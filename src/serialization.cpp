#include "angaria/serialization.h"

#include "angaria/detail/field_representation.h"
#include "angaria/detail/text_escaping.h"
#include "angaria/registry.h"
#include "compound_payload_layout.h"
#include "runtime_state.h"
#include "serialization_value.h"

#include <algorithm>
#include <array>
#include <bit>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <system_error>
#include <type_traits>
#include <utility>

#if defined(__APPLE__)
#include <cfenv>
#include <cstdlib>
#include <locale.h>
#include <xlocale.h>
#endif

namespace angaria::detail::serialization
{
  void TextWriter::append(std::string_view bytes)
  {
    if (bytes.size() > remaining())
    {
      text_capacity("Serialized text exceeds the byte limit");
    }
    _text.append(bytes);
  }

  void TextWriter::append(char byte)
  {
    if (remaining() == 0)
    {
      text_capacity("Serialized text exceeds the byte limit");
    }
    _text.push_back(byte);
  }

  std::size_t TextWriter::remaining() const noexcept
  {
    return _limit - _text.size();
  }

  std::string TextWriter::finish() && noexcept
  {
    return std::move(_text);
  }

  void NodeBudget::take(unsigned depth)
  {
    // A 16-level Field graph can have a list and a row list per level.
    if (depth > 40 || _remaining == 0)
    {
      text_capacity("Text exceeds its node or nesting limit");
    }
    --_remaining;
  }

  [[noreturn]] void invalid_text(std::string message)
  {
    runtime_fail(ErrorCode::InvalidArgument, "serialization.text", std::move(message));
  }

  [[noreturn]] void text_capacity(std::string message)
  {
    runtime_fail(ErrorCode::CapacityExceeded, "serialization.capacity", std::move(message));
  }
}

namespace angaria
{
  namespace
  {
    using namespace detail::serialization;
    using detail::CompoundPayloadNode;
    namespace chrono = std::chrono;

    Error serialization_error()
    {
      try
      {
        throw;
      }
      catch (const std::bad_alloc&)
      {
        return {ErrorCode::CapacityExceeded, "Insufficient memory for serialized values", "serialization.capacity"};
      }
      catch (const std::length_error&)
      {
        return {ErrorCode::CapacityExceeded, "Serialized value exceeds container capacity", "serialization.capacity"};
      }
      catch (...)
      {
        return detail::runtime_caught_error();
      }
    }

    void check_format(PayloadFormat format)
    {
      switch (format)
      {
      case PayloadFormat::Json:
      case PayloadFormat::Xml:
      case PayloadFormat::Csv:
      case PayloadFormat::Text:
        return;
      default:
        detail::runtime_fail(ErrorCode::UnsupportedPolicy, "serialization.format",
                             "Text payloads support JSON, XML, CSV and text");
      }
    }

    template<typename Number>
    Number integer(const Value& value)
    {
      Number number{};
      const auto& spelling = value._text;
      const auto end = spelling.data() + spelling.size();
      const auto parsed = std::from_chars(spelling.data(), end, number);
      if (value._kind != Kind::Number || parsed.ec != std::errc{} || parsed.ptr != end)
      {
        invalid_text("Expected an integer within the declared Field width");
      }
      return number;
    }

    const std::string& string_value(const Value& value)
    {
      if (value._kind != Kind::String)
      {
        invalid_text("Expected a text string");
      }
      return value._text;
    }

    std::vector<Value>& list(Value& value, std::size_t length)
    {
      if (value._kind != Kind::List || value._children.size() != length)
      {
        invalid_text("List length differs from the declared Field layout");
      }
      return value._children;
    }

    unsigned hex_value(char byte)
    {
      if (byte >= '0' && byte <= '9') { return static_cast<unsigned>(byte - '0'); }
      if (byte >= 'a' && byte <= 'f') { return static_cast<unsigned>(byte - 'a') + 10; }
      if (byte >= 'A' && byte <= 'F') { return static_cast<unsigned>(byte - 'A') + 10; }
      invalid_text("Expected a hexadecimal digit");
    }

    template<typename Float>
    using FloatBits = std::conditional_t<sizeof(Float) == 4, std::uint32_t, std::uint64_t>;

    template<typename Float>
    bool nonfinite(FloatBits<Float> bits)
    {
      constexpr auto mask = static_cast<FloatBits<Float>>(
          sizeof(Float) == 4 ? 0x7f800000ULL : 0x7ff0000000000000ULL);
      return (bits & mask) == mask;
    }

