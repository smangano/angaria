// Binary payloads use the exact registered schema and explicit byte widths.
// The metadata-only fixtures below are owning public Snapshot values, not raw
// native-session edits. Golden bytes are written independently of the codec.
#include "wire_fixture.h"
#include "result_helpers.h"
#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  namespace fs = std::filesystem;

  const SchemaId sample_schema{static_cast<MessageType>(42), 1};

  using angaria::test_support::require_value;

  template <typename T>
  void expect_error(const Result<T>& result, ErrorCode code, std::string_view path = {})
  {
    ASSERT_TRUE(std::holds_alternative<Error>(result));
    const auto& error = std::get<Error>(result);
    EXPECT_EQ(error._code, code) << error._path << ": " << error._message;
    EXPECT_FALSE(error._message.empty());
    EXPECT_FALSE(error._path.empty());
    if (!path.empty())
    {
      EXPECT_NE(error._path.find(path), std::string::npos) << error._path;
    }
  }

  using angaria::test_support::octets;

  FieldDescriptor field(EFieldBase base = EFieldBase::BASE_INT64, std::uint32_t size = 8,
                          std::uint32_t id = 0xee000001, std::string name = "PriceTicks")
  {
    FieldDescriptor descriptor;
    descriptor._id = static_cast<FieldId>(id);
    descriptor._name = std::move(name);
    descriptor._base = base;
    descriptor._size = size;
    descriptor._doc = "A fixed-width value";
    return descriptor;
  }

  RegistrySnapshot snapshot(std::vector<FieldDescriptor> fields, std::vector<FieldId> order)
  {
    RegistrySnapshot result;
    result._revision = 1;
    result._currentRevision = 1;
    const RegistrationMetadata metadata{TaskId{1}, UtcTimestamp{}, 1};
    TaskDescriptor setup;
    setup._name = "Setup";
    result._tasks.push_back(TaskSnapshot{TaskId{1}, setup, metadata});
    for (auto& descriptor : fields)
    {
      result._fields.push_back(FieldSnapshot{std::move(descriptor), metadata});
    }
    MessageDescriptor message;
    message._schema = sample_schema;
    message._name = "Sample";
    message._fields = std::move(order);
    message._doc = "Ordered scalar payload";
    result._messages.push_back(MessageSnapshot{std::move(message), metadata});
    return result;
  }

  RegistrySnapshot scalar_snapshot(EFieldBase base = EFieldBase::BASE_INT64, std::uint32_t size = 8)
  {
    const auto descriptor = field(base, size);
    return snapshot({descriptor}, {descriptor._id});
  }

  BinaryPayloadCodec codec(const RegistrySnapshot& definitions, std::uint64_t limit = 1024)
  {
    return require_value(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, limit));
  }

  FieldDescriptor logical_field(FieldLogicalKind kind, EFieldBase base, std::uint32_t size,
                                   std::uint32_t id = 0xee000001, std::string name = "LogicalValue")
  {
    auto descriptor = field(base, size, id, std::move(name));
    descriptor._logical._kind = kind;
    return descriptor;
  }

  FieldDescriptor enum_field(EFieldBase base, std::uint32_t size,
                              std::vector<EnumeratorDescriptor> entries,
                              std::uint32_t id = 0xee000001, std::string name = "Side")
  {
    auto descriptor = logical_field(FieldLogicalKind::Enumeration, base, size, id, std::move(name));
    descriptor._logical._enumerators = std::move(entries);
    return descriptor;
  }

  RegistrySnapshot one_field_snapshot(FieldDescriptor descriptor)
  {
    const auto id = descriptor._id;
    return snapshot({std::move(descriptor)}, {id});
  }

  FieldDescriptor compound_field(FieldLogicalKind kind, std::uint32_t size, std::uint32_t id,
                                  std::string name, std::vector<FieldId> members, std::uint32_t count = 0)
  {
    auto descriptor = logical_field(kind, EFieldBase::BASE_BYTES, size, id, std::move(name));
    descriptor._logical._compoundFields = std::move(members);
    descriptor._logical._compoundCount = count;
    return descriptor;
  }

  FieldDescriptor pooled_field(FieldLogicalKind kind, std::uint32_t textLimit, std::uint32_t id, std::string name)
  {
    const bool symbol = kind == FieldLogicalKind::Symbol;
    auto descriptor = logical_field(kind, symbol ? EFieldBase::BASE_SYMBOL : EFieldBase::BASE_STRING,
                                      symbol ? 4 : 8, id, std::move(name));
    descriptor._logical._textLimit = textLimit;
    return descriptor;
  }

  // Native send needs to admit caller-supplied bytes without building a vector
  // of application values. Validation enforces the same logical wire rules as
  // decode, including an error in the last Field after a valid earlier prefix.
  TEST(BinaryPayloadTest, ValidatesWireConstraintsWithoutMaterializingApplicationValues)
  {
    const auto boolean = logical_field(FieldLogicalKind::Boolean, EFieldBase::BASE_BYTE, 1,
                                         0xee000001, "Enabled");
    const auto side = enum_field(EFieldBase::BASE_INT8, 1,
        {{"Sell", std::int64_t{-1}}, {"Buy", std::int64_t{1}}}, 0xee000002, "Side");
    const auto text = logical_field(FieldLogicalKind::FixedAscii, EFieldBase::BASE_CHARS, 3,
                                      0xee000003, "Symbol");
    const auto wire = codec(snapshot({boolean, side, text}, {boolean._id, side._id, text._id}));
    const auto valid = octets({1, 0xff, 'A', 0, 0x7f});
    require_value(wire.validate(valid));
    for (const auto& invalid : {octets({2, 0xff, 'A', 0, 0x7f}),
                              octets({1, 0, 'A', 0, 0x7f}),
                              octets({1, 0xff, 'A', 0, 0x80}),
                              octets({1, 0xff, 'A', 0})})
    {
      expect_error(wire.validate(invalid), ErrorCode::InvalidArgument);
    }
    EXPECT_EQ(valid, octets({1, 0xff, 'A', 0, 0x7f}));
  }

  TEST(BinaryPayloadTest, WireValidationAllowsAllOrdinaryCharAndIeeeFloatingPointBits)
  {
    const auto character = field(EFieldBase::BASE_CHAR, 1, 0xee000001, "Character");
    const auto number = field(EFieldBase::BASE_FLOAT32, 4, 0xee000002, "Number");
    auto wire = codec(snapshot({character, number}, {character._id, number._id}));
    // A char is an uninterpreted byte; fixed ASCII is the separate restricted
    // kind. Infinity and a NaN are valid IEEE values, not malformed payloads.
    require_value(wire.validate(octets({0xff, 0, 0, 0x80, 0x7f})));
    require_value(wire.validate(octets({0x80, 1, 0, 0x80, 0x7f})));
    auto moved = std::move(wire);
    require_value(moved.validate(octets({0x80, 1, 0, 0x80, 0x7f})));
    expect_error(wire.validate({}), ErrorCode::InvalidState);
  }

  // The mixture deliberately places wide values after narrow ones. The 42
  // payload bytes have no C++ struct padding, Field IDs, or schema header.
  TEST(BinaryPayloadTest, EncodesAndDecodesAnIndependentGoldenPackedPayload)
  {
    const std::vector<FieldDescriptor> fields{
        field(EFieldBase::BASE_CHAR, 1, 0xee000000, "Character"),
        field(EFieldBase::BASE_BYTE, 1, 0xee000001, "Byte"),
        field(EFieldBase::BASE_INT16, 2, 0xee000002, "Signed16"),
        field(EFieldBase::BASE_UINT16, 2, 0xee000003, "Unsigned16"),
        field(EFieldBase::BASE_INT32, 4, 0xee000004, "Signed32"),
        field(EFieldBase::BASE_UINT32, 4, 0xee000005, "Unsigned32"),
        field(EFieldBase::BASE_INT64, 8, 0xee000006, "Signed64"),
        field(EFieldBase::BASE_UINT64, 8, 0xee000007, "Unsigned64"),
        field(EFieldBase::BASE_FLOAT32, 4, 0xee000008, "Float32"),
        field(EFieldBase::BASE_FLOAT64, 8, 0xeeffffff, "Float64")};
    std::vector<FieldId> order;
    for (const auto& descriptor : fields)
    {
      order.push_back(descriptor._id);
    }
    const auto encoder = codec(snapshot(fields, order));
    const std::vector<ScalarValue> values{
        char{'Z'}, std::uint8_t{0xa5}, std::int16_t{-2}, std::uint16_t{0xabcd},
        std::numeric_limits<std::int32_t>::min(), std::uint32_t{0x89abcdef},
        std::numeric_limits<std::int64_t>::min(), std::numeric_limits<std::uint64_t>::max(),
        1.0F, -2.5};
    const auto golden = octets({
        0x5a, 0xa5, 0xfe, 0xff, 0xcd, 0xab,
        0x00, 0x00, 0x00, 0x80, 0xef, 0xcd, 0xab, 0x89,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80,
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
        0x00, 0x00, 0x80, 0x3f,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x04, 0xc0});
    EXPECT_EQ(encoder.schema(), sample_schema);
    EXPECT_EQ(encoder.payload_size(), 42u);
    EXPECT_EQ(encoder.fields().size(), 10u);
    EXPECT_EQ(require_value(encoder.encode(values)), golden);
    // Decode the independent fixture, rather than only the encoder's output.
    EXPECT_EQ(require_value(encoder.decode(golden)), values);
  }

  TEST(BinaryPayloadTest, PreservesSignedExtremaAndUnsignedHighestBits)
  {
    struct IntegerCase
    {
      EFieldBase _base;
      std::uint32_t _size;
      ScalarValue _value;
      std::vector<std::byte> _golden;
    };
    const std::vector<IntegerCase> cases{
        {EFieldBase::BASE_INT16, 2, std::numeric_limits<std::int16_t>::min(), octets({0x00, 0x80})},
        {EFieldBase::BASE_INT16, 2, std::numeric_limits<std::int16_t>::max(), octets({0xff, 0x7f})},
        {EFieldBase::BASE_INT16, 2, std::int16_t{-1}, octets({0xff, 0xff})},
        {EFieldBase::BASE_INT32, 4, std::numeric_limits<std::int32_t>::min(), octets({0, 0, 0, 0x80})},
        {EFieldBase::BASE_INT32, 4, std::numeric_limits<std::int32_t>::max(), octets({0xff, 0xff, 0xff, 0x7f})},
        {EFieldBase::BASE_INT32, 4, std::int32_t{-1}, octets({0xff, 0xff, 0xff, 0xff})},
        {EFieldBase::BASE_INT64, 8, std::numeric_limits<std::int64_t>::min(), octets({0, 0, 0, 0, 0, 0, 0, 0x80})},
        {EFieldBase::BASE_INT64, 8, std::numeric_limits<std::int64_t>::max(), octets({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f})},
        {EFieldBase::BASE_INT64, 8, std::int64_t{-1}, octets({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff})},
        {EFieldBase::BASE_BYTE, 1, std::numeric_limits<std::uint8_t>::max(), octets({0xff})},
        {EFieldBase::BASE_UINT16, 2, std::numeric_limits<std::uint16_t>::max(), octets({0xff, 0xff})},
        {EFieldBase::BASE_UINT32, 4, std::numeric_limits<std::uint32_t>::max(), octets({0xff, 0xff, 0xff, 0xff})},
        {EFieldBase::BASE_UINT64, 8, std::numeric_limits<std::uint64_t>::max(), octets({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff})}};
    for (const auto& test : cases)
    {
      SCOPED_TRACE(static_cast<unsigned>(test._base));
      const auto encoder = codec(scalar_snapshot(test._base, test._size));
      const std::array values{test._value};
      EXPECT_EQ(require_value(encoder.encode(values)), test._golden);
      EXPECT_EQ(require_value(encoder.decode(test._golden)), (std::vector<ScalarValue>{test._value}));
    }
  }

  TEST(BinaryPayloadTest, TreatsCharAndByteAsDistinctRawOctetTypes)
  {
    const auto character = codec(scalar_snapshot(EFieldBase::BASE_CHAR, 1));
    const auto byte = codec(scalar_snapshot(EFieldBase::BASE_BYTE, 1));
    for (const auto bits : {std::uint8_t{0}, std::uint8_t{0x80}, std::uint8_t{0xff}})
    {
      const auto golden = octets({bits});
      const std::array<ScalarValue, 1> characters{std::bit_cast<char>(bits)};
      const std::array<ScalarValue, 1> bytes{bits};
      EXPECT_EQ(require_value(character.encode(characters)), golden);
      EXPECT_EQ(require_value(byte.encode(bytes)), golden);
      EXPECT_EQ(std::bit_cast<std::uint8_t>(std::get<char>(require_value(character.decode(golden))[0])), bits);
      EXPECT_EQ(std::get<std::uint8_t>(require_value(byte.decode(golden))[0]), bits);
      // A value's numeric range does not make it the other declared type.
      expect_error(character.encode(bytes), ErrorCode::InvalidArgument, "payload.values[0]");
      expect_error(byte.encode(characters), ErrorCode::InvalidArgument, "payload.values[0]");
    }
  }

  TEST(BinaryPayloadTest, PreservesIeeeFloatingPointBitsIncludingNanPayloads)
  {
    struct FloatCase
    {
      std::uint32_t _bits;
      std::vector<std::byte> _golden;
    };
    const std::vector<FloatCase> floats{
        {0x80000000u, octets({0, 0, 0, 0x80})},
        {0x7f800000u, octets({0, 0, 0x80, 0x7f})},
        {0xff800000u, octets({0, 0, 0x80, 0xff})},
        {0x7fc12345u, octets({0x45, 0x23, 0xc1, 0x7f})},
        {0x00000001u, octets({1, 0, 0, 0})},
        {0x7f7fffffu, octets({0xff, 0xff, 0x7f, 0x7f})}};
    const auto float_codec = codec(scalar_snapshot(EFieldBase::BASE_FLOAT32, 4));
    for (const auto& test : floats)
    {
      const std::array<ScalarValue, 1> values{std::bit_cast<float>(test._bits)};
      EXPECT_EQ(require_value(float_codec.encode(values)), test._golden);
      const auto decoded = require_value(float_codec.decode(test._golden));
      EXPECT_EQ(std::bit_cast<std::uint32_t>(std::get<float>(decoded[0])), test._bits);
    }
    struct DoubleCase
    {
      std::uint64_t _bits;
      std::vector<std::byte> _golden;
    };
    const std::vector<DoubleCase> doubles{
        {0x8000000000000000ull, octets({0, 0, 0, 0, 0, 0, 0, 0x80})},
        {0x7ff0000000000000ull, octets({0, 0, 0, 0, 0, 0, 0xf0, 0x7f})},
        {0xfff0000000000000ull, octets({0, 0, 0, 0, 0, 0, 0xf0, 0xff})},
        {0x7ff8123456789abcull, octets({0xbc, 0x9a, 0x78, 0x56, 0x34, 0x12, 0xf8, 0x7f})},
        {0x0000000000000001ull, octets({1, 0, 0, 0, 0, 0, 0, 0})},
        {0x7fefffffffffffffull, octets({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xef, 0x7f})}};
    const auto double_codec = codec(scalar_snapshot(EFieldBase::BASE_FLOAT64, 8));
    for (const auto& test : doubles)
    {
      const std::array<ScalarValue, 1> values{std::bit_cast<double>(test._bits)};
      EXPECT_EQ(require_value(double_codec.encode(values)), test._golden);
      const auto decoded = require_value(double_codec.decode(test._golden));
      EXPECT_EQ(std::bit_cast<std::uint64_t>(std::get<double>(decoded[0])), test._bits);
    }
  }

  TEST(BinaryPayloadTest, UsesSchemaOrderAndRepeatedOccurrencesWithoutAlignmentPadding)
  {
    const auto price = field(EFieldBase::BASE_INT16, 2, 0xee000001, "Price");
    const auto quantity = field(EFieldBase::BASE_BYTE, 1, 0xee000002, "Quantity");
    // Catalog order differs from schema order, and Price occurs twice.
    const auto encoder = codec(snapshot({quantity, price}, {price._id, quantity._id, price._id}));
    const std::array<ScalarValue, 3> values{std::int16_t{0x1234}, std::uint8_t{0x7f}, std::int16_t{-2}};
    EXPECT_EQ(encoder.payload_size(), 5u);
    ASSERT_EQ(encoder.fields().size(), 3u);
    EXPECT_EQ(encoder.fields()[0]._id, price._id);
    EXPECT_EQ(encoder.fields()[1]._id, quantity._id);
    EXPECT_EQ(encoder.fields()[2]._id, price._id);
    EXPECT_EQ(require_value(encoder.encode(values)), octets({0x34, 0x12, 0x7f, 0xfe, 0xff}));
  }

  TEST(BinaryPayloadTest, PreservesFieldCountsBeyondSixteenBits)
  {
    const auto byte = field(EFieldBase::BASE_BYTE, 1);
    constexpr std::size_t count = 65536;
    const auto encoder = codec(snapshot({byte}, std::vector<FieldId>(count, byte._id)), count);
    EXPECT_EQ(encoder.fields().size(), count);
    EXPECT_EQ(encoder.payload_size(), count);
    const std::vector<ScalarValue> values(count, std::uint8_t{0xa5});
    const std::vector<std::byte> expected(count, std::byte{0xa5});
    EXPECT_EQ(require_value(encoder.encode(values)), expected);
    EXPECT_EQ(require_value(encoder.decode(expected)), values);
  }

  TEST(BinaryPayloadTest, EmptyControlSchemasNeedNoPayloadCapacity)
  {
    const auto encoder = codec(snapshot({}, {}), 0);
    EXPECT_EQ(encoder.payload_size(), 0u);
    EXPECT_TRUE(encoder.fields().empty());
    EXPECT_TRUE(require_value(encoder.encode({})).empty());
    EXPECT_TRUE(require_value(encoder.decode({})).empty());
    const std::array<ScalarValue, 1> value{std::uint8_t{1}};
    expect_error(encoder.encode(value), ErrorCode::InvalidArgument);
    expect_error(encoder.decode(octets({1})), ErrorCode::InvalidArgument, "payload.size");
  }

  TEST(BinaryPayloadTest, ChecksTheCompleteRepeatedFieldByteBudgetBeforeAllocation)
  {
    const auto price = field();
    const auto definitions = snapshot({price}, {price._id, price._id, price._id});
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 23),
                 ErrorCode::CapacityExceeded, "payload.capacity");
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 0),
                 ErrorCode::CapacityExceeded, "payload.capacity");
    EXPECT_EQ(codec(definitions, 24).payload_size(), 24u);
    // The limit is a bound, not a request to allocate that many bytes.
    EXPECT_EQ(codec(definitions, std::numeric_limits<std::uint64_t>::max()).payload_size(), 24u);
  }

  TEST(BinaryPayloadTest, RequiresAnExactNonzeroSchemaIdentity)
  {
    auto definitions = scalar_snapshot();
    auto version_two = definitions._messages.front();
    version_two._descriptor._schema._version = 2;
    definitions._messages.push_back(version_two);
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, {MessageType::Invalid, 1}, 1024),
                 ErrorCode::InvalidArgument, "message.schema");
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, {sample_schema._type, 0}, 1024),
                 ErrorCode::InvalidArgument, "message.schema");
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, {sample_schema._type, 3}, 1024),
                 ErrorCode::NotFound, "message.schema");
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, {static_cast<MessageType>(43), 1}, 1024),
                 ErrorCode::NotFound, "message.schema");
    definitions._messages.clear();
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 1024),
                 ErrorCode::NotFound, "message.schema");
  }

  // A caller may construct Snapshot values itself, so selected metadata must
  // be checked rather than presumed to have come from a validated live Session.
  TEST(BinaryPayloadTest, RejectsMalformedSelectedSchemasAndAmbiguousFamilies)
  {
    const auto valid = scalar_snapshot();
    for (const auto& bad_name : {std::string{}, std::string{"bad\0name", 8}, std::string(1, static_cast<char>(0xff))})
    {
      auto definitions = valid;
      definitions._messages[0]._descriptor._name = bad_name;
      expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 1024), ErrorCode::InvalidArgument);
    }
    auto duplicate = valid;
    duplicate._messages.push_back(duplicate._messages.front());
    expect_error(BinaryPayloadCodec::from_snapshot(duplicate, sample_schema, 1024), ErrorCode::InvalidArgument);
    auto renamed = valid;
    auto other_name = renamed._messages.front();
    other_name._descriptor._schema._version = 2;
    other_name._descriptor._name = "DifferentName";
    renamed._messages.push_back(other_name);
    expect_error(BinaryPayloadCodec::from_snapshot(renamed, sample_schema, 1024), ErrorCode::InvalidArgument);
    auto retyped = valid;
    auto other_type = retyped._messages.front();
    other_type._descriptor._schema._type = static_cast<MessageType>(43);
    retyped._messages.push_back(other_type);
    expect_error(BinaryPayloadCodec::from_snapshot(retyped, sample_schema, 1024), ErrorCode::InvalidArgument);
    auto bad_reference = valid;
    bad_reference._messages[0]._descriptor._fields[0] = static_cast<FieldId>(0xef000001);
    expect_error(BinaryPayloadCodec::from_snapshot(bad_reference, sample_schema, 1024), ErrorCode::InvalidArgument);
  }

  TEST(BinaryPayloadTest, RejectsMissingAndAmbiguousReferencedFieldDefinitions)
  {
    const auto valid = scalar_snapshot();
    auto missing = valid;
    missing._fields.clear();
    expect_error(BinaryPayloadCodec::from_snapshot(missing, sample_schema, 1024), ErrorCode::NotFound, "message.fields");
    auto duplicate = valid;
    duplicate._fields.push_back(duplicate._fields.front());
    expect_error(BinaryPayloadCodec::from_snapshot(duplicate, sample_schema, 1024), ErrorCode::InvalidArgument);
    auto renamed_duplicate = valid;
    auto renamed = renamed_duplicate._fields.front();
    renamed._descriptor._name = "AnotherName";
    renamed_duplicate._fields.push_back(renamed);
    expect_error(BinaryPayloadCodec::from_snapshot(renamed_duplicate, sample_schema, 1024), ErrorCode::InvalidArgument);
    auto same_name = valid;
    auto alias = same_name._fields.front();
    alias._descriptor._id = static_cast<FieldId>(0xee000002);
    same_name._fields.push_back(alias);
    same_name._messages[0]._descriptor._fields.push_back(alias._descriptor._id);
    expect_error(BinaryPayloadCodec::from_snapshot(same_name, sample_schema, 1024), ErrorCode::InvalidArgument);
  }

  TEST(BinaryPayloadTest, RejectsBadReferencedFieldMetadataAndScalarWidths)
  {
    const auto valid = scalar_snapshot();
    for (const auto size : {0u, 1u, 7u, 9u, std::numeric_limits<std::uint32_t>::max()})
    {
      auto definitions = valid;
      definitions._fields[0]._descriptor._size = size;
      expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 1024), ErrorCode::InvalidArgument);
    }
    for (const auto& bad_name : {std::string{}, std::string{"bad\0name", 8}, std::string(1, static_cast<char>(0xff))})
    {
      auto definitions = valid;
      definitions._fields[0]._descriptor._name = bad_name;
      expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 1024), ErrorCode::InvalidArgument);
    }
    auto bad_doc = valid;
    bad_doc._fields[0]._descriptor._doc = std::string(1, static_cast<char>(0xff));
    expect_error(BinaryPayloadCodec::from_snapshot(bad_doc, sample_schema, 1024), ErrorCode::InvalidArgument);
  }

  TEST(BinaryPayloadTest, DistinguishesRecognizedFutureRepresentationsFromUnknownBases)
  {
    for (const auto base : {EFieldBase::BASE_DATE, EFieldBase::BASE_TIMESTAMP, EFieldBase::BASE_SECS,
                           EFieldBase::BASE_CHARS, EFieldBase::BASE_BYTES, EFieldBase::BASE_SYMBOL, EFieldBase::BASE_STRING})
    {
      SCOPED_TRACE(static_cast<unsigned>(base));
      expect_error(BinaryPayloadCodec::from_snapshot(scalar_snapshot(base, 0), sample_schema, 1024),
                   ErrorCode::UnsupportedPolicy);
    }
    expect_error(BinaryPayloadCodec::from_snapshot(scalar_snapshot(static_cast<EFieldBase>(0xffff), 8), sample_schema, 1024),
                 ErrorCode::InvalidArgument);
  }

  TEST(BinaryPayloadTest, EncodingRequiresExactValueCountAndVariantAlternatives)
  {
    const auto encoder = codec(scalar_snapshot());
    expect_error(encoder.encode({}), ErrorCode::InvalidArgument);
    const std::array<ScalarValue, 2> extra{std::int64_t{1}, std::int64_t{2}};
    expect_error(encoder.encode(extra), ErrorCode::InvalidArgument);
    const std::vector<ScalarValue> wrong_types{
        char{1}, std::uint8_t{1}, std::int16_t{1}, std::uint16_t{1}, std::int32_t{1},
        std::uint32_t{1}, std::uint64_t{1}, 1.0F, 1.0};
    for (const auto& value : wrong_types)
    {
      const std::array values{value};
      expect_error(encoder.encode(values), ErrorCode::InvalidArgument, "payload.values[0]");
    }
    const std::array<ScalarValue, 1> correct{std::int64_t{1}};
    EXPECT_EQ(require_value(encoder.encode(correct)), octets({1, 0, 0, 0, 0, 0, 0, 0}));
  }

  TEST(BinaryPayloadTest, DecodingRejectsBothTruncationAndTrailingBytes)
  {
    const auto encoder = codec(scalar_snapshot());
    for (const auto length : {std::size_t{0}, std::size_t{1}, std::size_t{7}, std::size_t{9}, std::size_t{16}})
    {
      const std::vector<std::byte> bytes(length);
      expect_error(encoder.decode(bytes), ErrorCode::InvalidArgument, "payload.size");
    }
    EXPECT_EQ(require_value(encoder.decode(octets({0, 0, 0, 0, 0, 0, 0, 0}))),
              (std::vector<ScalarValue>{std::int64_t{0}}));
  }

  TEST(BinaryPayloadTest, OwnsResolvedDefinitionsAndMaintainsValidMoveState)
  {
    auto definitions = scalar_snapshot();
    // A codec needs its selected family and referenced Fields, not unrelated
    // data a caller may have put in this process-local catalog value.
    definitions._fields.push_back(FieldSnapshot{field(static_cast<EFieldBase>(0xffff), 0, 0xee000010, "Unrelated"), {}});
    MessageDescriptor unrelated;
    unrelated._schema = {static_cast<MessageType>(99), 0};
    unrelated._name = "Unrelated";
    definitions._messages.push_back(MessageSnapshot{unrelated, {}});
    auto original = codec(definitions);
    definitions._fields[0]._descriptor._name = "ChangedAfterConstruction";
    definitions._fields[0]._descriptor._size = 1;
    definitions._messages[0]._descriptor._fields.clear();
    auto moved = std::move(original);
    const std::array<ScalarValue, 1> values{std::int64_t{5}};
    EXPECT_EQ(moved.fields()[0]._name, "PriceTicks");
    EXPECT_EQ(moved.payload_size(), 8u);
    EXPECT_EQ(require_value(moved.encode(values)), octets({5, 0, 0, 0, 0, 0, 0, 0}));
    expect_error(original.encode(values), ErrorCode::InvalidState, "payload.codec");
    expect_error(original.decode(octets({5, 0, 0, 0, 0, 0, 0, 0})), ErrorCode::InvalidState, "payload.codec");

    const auto byte = field(EFieldBase::BASE_BYTE, 1, 0xee000002, "Byte");
    const auto short_value = field(EFieldBase::BASE_UINT16, 2, 0xee000003, "Short");
    auto alternative = snapshot({byte, short_value}, {short_value._id, byte._id});
    alternative._messages[0]._descriptor._schema._version = 2;
    auto assigned = require_value(BinaryPayloadCodec::from_snapshot(
        alternative, {sample_schema._type, 2}, 3));
    EXPECT_EQ(assigned.payload_size(), 3u);
    // Copy assignment must switch the identity, Field layout, and byte count
    // together, leaving both the copied source and a self-assigned target usable.
    assigned = moved;
    EXPECT_EQ(assigned.schema(), sample_schema);
    EXPECT_EQ(assigned.payload_size(), 8u);
    ASSERT_EQ(assigned.fields().size(), 1u);
    EXPECT_EQ(assigned.fields()[0]._base, EFieldBase::BASE_INT64);
    auto* self = &assigned;
    assigned = *self;
    EXPECT_EQ(require_value(assigned.encode(values)), octets({5, 0, 0, 0, 0, 0, 0, 0}));
    EXPECT_EQ(require_value(moved.encode(values)), octets({5, 0, 0, 0, 0, 0, 0, 0}));
  }

  // Logical Fields carry meaning in addition to an integer storage width.
  // These fixtures remain public owning snapshots. Their bytes are hand-written
  // rather than obtained from the encoder under test.
  TEST(LogicalPayloadTest, EncodesAnIndependentMixedLogicalFixtureWithoutPadding)
  {
    const auto enabled = logical_field(FieldLogicalKind::Boolean, EFieldBase::BASE_BYTE, 1,
                                        0xee000001, "Enabled");
    const auto flags = logical_field(FieldLogicalKind::Bits, EFieldBase::BASE_UINT16, 2,
                                      0xee000002, "Flags");
    const auto side = enum_field(EFieldBase::BASE_INT8, 1,
        {{"Buy", std::int64_t{1}}, {"Sell", std::int64_t{-1}}}, 0xee000003);
    const auto code = logical_field(FieldLogicalKind::FixedAscii, EFieldBase::BASE_CHARS, 4,
                                     0xee000004, "Code");
    const auto offset = field(EFieldBase::BASE_INT8, 1, 0xee000005, "Offset");
    const auto definitions = snapshot({offset, code, side, flags, enabled},
        {enabled._id, flags._id, side._id, code._id, offset._id});
    const auto encoder = codec(definitions, 9);
    const std::vector<PayloadValue> values{
        true, BitFieldValue{0xa501}, EnumValue{std::int8_t{-1}},
        FixedAsciiValue{std::string{"AB\0 ", 4}}, std::numeric_limits<std::int8_t>::min()};
    const auto golden = octets({1, 1, 0xa5, 0xff, 'A', 'B', 0, ' ', 0x80});
    EXPECT_EQ(encoder.payload_size(), 9u);
    EXPECT_EQ(require_value(encoder.encode(values)), golden);
    EXPECT_EQ(require_value(encoder.decode(golden)), values);
    EXPECT_EQ(encoder.fields()[2]._logical._enumerators.front()._name, "Sell");
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 8),
                 ErrorCode::CapacityExceeded, "payload.capacity");
  }

  TEST(LogicalPayloadTest, BooleanAndOrdinaryByteRemainDistinctEvenWhenTheirNamesSuggestMeaning)
  {
    const auto boolean = logical_field(FieldLogicalKind::Boolean, EFieldBase::BASE_BYTE, 1);
    const auto encoder = codec(one_field_snapshot(boolean));
    EXPECT_EQ(require_value(encoder.encode({false})), octets({0}));
    EXPECT_EQ(require_value(encoder.encode({true})), octets({1}));
    EXPECT_EQ(require_value(encoder.decode(octets({0}))), (std::vector<PayloadValue>{false}));
    EXPECT_EQ(require_value(encoder.decode(octets({1}))), (std::vector<PayloadValue>{true}));
    for (const auto raw : {std::uint8_t{0}, std::uint8_t{1}, std::uint8_t{2}})
    {
      expect_error(encoder.encode({raw}), ErrorCode::InvalidArgument, "payload.values[0]");
    }
    for (const auto raw : {2u, 0x80u, 0xffu})
    {
      expect_error(encoder.decode(octets({raw})), ErrorCode::InvalidArgument, "payload.values[0]");
    }
    const auto ordinary = codec(one_field_snapshot(field(EFieldBase::BASE_BYTE, 1,
        0xee000001, "TradingEnabled")));
    EXPECT_EQ(require_value(ordinary.encode({std::uint8_t{0xff}})), octets({0xff}));
    expect_error(ordinary.encode({true}), ErrorCode::InvalidArgument);
  }

  TEST(LogicalPayloadTest, BitFieldsUseEachDeclaredWidthAndRejectValuesOutsideIt)
  {
    struct BitCase
    {
      EFieldBase _base;
      std::uint32_t _size;
      std::uint64_t _value;
      std::vector<std::byte> _golden;
    };
    const std::vector<BitCase> cases{
        {EFieldBase::BASE_BYTE, 1, 0x80, octets({0x80})},
        {EFieldBase::BASE_UINT16, 2, 0x8001, octets({1, 0x80})},
        {EFieldBase::BASE_UINT32, 4, 0x80000001, octets({1, 0, 0, 0x80})},
        {EFieldBase::BASE_UINT64, 8, 0x8000000000000001ull, octets({1, 0, 0, 0, 0, 0, 0, 0x80})}};
    for (const auto& test : cases)
    {
      SCOPED_TRACE(test._size);
      const auto encoder = codec(one_field_snapshot(logical_field(FieldLogicalKind::Bits, test._base, test._size)));
      EXPECT_EQ(require_value(encoder.encode({BitFieldValue{test._value}})), test._golden);
      EXPECT_EQ(require_value(encoder.decode(test._golden)),
                (std::vector<PayloadValue>{BitFieldValue{test._value}}));
      expect_error(encoder.encode({std::uint64_t{test._value}}), ErrorCode::InvalidArgument);
      if (test._size < 8)
      {
        expect_error(encoder.encode({BitFieldValue{std::uint64_t{1} << (test._size * 8)}}),
                     ErrorCode::InvalidArgument);
      }
      else
      {
        EXPECT_EQ(require_value(encoder.encode({BitFieldValue{std::numeric_limits<std::uint64_t>::max()}})),
                  octets({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}));
      }
    }
  }

  // These cases compile public, exact FixedBinary schemas, then compare
  // typed values with independent bytes and exercise admission validation.
  TEST(AdvancedScalarPayloadTest, WideBitsKeepTheirWidthAndByteOrder)
  {
    const auto narrow = codec(one_field_snapshot(logical_field(FieldLogicalKind::Bits, EFieldBase::BASE_BYTES, 16)));
    const auto wide = codec(one_field_snapshot(logical_field(FieldLogicalKind::Bits, EFieldBase::BASE_BYTES, 32)));
    BitField128Value bits128;
    bits128._bytes.front() = std::byte{1};
    bits128._bytes.back() = std::byte{0x80};
    BitField256Value bits256;
    bits256._bytes.front() = std::byte{2};
    bits256._bytes[16] = std::byte{0xa5};
    bits256._bytes.back() = std::byte{0x80};
    const auto golden128 = octets({1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80});
    const auto golden256 = octets({2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                   0xa5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x80});
    EXPECT_EQ(require_value(narrow.encode({bits128})), golden128);
    EXPECT_EQ(require_value(wide.encode({bits256})), golden256);
    EXPECT_EQ(require_value(narrow.decode(golden128)), (std::vector<PayloadValue>{bits128}));
    EXPECT_EQ(require_value(wide.decode(golden256)), (std::vector<PayloadValue>{bits256}));
    require_value(narrow.validate(golden128));
    require_value(wide.validate(golden256));
    expect_error(narrow.encode({bits256}), ErrorCode::InvalidArgument);
    expect_error(wide.encode({bits128}), ErrorCode::InvalidArgument);
    expect_error(wide.encode({BitFieldValue{1}}), ErrorCode::InvalidArgument);
    expect_error(wide.validate(golden128), ErrorCode::InvalidArgument, "payload.size");
  }

  TEST(AdvancedScalarPayloadTest, GregorianDateShapesPreserveOnlyDeclaredComponents)
  {
    using namespace std::chrono;
    struct DateCase
    {
      DateShape _shape;
      DateValue _value;
      DateValue _invalidValue;
      std::vector<std::byte> _golden;
      std::vector<std::byte> _invalidBytes;
    };
    const std::array cases{
        DateCase{DateShape::CalendarDate, DateValue{year{0} / February / 29}, DateValue{year{1900} / February / 29},
                 octets({0, 0, 2, 29}), octets({0x6c, 0x07, 2, 29})},
        DateCase{DateShape::YearMonth, DateValue{year{-1} / December}, DateValue{year{2024} / month{0}},
                 octets({0xff, 0xff, 12}), octets({0xe8, 0x07, 0})},
        DateCase{DateShape::Year, DateValue{year{-32767}}, DateValue{January / 1},
                 octets({1, 0x80}), octets({0, 0x80})},
        DateCase{DateShape::MonthDay, DateValue{February / 29}, DateValue{June / 31},
                 octets({2, 29}), octets({6, 31})}};
    for (const auto& test : cases)
    {
      SCOPED_TRACE(static_cast<unsigned>(test._shape));
      auto date = logical_field(FieldLogicalKind::Date, EFieldBase::BASE_DATE,
          static_cast<std::uint32_t>(test._golden.size()));
      date._logical._dateShape = test._shape;
      const auto encoder = codec(one_field_snapshot(date));
      EXPECT_EQ(require_value(encoder.encode({test._value})), test._golden);
      EXPECT_EQ(require_value(encoder.decode(test._golden)), (std::vector<PayloadValue>{test._value}));
      require_value(encoder.validate(test._golden));
      expect_error(encoder.encode({test._invalidValue}), ErrorCode::InvalidArgument, "payload.values[0]");
      expect_error(encoder.validate(test._invalidBytes), ErrorCode::InvalidArgument, "payload.values[0]");
      expect_error(encoder.decode(test._invalidBytes), ErrorCode::InvalidArgument, "payload.values[0]");
    }
    const auto calendar = codec(one_field_snapshot(logical_field(FieldLogicalKind::Date, EFieldBase::BASE_DATE, 4)));
    expect_error(calendar.encode({DateValue{year{2024} / February}}), ErrorCode::InvalidArgument);
    expect_error(calendar.encode({std::int32_t{20240229}}), ErrorCode::InvalidArgument);
  }

  TEST(AdvancedScalarPayloadTest, TimeUsesNanosecondsAndAnExplicitRecordedOffset)
  {
    using namespace std::chrono;
    auto clock = logical_field(FieldLogicalKind::Time, EFieldBase::BASE_TIME, 12);
    clock._logical._zone = ZoneRepresentation::RecordedOffset;
    clock._logical._clockNotation = ClockNotation::TwelveHour;
    const auto encoder = codec(one_field_snapshot(clock));
    const TimeValue lastOfDay{days{1} - nanoseconds{1}, seconds{-86399}};
    const auto lastGolden = octets({0xff, 0xff, 0x4e, 0x91, 0x94, 0x4e, 0, 0, 0x81, 0xae, 0xfe, 0xff});
    EXPECT_EQ(require_value(encoder.encode({lastOfDay})), lastGolden);
    EXPECT_EQ(require_value(encoder.decode(lastGolden)), (std::vector<PayloadValue>{lastOfDay}));
    require_value(encoder.validate(lastGolden));
    const TimeValue midnight{nanoseconds{0}, seconds{86399}};
    const auto midnightGolden = octets({0, 0, 0, 0, 0, 0, 0, 0, 0x7f, 0x51, 1, 0});
    EXPECT_EQ(require_value(encoder.encode({midnight})), midnightGolden);
    EXPECT_EQ(require_value(encoder.decode(midnightGolden)), (std::vector<PayloadValue>{midnight}));
    for (const auto invalid : {TimeValue{nanoseconds{-1}, {}}, TimeValue{days{1}, {}},
                               TimeValue{nanoseconds{0}, seconds{-86400}}, TimeValue{nanoseconds{0}, seconds{86400}}})
    {
      expect_error(encoder.encode({invalid}), ErrorCode::InvalidArgument);
    }
    for (const auto& invalid : {octets({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0}),
                                octets({0, 0, 0x4f, 0x91, 0x94, 0x4e, 0, 0, 0, 0, 0, 0}),
                                octets({0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0xae, 0xfe, 0xff}),
                                octets({0, 0, 0, 0, 0, 0, 0, 0, 0x80, 0x51, 1, 0})})
    {
      expect_error(encoder.validate(invalid), ErrorCode::InvalidArgument, "payload.values[0]");
      expect_error(encoder.decode(invalid), ErrorCode::InvalidArgument, "payload.values[0]");
    }

    // Clock notation changes presentation metadata, while UTC omits the offset word.
    clock._size = 8;
    clock._logical._zone = ZoneRepresentation::Utc;
    const auto utc = codec(one_field_snapshot(clock));
    const auto utcGolden = octets({0xff, 0xff, 0x4e, 0x91, 0x94, 0x4e, 0, 0});
    EXPECT_EQ(require_value(utc.encode({TimeValue{lastOfDay._sinceMidnight, {}}})), utcGolden);
    expect_error(utc.encode({lastOfDay}), ErrorCode::InvalidArgument);
  }

  TEST(AdvancedScalarPayloadTest, CivilDateTimeAndUtcTimestampStayDistinct)
  {
    using namespace std::chrono;
    auto civil = logical_field(FieldLogicalKind::DateTime, EFieldBase::BASE_DATE, 16);
    civil._logical._zone = ZoneRepresentation::RecordedOffset;
    auto instant = logical_field(FieldLogicalKind::Timestamp, EFieldBase::BASE_TIMESTAMP, 12,
                                 0xee000002, "UtcInstant");
    instant._logical._zone = ZoneRepresentation::RecordedOffset;
    const auto encoder = codec(snapshot({civil, instant}, {civil._id, instant._id}));
    const DateTimeValue dateTime{year{2024} / February / 29, {nanoseconds{1}, seconds{-1}}};
    const TimestampValue timestamp{UtcTimestamp{nanoseconds::min()}, seconds{1}};
    const std::vector<PayloadValue> values{dateTime, timestamp};
    const auto golden = octets({0xe8, 0x07, 2, 29, 1, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 0xff, 0xff,
                                0, 0, 0, 0, 0, 0, 0, 0x80, 1, 0, 0, 0});
    EXPECT_EQ(require_value(encoder.encode(values)), golden);
    EXPECT_EQ(require_value(encoder.decode(golden)), values);
    require_value(encoder.validate(golden));
    auto invalidDate = golden;
    invalidDate[3] = std::byte{30};
    expect_error(encoder.validate(invalidDate), ErrorCode::InvalidArgument, "payload.values[0]");
    auto invalidOffset = golden;
    invalidOffset.back() = std::byte{0x80};
    expect_error(encoder.validate(invalidOffset), ErrorCode::InvalidArgument, "payload.values[1]");
    expect_error(encoder.decode(invalidOffset), ErrorCode::InvalidArgument, "payload.values[1]");

    const std::vector<PayloadValue> wrongOrder{timestamp, dateTime};
    expect_error(encoder.encode(wrongOrder), ErrorCode::InvalidArgument, "payload.values[0]");
    // A bad offset in a later value leaves all caller-owned bytes unchanged.
    const std::vector<PayloadValue> invalidLate{dateTime, TimestampValue{timestamp._utc, days{1}}};
    std::vector<std::byte> output(28, std::byte{0x5a});
    expect_error(encoder.encode_into(invalidLate, output), ErrorCode::InvalidArgument, "payload.values[1]");
    EXPECT_EQ(output, std::vector<std::byte>(28, std::byte{0x5a}));

    civil._size = 12;
    civil._logical._zone = ZoneRepresentation::Utc;
    instant._size = 8;
    instant._logical._zone = ZoneRepresentation::Utc;
    const auto utc = codec(snapshot({civil, instant}, {civil._id, instant._id}));
    const std::vector<PayloadValue> utcValues{DateTimeValue{dateTime._date, {nanoseconds{1}, {}}},
                                              TimestampValue{UtcTimestamp{nanoseconds::max()}, {}}};
    const auto utcGolden = octets({0xe8, 0x07, 2, 29, 1, 0, 0, 0, 0, 0, 0, 0,
                                   0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x7f});
    EXPECT_EQ(require_value(utc.encode(utcValues)), utcGolden);
    EXPECT_EQ(require_value(utc.decode(utcGolden)), utcValues);
    expect_error(utc.encode({std::get<DateTimeValue>(utcValues[0]), timestamp}), ErrorCode::InvalidArgument,
                 "payload.values[1]");
  }

  TEST(AdvancedScalarPayloadTest, DurationsPreserveSignedCountsAndTheExactDeclaredUnit)
  {
    const std::array cases{
        std::pair{EFieldBase::BASE_YEARS, DurationUnit::Years},
        std::pair{EFieldBase::BASE_MONTHS, DurationUnit::Months},
        std::pair{EFieldBase::BASE_DAYS, DurationUnit::Days},
        std::pair{EFieldBase::BASE_HOURS, DurationUnit::Hours},
        std::pair{EFieldBase::BASE_MINS, DurationUnit::Minutes},
        std::pair{EFieldBase::BASE_SECS, DurationUnit::Seconds},
        std::pair{EFieldBase::BASE_MILLISECS, DurationUnit::Milliseconds},
        std::pair{EFieldBase::BASE_MICROSECS, DurationUnit::Microseconds},
        std::pair{EFieldBase::BASE_NANOSECS, DurationUnit::Nanoseconds}};
    const auto golden = octets({0, 0, 0, 0, 0, 0, 0, 0x80});
    for (const auto& [base, unit] : cases)
    {
      SCOPED_TRACE(static_cast<unsigned>(unit));
      const DurationValue duration{std::numeric_limits<std::int64_t>::min(), unit};
      const auto encoder = codec(one_field_snapshot(logical_field(FieldLogicalKind::Duration, base, 8)));
      EXPECT_EQ(require_value(encoder.encode({duration})), golden);
      EXPECT_EQ(require_value(encoder.decode(golden)), (std::vector<PayloadValue>{duration}));
      require_value(encoder.validate(golden));
      expect_error(encoder.encode({duration._count}), ErrorCode::InvalidArgument);
    }
    const auto months = codec(one_field_snapshot(logical_field(FieldLogicalKind::Duration, EFieldBase::BASE_MONTHS, 8)));
    expect_error(months.encode({DurationValue{1, DurationUnit::Years}}), ErrorCode::InvalidArgument);
  }

  TEST(AdvancedScalarPayloadTest, SequenceAndGuidAreApplicationValuesWithDistinctTypes)
  {
    const auto sequence = logical_field(FieldLogicalKind::Sequence, EFieldBase::BASE_UINT64, 8);
    const auto identifier = logical_field(FieldLogicalKind::Guid, EFieldBase::BASE_BYTES, 16,
                                          0xee000002, "Identifier");
    const auto encoder = codec(snapshot({sequence, identifier}, {sequence._id, identifier._id}));
    const SequenceValue number{0xf102030405060708ull};
    const GuidValue guid{{std::byte{0x00}, std::byte{0x11}, std::byte{0x22}, std::byte{0x33},
                          std::byte{0x44}, std::byte{0x55}, std::byte{0x66}, std::byte{0x77},
                          std::byte{0x88}, std::byte{0x99}, std::byte{0xaa}, std::byte{0xbb},
                          std::byte{0xcc}, std::byte{0xdd}, std::byte{0xee}, std::byte{0xff}}};
    const auto golden = octets({8, 7, 6, 5, 4, 3, 2, 0xf1,
                                0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff});
    EXPECT_EQ(require_value(encoder.encode({number, guid})), golden);
    EXPECT_EQ(require_value(encoder.decode(golden)), (std::vector<PayloadValue>{number, guid}));
    require_value(encoder.validate(golden));
    // Zero and max are legal application values, even when transport uses different sentinels.
    require_value(encoder.encode({SequenceValue{0}, GuidValue{}}));
    require_value(encoder.encode({SequenceValue{std::numeric_limits<std::uint64_t>::max()}, guid}));
    expect_error(encoder.encode({number._value, guid}), ErrorCode::InvalidArgument, "payload.values[0]");
    expect_error(encoder.encode({number, BitField128Value{guid._bytes}}), ErrorCode::InvalidArgument, "payload.values[1]");
  }

  TEST(LogicalPayloadTest, SignedEightBitScalarsHaveIndependentTwosComplementBytes)
  {
    const auto encoder = codec(scalar_snapshot(EFieldBase::BASE_INT8, 1));
    const std::array<std::int8_t, 4> values{
        std::numeric_limits<std::int8_t>::min(), std::int8_t{-1}, std::int8_t{0},
        std::numeric_limits<std::int8_t>::max()};
    const std::array<unsigned, 4> bytes{0x80, 0xff, 0, 0x7f};
    for (std::size_t index = 0; index < values.size(); ++index)
    {
      EXPECT_EQ(require_value(encoder.encode({values[index]})), octets({bytes[index]}));
      EXPECT_EQ(require_value(encoder.decode(octets({bytes[index]}))),
                (std::vector<PayloadValue>{values[index]}));
    }
    expect_error(encoder.encode({std::uint8_t{1}}), ErrorCode::InvalidArgument);
    expect_error(encoder.encode({char{1}}), ErrorCode::InvalidArgument);
    expect_error(encoder.encode({std::int16_t{1}}), ErrorCode::InvalidArgument);
  }

  TEST(LogicalPayloadTest, EnumStoragePreservesEveryIntegerWidthAndItsExactVariant)
  {
    struct EnumCase
    {
      EFieldBase _base;
      std::uint32_t _size;
      IntegerValue _value;
      EnumerationNumber _metadata;
      std::vector<std::byte> _golden;
    };
    const std::vector<EnumCase> cases{
        {EFieldBase::BASE_INT8, 1, std::int8_t{-128}, std::int64_t{-128}, octets({0x80})},
        {EFieldBase::BASE_BYTE, 1, std::uint8_t{255}, std::uint64_t{255}, octets({0xff})},
        {EFieldBase::BASE_INT16, 2, std::int16_t{-32768}, std::int64_t{-32768}, octets({0, 0x80})},
        {EFieldBase::BASE_UINT16, 2, std::uint16_t{65535}, std::uint64_t{65535}, octets({0xff, 0xff})},
        {EFieldBase::BASE_INT32, 4, std::numeric_limits<std::int32_t>::min(),
         std::int64_t{-2147483648ll}, octets({0, 0, 0, 0x80})},
        {EFieldBase::BASE_UINT32, 4, std::uint32_t{0x80000000u},
         std::uint64_t{0x80000000u}, octets({0, 0, 0, 0x80})},
        {EFieldBase::BASE_INT64, 8, std::numeric_limits<std::int64_t>::min(),
         std::numeric_limits<std::int64_t>::min(), octets({0, 0, 0, 0, 0, 0, 0, 0x80})},
        {EFieldBase::BASE_UINT64, 8, std::numeric_limits<std::uint64_t>::max(),
         std::numeric_limits<std::uint64_t>::max(), octets({0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff})}};
    for (const auto& test : cases)
    {
      SCOPED_TRACE(static_cast<unsigned>(test._base));
      const auto encoder = codec(one_field_snapshot(enum_field(test._base, test._size, {{"Boundary", test._metadata}})));
      const std::vector<PayloadValue> values{EnumValue{test._value}};
      EXPECT_EQ(require_value(encoder.encode(values)), test._golden);
      EXPECT_EQ(require_value(encoder.decode(test._golden)), values);
    }
  }

  TEST(LogicalPayloadTest, ClosedEnumsRejectUnnamedValuesAndWrongUnderlyingTypes)
  {
    const auto encoder = codec(one_field_snapshot(enum_field(EFieldBase::BASE_BYTE, 1,
        {{"Sell", std::uint64_t{2}}, {"Buy", std::uint64_t{1}}})));
    EXPECT_EQ(require_value(encoder.encode({EnumValue{std::uint8_t{1}}})), octets({1}));
    expect_error(encoder.encode({std::uint8_t{1}}), ErrorCode::InvalidArgument);
    expect_error(encoder.encode({EnumValue{std::uint16_t{1}}}), ErrorCode::InvalidArgument);
    expect_error(encoder.encode({EnumValue{std::int8_t{1}}}), ErrorCode::InvalidArgument);
    expect_error(encoder.encode({EnumValue{std::uint8_t{3}}}), ErrorCode::InvalidArgument);
    for (const auto unknown : {0u, 3u, 0xffu})
    {
      expect_error(encoder.decode(octets({unknown})), ErrorCode::InvalidArgument, "payload.values[0]");
    }
    ASSERT_EQ(encoder.fields()[0]._logical._enumerators.size(), 2u);
    EXPECT_EQ(encoder.fields()[0]._logical._enumerators[0]._name, "Buy");
    EXPECT_EQ(encoder.fields()[0]._logical._enumerators[1]._name, "Sell");
  }

  TEST(LogicalPayloadTest, FixedAsciiPreservesControlBytesAndCallerPaddingWithoutCoercion)
  {
    const auto encoder = codec(one_field_snapshot(logical_field(FieldLogicalKind::FixedAscii,
        EFieldBase::BASE_CHARS, 4)));
    const FixedAsciiValue text{std::string{'A', '\n', '\0', '\x7f'}};
    const auto golden = octets({'A', 10, 0, 0x7f});
    EXPECT_EQ(require_value(encoder.encode({text})), golden);
    EXPECT_EQ(require_value(encoder.decode(golden)), (std::vector<PayloadValue>{text}));
    EXPECT_EQ(require_value(encoder.encode({FixedAsciiValue{"AB  "}})), octets({'A', 'B', ' ', ' '}));
    for (const auto& invalid : {std::string{}, std::string{"AB"}, std::string{"ABCDE"},
                                std::string{'A', 'B', '\0', static_cast<char>(0x80)},
                                std::string{"\xc3\xa9" "AB", 4}})
    {
      expect_error(encoder.encode({FixedAsciiValue{invalid}}), ErrorCode::InvalidArgument);
    }
    expect_error(encoder.decode(octets({'A', 'B', 0x80, 0})), ErrorCode::InvalidArgument);
    expect_error(encoder.decode(octets({0xc3, 0xa9, 'A', 'B'})), ErrorCode::InvalidArgument);
    expect_error(encoder.encode({char{'A'}}), ErrorCode::InvalidArgument);
  }

  TEST(LogicalPayloadTest, BoundedConstructionLeavesCallerBytesUnchangedOnEveryInputFailure)
  {
    const auto enabled = logical_field(FieldLogicalKind::Boolean, EFieldBase::BASE_BYTE, 1,
        0xee000001, "Enabled");
    const auto code = logical_field(FieldLogicalKind::FixedAscii, EFieldBase::BASE_CHARS, 2,
        0xee000002, "Code");
    const auto encoder = codec(snapshot({enabled, code}, {enabled._id, code._id}), 3);
    std::array<std::byte, 3> output{std::byte{0xa5}, std::byte{0xa5}, std::byte{0xa5}};
    const auto original = output;
    const std::array<PayloadValue, 2> invalid_late{true, FixedAsciiValue{"A"}};
    expect_error(encoder.encode_into(invalid_late, output), ErrorCode::InvalidArgument);
    EXPECT_EQ(output, original);
    const std::array<PayloadValue, 2> invalid_early{std::uint8_t{1}, FixedAsciiValue{"AB"}};
    expect_error(encoder.encode_into(invalid_early, output), ErrorCode::InvalidArgument);
    EXPECT_EQ(output, original);
    const std::array<PayloadValue, 2> correct{true, FixedAsciiValue{"AB"}};
    expect_error(encoder.encode_into(correct, std::span<std::byte>{output}.first(2)),
                 ErrorCode::InvalidArgument, "payload.output_size");
    EXPECT_EQ(output, original);
    require_value(encoder.encode_into(correct, output));
    EXPECT_EQ((std::vector<std::byte>{output.begin(), output.end()}), octets({1, 'A', 'B'}));
    // Initializer-list construction also validates the complete declared bound.
    EXPECT_EQ(require_value(encoder.encode({false, FixedAsciiValue{"CD"}})), octets({0, 'C', 'D'}));
    const auto empty = codec(snapshot({}, {}), 0);
    require_value(empty.encode_into({}, {}));
  }

  TEST(LogicalPayloadTest, CallerOutputMayOverlapAnInputValue)
  {
    const auto bits = logical_field(FieldLogicalKind::Bits, EFieldBase::BASE_UINT16, 2);
    const auto encoder = codec(snapshot({bits}, {bits._id, bits._id}));
    std::array<PayloadValue, 2> values{BitFieldValue{0x3456}, BitFieldValue{0xabcd}};
    auto& backing = std::get<BitFieldValue>(values[1])._value;
    const auto output = std::as_writable_bytes(std::span{&backing, 1}).first(4);
    // A write of the first field can overlap the second field's input bytes.
    // Both values must be read before the result is copied into caller storage.
    require_value(encoder.encode_into(values, output));
    const auto golden = octets({0x56, 0x34, 0xcd, 0xab});
    EXPECT_TRUE(std::ranges::equal(output, golden));

    values[0] = std::uint16_t{0};
    expect_error(encoder.encode_into(values, output.first(3)), ErrorCode::InvalidArgument, "payload.output_size");
    expect_error(encoder.encode_into(values, output), ErrorCode::InvalidArgument, "payload.values[0]");
    EXPECT_TRUE(std::ranges::equal(output, golden));
  }

  TEST(LogicalPayloadTest, CallerOutputMayReuseTheOwnedAsciiBytes)
  {
    for (const auto size : {128u, 129u})
    {
      const auto ascii = logical_field(FieldLogicalKind::FixedAscii, EFieldBase::BASE_CHARS, size);
      const auto encoder = codec(one_field_snapshot(ascii));
      const std::string expected = "A" + std::string(size - 2, 'B') + '\0';
      std::array<PayloadValue, 1> values{FixedAsciiValue{expected}};
      auto& text = std::get<FixedAsciiValue>(values[0])._text;
      auto output = std::as_writable_bytes(std::span{text.data(), text.size()});
      // Include both sides of the staging boundary and a significant NUL byte.
      require_value(encoder.encode_into(values, output));
      EXPECT_EQ(text, expected);
    }
  }

  TEST(LogicalPayloadTest, RepeatedLogicalFieldsKeepOrderAndExactByteBudgets)
  {
    const auto value = logical_field(FieldLogicalKind::Boolean, EFieldBase::BASE_BYTE, 1);
    const auto definitions = snapshot({value}, {value._id, value._id, value._id});
    const auto encoder = codec(definitions, 3);
    EXPECT_EQ(require_value(encoder.encode({true, false, true})), octets({1, 0, 1}));
    EXPECT_EQ(require_value(encoder.decode(octets({1, 0, 1}))),
              (std::vector<PayloadValue>{true, false, true}));
    expect_error(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 2), ErrorCode::CapacityExceeded);
    auto huge_ascii = logical_field(FieldLogicalKind::FixedAscii, EFieldBase::BASE_CHARS,
        std::numeric_limits<std::uint32_t>::max());
    expect_error(BinaryPayloadCodec::from_snapshot(one_field_snapshot(huge_ascii), sample_schema, 16),
                 ErrorCode::CapacityExceeded, "payload.capacity");
  }

  TEST(LogicalPayloadTest, SnapshotCompilationRejectsInvalidLogicalDefinitions)
  {
    std::vector<FieldDescriptor> invalid{
        logical_field(FieldLogicalKind::Boolean, EFieldBase::BASE_BYTE, 2),
        logical_field(FieldLogicalKind::Bits, EFieldBase::BASE_UINT32, 3),
        logical_field(FieldLogicalKind::Bits, EFieldBase::BASE_INT16, 2),
        logical_field(FieldLogicalKind::FixedAscii, EFieldBase::BASE_CHARS, 0),
        logical_field(static_cast<FieldLogicalKind>(0xffff), EFieldBase::BASE_BYTE, 1),
        enum_field(EFieldBase::BASE_BYTE, 1, {}),
        enum_field(EFieldBase::BASE_BYTE, 1, {{"Buy", std::uint64_t{1}}, {"Alias", std::uint64_t{1}}}),
        enum_field(EFieldBase::BASE_BYTE, 1, {{"Buy", std::uint64_t{1}}, {"Buy", std::uint64_t{2}}}),
        enum_field(EFieldBase::BASE_BYTE, 1, {{"Negative", std::int64_t{-1}}})};
    for (const auto& descriptor : invalid)
    {
      expect_error(BinaryPayloadCodec::from_snapshot(one_field_snapshot(descriptor), sample_schema, 1024),
                   ErrorCode::InvalidArgument);
    }
  }

  TEST(LogicalPayloadTest, CompiledEnumMetadataOwnsItsLabelsAcrossCopiesAndMoves)
  {
    auto definitions = one_field_snapshot(enum_field(EFieldBase::BASE_INT16, 2,
        {{"Positive", std::int64_t{5}}, {"Negative", std::int64_t{-2}}}));
    auto original = codec(definitions);
    definitions._fields[0]._descriptor._logical._enumerators.clear();
    auto copy = original;
    auto moved = std::move(original);
    EXPECT_EQ(copy.fields()[0]._logical._enumerators.front()._name, "Negative");
    EXPECT_EQ(moved.fields()[0]._logical._enumerators.back()._name, "Positive");
    EXPECT_EQ(require_value(copy.encode({EnumValue{std::int16_t{-2}}})), octets({0xfe, 0xff}));
    EXPECT_EQ(require_value(moved.decode(octets({5, 0}))),
              (std::vector<PayloadValue>{EnumValue{std::int16_t{5}}}));
    std::array<std::byte, 2> output{std::byte{0xa5}, std::byte{0xa5}};
    const auto before = output;
    const std::array<PayloadValue, 1> values{EnumValue{std::int16_t{5}}};
    expect_error(original.encode_into(values, output), ErrorCode::InvalidState, "payload.codec");
    EXPECT_EQ(output, before);
  }

  TEST(CompoundPayloadTest, PackedNestedValuesPreserveIndependentGoldenAndCodecOwnership)
  {
    const auto enabled = logical_field(FieldLogicalKind::Boolean, EFieldBase::BASE_BYTE, 1,
                                        0xee000001, "Enabled");
    const auto word = field(EFieldBase::BASE_UINT16, 2, 0xee000002, "Word");
    const auto array = compound_field(FieldLogicalKind::Array, 4, 0xee000003, "Words", {word._id}, 2);
    const auto tuple = compound_field(FieldLogicalKind::Tuple, 5, 0xee000004, "Quote", {enabled._id, array._id});
    const auto group = compound_field(FieldLogicalKind::RepeatingGroup, 14, 0xee000005, "Quotes", {tuple._id}, 2);

    // Snapshots own definitions and may present them in any order. The codec
    // resolves shared array/tuple definitions once and does not borrow them.
    auto definitions = snapshot({group, tuple, enabled, word, array}, {tuple._id, group._id, enabled._id});
    auto compiled = codec(definitions, 20);
    auto retained = compiled;
    auto moved = std::move(compiled);
    definitions = {};
    EXPECT_EQ(retained.payload_size(), 20u);
    ASSERT_EQ(retained.fields().size(), 3u);
    EXPECT_EQ(retained.fields()[1]._id, group._id);

    const TupleValue standalone{{true, ArrayValue{{std::uint16_t{0xa1b2}, std::uint16_t{0xc3d4}}}}};
    const TupleValue entry{{false, ArrayValue{{std::uint16_t{0x0123}, std::uint16_t{0x4567}}}}};
    const std::vector<PayloadValue> values{standalone, GroupValue{{TupleValue{{entry}}}}, true};
    const auto golden = octets({1, 0xb2, 0xa1, 0xd4, 0xc3,
                                1, 0, 0, 0, 0, 0x23, 0x01, 0x67, 0x45, 0, 0, 0, 0, 0,
                                1});
    EXPECT_EQ(require_value(moved.encode(values)), golden);
    EXPECT_EQ(require_value(retained.decode(golden)), values);
    require_value(retained.validate(golden));
    auto caller = golden;
    std::ranges::fill(caller, std::byte{0x7f});
    require_value(retained.encode_into(values, caller));
    EXPECT_EQ(caller, golden);
    expect_error(compiled.decode(golden), ErrorCode::InvalidState);
  }

  TEST(CompoundPayloadTest, GroupSlotsValidateActiveValuesAndCanonicalUnusedBytes)
  {
    const auto side = enum_field(EFieldBase::BASE_BYTE, 1,
        {{"Buy", std::uint64_t{1}}, {"Sell", std::uint64_t{2}}}, 0xee000001, "Side");
    const auto group = compound_field(FieldLogicalKind::RepeatingGroup, 6, 0xee000002, "Orders", {side._id}, 2);
    const auto array = compound_field(FieldLogicalKind::Array, 12, 0xee000003, "Books", {group._id}, 2);
    const auto compiled = codec(snapshot({side, group, array}, {array._id}), 12);
    const GroupValue full{{TupleValue{{EnumValue{std::uint8_t{2}}}}, TupleValue{{EnumValue{std::uint8_t{1}}}}}};
    const ArrayValue both{{GroupValue{}, full}};
    // The empty group has no active enum values. Its reserved zero slots are
    // valid even though zero is not a declared application enum number.
    const auto golden = octets({0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 2, 1});
    EXPECT_EQ(require_value(compiled.encode({both})), golden);
    EXPECT_EQ(require_value(compiled.decode(golden)), (std::vector<PayloadValue>{both}));
    require_value(compiled.validate(golden));

    auto malformed = golden;
    malformed[9] = std::byte{1}; // Count is decoded little endian and checked before walking a row.
    expect_error(compiled.validate(malformed), ErrorCode::InvalidArgument, "payload.values[0]");
    expect_error(compiled.decode(malformed), ErrorCode::InvalidArgument, "payload.values[0]");
    malformed = golden;
    malformed[4] = std::byte{1}; // An inactive slot must be all zero, even if its byte is otherwise legal.
    expect_error(compiled.validate(malformed), ErrorCode::InvalidArgument);
    expect_error(compiled.decode(malformed), ErrorCode::InvalidArgument);
    malformed = golden;
    malformed[11] = std::byte{}; // An active slot still obeys its child Field's validation.
    expect_error(compiled.validate(malformed), ErrorCode::InvalidArgument);
    expect_error(compiled.decode(malformed), ErrorCode::InvalidArgument);
    expect_error(compiled.validate(std::span{golden}.first(11)), ErrorCode::InvalidArgument, "payload.size");
    malformed = golden;
    malformed.push_back(std::byte{});
    expect_error(compiled.decode(malformed), ErrorCode::InvalidArgument, "payload.size");
  }

  TEST(CompoundPayloadTest, NestedTypedFailuresLeaveCallerBytesAsTheyWere)
  {
    const auto leaf = field(EFieldBase::BASE_UINT16, 2, 0xee000001, "Leaf");
    const auto array = compound_field(FieldLogicalKind::Array, 4, 0xee000002, "Pair", {leaf._id}, 2);
    const auto tuple = compound_field(FieldLogicalKind::Tuple, 4, 0xee000003, "Tuple", {array._id});
    const auto group = compound_field(FieldLogicalKind::RepeatingGroup, 8, 0xee000004, "Group", {tuple._id}, 1);
    const auto compiled = codec(snapshot({group, leaf, tuple, array}, {group._id}));
    const auto complete = TupleValue{{ArrayValue{{std::uint16_t{0}, std::uint16_t{1}}}}};
    const std::array<PayloadValue, 6> failures{
        TupleValue{{complete}},
        GroupValue{{TupleValue{{complete}}, TupleValue{{complete}}}},
        GroupValue{{TupleValue{}}},
        GroupValue{{TupleValue{{TupleValue{}}}}},
        GroupValue{{TupleValue{{TupleValue{{ArrayValue{{std::uint16_t{0}}}}}}}}},
        GroupValue{{TupleValue{{TupleValue{{ArrayValue{{std::uint16_t{0}, std::uint8_t{1}}}}}}}}},
    };
    const std::vector<std::byte> untouched(8, std::byte{0xa5});
    for (const auto& value : failures)
    {
      const std::array<PayloadValue, 1> inputs{value};
      auto caller = untouched;
      expect_error(compiled.encode_into(inputs, caller), ErrorCode::InvalidArgument, "payload.values[0]");
      EXPECT_EQ(caller, untouched);
    }
  }

  TEST(CompoundPayloadTest, CompilationRejectsInvalidDescendantsWidthsAndCycles)
  {
    const auto leaf = field(EFieldBase::BASE_UINT16, 2, 0xee000001, "Leaf");
    const auto pair = compound_field(FieldLogicalKind::Array, 4, 0xee000002, "Pair", {leaf._id}, 2);
    const auto outer = compound_field(FieldLogicalKind::Tuple, 4, 0xee000003, "Outer", {pair._id});
    expect_error(BinaryPayloadCodec::from_snapshot(snapshot({outer, pair}, {outer._id}), sample_schema, 64),
                 ErrorCode::NotFound, "field.children");
    expect_error(BinaryPayloadCodec::from_snapshot(snapshot({outer, pair, leaf, leaf}, {outer._id}), sample_schema, 64),
                 ErrorCode::InvalidArgument, "field.children");
    auto invalid = pair;
    invalid._size = 3;
    expect_error(BinaryPayloadCodec::from_snapshot(snapshot({outer, invalid, leaf}, {outer._id}), sample_schema, 64),
                 ErrorCode::InvalidArgument, "field.size");
    invalid = pair;
    invalid._logical._compoundCount = std::numeric_limits<std::uint32_t>::max();
    expect_error(BinaryPayloadCodec::from_snapshot(snapshot({outer, invalid, leaf}, {outer._id}), sample_schema, 64),
                 ErrorCode::InvalidArgument, "field.size");
    const auto cycle = compound_field(FieldLogicalKind::Tuple, 4, 0xee000002, "Loop", {outer._id});
    expect_error(BinaryPayloadCodec::from_snapshot(snapshot({outer, cycle}, {outer._id}), sample_schema, 64),
                 ErrorCode::InvalidArgument, "field.children");
    expect_error(BinaryPayloadCodec::from_snapshot(snapshot({outer, pair, leaf}, {outer._id}), sample_schema, 3),
                 ErrorCode::CapacityExceeded, "payload.capacity");
  }

  TEST(CompoundPayloadTest, SixteenCompoundLayersAreAcceptedAndDeeperGraphsReject)
  {
    const auto leaf = field(EFieldBase::BASE_BYTE, 1, 0xee000001, "Leaf");
    std::vector<FieldDescriptor> fields{leaf};
    PayloadValue nested = std::uint8_t{42};
    for (std::uint32_t index = 1; index <= 16; ++index)
    {
      const auto child = fields.back()._id;
      fields.push_back(compound_field(FieldLogicalKind::Tuple, 1, 0xee000001 + index,
                                      "Layer" + std::to_string(index), {child}));
      nested = TupleValue{{std::move(nested)}};
    }
    const auto top = fields.back()._id;
    const auto compiled = codec(snapshot(fields, {top}));
    EXPECT_EQ(require_value(compiled.encode({nested})), octets({42}));
    EXPECT_EQ(require_value(compiled.decode(octets({42}))), (std::vector<PayloadValue>{nested}));

    // Earlier roots can cache a reachable subtree. Checking its resolved
    // height still detects an over-depth later root without recursing anew.
    const auto extra = compound_field(FieldLogicalKind::Tuple, 1, 0xee000012, "Extra", {top});
    fields.push_back(extra);
    expect_error(BinaryPayloadCodec::from_snapshot(snapshot(fields, {top, extra._id}), sample_schema, 8),
                 ErrorCode::InvalidArgument, "field.depth");
  }

  class PayloadRegistryTest : public testing::Test
  {
  protected:
    void SetUp() override
    {
      auto pattern = (fs::temp_directory_path() / "angaria-payload-XXXXXX").string();
      ASSERT_NE(::mkdtemp(pattern.data()), nullptr);
      _root = pattern;
    }

    void TearDown() override
    {
      std::error_code ignored;
      fs::remove_all(_root, ignored);
    }

    CreatedSession create(bool enableTextPools = false) const
    {
      SessionOptions options;
      options._name = "Payload examples";
      options._directory = _root / "session";
      options._maxLogBytes = 1048576;
      options._limits = CapacityLimits::empty().tasks(2).fields(4).message_schemas(4);
      if (enableTextPools)
      {
        options._limits.symbols(8).string_pool_bytes(256);
      }
      TaskDescriptor creator;
      creator._name = "Setup";
      return require_value(Session::create(options, creator));
    }

    static SchemaId register_quote(Registry actor)
    {
      const auto price = field();
      require_value(actor.register_field(price));
      MessageDescriptor quote;
      quote._schema = sample_schema;
      quote._name = "Quote";
      quote._fields = {price._id};
      return require_value(actor.register_message(quote));
    }

    fs::path _root;
  };

  TEST_F(PayloadRegistryTest, PooledFieldsRequireMatchingSessionContextAndOwnDecodedText)
  {
    const std::string symbolText = "\xce\xa9\xf0\x9f\x94\xa5"; // Two Unicode scalar values, six UTF-8 bytes.
    const std::string stringText{"Desk\0\xce\xb2", 7};
    const std::array<PayloadValue, 2> values{SymbolValue{symbolText}, Utf8StringValue{stringText}};
    const auto golden = octets({1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0});
    std::optional<BinaryPayloadCodec> retained;
    {
      auto created = create(true);
      auto registry = created._creator.registry();
      const auto symbol = pooled_field(FieldLogicalKind::Symbol, 2, 0xee000001, "Market");
      const auto string = pooled_field(FieldLogicalKind::Utf8String, 7, 0xee000002, "Desk");
      require_value(registry.register_field(symbol));
      require_value(registry.register_field(string));
      MessageDescriptor message;
      message._schema = sample_schema;
      message._name = "TradingDesk";
      message._fields = {symbol._id, string._id};
      require_value(registry.register_message(message));

      const auto definitions = require_value(registry.snapshot());
      const auto unbound = require_value(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 12));
      EXPECT_TRUE(unbound.uses_text_pools());
      EXPECT_EQ(unbound.pool_session(), SessionId{});
      expect_error(unbound.encode(values), ErrorCode::InvalidState, "payload.text_pools");
      expect_error(unbound.validate(golden), ErrorCode::InvalidState, "payload.text_pools");
      expect_error(unbound.decode(golden), ErrorCode::InvalidState, "payload.text_pools");

      // Binding resolves the Session namespace. Encoding looks up existing
      // text, and the application controls when entries consume pool space.
      retained.emplace(require_value(BinaryPayloadCodec::from_registry(registry, sample_schema, 12)));
      EXPECT_EQ(retained->pool_session(), created._session.identity());
      EXPECT_EQ(retained->payload_size(), 12u);
      auto pools = require_value(created._session.text_pools());
      expect_error(retained->encode(values), ErrorCode::NotFound);
      EXPECT_EQ(require_value(pools.usage())._symbols, 0u);
      EXPECT_EQ(require_value(pools.usage())._strings, 0u);
      require_value(pools.intern_symbol(symbolText));
      require_value(pools.intern_string(stringText));
      EXPECT_EQ(require_value(retained->encode(values)), golden);
      require_value(retained->validate(golden));
    }

    // An open codec keeps read access without keeping a Task claim, and each
    // decoded value owns its text after even that codec is destroyed.
    auto reopened = require_value(Session::attach(_root / "session"));
    auto replacement = require_value(reopened.attach_task(TaskId{1}));
    EXPECT_EQ(replacement.claim()._incarnation, 2u);
    auto decoded = require_value(retained->decode(golden));
    retained.reset();
    EXPECT_EQ(decoded, (std::vector<PayloadValue>(values.begin(), values.end())));
  }

  TEST_F(PayloadRegistryTest, NestedPooledTextChecksWireLimitsAndChargesEveryMaterializedReference)
  {
    auto created = create(true);
    auto pools = require_value(created._session.text_pools());
    const std::string word = "\xce\xb2";
    const std::string twoCharacters = "\xce\xb2\xce\xb3";
    require_value(pools.intern_symbol(word));
    require_value(pools.intern_symbol(twoCharacters));
    require_value(pools.intern_string(word));
    require_value(pools.intern_string(twoCharacters));
    const auto symbol = pooled_field(FieldLogicalKind::Symbol, 1, 0xee000001, "Code");
    const auto string = pooled_field(FieldLogicalKind::Utf8String, 2, 0xee000002, "Text");
    const auto group = compound_field(FieldLogicalKind::RepeatingGroup, 28, 0xee000003, "Rows",
                                        {symbol._id, string._id}, 2);
    const auto definitions = snapshot({group, string, symbol}, {group._id});
    const auto wire = require_value(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 28, pools));
    const TupleValue row{{SymbolValue{word}, Utf8StringValue{word}}};
    const std::array<PayloadValue, 1> values{GroupValue{{row, row}}};
    const auto bytes = require_value(wire.encode(values));
    const auto golden = octets({2, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0,
                                 1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0});
    EXPECT_EQ(bytes, golden);
    require_value(wire.validate(golden));
    // Both rows carry the same references. Each owning occurrence still
    // consumes its actual UTF-8 length from the decode budget.
    expect_error(wire.decode(golden, 7), ErrorCode::CapacityExceeded);
    EXPECT_EQ(require_value(wire.decode(golden, 8)), (std::vector<PayloadValue>{values.front()}));

    auto wrongSymbol = golden;
    wrongSymbol[4] = std::byte{2};
    expect_error(wire.validate(wrongSymbol), ErrorCode::InvalidArgument);
    expect_error(wire.decode(wrongSymbol), ErrorCode::InvalidArgument);
    auto wrongString = golden;
    wrongString[8] = std::byte{2};
    expect_error(wire.validate(wrongString), ErrorCode::InvalidArgument);
    expect_error(wire.decode(wrongString), ErrorCode::InvalidArgument);
    auto unassigned = golden;
    unassigned[20] = std::byte{0xff};
    expect_error(wire.validate(unassigned), ErrorCode::NotFound);

    // A missing reference or invalid UTF-8 in the last row leaves caller
    // storage intact even though staging read the first row successfully.
    std::vector<std::byte> output(bytes.size(), std::byte{0x5a});
    const auto unchanged = output;
    const TupleValue unknown{{SymbolValue{word}, Utf8StringValue{"x"}}};
    const std::array<PayloadValue, 1> missing{GroupValue{{row, unknown}}};
    expect_error(wire.encode_into(missing, output), ErrorCode::NotFound);
    EXPECT_EQ(output, unchanged);
    const TupleValue malformed{{SymbolValue{word}, Utf8StringValue{"\xc0\x80"}}};
    const std::array<PayloadValue, 1> invalid{GroupValue{{row, malformed}}};
    expect_error(wire.encode_into(invalid, output), ErrorCode::InvalidArgument, "payload.values");
    EXPECT_EQ(output, unchanged);
    require_value(wire.encode_into(values, output));
    EXPECT_EQ(output, golden);
  }

  TEST_F(PayloadRegistryTest, ExactVersionsRemainUsableAfterSessionClosureWithoutRetainingClaims)
  {
    std::optional<BinaryPayloadCodec> older;
    std::optional<BinaryPayloadCodec> newer;
    TaskId setup;
    {
      auto created = create();
      setup = created._creator.claim()._task;
      const auto version_one = register_quote(created._creator.registry());
      older.emplace(require_value(BinaryPayloadCodec::from_registry(created._creator.registry(), version_one, 1024)));
      const auto quantity = field(EFieldBase::BASE_BYTE, 1, 0xee000002, "Quantity");
      require_value(created._creator.registry().register_field(quantity));
      auto quote = require_value(created._session.registry().describe_message(version_one));
      quote._schema._version = 2;
      quote._fields.push_back(quantity._id);
      const auto version_two = require_value(created._creator.registry().register_message(quote));
      newer.emplace(require_value(BinaryPayloadCodec::from_registry(created._session.registry(), version_two, 1024)));
      EXPECT_EQ(older->schema(), version_one);
      EXPECT_EQ(newer->schema(), version_two);
      EXPECT_EQ(older->payload_size(), 8u);
      EXPECT_EQ(newer->payload_size(), 9u);
    }
    // Both the Session and its actor-bound Registry have ended. The codecs own
    // ordinary values, so another claimant can replace Setup while they exist.
    {
      auto attached = require_value(Session::attach(_root / "session"));
      auto replacement = require_value(attached.attach_task(setup));
      EXPECT_EQ(replacement.claim()._incarnation, 2u);
    }
    const std::array<ScalarValue, 1> first{std::int64_t{12345}};
    const std::array<ScalarValue, 2> second{std::int64_t{12345}, std::uint8_t{7}};
    EXPECT_EQ(require_value(older->encode(first)), octets({0x39, 0x30, 0, 0, 0, 0, 0, 0}));
    EXPECT_EQ(require_value(newer->encode(second)), octets({0x39, 0x30, 0, 0, 0, 0, 0, 0, 7}));
  }

  TEST_F(PayloadRegistryTest, HistoricalSnapshotsResolveOnlySchemasRegisteredAtTheirCut)
  {
    auto created = create();
    const auto version_one = register_quote(created._creator.registry());
    const auto reader = created._session.registry();
    const auto old = require_value(reader.snapshot());
    auto quote = require_value(reader.describe_message(version_one));
    quote._schema._version = 2;
    quote._fields.push_back(quote._fields.front());
    const auto version_two = require_value(created._creator.registry().register_message(quote));
    const auto historical = require_value(reader.snapshot(old._revision));
    const auto old_codec = require_value(BinaryPayloadCodec::from_snapshot(historical, version_one, 1024));
    EXPECT_EQ(old_codec.payload_size(), 8u);
    expect_error(BinaryPayloadCodec::from_snapshot(historical, version_two, 1024), ErrorCode::NotFound, "message.schema");
    const auto new_codec = require_value(BinaryPayloadCodec::from_registry(reader, version_two, 1024));
    EXPECT_EQ(new_codec.payload_size(), 16u);
    expect_error(BinaryPayloadCodec::from_registry(Registry{}, version_one, 1024), ErrorCode::InvalidState);
  }

  TEST_F(PayloadRegistryTest, LogicalDefinitionsRetainExactHistoricalMeaningAfterAllHandlesClose)
  {
    std::optional<BinaryPayloadCodec> older;
    std::optional<BinaryPayloadCodec> newer;
    RegistrySnapshot historical;
    TaskId setup;
    {
      auto created = create();
      setup = created._creator.claim()._task;
      auto actor = created._creator.registry();
      auto side = enum_field(EFieldBase::BASE_BYTE, 1,
          {{"Sell", std::uint64_t{2}}, {"Buy", std::uint64_t{1}}});
      const auto first_field = require_value(actor.register_field(side));
      MessageDescriptor status;
      status._schema = sample_schema;
      status._name = "Status";
      status._fields = {first_field};
      const auto first_schema = require_value(actor.register_message(status));
      historical = require_value(created._session.registry().snapshot());
      older.emplace(require_value(BinaryPayloadCodec::from_registry(actor, first_schema, 1)));

      // Enum declaration order is not meaning. Retrying an equivalent mapping
      // preserves the Registry revision, but adding a value under that identity
      // is a conflict and cannot change the old codec or retained schema.
      std::reverse(side._logical._enumerators.begin(), side._logical._enumerators.end());
      EXPECT_EQ(require_value(actor.register_field(side)), first_field);
      EXPECT_EQ(require_value(created._session.registry().snapshot())._revision, historical._revision);
      side._logical._enumerators.push_back({"Auction", std::uint64_t{3}});
      expect_error(actor.register_field(side), ErrorCode::Conflict);
      EXPECT_EQ(require_value(created._session.registry().snapshot())._revision, historical._revision);

      side._id = static_cast<FieldId>(0xee000002);
      side._name = "SideV2";
      const auto second_field = require_value(actor.register_field(side));
      status._schema._version = 2;
      status._fields = {second_field};
      const auto second_schema = require_value(actor.register_message(status));
      newer.emplace(require_value(BinaryPayloadCodec::from_registry(actor, second_schema, 1)));
    }
    {
      auto attached = require_value(Session::attach(_root / "session"));
      auto replacement = require_value(attached.attach_task(setup));
      EXPECT_EQ(replacement.claim()._incarnation, 2u);
    }
    const auto retained = codec(historical, 1);
    EXPECT_EQ(require_value(retained.encode({EnumValue{std::uint8_t{2}}})), octets({2}));
    expect_error(older->decode(octets({3})), ErrorCode::InvalidArgument);
    EXPECT_EQ(require_value(newer->decode(octets({3}))),
              (std::vector<PayloadValue>{EnumValue{std::uint8_t{3}}}));
    EXPECT_EQ(older->fields()[0]._logical._enumerators[0]._name, "Buy");
    EXPECT_EQ(newer->fields()[0]._logical._enumerators[2]._name, "Auction");
    expect_error(BinaryPayloadCodec::from_snapshot(historical, {sample_schema._type, 2}, 1),
                 ErrorCode::NotFound, "message.schema");
  }
} // namespace
