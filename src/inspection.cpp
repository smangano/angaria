#include "angaria/inspection.h"

#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/error_support.h"
#include "angaria/detail/identity_helpers.h"
#include "angaria/detail/field_representation.h"
#include "angaria/detail/text_escaping.h"
#include "angaria/detail/wire_codes.h"
#include "angaria/runtime.h"
#include "compound_fields.h"
#include "compound_payload_layout.h"
#include "runtime_state.h"
#include "schema_metadata.h"
#include "text_pool_storage.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <mutex>
#include <new>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace angaria
{
  namespace
  {
    struct InspectionFailure
    {
      Error _error;
    };

    [[noreturn]] void fail(ErrorCode code, const char* path, const char* message)
    {
      throw InspectionFailure{Error{code, message, path}};
    }

    Error caught_error()
    {
      try
      {
        throw;
      }
      catch (const InspectionFailure& failure)
      {
        return failure._error;
      }
      catch (const std::bad_alloc&)
      {
        return Error{ErrorCode::CapacityExceeded, "Insufficient memory for message inspection", "inspection.memory"};
      }
      catch (const std::length_error&)
      {
        return Error{ErrorCode::CapacityExceeded, "Inspection exceeds a native container limit", "inspection.memory"};
      }
      catch (...)
      {
        return Error{ErrorCode::InvalidState, "Unexpected message inspection failure", "inspection.internal"};
      }
    }

    std::uint64_t add_bytes(std::uint64_t left, std::uint64_t right)
    {
      const auto total = detail::checked_add(left, right);
      if (!total)
      {
        fail(ErrorCode::CapacityExceeded, "inspection.catalog", "Catalog byte count overflows");
      }
      return *total;
    }

    std::uint64_t multiply_bytes(std::uint64_t count, std::uint64_t width)
    {
      const auto total = detail::checked_multiply(count, width);
      if (!total)
      {
        fail(ErrorCode::CapacityExceeded, "inspection.catalog", "Catalog array byte count overflows");
      }
      return *total;
    }

    // This pass borrows the caller's strings/lists. It bounds subsequent deep
    // validation and copies, including labels that may greatly exceed payloads.
    std::uint64_t borrowed_field_bytes(const FieldDescriptor& field)
    {
      auto bytes = add_bytes(add_bytes(88, field._name.size()), field._doc.size());
      if (field._logical._kind == FieldLogicalKind::Enumeration)
      {
        bytes = add_bytes(bytes, add_bytes(16, multiply_bytes(field._logical._enumerators.size(), 24)));
        for (const auto& entry : field._logical._enumerators)
        {
          bytes = add_bytes(bytes, entry._name.size());
        }
      }
      else if (detail::compound_kind(field._logical._kind))
      {
        bytes = add_bytes(bytes, add_bytes(16, multiply_bytes(field._logical._compoundFields.size(), 4)));
      }
      else if (detail::pool_field_kind(field._logical._kind))
      {
        bytes = add_bytes(bytes, 16);
      }
      else if (field._logical._kind != FieldLogicalKind::None)
      {
        bytes = add_bytes(bytes, 8);
      }
      const auto& rules = field._constraints;
      if (!rules.empty())
      {
        bytes = add_bytes(bytes, detail::mapped::field_constraint_footer_bytes);
        if (rules._pattern)
        {
          bytes = add_bytes(bytes, rules._pattern->size());
        }
        if (rules._units)
        {
          bytes = add_bytes(bytes, rules._units->size());
        }
      }
      return bytes;
    }

    void validate_limits(InspectionLimits limits)
    {
      if (limits._maxRecordBytes < MessageRecordCodec::header_bytes)
      {
        fail(ErrorCode::InvalidArgument, "inspection.limits.record_bytes", "Record budget must include the 80-byte header");
      }
      if (limits._maxTextBytes == 0)
      {
        fail(ErrorCode::InvalidArgument, "inspection.limits.text_bytes", "Rendered text budget must be positive");
      }
    }

    void validate_catalog(const RegistrySnapshot& snapshot, InspectionLimits limits)
    {
      std::uint64_t bytes{};
      for (const auto& field : snapshot._fields)
      {
        bytes = add_bytes(bytes, borrowed_field_bytes(field._descriptor));
        if (bytes > limits._maxCatalogBytes)
        {
          fail(ErrorCode::CapacityExceeded, "inspection.catalog", "Retained Field definitions exceed the catalog byte budget");
        }
      }
      for (const auto& message : snapshot._messages)
      {
        const auto& descriptor = message._descriptor;
        auto body = add_bytes(add_bytes(88, descriptor._name.size()), descriptor._doc.size());
        body = add_bytes(body, multiply_bytes(descriptor._fields.size(), 4));
        bytes = add_bytes(bytes, body);
        if (bytes > limits._maxCatalogBytes)
        {
          fail(ErrorCode::CapacityExceeded, "inspection.catalog", "Retained schemas exceed the catalog byte budget");
        }
      }

      std::map<FieldId, const FieldDescriptor*> fields;
      std::set<std::string_view> fieldNames;
      for (const auto& entry : snapshot._fields)
      {
        const auto& field = entry._descriptor;
        detail::value_or_throw<InspectionFailure>(detail::mapped::validate_field_descriptor(field));
        if (!fields.emplace(field._id, &field).second || !fieldNames.insert(field._name).second)
        {
          fail(ErrorCode::InvalidArgument, "inspection.catalog.fields", "Field IDs and names must uniquely identify definitions");
        }
      }
      for (const auto& entry : snapshot._fields)
      {
        for (const auto child : entry._descriptor._logical._compoundFields)
        {
          if (!fields.contains(child))
          {
            fail(ErrorCode::InvalidArgument, "inspection.catalog.fields", "Compound Field references a missing child");
          }
        }
      }
      std::set<std::pair<MessageType, std::uint32_t>> identities;
      std::map<MessageType, std::string_view> typeNames;
      std::map<std::string_view, MessageType> nameTypes;
      for (const auto& entry : snapshot._messages)
      {
        const auto& message = entry._descriptor;
        detail::value_or_throw<InspectionFailure>(detail::mapped::validate_message_descriptor(message));
        const auto [type, newType] = typeNames.emplace(message._schema._type, message._name);
        const auto [name, newName] = nameTypes.emplace(message._name, message._schema._type);
        if (!identities.emplace(message._schema._type, message._schema._version).second ||
            (!newType && type->second != message._name) ||
            (!newName && name->second != message._schema._type))
        {
          fail(ErrorCode::InvalidArgument, "inspection.catalog.messages", "Schema identities and type/name families must be unambiguous");
        }
        for (const auto field : message._fields)
        {
          if (!fields.contains(field))
          {
            fail(ErrorCode::InvalidArgument, "inspection.catalog.messages.fields", "Schema references a missing Field definition");
          }
        }
      }
    }

    class BoundedText
    {
    public:
      explicit BoundedText(std::uint64_t limit) : _limit(limit)
      {
      }

      void append(std::string_view value)
      {
        if (value.size() > _limit - _text.size())
        {
          fail(ErrorCode::CapacityExceeded, "inspection.text", "Rendered inspection exceeds its text byte budget");
        }
        _text.append(value);
      }

      template <typename T>
      void integer(T value, std::size_t width = 0)
      {
        std::array<char, 32> bytes{};
        const auto converted = std::to_chars(bytes.data(), bytes.data() + bytes.size(), value);
        if (converted.ec != std::errc{})
        {
          fail(ErrorCode::InvalidState, "inspection.number", "Integer rendering failed");
        }
        const auto size = static_cast<std::size_t>(converted.ptr - bytes.data());
        if (size < width)
        {
          append(std::string_view{"000000000"}.substr(0, width - size));
        }
        append(std::string_view{bytes.data(), size});
      }

      void hex(std::uint64_t value, std::size_t digits)
      {
        std::array<char, 16> bytes{};
        for (std::size_t index = 0; index < digits; ++index)
        {
          bytes[digits - index - 1] = detail::hex_digit(static_cast<unsigned>((value >> (4 * index)) & 15));
        }
        append(std::string_view{bytes.data(), digits});
      }

      void quoted(std::string_view value)
      {
        append("\"");
        for (const auto raw : value)
        {
          const auto escaped = detail::escape_ascii_byte(static_cast<unsigned char>(raw), true);
          append(std::string_view{escaped._bytes.data(), escaped._size});
        }
        append("\"");
      }

      std::string finish() &&
      {
        return std::move(_text);
      }

    private:
      std::uint64_t _limit;
      std::string _text;
    };

    const char* base_name(EFieldBase base)
    {
      switch (base)
      {
      case EFieldBase::BASE_CHAR: return "char";
      case EFieldBase::BASE_BYTE: return "byte";
      case EFieldBase::BASE_INT8: return "int8";
      case EFieldBase::BASE_INT16: return "int16";
      case EFieldBase::BASE_UINT16: return "uint16";
      case EFieldBase::BASE_INT32: return "int32";
      case EFieldBase::BASE_UINT32: return "uint32";
      case EFieldBase::BASE_INT64: return "int64";
      case EFieldBase::BASE_UINT64: return "uint64";
      case EFieldBase::BASE_FLOAT32: return "float32";
      case EFieldBase::BASE_FLOAT64: return "float64";
      case EFieldBase::BASE_YEARS: return "years";
      case EFieldBase::BASE_MONTHS: return "months";
      case EFieldBase::BASE_DAYS: return "days";
      case EFieldBase::BASE_HOURS: return "hours";
      case EFieldBase::BASE_MINS: return "minutes";
      case EFieldBase::BASE_SECS: return "seconds";
      case EFieldBase::BASE_MILLISECS: return "milliseconds";
      case EFieldBase::BASE_MICROSECS: return "microseconds";
      case EFieldBase::BASE_NANOSECS: return "nanoseconds";
      default: fail(ErrorCode::UnsupportedPolicy, "inspection.field", "Field base has no implemented inspection representation");
      }
    }

    std::string_view date_shape_name(DateShape shape)
    {
      switch (shape)
      {
      case DateShape::CalendarDate: return "calendar_date";
      case DateShape::YearMonth: return "year_month";
      case DateShape::Year: return "year";
      case DateShape::MonthDay: return "month_day";
      }
      fail(ErrorCode::InvalidState, "inspection.field", "Unknown date shape");
    }

    std::string_view zone_name(ZoneRepresentation zone)
    {
      return zone == ZoneRepresentation::Utc ? "utc" : "recorded_offset";
    }

    void render_type(BoundedText& text, const FieldDescriptor& field)
    {
      switch (field._logical._kind)
      {
      case FieldLogicalKind::None:
        text.append(base_name(field._base));
        return;
      case FieldLogicalKind::Boolean:
        text.append("bool");
        return;
      case FieldLogicalKind::Bits:
        text.append("bits");
        text.integer(std::uint64_t{field._size} * 8);
        return;
      case FieldLogicalKind::Enumeration:
        text.append("enum<");
        text.append(base_name(field._base));
        text.append(">");
        return;
      case FieldLogicalKind::FixedAscii:
        text.append("chars<");
        text.integer(field._size);
        text.append(">");
        return;
      case FieldLogicalKind::Date:
        text.append("date<");
        text.append(date_shape_name(field._logical._dateShape));
        text.append(">");
        return;
      case FieldLogicalKind::Time:
        text.append(field._logical._clockNotation == ClockNotation::TwelveHour ? "time<12h," : "time<24h,");
        text.append(zone_name(field._logical._zone));
        text.append(">");
        return;
      case FieldLogicalKind::DateTime:
      case FieldLogicalKind::Timestamp:
        text.append(field._logical._kind == FieldLogicalKind::DateTime ? "datetime<" : "timestamp<");
        text.append(zone_name(field._logical._zone));
        text.append(">");
        return;
      case FieldLogicalKind::Duration:
        text.append("duration<");
        text.append(base_name(field._base));
        text.append(">");
        return;
      case FieldLogicalKind::Sequence:
        text.append("sequence");
        return;
      case FieldLogicalKind::Guid:
        text.append("guid");
        return;
      case FieldLogicalKind::Array:
        text.append("array<");
        text.integer(field._logical._compoundCount);
        text.append(">");
        return;
      case FieldLogicalKind::Tuple:
        text.append("tuple");
        return;
      case FieldLogicalKind::RepeatingGroup:
        text.append("group<max_rows=");
        text.integer(field._logical._compoundCount);
        text.append(">");
        return;
      case FieldLogicalKind::Symbol:
        text.append("symbol<max_characters=");
        text.integer(field._logical._textLimit);
        text.append(">");
        return;
      case FieldLogicalKind::Utf8String:
        text.append("utf8<max_bytes=");
        text.integer(field._logical._textLimit);
        text.append(">");
        return;
      }
      fail(ErrorCode::InvalidArgument, "inspection.field", "Unknown logical Field kind");
    }

    template <typename Date>
    void render_date(BoundedText& text, const Date& date)
    {
      if constexpr (std::is_same_v<Date, std::chrono::year>)
      {
        const auto year = static_cast<int>(date);
        if (year < 0)
        {
          text.append("-");
        }
        text.integer(year < 0 ? -year : year, 4);
      }
      else
      {
        if constexpr (std::is_same_v<Date, std::chrono::month_day>)
        {
          text.append("-");
        }
        else
        {
          render_date(text, date.year());
        }
        text.append("-");
        text.integer(static_cast<unsigned>(date.month()), 2);
        if constexpr (!std::is_same_v<Date, std::chrono::year_month>)
        {
          text.append("-");
          text.integer(static_cast<unsigned>(date.day()), 2);
        }
      }
    }

    void render_clock_parts(BoundedText& text, unsigned hours, unsigned minutes, unsigned seconds)
    {
      text.integer(hours, 2);
      text.append(":");
      text.integer(minutes, 2);
      text.append(":");
      text.integer(seconds, 2);
    }

    void render_zone(BoundedText& text, ZoneRepresentation zone, std::chrono::seconds offset)
    {
      if (zone == ZoneRepresentation::Utc)
      {
        text.append("Z");
        return;
      }
      text.append(offset.count() < 0 ? "-" : "+");
      const auto seconds = static_cast<unsigned>(std::chrono::abs(offset).count());
      render_clock_parts(text, seconds / 3600, seconds / 60 % 60, seconds % 60);
    }

    void render_time(BoundedText& text, const FieldLogicalMetadata& logical, const TimeValue& time)
    {
      const std::chrono::hh_mm_ss parts{time._sinceMidnight};
      const auto hours = static_cast<unsigned>(parts.hours().count());
      const bool twelveHour = logical._clockNotation == ClockNotation::TwelveHour;
      const auto displayHours = twelveHour ? (hours + 11) % 12 + 1 : hours;
      render_clock_parts(text, displayHours, static_cast<unsigned>(parts.minutes().count()),
                         static_cast<unsigned>(parts.seconds().count()));
      text.append(".");
      text.integer(parts.subseconds().count(), 9);
      if (twelveHour)
      {
        text.append(hours < 12 ? " AM " : " PM ");
      }
      render_zone(text, logical._zone, time._utcOffset);
    }

    template <typename T>
    void render_float(BoundedText& text, const T& value)
    {
      using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;
      const auto bits = std::bit_cast<Bits>(value);
      constexpr unsigned fractionBits = sizeof(T) == 4 ? 23 : 52;
      constexpr Bits exponentMask = sizeof(T) == 4 ? 0xff : 0x7ff;
      constexpr Bits fractionMask = (Bits{1} << fractionBits) - 1;
      constexpr Bits signMask = Bits{1} << (sizeof(T) * 8 - 1);
      const auto exponent = (bits >> fractionBits) & exponentMask;
      // Classify through integer bits. In particular, do not quiet a signaling
      // NaN merely to decide which diagnostic representation to print.
      if (exponent == exponentMask && (bits & fractionMask) != 0)
      {
        text.append("nan(0x");
        text.hex(bits, sizeof(T) * 2);
        text.append(")");
      }
      else if (exponent == exponentMask)
      {
        text.append((bits & signMask) != 0 ? "-inf" : "inf");
      }
      else if (bits == signMask)
      {
        text.append("-0");
      }
      else
      {
        std::ostringstream stream;
        stream.imbue(std::locale::classic());
        stream << std::setprecision(std::numeric_limits<T>::max_digits10) << value;
        text.append(stream.str());
      }
    }

    void render_value(BoundedText& text, const FieldDescriptor& field, const PayloadValue& value,
                       const detail::CompoundPayloadNode* node);

    void render_field_rules(BoundedText& text, const FieldConstraints& rules)
    {
      const auto bound = [&](std::string_view label, const std::optional<FieldBound>& value)
      {
        if (value)
        {
          text.append(label);
          std::visit([&](const auto& number)
          {
            if constexpr (std::is_floating_point_v<std::decay_t<decltype(number)>>)
            {
              render_float(text, number);
            }
            else
            {
              text.integer(number);
            }
          }, *value);
        }
      };
      bound(" minimum=", rules._minimum);
      bound(" maximum=", rules._maximum);
      if (rules._pattern)
      {
        text.append(" pattern=");
        text.quoted(*rules._pattern);
      }
      if (rules._units)
      {
        text.append(" units=");
        text.quoted(*rules._units);
      }
    }

    void render_tuple(BoundedText& text, const TupleValue& tuple, const detail::CompoundPayloadNode& node)
    {
      text.append("(");
      for (std::size_t index = 0; index < tuple._fields.size(); ++index)
      {
        if (index != 0)
        {
          text.append(", ");
        }
        const auto* child = node._children[index];
        render_value(text, child->_field, tuple._fields[index], child);
      }
      text.append(")");
    }

    void render_value(BoundedText& text, const FieldDescriptor& field, const PayloadValue& value,
                       const detail::CompoundPayloadNode* node)
    {
      std::visit([&](const auto& item)
      {
        using T = std::decay_t<decltype(item)>;
        if constexpr (std::is_same_v<T, bool>)
        {
          text.append(item ? "true" : "false");
        }
        else if constexpr (std::is_same_v<T, char>)
        {
          text.quoted(std::string_view{&item, 1});
        }
        else if constexpr (std::is_same_v<T, BitFieldValue>)
        {
          text.append("0x");
          text.hex(item._value, field._size * 2);
        }
        else if constexpr (std::is_same_v<T, BitField128Value> || std::is_same_v<T, BitField256Value>)
        {
          text.append("0x");
          for (auto byte = item._bytes.rbegin(); byte != item._bytes.rend(); ++byte)
          {
            text.hex(std::to_integer<unsigned>(*byte), 2);
          }
        }
        else if constexpr (std::is_same_v<T, EnumValue>)
        {
          const auto number = std::visit([](auto integer) -> EnumerationNumber
          {
            if constexpr (std::is_signed_v<decltype(integer)>)
            {
              return static_cast<std::int64_t>(integer);
            }
            else
            {
              return static_cast<std::uint64_t>(integer);
            }
          }, item._value);
          const EnumeratorDescriptor* found{};
          for (const auto& entry : field._logical._enumerators)
          {
            if (entry._value == number)
            {
              found = &entry;
              break;
            }
          }
          if (!found)
          {
            fail(ErrorCode::InvalidState, "inspection.enum", "Decoded enum has no registered label");
          }
          text.quoted(found->_name);
          text.append(" (");
          std::visit([&](auto integer)
          {
            text.integer(integer);
          }, number);
          text.append(")");
        }
        else if constexpr (std::is_same_v<T, FixedAsciiValue> || std::is_same_v<T, SymbolValue> ||
                           std::is_same_v<T, Utf8StringValue>)
        {
          text.quoted(item._text);
        }
        else if constexpr (std::is_same_v<T, DateValue>)
        {
          std::visit([&text](const auto& date) { render_date(text, date); }, item._value);
        }
        else if constexpr (std::is_same_v<T, TimeValue>)
        {
          render_time(text, field._logical, item);
        }
        else if constexpr (std::is_same_v<T, DateTimeValue>)
        {
          render_date(text, item._date);
          text.append("T");
          render_time(text, field._logical, item._time);
        }
        else if constexpr (std::is_same_v<T, TimestampValue>)
        {
          text.integer(item._utc.time_since_epoch().count());
          text.append(" ns @");
          render_zone(text, field._logical._zone, item._utcOffset);
        }
        else if constexpr (std::is_same_v<T, DurationValue>)
        {
          text.integer(item._count);
        }
        else if constexpr (std::is_same_v<T, SequenceValue>)
        {
          text.integer(item._value);
        }
        else if constexpr (std::is_same_v<T, GuidValue>)
        {
          for (std::size_t index = 0; index < item._bytes.size(); ++index)
          {
            if (index == 4 || index == 6 || index == 8 || index == 10)
            {
              text.append("-");
            }
            text.hex(std::to_integer<unsigned>(item._bytes[index]), 2);
          }
        }
        else if constexpr (std::is_same_v<T, ArrayValue> || std::is_same_v<T, TupleValue> || std::is_same_v<T, GroupValue>)
        {
          if (!node)
          {
            fail(ErrorCode::InvalidState, "inspection.field", "Compound Field has no compiled child layout");
          }
          if constexpr (std::is_same_v<T, TupleValue>)
          {
            render_tuple(text, item, *node);
          }
          else if constexpr (std::is_same_v<T, ArrayValue>)
          {
            const auto* element = node->_children.front();
            text.append("[");
            for (std::size_t index = 0; index < item._elements.size(); ++index)
            {
              if (index != 0)
              {
                text.append(", ");
              }
              render_value(text, element->_field, item._elements[index], element);
            }
            text.append("]");
          }
          else
          {
            text.append("[");
            for (std::size_t index = 0; index < item._rows.size(); ++index)
            {
              if (index != 0)
              {
                text.append(", ");
              }
              render_tuple(text, item._rows[index], *node);
            }
            text.append("]");
          }
        }
        else if constexpr (std::is_floating_point_v<T>)
        {
          render_float(text, item);
        }
        else if constexpr (std::is_signed_v<T>)
        {
          text.integer(static_cast<std::int64_t>(item));
        }
        else
        {
          text.integer(static_cast<std::uint64_t>(item));
        }
      }, value);
      render_field_rules(text, field._constraints);
    }

    constexpr std::string_view bounded_format_name(PayloadFormat format) noexcept
    {
      switch (format)
      {
        case PayloadFormat::OpaqueBytes: return "opaque_bytes";
        case PayloadFormat::FixTagValue: return "fix_tag_value";
        case PayloadFormat::Sbe: return "sbe";
        default: return {};
      }
    }

    std::string render_message(const MessageRecordView& record, const MessageDescriptor& message,
                                 std::span<const FieldDescriptor> fields, std::span<const PayloadValue> values,
                                 std::uint64_t textLimit, const detail::CompoundPayloadLayout* layout = nullptr)
    {
      const auto& header = record._header;
      const auto& producer = header._publication._producer;
      BoundedText text{textLimit};
      text.append("message ");
      text.quoted(message._name);
      text.append(" session=");
      text.hex(producer._session._high, 16);
      text.hex(producer._session._low, 16);
      text.append(" type=");
      text.integer(static_cast<std::uint16_t>(header._schema._type));
      text.append(" version=");
      text.integer(header._schema._version);
      text.append(" producer=");
      text.integer(static_cast<std::uint16_t>(producer._task));
      text.append(" incarnation=");
      text.integer(producer._incarnation);
      text.append(" sequence=");
      text.integer(header._publication._sequence);
      text.append(" time_ns=");
      text.integer(header._publishedAt.time_since_epoch().count());
      text.append(" flags=0x");
      text.hex(header._flags, 8);
      const auto format = bounded_format_name(header._format);
      if (!format.empty())
      {
        text.append(" format=");
        text.append(format);
        text.append(" bytes=");
        text.integer(header._payloadBytes);
      }
      text.append("\n");
      for (std::size_t index = 0; index < fields.size(); ++index)
      {
        text.append("  [");
        text.integer(index);
        text.append("] ");
        text.quoted(fields[index]._name);
        text.append(" ");
        render_type(text, fields[index]);
        text.append(" = ");
        render_value(text, fields[index], values[index], layout ? layout->_roots[index] : nullptr);
        text.append("\n");
      }
      return std::move(text).finish();
    }
  } // namespace

  struct MessageInspector::CodecCache
  {
    std::mutex _mutex;
    std::map<std::uint64_t, std::shared_ptr<const BinaryPayloadCodec>> _codecs;
    std::uint64_t _bytes{};
  };

  MessageInspector::MessageInspector(SessionId session, RegistrySnapshot catalog, InspectionLimits limits,
                                     std::optional<TextPools> pools)
      : _session(session), _catalog(std::move(catalog)), _limits(limits), _textPools(std::move(pools)),
        _codecCache(std::make_shared<CodecCache>())
  {
  }

  MessageInspector& MessageInspector::operator=(const MessageInspector& other)
  {
    if (this != &other)
    {
      MessageInspector complete(other);
      *this = std::move(complete);
    }
    return *this;
  }

  MessageInspector::MessageInspector(MessageInspector&& other) noexcept
      : _session(std::exchange(other._session, {})), _catalog(std::move(other._catalog)), _limits(other._limits),
        _textPools(std::move(other._textPools)), _codecCache(std::move(other._codecCache))
  {
    other._catalog = {};
  }

  MessageInspector& MessageInspector::operator=(MessageInspector&& other) noexcept
  {
    if (this != &other)
    {
      _session = std::exchange(other._session, {});
      _catalog = std::move(other._catalog);
      _limits = other._limits;
      _textPools = std::move(other._textPools);
      _codecCache = std::move(other._codecCache);
      other._catalog = {};
    }
    return *this;
  }

  SessionId MessageInspector::session() const
  {
    return _session;
  }

  Result<MessageInspector> MessageInspector::from_session(const Session& session, InspectionLimits limits)
  {
    try
    {
      validate_limits(limits);
      const auto identity = session.identity();
      if (identity == SessionId{})
      {
        fail(ErrorCode::InvalidState, "inspection.session", "Inspector needs a live Session handle");
      }
      const auto catalog = detail::value_or_throw<InspectionFailure>(session.registry().snapshot());
      std::optional<TextPools> pools;
      if (std::ranges::any_of(catalog._fields, [](const auto& field)
          {
            return detail::pool_field_kind(field._descriptor._logical._kind);
          }))
      {
        const auto& state = *session._state;
        pools.emplace(detail::value_or_throw<InspectionFailure>(detail::TextPoolAccess::open(
            state._directory, identity, state._controller->configuration()._limits, false)));
      }
      return from_snapshot(identity, catalog, limits, std::move(pools));
    }
    catch (...)
    {
      return caught_error();
    }
  }

  Result<MessageInspector> MessageInspector::from_snapshot(SessionId schemaSession,
                                                            const RegistrySnapshot& snapshot,
                                                            InspectionLimits limits,
                                                            std::optional<TextPools> pools)
  {
    try
    {
      validate_limits(limits);
      if (schemaSession == SessionId{})
      {
        fail(ErrorCode::InvalidArgument, "inspection.session", "Schema Session identity must be nonzero");
      }
      if (pools && pools->session() != schemaSession)
      {
        fail(ErrorCode::SchemaConflict, "inspection.pool_session", "Text pools belong to a different Session");
      }
      validate_catalog(snapshot, limits);
      RegistrySnapshot catalog;
      catalog._revision = snapshot._revision;
      catalog._currentRevision = snapshot._currentRevision;
      catalog._fields.reserve(snapshot._fields.size());
      for (const auto& field : snapshot._fields)
      {
        catalog._fields.push_back({detail::value_or_throw<InspectionFailure>(detail::mapped::canonicalize_field_descriptor(field._descriptor)),
                                    field._registration});
      }
      catalog._messages = snapshot._messages;
      return MessageInspector{schemaSession, std::move(catalog), limits, std::move(pools)};
    }
    catch (...)
    {
      return caught_error();
    }
  }

  Result<std::string> MessageInspector::inspect(std::span<const std::byte> record) const
  {
    try
    {
      if (_session == SessionId{})
      {
        fail(ErrorCode::InvalidState, "inspection.state", "Inspector has been moved from");
      }
      return inspect(detail::value_or_throw<InspectionFailure>(MessageRecordCodec::decode_view(record, _limits._maxRecordBytes)));
    }
    catch (...)
    {
      return caught_error();
    }
  }

  std::shared_ptr<const BinaryPayloadCodec> MessageInspector::binary_codec(const MessageDescriptor& schema) const
  {
    std::lock_guard lock(_codecCache->_mutex);
    const auto key = detail::schema_key(schema._schema);
    if (const auto found = _codecCache->_codecs.find(key); found != _codecCache->_codecs.end())
    {
      return found->second;
    }
    std::map<FieldId, std::uint64_t> widths;
    for (const auto& field : _catalog._fields)
    {
      widths.emplace(field._descriptor._id, borrowed_field_bytes(field._descriptor));
    }
    std::uint64_t expanded{};
    for (const auto id : schema._fields)
    {
      expanded = add_bytes(expanded, widths.at(id));
      if (expanded > _limits._maxCatalogBytes)
      {
        fail(ErrorCode::CapacityExceeded, "inspection.layout", "Expanded Field layout exceeds the catalog byte budget");
      }
    }
    auto codec = std::make_shared<BinaryPayloadCodec>(detail::value_or_throw<InspectionFailure>(
        BinaryPayloadCodec::from_snapshot(_catalog, schema._schema,
            _limits._maxRecordBytes - MessageRecordCodec::header_bytes, _textPools)));
    const auto cacheBytes = add_bytes(expanded, sizeof(BinaryPayloadCodec));
    if (cacheBytes <= _limits._maxCatalogBytes)
    {
      // Keep the additional compiled layouts within the catalog budget. A
      // reader already using an older layout retains it outside the lock.
      if (cacheBytes > _limits._maxCatalogBytes - _codecCache->_bytes)
      {
        _codecCache->_codecs.clear();
        _codecCache->_bytes = 0;
      }
      _codecCache->_codecs.emplace(key, codec);
      _codecCache->_bytes += cacheBytes;
    }
    return codec;
  }

  Result<std::string> MessageInspector::inspect(const MessageRecordView& record) const
  {
    try
    {
      if (_session == SessionId{})
      {
        fail(ErrorCode::InvalidState, "inspection.state", "Inspector has been moved from");
      }
      detail::value_or_throw<InspectionFailure>(MessageRecordCodec::encode_header(record._header, _limits._maxRecordBytes));
      if (record._header._payloadBytes != record._payload.size())
      {
        fail(ErrorCode::InvalidArgument, "message_record.payload_size", "Declared payload length differs from the supplied view");
      }
      if (record._header._publication._producer._session != _session)
      {
        fail(ErrorCode::SchemaConflict, "inspection.session", "Record and schema catalog belong to different Sessions");
      }
      const auto format = record._header._format;
      const bool bounded = detail::wire::is_bounded_payload_format(format);
      if (format != PayloadFormat::Binary && !bounded)
      {
        fail(ErrorCode::UnsupportedPolicy, "inspection.format", "Inspection requires a Binary or bounded-byte payload format");
      }
      const MessageDescriptor* selected{};
      for (const auto& entry : _catalog._messages)
      {
        if (entry._descriptor._schema == record._header._schema)
        {
          selected = &entry._descriptor;
          break;
        }
      }
      if (!selected)
      {
        fail(ErrorCode::NotFound, "inspection.schema", "The exact record schema is absent from the retained catalog");
      }
      if (format != selected->payload_format())
      {
        fail(ErrorCode::UnsupportedPolicy, "inspection.format", "Record format differs from its exact schema label");
      }
      if (bounded)
      {
        if (record._payload.size() > *selected->_maxPayloadBytes)
        {
          fail(ErrorCode::PayloadTooLarge, "inspection.payload", "Record payload exceeds its schema byte limit");
        }
        return render_message(record, *selected, {}, {}, _limits._maxTextBytes);
      }
      const auto codec = binary_codec(*selected);
      const auto values = detail::value_or_throw<InspectionFailure>(MessageRecordCodec::decode_binary(
          record, *codec, _session, _limits._maxTextBytes));
      return render_message(record, *selected, codec->fields(), values, _limits._maxTextBytes, codec->_compoundLayout.get());
    }
    catch (...)
    {
      return caught_error();
    }
  }
} // namespace angaria