    template<typename Float>
    bool parse_decimal(const std::string& spelling, Float& number)
    {
      const auto end = spelling.data() + spelling.size();
#if defined(__APPLE__)
      // macOS 15 provides these width-specific conversions. A fixed C locale
      // keeps the decimal point independent of the application's locale.
      // Use nearest rounding with subnormals enabled, then restore the
      // caller's floating-point modes and exception flags.
      std::fenv_t environment;
      if (std::fegetenv(&environment) != 0 || std::fesetenv(FE_DFL_ENV) != 0)
      {
        return false;
      }
      char* parsedEnd{};
      if constexpr (std::is_same_v<Float, float>)
      {
        number = strtof_l(spelling.c_str(), &parsedEnd, LC_C_LOCALE);
      }
      else
      {
        number = strtod_l(spelling.c_str(), &parsedEnd, LC_C_LOCALE);
      }
      std::fesetenv(&environment);
      // A representable subnormal is valid. When a nonzero significand rounds
      // down to zero, reject it like floating-point from_chars does.
      constexpr auto magnitudeMask = std::numeric_limits<FloatBits<Float>>::max() >> 1;
      if (parsedEnd != end || (std::bit_cast<FloatBits<Float>>(number) & magnitudeMask) != 0)
      {
        return parsedEnd == end;
      }
      const auto significand = std::string_view{spelling}.substr(0, spelling.find_first_of("eE"));
      return significand.find_first_of("123456789") == std::string_view::npos;
#else
      const auto parsed = std::from_chars(spelling.data(), end, number, std::chars_format::general);
      return parsed.ec == std::errc{} && parsed.ptr == end;
#endif
    }

    template<typename Float>
    Float floating(const Value& value)
    {
      if (value._kind == Kind::String)
      {
        constexpr std::string_view prefix = "bits:0x";
        if (!value._text.starts_with(prefix) || value._text.size() != prefix.size() + sizeof(Float) * 2)
        {
          invalid_text("Expected the exact hexadecimal bits of a nonfinite float");
        }
        FloatBits<Float> bits{};
        for (const auto digit : std::string_view{value._text}.substr(prefix.size()))
        {
          bits = static_cast<FloatBits<Float>>((bits << 4) | hex_value(digit));
        }
        if (!nonfinite<Float>(bits))
        {
          invalid_text("Only nonfinite floats use the bit representation");
        }
        return std::bit_cast<Float>(bits);
      }

      Float number{};
      if (value._kind != Kind::Number || !parse_decimal(value._text, number) ||
          nonfinite<Float>(std::bit_cast<FloatBits<Float>>(number)))
      {
        invalid_text("Expected a finite number within the declared floating-point width");
      }
      return number;
    }

    EnumerationNumber enum_number(const IntegerValue& value)
    {
      return std::visit([](auto number) -> EnumerationNumber
      {
        if constexpr (std::is_signed_v<decltype(number)>)
        {
          return static_cast<std::int64_t>(number);
        }
        else
        {
          return static_cast<std::uint64_t>(number);
        }
      }, value);
    }

    EnumValue enum_value(EFieldBase base, const EnumerationNumber& number)
    {
      switch (base)
      {
      case EFieldBase::BASE_INT8: return {static_cast<std::int8_t>(std::get<std::int64_t>(number))};
      case EFieldBase::BASE_INT16: return {static_cast<std::int16_t>(std::get<std::int64_t>(number))};
      case EFieldBase::BASE_INT32: return {static_cast<std::int32_t>(std::get<std::int64_t>(number))};
      case EFieldBase::BASE_INT64: return {std::get<std::int64_t>(number)};
      case EFieldBase::BASE_BYTE: return {static_cast<std::uint8_t>(std::get<std::uint64_t>(number))};
      case EFieldBase::BASE_UINT16: return {static_cast<std::uint16_t>(std::get<std::uint64_t>(number))};
      case EFieldBase::BASE_UINT32: return {static_cast<std::uint32_t>(std::get<std::uint64_t>(number))};
      case EFieldBase::BASE_UINT64: return {std::get<std::uint64_t>(number)};
      default: invalid_text("Enumeration has an invalid integer base");
      }
    }

    chrono::year year(const Value& value)
    {
      return chrono::year{integer<std::int16_t>(value)};
    }

    chrono::month month(const Value& value)
    {
      return chrono::month{integer<std::uint8_t>(value)};
    }

    chrono::day day(const Value& value)
    {
      return chrono::day{integer<std::uint8_t>(value)};
    }

