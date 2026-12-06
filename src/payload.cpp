#include "payload_binding.h"

#include "compound_fields.h"
#include "compound_payload_layout.h"
#include "field_constraints.h"
#include "performance_diagnostics.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/field_representation.h"
#include "angaria/detail/utf8.h"

#include "angaria/registry.h"
#include "runtime_state.h"
#include "schema_metadata.h"
#include "session_controller.h"
#include "text_pool_storage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

namespace angaria::detail
{
  struct FlatFieldRules
  {
    struct Occurrence
    {
      std::size_t _index{};
      std::size_t _offset{};
      std::shared_ptr<const re2::RE2> _pattern;
    };

    std::vector<Occurrence> _fields;
  };
}

namespace angaria
{
  namespace
  {
    using angaria::detail::read_signed_le;
    using angaria::detail::read_unsigned_le;
    using angaria::detail::write_signed_le;
    using angaria::detail::write_unsigned_le;

    Error payload_error()
    {
      try
      {
        throw;
      }
      catch (const std::bad_alloc&)
      {
        return Error{ErrorCode::CapacityExceeded, "Insufficient memory for payload values or metadata", "payload.memory"};
      }
      catch (const std::length_error&)
      {
        return Error{ErrorCode::CapacityExceeded, "Payload values or metadata exceed container capacity", "payload.memory"};
      }
      catch (...)
      {
        return detail::runtime_caught_error();
      }
    }

    template <typename Float>
    void check_float_representation()
    {
      constexpr auto width = std::is_same_v<Float, float> ? 4u : 8u;
      if constexpr (sizeof(Float) != width || !std::numeric_limits<Float>::is_iec559)
      {
        detail::runtime_fail(ErrorCode::UnsupportedPolicy, "payload.representation",
                             "Binary floating-point payloads require IEEE 754 binary32/binary64");
      }
    }

    template <typename Value>
    bool integer_matches(EFieldBase base, const Value& value)
    {
      switch (base)
      {
      case EFieldBase::BASE_INT8:
        return std::holds_alternative<std::int8_t>(value);
      case EFieldBase::BASE_BYTE:
        return std::holds_alternative<std::uint8_t>(value);
      case EFieldBase::BASE_INT16:
        return std::holds_alternative<std::int16_t>(value);
      case EFieldBase::BASE_UINT16:
        return std::holds_alternative<std::uint16_t>(value);
      case EFieldBase::BASE_INT32:
        return std::holds_alternative<std::int32_t>(value);
      case EFieldBase::BASE_UINT32:
        return std::holds_alternative<std::uint32_t>(value);
      case EFieldBase::BASE_INT64:
        return std::holds_alternative<std::int64_t>(value);
      case EFieldBase::BASE_UINT64:
        return std::holds_alternative<std::uint64_t>(value);
      default:
        return false;
      }
    }

    bool scalar_matches(EFieldBase base, const PayloadValue& value)
    {
      switch (base)
      {
      case EFieldBase::BASE_CHAR:
        return std::holds_alternative<char>(value);
      case EFieldBase::BASE_FLOAT32:
        return std::holds_alternative<float>(value);
      case EFieldBase::BASE_FLOAT64:
        return std::holds_alternative<double>(value);
      default:
        return integer_matches(base, value);
      }
    }

    EnumerationNumber enumeration_number(const IntegerValue& value)
    {
      return std::visit([](auto integer) -> EnumerationNumber
      {
        if constexpr (std::is_signed_v<decltype(integer)>)
        {
          return static_cast<std::int64_t>(integer);
        }
        else
        {
          return static_cast<std::uint64_t>(integer);
        }
      }, value);
    }

    bool declared_enumerator(const FieldDescriptor& field, const IntegerValue& value)
    {
      const auto number = enumeration_number(value);
      const auto& entries = field._logical._enumerators;
      const auto entry = std::lower_bound(entries.begin(), entries.end(), number,
          [](const EnumeratorDescriptor& candidate, const EnumerationNumber& selected)
          {
            return candidate._value < selected;
          });
      return entry != entries.end() && entry->_value == number;
    }

    [[noreturn]] void invalid_value(const FieldDescriptor& field, std::size_t index, const char* message)
    {
      detail::runtime_fail(ErrorCode::InvalidArgument, "payload.values[" + std::to_string(index) + "]",
                           "Field " + field._name + ": " + message);
    }

    template <typename Value>
    const Value& require_payload_value(const FieldDescriptor& field, const PayloadValue& value,
                                       std::size_t index, const char* message)
    {
      const auto* selected = std::get_if<Value>(&value);
      if (!selected)
      {
        invalid_value(field, index, message);
      }
      return *selected;
    }

    bool matches_date_shape(const DateValue& date, DateShape shape)
    {
      switch (shape)
      {
      case DateShape::CalendarDate:
        return std::holds_alternative<std::chrono::year_month_day>(date._value);
      case DateShape::YearMonth:
        return std::holds_alternative<std::chrono::year_month>(date._value);
      case DateShape::Year:
        return std::holds_alternative<std::chrono::year>(date._value);
      case DateShape::MonthDay:
        return std::holds_alternative<std::chrono::month_day>(date._value);
      }
      return false;
    }

    bool valid_date(const DateValue& date)
    {
      return std::visit([](const auto& part) { return part.ok(); }, date._value);
    }

    bool valid_time_of_day(std::chrono::nanoseconds time)
    {
      return time >= std::chrono::nanoseconds::zero() && time < std::chrono::days{1};
    }

    bool valid_utc_offset(std::chrono::seconds offset, ZoneRepresentation zone)
    {
      if (zone == ZoneRepresentation::Utc)
      {
        return offset == std::chrono::seconds::zero();
      }
      return offset > -std::chrono::days{1} && offset < std::chrono::days{1};
    }

    void validate_offset(const FieldDescriptor& field, std::chrono::seconds offset, std::size_t index)
    {
      if (!valid_utc_offset(offset, field._logical._zone))
      {
        invalid_value(field, index, "UTC offset must be zero for UTC or within one day for RecordedOffset");
      }
    }

    void validate_time(const FieldDescriptor& field, const TimeValue& time, std::size_t index)
    {
      if (!valid_time_of_day(time._sinceMidnight))
      {
        invalid_value(field, index, "Time must be in the half-open range from midnight to the next midnight");
      }
      validate_offset(field, time._utcOffset, index);
    }

    void validate_scalar(const FieldDescriptor& field, const PayloadValue& value, std::size_t index)
    {
      if (!scalar_matches(field._base, value))
      {
        invalid_value(field, index, "Value alternative must exactly match the scalar storage base");
      }
    }

