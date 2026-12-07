#pragma once

#include "angaria/descriptors.h"
#include "angaria/results.h"
#include "angaria/text_pools.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace angaria
{
  class Registry;
  class MessageInspector;
  class TextPayloadCodec;
  namespace detail
  {
    struct CompoundPayloadLayout;
    struct FlatFieldRules;
    struct PayloadBinding;
  }

  using IntegerValue = std::variant<std::int8_t, std::uint8_t, std::int16_t, std::uint16_t,
                                     std::int32_t, std::uint32_t, std::int64_t, std::uint64_t>;

  struct BitFieldValue
  {
    std::uint64_t _value{};
    bool operator==(const BitFieldValue&) const = default;

    // Supply the Field's declared width in bits: 8, 16, 32, or 64.
    static Result<BitFieldValue> from_hex(std::string_view text, std::size_t width);
    Result<std::string> to_hex(std::size_t width) const;
    Result<bool> test(std::size_t index, std::size_t width) const;
    OperationResult set(std::size_t index, std::size_t width, bool value = true);
    Result<BitFieldValue> bit_and(const BitFieldValue& other, std::size_t width) const;
    Result<BitFieldValue> bit_or(const BitFieldValue& other, std::size_t width) const;
    Result<BitFieldValue> bit_xor(const BitFieldValue& other, std::size_t width) const;
    Result<BitFieldValue> bit_not(std::size_t width) const;
    Result<BitFieldValue> shift_left(std::size_t count, std::size_t width) const;
    Result<BitFieldValue> shift_right(std::size_t count, std::size_t width) const;
  };

  // The first byte holds bits 0 through 7, with bit 0 least significant.
  struct BitField128Value
  {
    std::array<std::byte, 16> _bytes{};
    bool operator==(const BitField128Value&) const = default;

    static Result<BitField128Value> from_hex(std::string_view text);
    Result<std::string> to_hex() const;
    Result<bool> test(std::size_t index) const;
    OperationResult set(std::size_t index, bool value = true);
    Result<BitField128Value> bit_and(const BitField128Value& other) const;
    Result<BitField128Value> bit_or(const BitField128Value& other) const;
    Result<BitField128Value> bit_xor(const BitField128Value& other) const;
    Result<BitField128Value> bit_not() const;
    Result<BitField128Value> shift_left(std::size_t count) const;
    Result<BitField128Value> shift_right(std::size_t count) const;
  };

  struct BitField256Value
  {
    std::array<std::byte, 32> _bytes{};
    bool operator==(const BitField256Value&) const = default;

    static Result<BitField256Value> from_hex(std::string_view text);
    Result<std::string> to_hex() const;
    Result<bool> test(std::size_t index) const;
    OperationResult set(std::size_t index, bool value = true);
    Result<BitField256Value> bit_and(const BitField256Value& other) const;
    Result<BitField256Value> bit_or(const BitField256Value& other) const;
    Result<BitField256Value> bit_xor(const BitField256Value& other) const;
    Result<BitField256Value> bit_not() const;
    Result<BitField256Value> shift_left(std::size_t count) const;
    Result<BitField256Value> shift_right(std::size_t count) const;
  };

  struct EnumValue
  {
    IntegerValue _value{};
    bool operator==(const EnumValue&) const = default;
  };

  struct FixedAsciiValue
  {
    std::string _text;
    bool operator==(const FixedAsciiValue&) const = default;
  };

  struct SymbolValue
  {
    std::string _text;
    bool operator==(const SymbolValue&) const = default;
  };

  struct Utf8StringValue
  {
    std::string _text;
    bool operator==(const Utf8StringValue&) const = default;
  };

  struct DateValue
  {
    std::variant<std::chrono::year_month_day, std::chrono::year_month,
                 std::chrono::year, std::chrono::month_day> _value;
    bool operator==(const DateValue&) const = default;
  };

  struct TimeValue
  {
    std::chrono::nanoseconds _sinceMidnight{};
    std::chrono::seconds _utcOffset{}; // Local time minus UTC. Zero for UTC Fields.
    bool operator==(const TimeValue&) const = default;
  };

  struct DateTimeValue
  {
    std::chrono::year_month_day _date{};
    TimeValue _time{};
    bool operator==(const DateTimeValue&) const = default;
  };

  struct TimestampValue
  {
    UtcTimestamp _utc{};
    std::chrono::seconds _utcOffset{}; // Used by RecordedOffset Fields for presentation.
    bool operator==(const TimestampValue&) const = default;
  };

  struct DurationValue
  {
    std::int64_t _count{};
    DurationUnit _unit{DurationUnit::Nanoseconds};
    bool operator==(const DurationValue&) const = default;
  };

  struct SequenceValue
  {
    std::uint64_t _value{};
    bool operator==(const SequenceValue&) const = default;
  };

  struct GuidValue
  {
    std::array<std::byte, 16> _bytes{}; // In the same order as hexadecimal text.
    bool operator==(const GuidValue&) const = default;
  };

  struct PayloadElement;

  struct ArrayValue
  {
    std::vector<PayloadElement> _elements;
    bool operator==(const ArrayValue&) const = default;
  };

  struct TupleValue
  {
    std::vector<PayloadElement> _fields;
    bool operator==(const TupleValue&) const = default;
  };

  struct GroupValue
  {
    std::vector<TupleValue> _rows;
    bool operator==(const GroupValue&) const = default;
  };

  // Alternatives distinguish scalar widths and the declared logical Field kind.
  using PayloadValue = std::variant<char, std::uint8_t, std::int16_t, std::uint16_t,
                                     std::int32_t, std::uint32_t, std::int64_t,
                                     std::uint64_t, float, double, std::int8_t, bool,
                                     BitFieldValue, EnumValue, FixedAsciiValue, BitField128Value,
                                     BitField256Value, DateValue, TimeValue, DateTimeValue,
                                     TimestampValue, DurationValue, SequenceValue, GuidValue,
                                     ArrayValue, TupleValue, GroupValue, SymbolValue, Utf8StringValue>;

  // A nested position accepts the same owning alternatives as a message Field.
  struct PayloadElement : PayloadValue
  {
    using PayloadValue::PayloadValue;
    using PayloadValue::operator=;

    PayloadElement() = default;
    PayloadElement(const PayloadValue& value) : PayloadValue(value)
    {
    }
    PayloadElement(PayloadValue&& value) noexcept : PayloadValue(std::move(value))
    {
    }
    bool operator==(const PayloadElement&) const = default;
  };

  using ScalarValue = PayloadValue;

  // An owning, resolved exact schema for binary payloads. Bytes follow
  // Field order, without native padding or embedded Field/schema identities.
  class BinaryPayloadCodec
  {
  public:
    static Result<BinaryPayloadCodec> from_registry(const Registry& registry, SchemaId schema,
                                                     std::uint64_t maxPayloadBytes);
    static Result<BinaryPayloadCodec> from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                     std::uint64_t maxPayloadBytes, std::optional<TextPools> pools = {});

    BinaryPayloadCodec(const BinaryPayloadCodec&) = default;
    BinaryPayloadCodec& operator=(const BinaryPayloadCodec& other);
    BinaryPayloadCodec(BinaryPayloadCodec&& other) noexcept;
    BinaryPayloadCodec& operator=(BinaryPayloadCodec&& other) noexcept;

    SchemaId schema() const;
    std::uint64_t payload_size() const;
    std::span<const FieldDescriptor> fields() const;
    bool uses_text_pools() const noexcept
    {
      return _usesTextPools;
    }
    SessionId pool_session() const noexcept;

    // Pooled text must already be interned in the codec's Session.
    Result<std::vector<std::byte>> encode(std::span<const PayloadValue> values) const;
    Result<std::vector<std::byte>> encode(std::initializer_list<PayloadValue> values) const;
    // The output must have exactly payload_size() bytes. Any error leaves it
    // unchanged; successful encoding replaces its complete contents.
    OperationResult encode_into(std::span<const PayloadValue> values, std::span<std::byte> output) const;
    // Check exact wire length and logical Field constraints without allocating
    // decoded values or copying application bytes. Used by native admission.
    OperationResult validate(std::span<const std::byte> payload) const;
    // Decoded pooled values own their UTF-8 text. Charge every copied value,
    // including repeated references, to the supplied materialization budget.
    Result<std::vector<PayloadValue>> decode(std::span<const std::byte> payload,
        std::uint64_t maxPooledTextBytes = std::numeric_limits<std::uint64_t>::max()) const;

  private:
    friend class MessageInspector;
    friend class TextPayloadCodec;
    friend struct Message;
    friend struct detail::PayloadBinding;
    static BinaryPayloadCodec compile(const RegistrySnapshot& snapshot, const MessageDescriptor& descriptor,
                                     std::uint64_t maxPayloadBytes, std::optional<TextPools> pools = {});
    BinaryPayloadCodec(SchemaId schema, std::vector<FieldDescriptor> fields, std::uint64_t payloadSize,
                       std::shared_ptr<const detail::CompoundPayloadLayout> compoundLayout,
                       bool usesTextPools, std::optional<TextPools> pools);
    void check_valid() const;
    const TextPools* checked_text_pools() const;
    void check_field_rules(std::span<const std::byte> bytes, const TextPools* pools) const;
    void validate_text_values(std::span<const PayloadValue> values) const;
    bool same_layout(const BinaryPayloadCodec& other) const;

    SchemaId _schema;
    std::vector<FieldDescriptor> _fields;
    std::uint64_t _payloadSize{};
    std::shared_ptr<const detail::CompoundPayloadLayout> _compoundLayout;
    std::shared_ptr<const detail::FlatFieldRules> _flatFieldRules;
    std::optional<TextPools> _textPools;
    bool _usesTextPools{};
    bool _hasWireConstraints{};
    bool _hasValueConstraints{};
  };
} // namespace angaria