    TimeValue time_value(const Value& ticks, const Value& offset)
    {
      return {chrono::nanoseconds{integer<std::int64_t>(ticks)}, chrono::seconds{integer<std::int32_t>(offset)}};
    }

    GuidValue guid_value(const Value& value)
    {
      const auto& text = string_value(value);
      if (text.size() != 36 || text[8] != '-' || text[13] != '-' || text[18] != '-' || text[23] != '-')
      {
        invalid_text("Expected a hyphenated GUID");
      }
      GuidValue result;
      std::size_t offset{};
      for (std::size_t index = 0; index < result._bytes.size(); ++index)
      {
        if (index == 4 || index == 6 || index == 8 || index == 10)
        {
          ++offset;
        }
        result._bytes[index] = static_cast<std::byte>((hex_value(text[offset]) << 4) | hex_value(text[offset + 1]));
        offset += 2;
      }
      return result;
    }

    class Projection
    {
    public:
      explicit Projection(SerializationLimits limits) : _nodes(limits._maxNodes), _remaining(limits._maxTextBytes) {}

      Value message(std::span<const FieldDescriptor> fields, std::span<const PayloadValue> values,
                    const detail::CompoundPayloadLayout* layout)
      {
        auto root = array(values.size(), 0);
        for (std::size_t index = 0; index < values.size(); ++index)
        {
          root._children.push_back(project(fields[index], values[index], layout ? layout->_roots[index] : nullptr, 1));
        }
        return root;
      }

    private:
      Value atom(Kind kind, std::string_view text, unsigned depth)
      {
        _nodes.take(depth);
        if (text.size() > _remaining)
        {
          text_capacity("Field text exceeds the byte limit");
        }
        _remaining -= text.size();
        return Value{kind, std::string{text}};
      }

      Value array(std::size_t count, unsigned depth)
      {
        _nodes.take(depth);
        // Every child consumes another node and contributes at least one byte.
        // Keep a hostile caller-supplied vector size out of reserve().
        if (count > _remaining || count > _nodes.remaining())
        {
          text_capacity("List cannot fit in the text byte or node limit");
        }
        Value result;
        result._children.reserve(count);
        return result;
      }

      template<typename Number>
      Value number(Number value, unsigned depth)
      {
        std::array<char, 64> bytes{};
        const auto converted = std::to_chars(bytes.data(), bytes.data() + bytes.size(), value);
        if (converted.ec != std::errc{})
        {
          invalid_text("Number could not be formatted");
        }
        return atom(Kind::Number, {bytes.data(), static_cast<std::size_t>(converted.ptr - bytes.data())}, depth);
      }

      template<typename... Number>
      Value numbers(unsigned depth, Number... items)
      {
        auto result = array(sizeof...(items), depth);
        (result._children.push_back(number(items, depth + 1)), ...);
        return result;
      }

      template<typename Float>
      Value float_atom(Float value, unsigned depth)
      {
        const auto bits = std::bit_cast<FloatBits<Float>>(value);
        if (!nonfinite<Float>(bits))
        {
          return number(value, depth);
        }
        std::string text{"bits:0x"};
        for (std::size_t digit = sizeof(Float) * 2; digit > 0; --digit)
        {
          text.push_back(detail::hex_digit(static_cast<unsigned>(bits >> ((digit - 1) * 4))));
        }
        return atom(Kind::String, text, depth);
      }

      Value guid_atom(const GuidValue& guid, unsigned depth)
      {
        std::array<char, 36> text{};
        std::size_t offset{};
        for (std::size_t index = 0; index < guid._bytes.size(); ++index)
        {
          if (index == 4 || index == 6 || index == 8 || index == 10)
          {
            text[offset++] = '-';
          }
          const auto byte = std::to_integer<unsigned>(guid._bytes[index]);
          text[offset++] = detail::hex_digit(byte >> 4);
          text[offset++] = detail::hex_digit(byte);
        }
        return atom(Kind::String, {text.data(), text.size()}, depth);
      }

      Value tuple(const TupleValue& value, const CompoundPayloadNode& layout, unsigned depth)
      {
        auto result = array(value._fields.size(), depth);
        for (std::size_t member = 0; member < value._fields.size(); ++member)
        {
          const auto* child = layout._children[member];
          result._children.push_back(project(child->_field, value._fields[member], child, depth + 1));
        }
        return result;
      }