    void validate_value(const FieldDescriptor& field, const PayloadValue& value, std::size_t index)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
        validate_scalar(field, value, index);
        return;
      case FieldLogicalKind::Boolean:
        if (!std::holds_alternative<bool>(value))
        {
          invalid_value(field, index, "A Boolean requires an explicit bool value");
        }
        return;
      case FieldLogicalKind::Bits:
      {
        if (field._size == 16)
        {
          require_payload_value<BitField128Value>(field, value, index, "A 128-bit field requires BitField128Value");
          return;
        }
        if (field._size == 32)
        {
          require_payload_value<BitField256Value>(field, value, index, "A 256-bit field requires BitField256Value");
          return;
        }
        const auto& bits = require_payload_value<BitFieldValue>(field, value, index, "A bit field requires BitFieldValue");
        if (field._size < 8 && bits._value >= (std::uint64_t{1} << (field._size * 8)))
        {
          invalid_value(field, index, "Bit-field value exceeds its declared width");
        }
        return;
      }
      case FieldLogicalKind::Enumeration:
      {
        const auto* selected = std::get_if<EnumValue>(&value);
        if (!selected || !integer_matches(field._base, selected->_value))
        {
          invalid_value(field, index, "An enum requires EnumValue with the exact underlying integer alternative");
        }
        if (!declared_enumerator(field, selected->_value))
        {
          invalid_value(field, index, "Enum number has no registered label");
        }
        return;
      }
      case FieldLogicalKind::FixedAscii:
      {
        const auto* text = std::get_if<FixedAsciiValue>(&value);
        if (!text || text->_text.size() != field._size)
        {
          invalid_value(field, index, "Fixed ASCII requires exactly the declared number of bytes");
        }
        for (const auto byte : text->_text)
        {
          if (static_cast<unsigned char>(byte) > 0x7f)
          {
            invalid_value(field, index, "Fixed ASCII contains a byte outside 00..7f");
          }
        }
        return;
      }
      case FieldLogicalKind::Date:
      {
        const auto& date = require_payload_value<DateValue>(field, value, index, "A date requires DateValue");
        if (!matches_date_shape(date, field._logical._dateShape) || !valid_date(date))
        {
          invalid_value(field, index, "Date must match the declared shape and be a valid Gregorian date or part");
        }
        return;
      }
      case FieldLogicalKind::Time:
        validate_time(field, require_payload_value<TimeValue>(field, value, index, "A time requires TimeValue"), index);
        return;
      case FieldLogicalKind::DateTime:
      {
        const auto& dateTime = require_payload_value<DateTimeValue>(field, value, index, "A date and time requires DateTimeValue");
        if (!dateTime._date.ok())
        {
          invalid_value(field, index, "Date and time requires a valid Gregorian date");
        }
        validate_time(field, dateTime._time, index);
        return;
      }
      case FieldLogicalKind::Timestamp:
      {
        const auto& timestamp = require_payload_value<TimestampValue>(field, value, index, "A timestamp requires TimestampValue");
        validate_offset(field, timestamp._utcOffset, index);
        return;
      }
      case FieldLogicalKind::Duration:
      {
        const auto& duration = require_payload_value<DurationValue>(field, value, index, "A duration requires DurationValue");
        if (detail::duration_unit(field._base) != duration._unit)
        {
          invalid_value(field, index, "Duration unit must match the declared unit");
        }
        return;
      }
      case FieldLogicalKind::Sequence:
        require_payload_value<SequenceValue>(field, value, index, "A sequence requires SequenceValue");
        return;
      case FieldLogicalKind::Guid:
        require_payload_value<GuidValue>(field, value, index, "A GUID requires GuidValue");
        return;
      case FieldLogicalKind::Symbol:
      {
        const auto& text = require_payload_value<SymbolValue>(field, value, index, "A symbol requires SymbolValue")._text;
        const auto characters = text.size() <= 4u * field._logical._textLimit
            ? detail::utf8_scalar_count(text) : std::nullopt;
        if (!characters || *characters > field._logical._textLimit)
        {
          invalid_value(field, index, "Symbol text must be valid UTF-8 within its declared character limit");
        }
        return;
      }
      case FieldLogicalKind::Utf8String:
      {
        const auto& text = require_payload_value<Utf8StringValue>(field, value, index, "A UTF-8 string requires Utf8StringValue")._text;
        if (text.size() > field._logical._textLimit || !detail::utf8_scalar_count(text))
        {
          invalid_value(field, index, "String text must be valid UTF-8 within its declared byte limit");
        }
        return;
      }
      case FieldLogicalKind::Array:
      case FieldLogicalKind::Tuple:
      case FieldLogicalKind::RepeatingGroup:
        break;
      }
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unknown logical Field kind");
    }

    template <typename Float>
    void write_float(std::span<std::byte> output, std::size_t offset, Float value)
    {
      using Bits = std::conditional_t<std::is_same_v<Float, float>, std::uint32_t, std::uint64_t>;
      if constexpr (sizeof(Float) == sizeof(Bits) && std::numeric_limits<Float>::is_iec559)
      {
        write_unsigned_le(output, offset, std::bit_cast<Bits>(value));
      }
      else
      {
        check_float_representation<Float>();
      }
    }

    template <typename Float>
    Float read_float(std::span<const std::byte> input, std::size_t offset)
    {
      using Bits = std::conditional_t<std::is_same_v<Float, float>, std::uint32_t, std::uint64_t>;
      if constexpr (sizeof(Float) == sizeof(Bits) && std::numeric_limits<Float>::is_iec559)
      {
        return std::bit_cast<Float>(read_unsigned_le<Bits>(input, offset));
      }
      else
      {
        check_float_representation<Float>();
        return Float{};
      }
    }

    void write_scalar(std::span<std::byte> output, std::size_t offset, const PayloadValue& value)
    {
      std::visit([&](const auto& scalar)
      {
        using Type = std::remove_cvref_t<decltype(scalar)>;
        if constexpr (std::is_same_v<Type, char>)
        {
          write_unsigned_le(output, offset, std::bit_cast<std::uint8_t>(scalar));
        }
        else if constexpr (std::is_integral_v<Type> && !std::is_same_v<Type, bool>)
        {
          write_unsigned_le(output, offset, static_cast<std::make_unsigned_t<Type>>(scalar));
        }
        else if constexpr (std::is_floating_point_v<Type>)
        {
          write_float(output, offset, scalar);
        }
        else
        {
          detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Logical value reached the scalar encoder");
        }
      }, value);
    }

    PayloadValue read_scalar(EFieldBase base, std::span<const std::byte> input, std::size_t offset)
    {
      switch (base)
      {
      case EFieldBase::BASE_CHAR:
        return ScalarValue{std::in_place_type<char>, std::bit_cast<char>(read_unsigned_le<std::uint8_t>(input, offset))};
      case EFieldBase::BASE_BYTE:
        return ScalarValue{std::in_place_type<std::uint8_t>, read_unsigned_le<std::uint8_t>(input, offset)};
      case EFieldBase::BASE_INT8:
        return ScalarValue{std::in_place_type<std::int8_t>, read_signed_le<std::int8_t>(input, offset)};
      case EFieldBase::BASE_INT16:
        return ScalarValue{std::in_place_type<std::int16_t>, read_signed_le<std::int16_t>(input, offset)};
      case EFieldBase::BASE_UINT16:
        return ScalarValue{std::in_place_type<std::uint16_t>, read_unsigned_le<std::uint16_t>(input, offset)};
      case EFieldBase::BASE_INT32:
        return ScalarValue{std::in_place_type<std::int32_t>, read_signed_le<std::int32_t>(input, offset)};
      case EFieldBase::BASE_UINT32:
        return ScalarValue{std::in_place_type<std::uint32_t>, read_unsigned_le<std::uint32_t>(input, offset)};
      case EFieldBase::BASE_INT64:
        return ScalarValue{std::in_place_type<std::int64_t>, read_signed_le<std::int64_t>(input, offset)};
      case EFieldBase::BASE_UINT64:
        return ScalarValue{std::in_place_type<std::uint64_t>, read_unsigned_le<std::uint64_t>(input, offset)};
      case EFieldBase::BASE_FLOAT32:
        return ScalarValue{std::in_place_type<float>, read_float<float>(input, offset)};
      case EFieldBase::BASE_FLOAT64:
        return ScalarValue{std::in_place_type<double>, read_float<double>(input, offset)};
      default:
        detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unsupported Field base");
      }
    }

    void write_year(std::span<std::byte> output, std::size_t offset, std::chrono::year year)
    {
      write_signed_le(output, offset, static_cast<std::int16_t>(static_cast<int>(year)));
    }

    void write_month_day(std::span<std::byte> output, std::size_t offset, std::chrono::month_day date)
    {
      output[offset] = static_cast<std::byte>(static_cast<unsigned>(date.month()));
      output[offset + 1] = static_cast<std::byte>(static_cast<unsigned>(date.day()));
    }

    void write_calendar_date(std::span<std::byte> output, std::size_t offset, std::chrono::year_month_day date)
    {
      write_year(output, offset, date.year());
      write_month_day(output, offset + 2, date.month() / date.day());
    }

    void write_date(std::span<std::byte> output, std::size_t offset, const DateValue& date)
    {
      std::visit([&](auto part)
      {
        using Type = decltype(part);
        if constexpr (std::is_same_v<Type, std::chrono::year_month_day>)
        {
          write_calendar_date(output, offset, part);
        }
        else if constexpr (std::is_same_v<Type, std::chrono::year_month>)
        {
          write_year(output, offset, part.year());
          output[offset + 2] = static_cast<std::byte>(static_cast<unsigned>(part.month()));
        }
        else if constexpr (std::is_same_v<Type, std::chrono::year>)
        {
          write_year(output, offset, part);
        }
        else
        {
          write_month_day(output, offset, part);
        }
      }, date._value);
    }

    void write_offset(std::span<std::byte> output, std::size_t offset, ZoneRepresentation zone,
                      std::chrono::seconds utcOffset)
    {
      if (zone == ZoneRepresentation::RecordedOffset)
      {
        write_signed_le(output, offset, static_cast<std::int32_t>(utcOffset.count()));
      }
    }

    void write_time(std::span<std::byte> output, std::size_t offset, ZoneRepresentation zone, const TimeValue& time)
    {
      write_signed_le(output, offset, static_cast<std::int64_t>(time._sinceMidnight.count()));
      write_offset(output, offset + 8, zone, time._utcOffset);
    }

    void write_field(std::span<std::byte> output, std::size_t offset,
                       const FieldDescriptor& field, const PayloadValue& value, const TextPools* pools)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
        write_scalar(output, offset, value);
        return;
      case FieldLogicalKind::Boolean:
        output[offset] = std::get<bool>(value) ? std::byte{1} : std::byte{};
        return;
      case FieldLogicalKind::Bits:
      {
        if (field._size == 16)
        {
          const auto& bytes = std::get<BitField128Value>(value)._bytes;
          std::copy(bytes.begin(), bytes.end(), output.data() + offset);
          return;
        }
        if (field._size == 32)
        {
          const auto& bytes = std::get<BitField256Value>(value)._bytes;
          std::copy(bytes.begin(), bytes.end(), output.data() + offset);
          return;
        }
        write_unsigned_le(output, offset, std::get<BitFieldValue>(value)._value, field._size);
        return;
      }
      case FieldLogicalKind::Enumeration:
        std::visit([&](auto integer)
        {
          using Unsigned = std::make_unsigned_t<decltype(integer)>;
          write_unsigned_le(output, offset, static_cast<Unsigned>(integer));
        }, std::get<EnumValue>(value)._value);
        return;
      case FieldLogicalKind::FixedAscii:
      {
        const auto& text = std::get<FixedAsciiValue>(value)._text;
        for (std::size_t byte = 0; byte < text.size(); ++byte)
        {
          output[offset + byte] = static_cast<std::byte>(static_cast<unsigned char>(text[byte]));
        }
        return;
      }
      case FieldLogicalKind::Date:
        write_date(output, offset, std::get<DateValue>(value));
        return;
      case FieldLogicalKind::Time:
        write_time(output, offset, field._logical._zone, std::get<TimeValue>(value));
        return;
      case FieldLogicalKind::DateTime:
      {
        const auto& dateTime = std::get<DateTimeValue>(value);
        write_calendar_date(output, offset, dateTime._date);
        write_time(output, offset + 4, field._logical._zone, dateTime._time);
        return;
      }
      case FieldLogicalKind::Timestamp:
      {
        const auto& timestamp = std::get<TimestampValue>(value);
        write_signed_le(output, offset, static_cast<std::int64_t>(timestamp._utc.time_since_epoch().count()));
        write_offset(output, offset + 8, field._logical._zone, timestamp._utcOffset);
        return;
      }
      case FieldLogicalKind::Duration:
        write_signed_le(output, offset, std::get<DurationValue>(value)._count);
        return;
      case FieldLogicalKind::Sequence:
        write_unsigned_le(output, offset, std::get<SequenceValue>(value)._value);
        return;
      case FieldLogicalKind::Guid:
      {
        const auto& bytes = std::get<GuidValue>(value)._bytes;
        std::copy(bytes.begin(), bytes.end(), output.data() + offset);
        return;
      }
      case FieldLogicalKind::Symbol:
      {
        const auto ordinal = detail::TextPoolAccess::require_symbol_ordinal(*pools, std::get<SymbolValue>(value)._text);
        write_unsigned_le(output, offset, ordinal);
        return;
      }
      case FieldLogicalKind::Utf8String:
      {
        const auto ordinal = detail::TextPoolAccess::require_string_ordinal(*pools, std::get<Utf8StringValue>(value)._text);
        write_unsigned_le(output, offset, ordinal);
        return;
      }
      case FieldLogicalKind::Array:
      case FieldLogicalKind::Tuple:
      case FieldLogicalKind::RepeatingGroup:
        break;
      }
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unknown logical Field kind");
    }

    void check_value_count(std::size_t fields, std::size_t values)
    {
      if (values != fields)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "payload.values", "Value count must equal the schema's ordered Field count");
      }
    }

    void validate_values(std::span<const FieldDescriptor> fields, std::span<const PayloadValue> values)
    {
      check_value_count(fields.size(), values.size());
      for (std::size_t index = 0; index < values.size(); ++index)
      {
        validate_value(fields[index], values[index], index);
      }
    }

    void write_payload(std::span<const FieldDescriptor> fields, std::span<const PayloadValue> values,
                       std::span<std::byte> output, const TextPools* pools)
    {
      std::size_t offset{};
      for (std::size_t index = 0; index < values.size(); ++index)
      {
        write_field(output, offset, fields[index], values[index], pools);
        offset += fields[index]._size;
      }
    }

    IntegerValue read_enum_integer(EFieldBase base, std::span<const std::byte> input, std::size_t offset)
    {
      switch (base)
      {
      case EFieldBase::BASE_INT8:
        return read_signed_le<std::int8_t>(input, offset);
      case EFieldBase::BASE_BYTE:
        return read_unsigned_le<std::uint8_t>(input, offset);
      case EFieldBase::BASE_INT16:
        return read_signed_le<std::int16_t>(input, offset);
      case EFieldBase::BASE_UINT16:
        return read_unsigned_le<std::uint16_t>(input, offset);
      case EFieldBase::BASE_INT32:
        return read_signed_le<std::int32_t>(input, offset);
      case EFieldBase::BASE_UINT32:
        return read_unsigned_le<std::uint32_t>(input, offset);
      case EFieldBase::BASE_INT64:
        return read_signed_le<std::int64_t>(input, offset);
      case EFieldBase::BASE_UINT64:
        return read_unsigned_le<std::uint64_t>(input, offset);
      default:
        detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains invalid enum storage");
      }
    }

    std::chrono::year read_year(const FieldDescriptor& field, std::span<const std::byte> input,
                                std::size_t offset, std::size_t index)
    {
      const auto value = read_signed_le<std::int16_t>(input, offset);
      if (value < static_cast<int>(std::chrono::year::min()))
      {
        invalid_value(field, index, "Date wire year is outside the supported Gregorian year range");
      }
      return std::chrono::year{value};
    }

    std::chrono::month read_month(std::span<const std::byte> input, std::size_t offset)
    {
      return std::chrono::month{std::to_integer<unsigned>(input[offset])};
    }

    std::chrono::month_day read_month_day(std::span<const std::byte> input, std::size_t offset)
    {
      return read_month(input, offset) / std::chrono::day{std::to_integer<unsigned>(input[offset + 1])};
    }

    std::chrono::year_month_day read_calendar_date(const FieldDescriptor& field, std::span<const std::byte> input,
                                                   std::size_t offset, std::size_t index)
    {
      return read_year(field, input, offset, index) / read_month_day(input, offset + 2);
    }

    DateValue read_date_parts(const FieldDescriptor& field, std::span<const std::byte> input,
                              std::size_t offset, std::size_t index)
    {
      switch (field._logical._dateShape)
      {
      case DateShape::CalendarDate:
        return DateValue{read_calendar_date(field, input, offset, index)};
      case DateShape::YearMonth:
        return DateValue{read_year(field, input, offset, index) / read_month(input, offset + 2)};
      case DateShape::Year:
        return DateValue{read_year(field, input, offset, index)};
      case DateShape::MonthDay:
        return DateValue{read_month_day(input, offset)};
      }
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unknown date shape");
    }

    DateValue read_date(const FieldDescriptor& field, std::span<const std::byte> input,
                        std::size_t offset, std::size_t index)
    {
      const auto date = read_date_parts(field, input, offset, index);
      if (!valid_date(date))
      {
        invalid_value(field, index, "Date wire bytes do not describe a valid Gregorian date or part");
      }
      return date;
    }

    std::chrono::seconds read_offset(const FieldDescriptor& field, std::span<const std::byte> input,
                                     std::size_t offset)
    {
      if (field._logical._zone == ZoneRepresentation::RecordedOffset)
      {
        return std::chrono::seconds{read_signed_le<std::int32_t>(input, offset)};
      }
      return {};
    }

    TimeValue read_time(const FieldDescriptor& field, std::span<const std::byte> input,
                        std::size_t offset, std::size_t index)
    {
      const TimeValue time{std::chrono::nanoseconds{read_signed_le<std::int64_t>(input, offset)},
                           read_offset(field, input, offset + 8)};
      validate_time(field, time, index);
      return time;
    }

    DateTimeValue read_date_time(const FieldDescriptor& field, std::span<const std::byte> input,
                                 std::size_t offset, std::size_t index)
    {
      const auto date = read_calendar_date(field, input, offset, index);
      if (!date.ok())
      {
        invalid_value(field, index, "Date and time wire bytes do not contain a valid Gregorian date");
      }
      return DateTimeValue{date, read_time(field, input, offset + 4, index)};
    }

    void validate_wire_field(const FieldDescriptor& field, std::span<const std::byte> input,
                               std::size_t offset, std::size_t index, const TextPools* pools = nullptr)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
      case FieldLogicalKind::Bits:
      case FieldLogicalKind::Duration:
      case FieldLogicalKind::Sequence:
      case FieldLogicalKind::Guid:
        return;
      case FieldLogicalKind::Boolean:
      {
        const auto byte = std::to_integer<unsigned>(input[offset]);
        if (byte > 1)
        {
          invalid_value(field, index, "Boolean wire byte must be 00 or 01");
        }
        return;
      }
      case FieldLogicalKind::Enumeration:
      {
        auto number = read_enum_integer(field._base, input, offset);
        if (!declared_enumerator(field, number))
        {
          invalid_value(field, index, "Enum wire number has no registered label");
        }
        return;
      }
      case FieldLogicalKind::FixedAscii:
      {
        for (std::size_t byte = 0; byte < field._size; ++byte)
        {
          if (std::to_integer<unsigned>(input[offset + byte]) > 0x7f)
          {
            invalid_value(field, index, "Fixed ASCII wire byte is outside 00..7f");
          }
        }
        return;
      }
      case FieldLogicalKind::Date:
        read_date(field, input, offset, index);
        return;
      case FieldLogicalKind::Time:
        read_time(field, input, offset, index);
        return;
      case FieldLogicalKind::DateTime:
        read_date_time(field, input, offset, index);
        return;
      case FieldLogicalKind::Timestamp:
        validate_offset(field, read_offset(field, input, offset + 8), index);
        return;
      case FieldLogicalKind::Symbol:
        detail::TextPoolAccess::require_valid_symbol_ordinal(
            *pools, read_unsigned_le<std::uint32_t>(input, offset), field._logical._textLimit);
        return;
      case FieldLogicalKind::Utf8String:
        detail::TextPoolAccess::require_valid_string_ordinal(
            *pools, read_unsigned_le<std::uint64_t>(input, offset), field._logical._textLimit);
        return;
      case FieldLogicalKind::Array:
      case FieldLogicalKind::Tuple:
      case FieldLogicalKind::RepeatingGroup:
        break;
      }
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unknown logical Field kind");
    }

    struct DecodeTextContext
    {
      const TextPools* _pools;
      std::uint64_t _remainingBytes;
    };

    PayloadValue read_field(const FieldDescriptor& field, std::span<const std::byte> input,
                             std::size_t offset, std::size_t index, DecodeTextContext& text)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
        return read_scalar(field._base, input, offset);
      case FieldLogicalKind::Boolean:
        validate_wire_field(field, input, offset, index);
        return input[offset] == std::byte{1};
      case FieldLogicalKind::Bits:
        if (field._size == 16)
        {
          BitField128Value bits;
          std::copy_n(input.data() + offset, bits._bytes.size(), bits._bytes.begin());
          return bits;
        }
        if (field._size == 32)
        {
          BitField256Value bits;
          std::copy_n(input.data() + offset, bits._bytes.size(), bits._bytes.begin());
          return bits;
        }
        return BitFieldValue{read_unsigned_le(input, offset, field._size)};
      case FieldLogicalKind::Enumeration:
        validate_wire_field(field, input, offset, index);
        return EnumValue{read_enum_integer(field._base, input, offset)};
      case FieldLogicalKind::FixedAscii:
        validate_wire_field(field, input, offset, index);
        return FixedAsciiValue{std::string{reinterpret_cast<const char*>(input.data() + offset), field._size}};
      case FieldLogicalKind::Date:
        return read_date(field, input, offset, index);
      case FieldLogicalKind::Time:
        return read_time(field, input, offset, index);
      case FieldLogicalKind::DateTime:
        return read_date_time(field, input, offset, index);
      case FieldLogicalKind::Timestamp:
      {
        const auto utcOffset = read_offset(field, input, offset + 8);
        validate_offset(field, utcOffset, index);
        return TimestampValue{UtcTimestamp{std::chrono::nanoseconds{read_signed_le<std::int64_t>(input, offset)}}, utcOffset};
      }
      case FieldLogicalKind::Duration:
        return DurationValue{read_signed_le<std::int64_t>(input, offset), *detail::duration_unit(field._base)};
      case FieldLogicalKind::Sequence:
        return SequenceValue{read_unsigned_le<std::uint64_t>(input, offset)};
      case FieldLogicalKind::Guid:
      {
        GuidValue guid;
        std::copy_n(input.data() + offset, guid._bytes.size(), guid._bytes.begin());
        return guid;
      }
      case FieldLogicalKind::Symbol:
      {
        const auto& pools = *text._pools;
        auto value = detail::runtime_value(pools.resolve_symbol(
            {pools.session(), read_unsigned_le<std::uint32_t>(input, offset)}, field._logical._textLimit, text._remainingBytes));
        text._remainingBytes -= value.size();
        return SymbolValue{std::move(value)};
      }
      case FieldLogicalKind::Utf8String:
      {
        const auto& pools = *text._pools;
        auto value = detail::runtime_value(pools.resolve_string(
            {pools.session(), read_unsigned_le<std::uint64_t>(input, offset)}, field._logical._textLimit, text._remainingBytes));
        text._remainingBytes -= value.size();
        return Utf8StringValue{std::move(value)};
      }
      case FieldLogicalKind::Array:
      case FieldLogicalKind::Tuple:
      case FieldLogicalKind::RepeatingGroup:
        break;
      }
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unknown logical Field kind");
    }

    bool has_wire_constraints(const FieldDescriptor& field)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
      case FieldLogicalKind::Bits:
      case FieldLogicalKind::Duration:
      case FieldLogicalKind::Sequence:
      case FieldLogicalKind::Guid:
        return false;
      case FieldLogicalKind::Timestamp:
        return field._logical._zone == ZoneRepresentation::RecordedOffset;
      default:
        return true;
      }
    }

    using detail::CompoundPayloadLayout;
    using detail::CompoundPayloadNode;
    using detail::repeating_group_count_bytes;

    bool has_value_constraints(const FieldDescriptor& field)
    {
      const auto& rules = field._constraints;
      return rules._minimum || rules._maximum || rules._pattern;
    }

    std::shared_ptr<const re2::RE2> field_pattern(const FieldDescriptor& field)
    {
      return field._constraints._pattern
          ? detail::compile_field_pattern(*field._constraints._pattern, ErrorCode::InvalidArgument) : nullptr;
    }

    template<typename Number>
    void check_bounds(const FieldDescriptor& field, std::size_t index, Number value)
    {
      const auto& rules = field._constraints;
      if constexpr (std::is_floating_point_v<Number>)
      {
        if (std::isnan(value))
        {
          invalid_value(field, index, "NaN has no ordered value for a bounded Field");
        }
      }
      if ((rules._minimum && value < std::get<Number>(*rules._minimum)) ||
          (rules._maximum && value > std::get<Number>(*rules._maximum)))
      {
        invalid_value(field, index, "Value is outside the inclusive Field bounds");
      }
    }

    void check_pattern(const FieldDescriptor& field, std::size_t index, const re2::RE2& pattern,
                        std::string_view text)
    {
      if (!detail::matches_field_pattern(pattern, text))
      {
        invalid_value(field, index, "Text does not match its whole-Field pattern");
      }
    }

    void validate_field_rules(const FieldDescriptor& field, const re2::RE2* pattern,
                              std::span<const std::byte> input, std::size_t offset,
                              std::size_t index, const TextPools* pools)
    {
      if (pattern)
      {
        std::string_view text;
        switch (field._logical._kind)
        {
        case FieldLogicalKind::Symbol:
          text = detail::TextPoolAccess::symbol_text(*pools, read_unsigned_le<std::uint32_t>(input, offset),
                                                     field._logical._textLimit);
          break;
        case FieldLogicalKind::Utf8String:
          text = detail::TextPoolAccess::string_text(*pools, read_unsigned_le<std::uint64_t>(input, offset),
                                                     field._logical._textLimit);
          break;
        default:
          // Fixed ASCII matches the stored width, including its spaces.
          text = std::string_view{reinterpret_cast<const char*>(input.data() + offset), field._size};
          break;
        }
        check_pattern(field, index, *pattern, text);
        return;
      }

      if (const auto shape = detail::integer_bound_shape(field))
      {
        if (shape->_signed)
        {
          const auto value = field._logical._kind == FieldLogicalKind::Duration
              ? read_signed_le<std::int64_t>(input, offset)
              : std::visit([](auto number) { return static_cast<std::int64_t>(number); },
                           read_enum_integer(field._base, input, offset));
          check_bounds(field, index, value);
        }
        else
        {
          check_bounds(field, index, read_unsigned_le(input, offset, shape->_bytes));
        }
        return;
      }
      const double value = field._base == EFieldBase::BASE_FLOAT32
          ? std::bit_cast<float>(read_unsigned_le<std::uint32_t>(input, offset))
          : std::bit_cast<double>(read_unsigned_le<std::uint64_t>(input, offset));
      check_bounds(field, index, value);
    }

    std::shared_ptr<const detail::FlatFieldRules> compile_flat_field_rules(std::span<const FieldDescriptor> fields)
    {
      std::shared_ptr<detail::FlatFieldRules> rules;
      std::map<FieldId, std::shared_ptr<const re2::RE2>> patterns;
      std::size_t offset{};
      for (std::size_t index = 0; index < fields.size(); ++index)
      {
        const auto& field = fields[index];
        if (has_value_constraints(field))
        {
          if (!rules)
          {
            rules = std::make_shared<detail::FlatFieldRules>();
          }
          std::shared_ptr<const re2::RE2> pattern;
          if (field._constraints._pattern)
          {
            const auto [entry, added] = patterns.try_emplace(field._id);
            if (added)
            {
              entry->second = field_pattern(field);
            }
            pattern = entry->second;
          }
          rules->_fields.push_back({index, offset, std::move(pattern)});
        }
        offset += field._size;
      }
      return rules;
    }

    template <typename Visit>
    void visit_fields(std::span<const CompoundPayloadNode* const> fields, std::size_t offset, Visit visit)
    {
      for (std::size_t index = 0; index < fields.size(); ++index)
      {
        const auto& field = *fields[index];
        visit(field, offset, index);
        offset += field._field._size;
      }
    }

    template <typename Visit>
    void visit_elements(const CompoundPayloadNode& node, std::size_t offset, Visit visit)
    {
      const auto& element = *node._children.front();
      for (std::size_t index = 0; index < node._field._logical._compoundCount; ++index)
      {
        visit(element, offset, index);
        offset += element._field._size;
      }
    }

    void validate_node_value(const CompoundPayloadNode& node, const PayloadValue& value, std::size_t index)
    {
      const auto& field = node._field;
      const auto validate_members = [&](const TupleValue& tuple)
      {
        if (tuple._fields.size() != node._children.size())
        {
          invalid_value(field, index, "Tuple or group row must have exactly the declared member count");
        }
        for (std::size_t member = 0; member < tuple._fields.size(); ++member)
        {
          validate_node_value(*node._children[member], tuple._fields[member], index);
        }
      };
      switch (field._logical._kind)
      {
      case FieldLogicalKind::Array:
      {
        const auto& elements = require_payload_value<ArrayValue>(field, value, index, "An array requires ArrayValue")._elements;
        if (elements.size() != field._logical._compoundCount)
        {
          invalid_value(field, index, "Array must have exactly the declared element count");
        }
        const auto& element = *node._children.front();
        for (const auto& item : elements)
        {
          validate_node_value(element, item, index);
        }
        return;
      }
      case FieldLogicalKind::Tuple:
        validate_members(require_payload_value<TupleValue>(field, value, index, "A tuple requires TupleValue"));
        return;
      case FieldLogicalKind::RepeatingGroup:
      {
        const auto& rows = require_payload_value<GroupValue>(field, value, index, "A repeating group requires GroupValue")._rows;
        if (rows.size() > field._logical._compoundCount)
        {
          invalid_value(field, index, "Repeating group row count exceeds its declared maximum");
        }
        for (const auto& row : rows)
        {
          validate_members(row);
        }
        return;
      }
      default:
        validate_value(field, value, index);
        return;
      }
    }

    void write_node(std::span<std::byte> output, std::size_t offset,
                    const CompoundPayloadNode& node, const PayloadValue& value, const TextPools* pools)
    {
      const auto write_members = [&](std::size_t start, const TupleValue& tuple)
      {
        visit_fields(node._children, start, [&](const auto& child, std::size_t memberOffset, std::size_t member)
        {
          write_node(output, memberOffset, child, tuple._fields[member], pools);
        });
      };
      switch (node._field._logical._kind)
      {
      case FieldLogicalKind::Array:
      {
        const auto& elements = std::get<ArrayValue>(value)._elements;
        visit_elements(node, offset, [&](const auto& child, std::size_t elementOffset, std::size_t element)
        {
          write_node(output, elementOffset, child, elements[element], pools);
        });
        return;
      }
      case FieldLogicalKind::Tuple:
        write_members(offset, std::get<TupleValue>(value));
        return;
      case FieldLogicalKind::RepeatingGroup:
      {
        const auto& rows = std::get<GroupValue>(value)._rows;
        write_unsigned_le(output, offset, static_cast<std::uint32_t>(rows.size()));
        auto rowOffset = offset + repeating_group_count_bytes;
        for (const auto& row : rows)
        {
          write_members(rowOffset, row);
          rowOffset += node._rowWidth;
        }
        auto unused = output.subspan(rowOffset, offset + node._field._size - rowOffset);
        std::fill(unused.begin(), unused.end(), std::byte{});
        return;
      }
      default:
        write_field(output, offset, node._field, value, pools);
        return;
      }
    }

    std::uint32_t group_row_count(const CompoundPayloadNode& node, std::span<const std::byte> input,
                                  std::size_t offset, std::size_t index)
    {
      const auto rows = read_unsigned_le<std::uint32_t>(input, offset);
      if (rows > node._field._logical._compoundCount)
      {
        invalid_value(node._field, index, "Wire repeating group row count exceeds its declared maximum");
      }
      return rows;
    }

    std::uint32_t active_group_rows(const CompoundPayloadNode& node, std::span<const std::byte> input,
                                    std::size_t offset, std::size_t index)
    {
      const auto rows = group_row_count(node, input, offset, index);
      const auto used = repeating_group_count_bytes + std::size_t{rows} * node._rowWidth;
      if (!detail::all_zero(input.subspan(offset + used, node._field._size - used)))
      {
        invalid_value(node._field, index, "Unused repeating group row slots must contain zero bytes");
      }
      return rows;
    }

    void validate_node_wire(const CompoundPayloadNode& node, std::span<const std::byte> input,
                            std::size_t offset, std::size_t index, const TextPools* pools)
    {
      if (!node._hasWireConstraints)
      {
        return;
      }
      const auto validate_child = [&](const auto& child, std::size_t childOffset, std::size_t)
      {
        validate_node_wire(child, input, childOffset, index, pools);
      };
      switch (node._field._logical._kind)
      {
      case FieldLogicalKind::Array:
        visit_elements(node, offset, validate_child);
        return;
      case FieldLogicalKind::Tuple:
        visit_fields(node._children, offset, validate_child);
        return;
      case FieldLogicalKind::RepeatingGroup:
      {
        const auto rows = active_group_rows(node, input, offset, index);
        auto rowOffset = offset + repeating_group_count_bytes;
        for (std::uint32_t row = 0; row < rows; ++row)
        {
          visit_fields(node._children, rowOffset, validate_child);
          rowOffset += node._rowWidth;
        }
        return;
      }
      default:
        validate_wire_field(node._field, input, offset, index, pools);
        return;
      }
    }

    PayloadValue read_node(const CompoundPayloadNode& node, std::span<const std::byte> input,
                           std::size_t offset, std::size_t index, DecodeTextContext& text)
    {
      const auto read_members = [&](std::size_t start)
      {
        TupleValue tuple;
        tuple._fields.reserve(node._children.size());
        visit_fields(node._children, start, [&](const auto& child, std::size_t memberOffset, std::size_t)
        {
          tuple._fields.emplace_back(read_node(child, input, memberOffset, index, text));
        });
        return tuple;
      };
      switch (node._field._logical._kind)
      {
      case FieldLogicalKind::Array:
      {
        ArrayValue array;
        array._elements.reserve(node._field._logical._compoundCount);
        visit_elements(node, offset, [&](const auto& child, std::size_t elementOffset, std::size_t)
        {
          array._elements.emplace_back(read_node(child, input, elementOffset, index, text));
        });
        return array;
      }
      case FieldLogicalKind::Tuple:
        return read_members(offset);
      case FieldLogicalKind::RepeatingGroup:
      {
        GroupValue group;
        const auto rows = active_group_rows(node, input, offset, index);
        group._rows.reserve(rows);
        auto rowOffset = offset + repeating_group_count_bytes;
        for (std::uint32_t row = 0; row < rows; ++row)
        {
          group._rows.push_back(read_members(rowOffset));
          rowOffset += node._rowWidth;
        }
        return group;
      }
      default:
        return read_field(node._field, input, offset, index, text);
      }
    }

    void validate_node_rules(const CompoundPayloadNode& node, std::span<const std::byte> input,
                             std::size_t offset, std::size_t index, const TextPools* pools)
    {
      if (!node._hasValueConstraints)
      {
        return;
      }
      const auto child_rule = [&](const auto& child, std::size_t childOffset, std::size_t)
      {
        validate_node_rules(child, input, childOffset, index, pools);
      };
      switch (node._field._logical._kind)
      {
      case FieldLogicalKind::Array:
        visit_elements(node, offset, child_rule);
        return;
      case FieldLogicalKind::Tuple:
        visit_fields(node._children, offset, child_rule);
        return;
      case FieldLogicalKind::RepeatingGroup:
      {
        const auto rows = group_row_count(node, input, offset, index);
        auto rowOffset = offset + repeating_group_count_bytes;
        for (std::uint32_t row = 0; row < rows; ++row)
        {
          visit_fields(node._children, rowOffset, child_rule);
          rowOffset += node._rowWidth;
        }
        return;
      }
      default:
        validate_field_rules(node._field, node._pattern.get(), input, offset, index, pools);
        return;
      }
    }

    // Text codecs work with owning text independently of pool storage. Use the
    // same bounds and compiled pattern as native wire validation.
    void validate_typed_rules(const FieldDescriptor& field, const re2::RE2* pattern,
                              const PayloadValue& value, std::size_t index)
    {
      std::visit([&](const auto& item)
      {
        using Type = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<Type, FixedAsciiValue> || std::is_same_v<Type, SymbolValue> ||
                      std::is_same_v<Type, Utf8StringValue>)
        {
          check_pattern(field, index, *pattern, item._text);
        }
        else if constexpr (std::is_same_v<Type, DurationValue>)
        {
          check_bounds(field, index, item._count);
        }
        else if constexpr (std::is_same_v<Type, SequenceValue>)
        {
          check_bounds(field, index, item._value);
        }
        else if constexpr (std::is_floating_point_v<Type>)
        {
          check_bounds(field, index, static_cast<double>(item));
        }
        else if constexpr (std::is_integral_v<Type> && !std::is_same_v<Type, bool> && !std::is_same_v<Type, char>)
        {
          using Bound = std::conditional_t<std::is_signed_v<Type>, std::int64_t, std::uint64_t>;
          check_bounds(field, index, static_cast<Bound>(item));
        }
      }, value);
    }

    void validate_typed_node_rules(const CompoundPayloadNode& node, const PayloadValue& value, std::size_t index)
    {
      if (!node._hasValueConstraints)
      {
        return;
      }
      const auto members = [&](const TupleValue& tuple)
      {
        for (std::size_t member = 0; member < tuple._fields.size(); ++member)
        {
          validate_typed_node_rules(*node._children[member], tuple._fields[member], index);
        }
      };
      switch (node._field._logical._kind)
      {
      case FieldLogicalKind::Array:
        for (const auto& element : std::get<ArrayValue>(value)._elements)
        {
          validate_typed_node_rules(*node._children.front(), element, index);
        }
        return;
      case FieldLogicalKind::Tuple:
        members(std::get<TupleValue>(value));
        return;
      case FieldLogicalKind::RepeatingGroup:
        for (const auto& row : std::get<GroupValue>(value)._rows)
        {
          members(row);
        }
        return;
      default:
        validate_typed_rules(node._field, node._pattern.get(), value, index);
        return;
      }
    }

    void validate_resolved_values(std::span<const FieldDescriptor> fields, const CompoundPayloadLayout* layout,
                                  std::span<const PayloadValue> values)
    {
      if (!layout)
      {
        validate_values(fields, values);
        return;
      }
      check_value_count(layout->_roots.size(), values.size());
      for (std::size_t index = 0; index < values.size(); ++index)
      {
        validate_node_value(*layout->_roots[index], values[index], index);
      }
    }

    void write_resolved_payload(std::span<const FieldDescriptor> fields, const CompoundPayloadLayout* layout,
                                std::span<const PayloadValue> values, std::span<std::byte> output,
                                const TextPools* pools)
    {
      if (!layout)
      {
        write_payload(fields, values, output, pools);
        return;
      }
      visit_fields(layout->_roots, 0, [&](const auto& node, std::size_t offset, std::size_t index)
      {
        write_node(output, offset, node, values[index], pools);
      });
    }

    void validate_codec_field(const FieldDescriptor& field)
    {
      detail::runtime_value(detail::mapped::validate_field_descriptor(field));
      if (detail::compound_kind(field._logical._kind))
      {
        return; // The graph compiler verifies the exact width and nesting.
      }
      detail::runtime_validate_field_policy(field, ErrorCode::InvalidArgument);
      if (field._base == EFieldBase::BASE_FLOAT32)
      {
        check_float_representation<float>();
      }
      else if (field._base == EFieldBase::BASE_FLOAT64)
      {
        check_float_representation<double>();
      }
    }

    class CompoundPayloadCompiler
    {
    public:
      CompoundPayloadCompiler(const RegistrySnapshot& snapshot, CompoundPayloadLayout& layout) : _layout(layout)
      {
        for (const auto& entry : snapshot._fields)
        {
          const auto& field = entry._descriptor;
          const auto [position, added] = _catalog.emplace(field._id, &field);
          if (!added)
          {
            position->second = nullptr; // Reject duplication only if this Field is reached.
          }
        }
      }

      const CompoundPayloadNode& field_node(FieldId id, unsigned depth)
      {
        if (depth > detail::max_compound_depth)
        {
          detail::runtime_fail(ErrorCode::InvalidArgument, "field.depth", "Compound Field nesting exceeds sixteen layers");
        }
        const auto [position, added] = _layout._nodes.try_emplace(id);
        auto& node = position->second;
        if (!added)
        {
          if (!node._compiled)
          {
            detail::runtime_fail(ErrorCode::InvalidArgument, "field.children", "Compound Field references contain a cycle");
          }
          return node;
        }
        const auto entry = _catalog.find(id);
        if (entry == _catalog.end())
        {
          detail::runtime_fail(ErrorCode::NotFound, "field.children", "A referenced member Field is absent from the snapshot");
        }
        if (!entry->second)
        {
          detail::runtime_fail(ErrorCode::InvalidArgument, "field.children", "Snapshot has duplicate definitions for a referenced member Field");
        }
        const auto& supplied = *entry->second;
        validate_codec_field(supplied);
        if (!_names.emplace(supplied._name, supplied._id).second)
        {
          detail::runtime_fail(ErrorCode::InvalidArgument, "field.name", "Referenced Field names must identify unique definitions");
        }
        node._field = detail::runtime_value(detail::mapped::canonicalize_field_descriptor(supplied));
        node._hasWireConstraints = has_wire_constraints(node._field);
        node._hasValueConstraints = has_value_constraints(node._field);
        if (node._hasValueConstraints)
        {
          node._pattern = field_pattern(node._field);
        }
        if (detail::compound_kind(node._field._logical._kind))
        {
          compile_children(node, depth);
        }
        node._compiled = true;
        return node;
      }

    private:
      void compile_children(CompoundPayloadNode& node, unsigned depth)
      {
        const auto& logical = node._field._logical;
        std::vector<const FieldDescriptor*> descriptors;
        std::vector<unsigned> childDepths;
        descriptors.reserve(logical._compoundFields.size());
        childDepths.reserve(logical._compoundFields.size());
        node._children.reserve(logical._compoundFields.size());
        const bool group = logical._kind == FieldLogicalKind::RepeatingGroup;
        node._hasWireConstraints = group;
        for (const auto id : logical._compoundFields)
        {
          const auto& child = field_node(id, depth + 1);
          node._children.push_back(&child);
          descriptors.push_back(&child._field);
          childDepths.push_back(child._depth);
          node._hasWireConstraints |= child._hasWireConstraints;
          node._hasValueConstraints |= child._hasValueConstraints;
        }
        const auto width = detail::compound_field_width(node._field, descriptors, ErrorCode::InvalidArgument);
        if (width != node._field._size)
        {
          detail::runtime_fail(ErrorCode::InvalidArgument, "field.size", "Declared Field size must match its compound wire width");
        }
        node._depth = detail::compound_field_depth(childDepths, ErrorCode::InvalidArgument);
        if (group)
        {
          node._rowWidth = static_cast<std::uint32_t>((width - repeating_group_count_bytes) / logical._compoundCount);
        }
      }

      CompoundPayloadLayout& _layout;
      std::map<FieldId, const FieldDescriptor*> _catalog;
      std::map<std::string_view, FieldId> _names;
    };

    std::shared_ptr<const CompoundPayloadLayout> compile_compound_layout(const RegistrySnapshot& snapshot,
                                                                         std::span<const FieldId> fields)
    {
      auto layout = std::make_shared<CompoundPayloadLayout>();
      CompoundPayloadCompiler compiler{snapshot, *layout};
      layout->_roots.reserve(fields.size());
      for (const auto id : fields)
      {
        layout->_roots.push_back(&compiler.field_node(id, 0));
      }
      return layout;
    }

    bool same_field(const FieldDescriptor& left, const FieldDescriptor& right)
    {
      return left._id == right._id && left._name == right._name && left._base == right._base &&
             left._size == right._size && left._doc == right._doc && left._logical == right._logical &&
             left._constraints == right._constraints;
    }

    const MessageDescriptor& select_schema(const RegistrySnapshot& snapshot, SchemaId schema)
    {
      if (schema._type == MessageType::Invalid || schema._version == 0)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "message.schema", "Message type and version must be nonzero");
      }
      const MessageDescriptor* selected{};
      for (const auto& message : snapshot._messages)
      {
        if (message._descriptor._schema == schema)
        {
          if (selected)
          {
            detail::runtime_fail(ErrorCode::InvalidArgument, "message.schema", "Snapshot has duplicate definitions for the exact schema");
          }
          selected = &message._descriptor;
        }
      }
      if (!selected)
      {
        detail::runtime_fail(ErrorCode::NotFound, "message.schema", "Exact message schema is not present in the snapshot");
      }
      detail::runtime_value(detail::mapped::validate_message_descriptor(*selected));
      for (const auto& message : snapshot._messages)
      {
        const auto& candidate = message._descriptor;
        if ((candidate._schema._type == schema._type) != (candidate._name == selected->_name))
        {
          detail::runtime_fail(ErrorCode::InvalidArgument, "message.schema", "Message type and name disagree within the selected schema family");
        }
      }
      return *selected;
    }
  } // namespace

  BinaryPayloadCodec::BinaryPayloadCodec(SchemaId schema, std::vector<FieldDescriptor> fields,
                                           std::uint64_t payloadSize,
                                           std::shared_ptr<const CompoundPayloadLayout> compoundLayout,
                                           bool usesTextPools, std::optional<TextPools> pools)
      : _schema(schema), _fields(std::move(fields)), _payloadSize(payloadSize),
        _compoundLayout(std::move(compoundLayout)),
        _flatFieldRules(_compoundLayout ? nullptr : compile_flat_field_rules(_fields)),
        _textPools(usesTextPools && pools && pools->session() != SessionId{} ? std::move(pools) : std::nullopt),
        _usesTextPools(usesTextPools),
        _hasWireConstraints(_compoundLayout
            ? std::ranges::any_of(_compoundLayout->_roots, [](const auto* node) { return node->_hasWireConstraints; })
            : std::ranges::any_of(_fields, has_wire_constraints)),
        _hasValueConstraints(_compoundLayout
            ? std::ranges::any_of(_compoundLayout->_roots, [](const auto* node) { return node->_hasValueConstraints; })
            : static_cast<bool>(_flatFieldRules))
  {
  }

  BinaryPayloadCodec::BinaryPayloadCodec(BinaryPayloadCodec&& other) noexcept
      : _schema(std::exchange(other._schema, {})), _fields(std::move(other._fields)),
        _payloadSize(std::exchange(other._payloadSize, 0)),
        _compoundLayout(std::move(other._compoundLayout)),
        _flatFieldRules(std::move(other._flatFieldRules)),
        _textPools(std::exchange(other._textPools, std::nullopt)),
        _usesTextPools(std::exchange(other._usesTextPools, false)),
        _hasWireConstraints(std::exchange(other._hasWireConstraints, false)),
        _hasValueConstraints(std::exchange(other._hasValueConstraints, false))
  {
    other._fields.clear();
  }

  BinaryPayloadCodec& BinaryPayloadCodec::operator=(const BinaryPayloadCodec& other)
  {
    if (this != &other)
    {
      // Descriptor strings can allocate while copying. Commit only after the
      // complete schema, ordered metadata, and byte count have been copied.
      BinaryPayloadCodec copy{other};
      *this = std::move(copy);
    }
    return *this;
  }

  BinaryPayloadCodec& BinaryPayloadCodec::operator=(BinaryPayloadCodec&& other) noexcept
  {
    if (this != &other)
    {
      _schema = std::exchange(other._schema, {});
      _fields = std::move(other._fields);
      _payloadSize = std::exchange(other._payloadSize, 0);
      _compoundLayout = std::move(other._compoundLayout);
      _flatFieldRules = std::move(other._flatFieldRules);
      _textPools = std::exchange(other._textPools, std::nullopt);
      _usesTextPools = std::exchange(other._usesTextPools, false);
      _hasWireConstraints = std::exchange(other._hasWireConstraints, false);
      _hasValueConstraints = std::exchange(other._hasValueConstraints, false);
      other._fields.clear();
    }
    return *this;
  }

  Result<BinaryPayloadCodec> BinaryPayloadCodec::from_registry(const Registry& registry, SchemaId schema,
                                                               std::uint64_t maxPayloadBytes)
  {
    try
    {
      const auto snapshot = detail::runtime_value(registry.snapshot());
      auto codec = compile(snapshot, select_schema(snapshot, schema), maxPayloadBytes);
      if (codec.uses_text_pools())
      {
        const auto& state = *registry._state;
        const auto& controller = *state._controller;
        codec._textPools = detail::runtime_value(detail::TextPoolAccess::open(state._directory,
            controller.session_id(), controller.configuration()._limits, false));
      }
      return codec;
    }
    catch (...)
    {
      return payload_error();
    }
  }

  Result<BinaryPayloadCodec> BinaryPayloadCodec::from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                               std::uint64_t maxPayloadBytes, std::optional<TextPools> pools)
  {
    try
    {
      return compile(snapshot, select_schema(snapshot, schema), maxPayloadBytes, std::move(pools));
    }
    catch (...)
    {
      return payload_error();
    }
  }

  BinaryPayloadCodec BinaryPayloadCodec::compile(const RegistrySnapshot& snapshot, const MessageDescriptor& selected,
                                                  std::uint64_t maxPayloadBytes, std::optional<TextPools> pools)
  {
    ANGARIA_DIAGNOSTIC_SCOPE(CodecBuild);
    if (selected._payloadProfile != PayloadProfile::FixedBinary)
    {
      detail::runtime_fail(ErrorCode::UnsupportedPolicy, "payload.profile", "Field decoding requires a FixedBinary schema");
    }
    std::map<FieldId, const FieldDescriptor*> referenced;
    for (const auto field : selected._fields)
    {
      referenced.try_emplace(field, nullptr);
    }
    std::map<std::string_view, FieldId> names;
    for (const auto& field : snapshot._fields)
    {
      const auto& descriptor = field._descriptor;
      const auto needed = referenced.find(descriptor._id);
      if (needed == referenced.end())
      {
        continue;
      }
      if (needed->second)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "message.fields", "Snapshot has duplicate definitions for a referenced Field ID");
      }
      validate_codec_field(descriptor);
      if (!names.emplace(descriptor._name, descriptor._id).second)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "field.name", "Referenced Field names must identify unique definitions");
      }
      needed->second = &descriptor;
    }

    std::uint64_t size{};
    bool hasCompound{};
    bool usesTextPools{};
    for (const auto id : selected._fields)
    {
      const auto* field = referenced.at(id);
      if (!field)
      {
        detail::runtime_fail(ErrorCode::NotFound, "message.fields", "A referenced Field is absent from the snapshot");
      }
      const auto next = detail::checked_add(size, field->_size);
      if (!next || *next > maxPayloadBytes)
      {
        detail::runtime_fail(ErrorCode::CapacityExceeded, "payload.capacity", "Schema payload exceeds its configured byte limit");
      }
      size = *next;
      hasCompound |= detail::compound_kind(field->_logical._kind);
      usesTextPools |= detail::pool_field_kind(field->_logical._kind);
    }
    if (!detail::fits_size_t(size) || size > std::vector<std::byte>{}.max_size() ||
        selected._fields.size() > std::vector<FieldDescriptor>{}.max_size())
    {
      detail::runtime_fail(ErrorCode::CapacityExceeded, "payload.capacity", "Schema payload or layout exceeds host container capacity");
    }
    // Validate the whole byte budget before duplicating the ordered metadata,
    // particularly when one registered Field appears many times in a schema.
    std::vector<FieldDescriptor> ordered;
    ordered.reserve(selected._fields.size());
    for (const auto id : selected._fields)
    {
      ordered.push_back(detail::runtime_value(
          detail::mapped::canonicalize_field_descriptor(*referenced.at(id))));
    }
    auto layout = hasCompound ? compile_compound_layout(snapshot, selected._fields) : nullptr;
    usesTextPools = usesTextPools || (layout && std::ranges::any_of(layout->_nodes, [](const auto& entry)
    {
      return detail::pool_field_kind(entry.second._field._logical._kind);
    }));
    return BinaryPayloadCodec{selected._schema, std::move(ordered), size, std::move(layout), usesTextPools, std::move(pools)};
  }

  Result<detail::PayloadBinding> detail::PayloadBinding::from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                                      std::uint64_t reference, std::uint64_t fixedLimit,
                                                                      std::optional<TextPools> pools)
  {
    try
    {
      const auto& descriptor = select_schema(snapshot, schema);
      const auto format = descriptor.payload_format();
      if (descriptor._payloadProfile == PayloadProfile::BoundedBytes)
      {
        return PayloadBinding{schema, reference, descriptor._payloadProfile, format, *descriptor._maxPayloadBytes,
                              std::nullopt};
      }
      auto codec = BinaryPayloadCodec::compile(snapshot, descriptor, fixedLimit, std::move(pools));
      const auto size = codec.payload_size();
      return PayloadBinding{schema, reference, descriptor._payloadProfile, format, size, std::move(codec)};
    }
    catch (...)
    {
      return payload_error();
    }
  }

  SchemaId BinaryPayloadCodec::schema() const
  {
    return _schema;
  }

  std::uint64_t BinaryPayloadCodec::payload_size() const
  {
    return _payloadSize;
  }

  std::span<const FieldDescriptor> BinaryPayloadCodec::fields() const
  {
    return _fields;
  }

  SessionId BinaryPayloadCodec::pool_session() const noexcept
  {
    return _textPools ? _textPools->session() : SessionId{};
  }

  void BinaryPayloadCodec::check_valid() const
  {
    if (_schema._type == MessageType::Invalid || _schema._version == 0)
    {
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec has been moved from");
    }
  }

  const TextPools* BinaryPayloadCodec::checked_text_pools() const
  {
    if (!_usesTextPools)
    {
      return nullptr;
    }
    if (!_textPools)
    {
      detail::runtime_fail(ErrorCode::InvalidState, "payload.text_pools", "Pooled Fields require a matching Session text pool");
    }
    return &*_textPools;
  }

  void BinaryPayloadCodec::check_field_rules(std::span<const std::byte> bytes, const TextPools* pools) const
  {
    if (_compoundLayout)
    {
      visit_fields(_compoundLayout->_roots, 0, [&](const auto& node, std::size_t offset, std::size_t index)
      {
        validate_node_rules(node, bytes, offset, index, pools);
      });
      return;
    }
    for (const auto& check : _flatFieldRules->_fields)
    {
      validate_field_rules(_fields[check._index], check._pattern.get(), bytes, check._offset, check._index, pools);
    }
  }

  void BinaryPayloadCodec::validate_text_values(std::span<const PayloadValue> values) const
  {
    check_valid();
    validate_resolved_values(_fields, _compoundLayout.get(), values);
    if (!_hasValueConstraints)
    {
      return;
    }
    if (_compoundLayout)
    {
      for (std::size_t index = 0; index < values.size(); ++index)
      {
        validate_typed_node_rules(*_compoundLayout->_roots[index], values[index], index);
      }
      return;
    }
    for (const auto& check : _flatFieldRules->_fields)
    {
      validate_typed_rules(_fields[check._index], check._pattern.get(), values[check._index], check._index);
    }
  }

  bool BinaryPayloadCodec::same_layout(const BinaryPayloadCodec& other) const
  {
    if (_schema != other._schema || _payloadSize != other._payloadSize ||
        _usesTextPools != other._usesTextPools || (_usesTextPools && pool_session() != other.pool_session()) ||
        !std::ranges::equal(_fields, other._fields, same_field))
    {
      return false;
    }
    if (_compoundLayout == other._compoundLayout)
    {
      return true;
    }
    return _compoundLayout && other._compoundLayout &&
           std::ranges::equal(_compoundLayout->_nodes, other._compoundLayout->_nodes,
              [](const auto& left, const auto& right)
              {
                return left.first == right.first && same_field(left.second._field, right.second._field);
              });
  }

  Result<std::vector<std::byte>> BinaryPayloadCodec::encode(std::span<const PayloadValue> values) const
  {
    try
    {
      check_valid();
      const auto* pools = checked_text_pools();
      validate_resolved_values(_fields, _compoundLayout.get(), values);
      std::vector<std::byte> result(static_cast<std::size_t>(_payloadSize));
      write_resolved_payload(_fields, _compoundLayout.get(), values, result, pools);
      if (_hasValueConstraints)
      {
        check_field_rules(result, pools);
      }
      return result;
    }
    catch (...)
    {
      return payload_error();
    }
  }

  Result<std::vector<std::byte>> BinaryPayloadCodec::encode(std::initializer_list<PayloadValue> values) const
  {
    return encode(std::span<const PayloadValue>{values.begin(), values.size()});
  }

  OperationResult BinaryPayloadCodec::encode_into(std::span<const PayloadValue> values,
                                                  std::span<std::byte> output) const
  {
    try
    {
      check_valid();
      if (output.size() != _payloadSize)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "payload.output_size",
                             "Output byte count must exactly match the schema");
      }
      const auto* pools = checked_text_pools();
      // Finish reading all inputs before copying the private result. The
      // caller's output may overlap a value or its owned text bytes.
      constexpr std::size_t stackPayloadBytes = 128;
      if (output.size() <= stackPayloadBytes)
      {
        std::array<std::byte, stackPayloadBytes> scratch;
        const auto staged = std::span{scratch}.first(output.size());
        if (_compoundLayout)
        {
          validate_resolved_values(_fields, _compoundLayout.get(), values);
          write_resolved_payload(_fields, _compoundLayout.get(), values, staged, pools);
        }
        else
        {
          // Each flat Field fills its own slice. Validating immediately before
          // staging it keeps both descriptor and value hot for the write.
          const auto fields = std::span<const FieldDescriptor>{_fields};
          check_value_count(fields.size(), values.size());
          std::size_t offset{};
          std::size_t index{};
          for (const auto& field : fields)
          {
            const auto& value = values[index];
            if (field._logical._kind == FieldLogicalKind::None)
            {
              validate_scalar(field, value, index);
              write_scalar(staged, offset, value);
            }
            else
            {
              validate_value(field, value, index);
              write_field(staged, offset, field, value, pools);
            }
            offset += field._size;
            ++index;
          }
        }
        if (_hasValueConstraints)
        {
          check_field_rules(staged, pools);
        }
        std::copy(staged.begin(), staged.end(), output.begin());
      }
      else
      {
        validate_resolved_values(_fields, _compoundLayout.get(), values);
        std::vector<std::byte> scratch(output.size());
        write_resolved_payload(_fields, _compoundLayout.get(), values, scratch, pools);
        if (_hasValueConstraints)
        {
          check_field_rules(scratch, pools);
        }
        std::copy(scratch.begin(), scratch.end(), output.begin());
      }
      return std::monostate{};
    }
    catch (...)
    {
      return payload_error();
    }
  }

  OperationResult BinaryPayloadCodec::validate(std::span<const std::byte> payload) const
  {
    ANGARIA_DIAGNOSTIC_SCOPE(PayloadValidation);
    try
    {
      check_valid();
      if (payload.size() != _payloadSize)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "payload.size", "Payload byte count must exactly match the schema");
      }
      // Skip the Field walk when every Field accepts all bit patterns of its width.
      if (!_hasWireConstraints && !_hasValueConstraints)
      {
        return std::monostate{};
      }
      const auto* pools = checked_text_pools();
      if (_hasValueConstraints)
      {
        check_field_rules(payload, pools);
      }
      if (!_hasWireConstraints)
      {
        return std::monostate{};
      }
      if (_compoundLayout)
      {
        visit_fields(_compoundLayout->_roots, 0, [&](const auto& node, std::size_t offset, std::size_t index)
        {
          validate_node_wire(node, payload, offset, index, pools);
        });
        return std::monostate{};
      }
      std::size_t offset{};
      std::size_t index{};
      for (const auto& field : std::span<const FieldDescriptor>{_fields})
      {
        if (has_wire_constraints(field))
        {
          validate_wire_field(field, payload, offset, index, pools);
        }
        offset += field._size;
        ++index;
      }
      return std::monostate{};
    }
    catch (...)
    {
      return payload_error();
    }
  }

  Result<std::vector<PayloadValue>> BinaryPayloadCodec::decode(std::span<const std::byte> payload,
                                                              std::uint64_t maxPooledTextBytes) const
  {
    try
    {
      check_valid();
      if (payload.size() != _payloadSize)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "payload.size", "Payload byte count must exactly match the schema");
      }
      DecodeTextContext text{checked_text_pools(), maxPooledTextBytes};
      if (_hasValueConstraints)
      {
        check_field_rules(payload, text._pools);
      }
      std::vector<PayloadValue> result;
      result.reserve(_fields.size());
      if (_compoundLayout)
      {
        visit_fields(_compoundLayout->_roots, 0, [&](const auto& node, std::size_t offset, std::size_t index)
        {
          result.push_back(read_node(node, payload, offset, index, text));
        });
        return result;
      }
      std::size_t offset{};
      for (std::size_t index = 0; index < _fields.size(); ++index)
      {
        const auto& field = _fields[index];
        result.push_back(read_field(field, payload, offset, index, text));
        offset += field._size;
      }
      return result;
    }
    catch (...)
    {
      return payload_error();
    }
  }
} // namespace angaria
