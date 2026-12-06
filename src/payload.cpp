#include "payload_binding.h"

#include "performance_diagnostics.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/field_representation.h"

#include "angaria/registry.h"
#include "runtime_state.h"
#include "schema_metadata.h"

#include <algorithm>
#include <bit>
#include <chrono>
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

    void validate_value(const FieldDescriptor& field, const PayloadValue& value, std::size_t index)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
        if (!scalar_matches(field._base, value))
        {
          invalid_value(field, index, "Value alternative must exactly match the scalar storage base");
        }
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

    void write_scalar(EFieldBase base, std::span<std::byte> output, std::size_t offset,
                      const PayloadValue& value)
    {
      // The validation pass has already matched the value to the storage base.
      switch (base)
      {
      case EFieldBase::BASE_CHAR:
        write_unsigned_le(output, offset, std::bit_cast<std::uint8_t>(std::get<char>(value)));
        return;
      case EFieldBase::BASE_BYTE:
        write_unsigned_le(output, offset, std::get<std::uint8_t>(value));
        return;
      case EFieldBase::BASE_INT8:
        write_signed_le(output, offset, std::get<std::int8_t>(value));
        return;
      case EFieldBase::BASE_INT16:
        write_signed_le(output, offset, std::get<std::int16_t>(value));
        return;
      case EFieldBase::BASE_UINT16:
        write_unsigned_le(output, offset, std::get<std::uint16_t>(value));
        return;
      case EFieldBase::BASE_INT32:
        write_signed_le(output, offset, std::get<std::int32_t>(value));
        return;
      case EFieldBase::BASE_UINT32:
        write_unsigned_le(output, offset, std::get<std::uint32_t>(value));
        return;
      case EFieldBase::BASE_INT64:
        write_signed_le(output, offset, std::get<std::int64_t>(value));
        return;
      case EFieldBase::BASE_UINT64:
        write_unsigned_le(output, offset, std::get<std::uint64_t>(value));
        return;
      case EFieldBase::BASE_FLOAT32:
        write_float(output, offset, std::get<float>(value));
        return;
      case EFieldBase::BASE_FLOAT64:
        write_float(output, offset, std::get<double>(value));
        return;
      default:
        detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unsupported Field base");
      }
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
                       const FieldDescriptor& field, const PayloadValue& value)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
        write_scalar(field._base, output, offset, value);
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
      }
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unknown logical Field kind");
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
                               std::size_t offset, std::size_t index)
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
      }
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec contains an unknown logical Field kind");
    }

    PayloadValue read_field(const FieldDescriptor& field, std::span<const std::byte> input,
                             std::size_t offset, std::size_t index)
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
                                           std::uint64_t payloadSize)
      : _schema(schema), _fields(std::move(fields)), _payloadSize(payloadSize),
        _hasWireConstraints(std::any_of(_fields.begin(), _fields.end(), has_wire_constraints))
  {
  }

  BinaryPayloadCodec::BinaryPayloadCodec(BinaryPayloadCodec&& other) noexcept
      : _schema(std::exchange(other._schema, {})), _fields(std::move(other._fields)),
        _payloadSize(std::exchange(other._payloadSize, 0)),
        _hasWireConstraints(std::exchange(other._hasWireConstraints, false))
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
      _hasWireConstraints = std::exchange(other._hasWireConstraints, false);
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
      return from_snapshot(snapshot, schema, maxPayloadBytes);
    }
    catch (...)
    {
      return payload_error();
    }
  }

  Result<BinaryPayloadCodec> BinaryPayloadCodec::from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                               std::uint64_t maxPayloadBytes)
  {
    try
    {
      return compile(snapshot, select_schema(snapshot, schema), maxPayloadBytes);
    }
    catch (...)
    {
      return payload_error();
    }
  }

  BinaryPayloadCodec BinaryPayloadCodec::compile(const RegistrySnapshot& snapshot, const MessageDescriptor& selected,
                                                  std::uint64_t maxPayloadBytes)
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
      detail::runtime_value(detail::mapped::validate_field_descriptor(descriptor));
      detail::runtime_validate_field_policy(descriptor, ErrorCode::InvalidArgument);
      if (!names.emplace(descriptor._name, descriptor._id).second)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "field.name", "Referenced Field names must identify unique definitions");
      }
      if (descriptor._base == EFieldBase::BASE_FLOAT32)
      {
        check_float_representation<float>();
      }
      else if (descriptor._base == EFieldBase::BASE_FLOAT64)
      {
        check_float_representation<double>();
      }
      needed->second = &descriptor;
    }

    std::uint64_t size{};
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
    return BinaryPayloadCodec{selected._schema, std::move(ordered), size};
  }

  Result<detail::PayloadBinding> detail::PayloadBinding::from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                                      std::uint64_t reference, std::uint64_t fixedLimit)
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
      auto codec = BinaryPayloadCodec::compile(snapshot, descriptor, fixedLimit);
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

  void BinaryPayloadCodec::check_valid() const
  {
    if (_schema._type == MessageType::Invalid || _schema._version == 0)
    {
      detail::runtime_fail(ErrorCode::InvalidState, "payload.codec", "Codec has been moved from");
    }
  }

  Result<std::vector<std::byte>> BinaryPayloadCodec::encode(std::span<const PayloadValue> values) const
  {
    try
    {
      check_valid();
      if (values.size() != _fields.size())
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "payload.values", "Value count must equal the schema's ordered Field count");
      }
      for (std::size_t index = 0; index < values.size(); ++index)
      {
        validate_value(_fields[index], values[index], index);
      }
      std::vector<std::byte> result(static_cast<std::size_t>(_payloadSize));
      std::size_t offset{};
      for (std::size_t index = 0; index < values.size(); ++index)
      {
        write_field(result, offset, _fields[index], values[index]);
        offset += _fields[index]._size;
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
      // Complete validation and temporary allocation before touching caller
      // storage. No failing later Field can leave an earlier prefix written.
      const auto encoded = detail::runtime_value(encode(values));
      std::copy(encoded.begin(), encoded.end(), output.begin());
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
      if (!_hasWireConstraints)
      {
        return std::monostate{};
      }
      std::size_t offset{};
      for (std::size_t index = 0; index < _fields.size(); ++index)
      {
        validate_wire_field(_fields[index], payload, offset, index);
        offset += _fields[index]._size;
      }
      return std::monostate{};
    }
    catch (...)
    {
      return payload_error();
    }
  }

  Result<std::vector<PayloadValue>> BinaryPayloadCodec::decode(std::span<const std::byte> payload) const
  {
    try
    {
      check_valid();
      if (payload.size() != _payloadSize)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "payload.size", "Payload byte count must exactly match the schema");
      }
      std::vector<PayloadValue> result;
      result.reserve(_fields.size());
      std::size_t offset{};
      for (std::size_t index = 0; index < _fields.size(); ++index)
      {
        const auto& field = _fields[index];
        result.push_back(read_field(field, payload, offset, index));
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