      Value project(const FieldDescriptor& field, const PayloadValue& value, const CompoundPayloadNode* layout,
                    unsigned depth)
      {
        return std::visit([&](const auto& item) -> Value
        {
          using Type = std::decay_t<decltype(item)>;
          if constexpr (std::is_same_v<Type, bool>)
          {
            return atom(Kind::Boolean, item ? "true" : "false", depth);
          }
          else if constexpr (std::is_same_v<Type, char>)
          {
            return number(static_cast<unsigned>(std::bit_cast<unsigned char>(item)), depth);
          }
          else if constexpr (std::is_integral_v<Type>)
          {
            return number(item, depth);
          }
          else if constexpr (std::is_floating_point_v<Type>)
          {
            return float_atom(item, depth);
          }
          else if constexpr (std::is_same_v<Type, FixedAsciiValue> || std::is_same_v<Type, SymbolValue> ||
                             std::is_same_v<Type, Utf8StringValue>)
          {
            return atom(Kind::String, item._text, depth);
          }
          else if constexpr (std::is_same_v<Type, EnumValue>)
          {
            const auto entry = std::ranges::lower_bound(field._logical._enumerators, enum_number(item._value),
                                                        {}, &EnumeratorDescriptor::_value);
            return atom(Kind::String, entry->_name, depth);
          }
          else if constexpr (std::is_same_v<Type, BitFieldValue>)
          {
            return atom(Kind::String, detail::runtime_value(item.to_hex(field._size * 8)), depth);
          }
          else if constexpr (std::is_same_v<Type, BitField128Value> || std::is_same_v<Type, BitField256Value>)
          {
            return atom(Kind::String, detail::runtime_value(item.to_hex()), depth);
          }
          else if constexpr (std::is_same_v<Type, DateValue>)
          {
            return std::visit([&](const auto& date)
            {
              using Date = std::decay_t<decltype(date)>;
              if constexpr (std::is_same_v<Date, chrono::year_month_day>)
              {
                return numbers(depth, static_cast<int>(date.year()), static_cast<unsigned>(date.month()),
                               static_cast<unsigned>(date.day()));
              }
              else if constexpr (std::is_same_v<Date, chrono::year_month>)
              {
                return numbers(depth, static_cast<int>(date.year()), static_cast<unsigned>(date.month()));
              }
              else if constexpr (std::is_same_v<Date, chrono::month_day>)
              {
                return numbers(depth, static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));
              }
              else
              {
                return numbers(depth, static_cast<int>(date));
              }
            }, item._value);
          }
          else if constexpr (std::is_same_v<Type, TimeValue>)
          {
            return numbers(depth, item._sinceMidnight.count(), item._utcOffset.count());
          }
          else if constexpr (std::is_same_v<Type, DateTimeValue>)
          {
            return numbers(depth, static_cast<int>(item._date.year()), static_cast<unsigned>(item._date.month()),
                           static_cast<unsigned>(item._date.day()), item._time._sinceMidnight.count(),
                           item._time._utcOffset.count());
          }
          else if constexpr (std::is_same_v<Type, TimestampValue>)
          {
            return numbers(depth, item._utc.time_since_epoch().count(), item._utcOffset.count());
          }
          else if constexpr (std::is_same_v<Type, DurationValue>)
          {
            return number(item._count, depth);
          }
          else if constexpr (std::is_same_v<Type, SequenceValue>)
          {
            return number(item._value, depth);
          }
          else if constexpr (std::is_same_v<Type, GuidValue>)
          {
            return guid_atom(item, depth);
          }
          else if constexpr (std::is_same_v<Type, TupleValue>)
          {
            return tuple(item, *layout, depth);
          }
          else if constexpr (std::is_same_v<Type, ArrayValue>)
          {
            auto result = array(item._elements.size(), depth);
            const auto* child = layout->_children.front();
            for (const auto& element : item._elements)
            {
              result._children.push_back(project(child->_field, element, child, depth + 1));
            }
            return result;
          }
          else
          {
            auto result = array(item._rows.size(), depth);
            for (const auto& row : item._rows)
            {
              result._children.push_back(tuple(row, *layout, depth + 1));
            }
            return result;
          }
        }, value);
      }

      NodeBudget _nodes;
      std::size_t _remaining;
    };

    PayloadValue parse_plain(EFieldBase base, const Value& value)
    {
      switch (base)
      {
      case EFieldBase::BASE_CHAR: return std::bit_cast<char>(integer<unsigned char>(value));
      case EFieldBase::BASE_BYTE: return integer<std::uint8_t>(value);
      case EFieldBase::BASE_INT8: return integer<std::int8_t>(value);
      case EFieldBase::BASE_INT16: return integer<std::int16_t>(value);
      case EFieldBase::BASE_UINT16: return integer<std::uint16_t>(value);
      case EFieldBase::BASE_INT32: return integer<std::int32_t>(value);
      case EFieldBase::BASE_UINT32: return integer<std::uint32_t>(value);
      case EFieldBase::BASE_INT64: return integer<std::int64_t>(value);
      case EFieldBase::BASE_UINT64: return integer<std::uint64_t>(value);
      case EFieldBase::BASE_FLOAT32: return floating<float>(value);
      case EFieldBase::BASE_FLOAT64: return floating<double>(value);
      default: invalid_text("Unsupported Field base for text");
      }
    }

    DateValue parse_date(DateShape shape, Value& value)
    {
      switch (shape)
      {
      case DateShape::CalendarDate:
      {
        const auto& items = list(value, 3);
        return {year(items[0]) / month(items[1]) / day(items[2])};
      }
      case DateShape::YearMonth:
      {
        const auto& items = list(value, 2);
        return {year(items[0]) / month(items[1])};
      }
      case DateShape::Year:
        return {year(list(value, 1).front())};
      case DateShape::MonthDay:
      {
        const auto& items = list(value, 2);
        return {month(items[0]) / day(items[1])};
      }
      }
      invalid_text("Unsupported date shape");
    }

    PayloadValue interpret(const FieldDescriptor& field, Value& node, const CompoundPayloadNode* layout);

    TupleValue parse_tuple(Value& node, const CompoundPayloadNode& layout)
    {
      auto& items = list(node, layout._children.size());
      TupleValue result;
      result._fields.reserve(items.size());
      for (std::size_t index = 0; index < items.size(); ++index)
      {
        const auto* child = layout._children[index];
        result._fields.emplace_back(interpret(child->_field, items[index], child));
      }
      return result;
    }

    std::string take_string(Value& node)
    {
      string_value(node);
      return std::move(node._text);
    }

    PayloadValue interpret(const FieldDescriptor& field, Value& node, const CompoundPayloadNode* layout)
    {
      const auto& logical = field._logical;
      switch (logical._kind)
      {
      case FieldLogicalKind::None: return parse_plain(field._base, node);
      case FieldLogicalKind::Boolean:
        if (node._kind != Kind::Boolean)
        {
          invalid_text("Expected a Boolean value");
        }
        return node._text == "true";
      case FieldLogicalKind::Bits:
        if (field._size == 16)
        {
          return detail::runtime_value(BitField128Value::from_hex(string_value(node)));
        }
        if (field._size == 32)
        {
          return detail::runtime_value(BitField256Value::from_hex(string_value(node)));
        }
        return detail::runtime_value(BitFieldValue::from_hex(string_value(node), field._size * 8));
      case FieldLogicalKind::Enumeration:
      {
        const auto entry = std::ranges::find(logical._enumerators, string_value(node), &EnumeratorDescriptor::_name);
        if (entry == logical._enumerators.end())
        {
          invalid_text("Enumeration label is absent from the Field definition");
        }
        return enum_value(field._base, entry->_value);
      }
      case FieldLogicalKind::FixedAscii: return FixedAsciiValue{take_string(node)};
      case FieldLogicalKind::Symbol: return SymbolValue{take_string(node)};
      case FieldLogicalKind::Utf8String: return Utf8StringValue{take_string(node)};
      case FieldLogicalKind::Date: return parse_date(logical._dateShape, node);
      case FieldLogicalKind::Time:
      {
        const auto& items = list(node, 2);
        return time_value(items[0], items[1]);
      }
      case FieldLogicalKind::DateTime:
      {
        const auto& items = list(node, 5);
        return DateTimeValue{year(items[0]) / month(items[1]) / day(items[2]), time_value(items[3], items[4])};
      }
      case FieldLogicalKind::Timestamp:
      {
        const auto& items = list(node, 2);
        return TimestampValue{UtcTimestamp{chrono::nanoseconds{integer<std::int64_t>(items[0])}},
                              chrono::seconds{integer<std::int32_t>(items[1])}};
      }
      case FieldLogicalKind::Duration:
        return DurationValue{integer<std::int64_t>(node), *detail::duration_unit(field._base)};
      case FieldLogicalKind::Sequence: return SequenceValue{integer<std::uint64_t>(node)};
      case FieldLogicalKind::Guid: return guid_value(node);
      case FieldLogicalKind::Array:
      {
        auto& items = list(node, logical._compoundCount);
        ArrayValue result;
        result._elements.reserve(items.size());
        const auto* child = layout->_children.front();
        for (auto& item : items)
        {
          result._elements.emplace_back(interpret(child->_field, item, child));
        }
        return result;
      }
      case FieldLogicalKind::Tuple: return parse_tuple(node, *layout);
      case FieldLogicalKind::RepeatingGroup:
      {
        if (node._kind != Kind::List || node._children.size() > logical._compoundCount)
        {
          invalid_text("Repeating group exceeds its declared row count");
        }
        GroupValue result;
        result._rows.reserve(node._children.size());
        for (auto& row : node._children)
        {
          result._rows.push_back(parse_tuple(row, *layout));
        }
        return result;
      }
      }
      invalid_text("Unsupported logical Field kind");
    }
  }

  TextPayloadCodec::TextPayloadCodec(BinaryPayloadCodec codec, SerializationLimits limits)
      : _codec(std::move(codec)), _limits(limits)
  {
  }

  Result<TextPayloadCodec> TextPayloadCodec::from_registry(const Registry& registry, SchemaId schema,
                                                           SerializationLimits limits)
  {
    try
    {
      return from_snapshot(detail::runtime_value(registry.snapshot()), schema, limits);
    }
    catch (...)
    {
      return serialization_error();
    }
  }

  Result<TextPayloadCodec> TextPayloadCodec::from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                           SerializationLimits limits)
  {
    try
    {
      if (limits._maxNodes == 0)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "serialization.limits",
                             "The node limit must allow the message root");
      }
      auto codec = detail::runtime_value(BinaryPayloadCodec::from_snapshot(
          snapshot, schema, std::numeric_limits<std::uint64_t>::max()));
      return TextPayloadCodec{std::move(codec), limits};
    }
    catch (...)
    {
      return serialization_error();
    }
  }

  SchemaId TextPayloadCodec::schema() const
  {
    return _codec.schema();
  }

  std::span<const FieldDescriptor> TextPayloadCodec::fields() const
  {
    return _codec.fields();
  }

  Result<std::string> TextPayloadCodec::serialize(std::span<const PayloadValue> values, PayloadFormat format) const
  {
    try
    {
      check_format(format);
      _codec.validate_text_values(values);
      const auto root = Projection{_limits}.message(fields(), values, _codec._compoundLayout.get());
      TextWriter writer{_limits._maxTextBytes};
      switch (format)
      {
      case PayloadFormat::Json: write_json(writer, root); break;
      case PayloadFormat::Xml: write_xml(writer, root); break;
      case PayloadFormat::Csv: write_csv(writer, root); break;
      case PayloadFormat::Text: write_text(writer, root, fields()); break;
      default: break;
      }
      return std::move(writer).finish();
    }
    catch (...)
    {
      return serialization_error();
    }
  }

  Result<std::string> TextPayloadCodec::serialize(std::initializer_list<PayloadValue> values, PayloadFormat format) const
  {
    return serialize(std::span<const PayloadValue>{values.begin(), values.size()}, format);
  }

  Result<std::vector<PayloadValue>> TextPayloadCodec::parse(std::string_view text, PayloadFormat format) const
  {
    try
    {
      check_format(format);
      _codec.check_valid();
      if (text.size() > _limits._maxTextBytes)
      {
        text_capacity("Input exceeds the text byte limit");
      }
      NodeBudget budget{_limits._maxNodes};
      auto root = [&]
      {
        switch (format)
        {
        case PayloadFormat::Json: return parse_json(text, budget);
        case PayloadFormat::Xml: return parse_xml(text, budget);
        case PayloadFormat::Csv: return parse_csv(text, budget);
        case PayloadFormat::Text: return parse_text(text, budget, fields());
        default: invalid_text("Unknown text format");
        }
      }();
      const auto ordered = fields();
      auto& nodes = list(root, ordered.size());
      std::vector<PayloadValue> values;
      values.reserve(nodes.size());
      for (std::size_t index = 0; index < nodes.size(); ++index)
      {
        const auto* layout = _codec._compoundLayout ? _codec._compoundLayout->_roots[index] : nullptr;
        values.push_back(interpret(ordered[index], nodes[index], layout));
      }
      _codec.validate_text_values(values);
      return values;
    }
    catch (...)
    {
      return serialization_error();
    }
  }
}
