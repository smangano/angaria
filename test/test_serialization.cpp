// These public examples describe text with exact Binary schemas. Catalog-only
// fixtures construct snapshots directly. The pool scenario opens a real Session.
#include "angaria/serialization.h"

#include "public_runtime_fixture.h"
#include "result_assertions.h"
#include "result_helpers.h"

#include <gtest/gtest.h>

#include <array>
#include <bit>
#include <cfenv>
#include <chrono>
#include <clocale>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using test_support::expect_error;
  using test_support::require_value;

  constexpr SchemaId sample_schema{MessageType{42}, 1};
  constexpr std::array formats{PayloadFormat::Json, PayloadFormat::Xml, PayloadFormat::Csv, PayloadFormat::Text};

  FieldDescriptor field(std::uint32_t suffix, std::string name, EFieldBase base, std::uint32_t size,
                        FieldLogicalKind kind = FieldLogicalKind::None)
  {
    FieldDescriptor descriptor{FieldId{0xee000000u + suffix}, std::move(name), base, size};
    descriptor._logical._kind = kind;
    return descriptor;
  }

  RegistrySnapshot snapshot(std::vector<FieldDescriptor> fields, std::vector<FieldId> order)
  {
    RegistrySnapshot result;
    result._revision = 1;
    result._currentRevision = 1;
    for (auto& descriptor : fields)
    {
      result._fields.push_back({std::move(descriptor), {TaskId{1}, UtcTimestamp{}, 1}});
    }
    MessageDescriptor message{sample_schema, "Sample", std::move(order)};
    result._messages.push_back({std::move(message), {TaskId{1}, UtcTimestamp{}, 1}});
    return result;
  }

  TextPayloadCodec codec(const RegistrySnapshot& definitions, SerializationLimits limits = {})
  {
    return require_value(TextPayloadCodec::from_snapshot(definitions, sample_schema, limits));
  }

  TEST(TextSerialization, PreservesExactFieldOrderAndRepeatedOccurrencesInAllFourFormats)
  {
    const auto count = field(1, "Count", EFieldBase::BASE_INT64, 8);
    const auto label = field(2, "Label \"quoted\"", EFieldBase::BASE_CHARS, 4, FieldLogicalKind::FixedAscii);
    const auto flag = field(3, "Enabled", EFieldBase::BASE_BYTE, 1, FieldLogicalKind::Boolean);
    auto flags = field(4, "Flags", EFieldBase::BASE_BYTES, 2, FieldLogicalKind::Array);
    flags._logical._compoundFields = {flag._id};
    flags._logical._compoundCount = 2;
    const auto text = codec(snapshot({flags, label, count, flag}, {count._id, label._id, flags._id, count._id}));
    const std::vector<PayloadValue> values{std::int64_t{7}, FixedAsciiValue{"A<&,"}, ArrayValue{{true, false}},
                                           std::int64_t{-8}};
    const std::array<std::string_view, 4> golden{
        R"([7,"A<&,",[true,false],-8])",
        "<message><number>7</number><string>&quot;A&lt;&amp;,&quot;</string>"
        "<array><boolean>true</boolean><boolean>false</boolean></array><number>-8</number></message>",
        R"(7,"""A<&,""","[true,false]",-8)" "\r\n",
        "\"Count\"=7\n\"Label \\\"quoted\\\"\"=\"A<&,\"\n\"Flags\"=[true,false]\n\"Count\"=-8\n"};

    // Each format keeps one value for each occurrence, even where two Fields
    // at different positions refer to the same registered definition.
    for (std::size_t index = 0; index < formats.size(); ++index)
    {
      SCOPED_TRACE(static_cast<unsigned>(formats[index]));
      EXPECT_EQ(require_value(text.serialize(values, formats[index])), golden[index]);
      EXPECT_EQ(require_value(text.parse(golden[index], formats[index])), values);
    }
  }

  TEST(TextSerialization, NestedArraysTuplesAndGroupsDescribeOnlyActiveRows)
  {
    const auto code = field(1, "Code", EFieldBase::BASE_UINT16, 2);
    const auto flag = field(2, "Enabled", EFieldBase::BASE_BYTE, 1, FieldLogicalKind::Boolean);
    auto codes = field(3, "Codes", EFieldBase::BASE_BYTES, 4, FieldLogicalKind::Array);
    codes._logical._compoundFields = {code._id};
    codes._logical._compoundCount = 2;
    auto sample = field(4, "Sample", EFieldBase::BASE_BYTES, 5, FieldLogicalKind::Tuple);
    sample._logical._compoundFields = {codes._id, flag._id};
    auto history = field(5, "History", EFieldBase::BASE_BYTES, 19, FieldLogicalKind::RepeatingGroup);
    history._logical._compoundFields = {sample._id};
    history._logical._compoundCount = 3;
    const auto definitions = snapshot({history, sample, codes, code, flag}, {history._id});
    const auto text = codec(definitions);
    const auto binary = require_value(BinaryPayloadCodec::from_snapshot(definitions, sample_schema, 19));
    const TupleValue entry{{ArrayValue{{std::uint16_t{2}, std::uint16_t{3}}}, true}};
    const std::vector<PayloadValue> values{GroupValue{{TupleValue{{entry}}}}};

    EXPECT_EQ(require_value(text.serialize(values, PayloadFormat::Json)), "[[[[[2,3],true]]]]");
    EXPECT_EQ(require_value(text.serialize({GroupValue{}}, PayloadFormat::Json)), "[[]]");
    const auto encoded = require_value(binary.encode(values));
    EXPECT_EQ(encoded.size(), 19u);
    for (const auto format : formats)
    {
      const auto output = require_value(text.serialize(values, format));
      const auto restored = require_value(text.parse(output, format));
      EXPECT_EQ(restored, values);
      EXPECT_EQ(require_value(binary.encode(restored)), encoded);
    }
    expect_error(text.parse("[[[],[],[],[]]]", PayloadFormat::Json), ErrorCode::InvalidArgument);
    expect_error(text.parse("[[[[[2],true]]]]", PayloadFormat::Json), ErrorCode::InvalidArgument);
  }

  TEST(TextSerialization, ScalarAtomsPreserveTypedValuesAndNonfiniteIeeeBits)
  {
    using namespace std::chrono;
    const auto character = field(1, "Character", EFieldBase::BASE_CHAR, 1);
    auto state = field(2, "State", EFieldBase::BASE_BYTE, 1, FieldLogicalKind::Enumeration);
    state._logical._enumerators = {{"Open", std::uint64_t{1}}, {"Closed", std::uint64_t{2}}};
    const auto tiny = field(3, "Tiny", EFieldBase::BASE_UINT16, 2, FieldLogicalKind::Bits);
    const auto wide = field(4, "Wide", EFieldBase::BASE_BYTES, 16, FieldLogicalKind::Bits);
    const auto single = field(5, "Single", EFieldBase::BASE_FLOAT32, 4);
    const auto precise = field(6, "Precise", EFieldBase::BASE_FLOAT64, 8);
    const auto date = field(7, "Date", EFieldBase::BASE_DATE, 4, FieldLogicalKind::Date);
    const auto guid = field(8, "Guid", EFieldBase::BASE_BYTES, 16, FieldLogicalKind::Guid);
    const auto ordered = snapshot({character, state, tiny, wide, single, precise, date, guid},
        {character._id, state._id, tiny._id, wide._id, single._id, precise._id, date._id, guid._id});
    const auto text = codec(ordered);
    const auto binary = require_value(BinaryPayloadCodec::from_snapshot(ordered, sample_schema, 128));

    BitField128Value mask;
    mask._bytes[0] = std::byte{1};
    mask._bytes[15] = std::byte{0x80};
    const GuidValue identifier{{std::byte{0x00}, std::byte{0x11}, std::byte{0x22}, std::byte{0x33},
                                 std::byte{0x44}, std::byte{0x55}, std::byte{0x66}, std::byte{0x77},
                                 std::byte{0x88}, std::byte{0x99}, std::byte{0xaa}, std::byte{0xbb},
                                 std::byte{0xcc}, std::byte{0xdd}, std::byte{0xee}, std::byte{0xff}}};
    const std::vector<PayloadValue> values{std::bit_cast<char>(std::uint8_t{0xff}), EnumValue{std::uint8_t{2}},
        BitFieldValue{0x81}, mask, std::bit_cast<float>(std::uint32_t{0x7fc01234}),
        std::bit_cast<double>(std::uint64_t{0xfff0000000000000}), DateValue{year{2024} / February / 29}, identifier};
    const std::string_view golden = R"([255,"Closed","0x0081","0x80000000000000000000000000000001",)"
        R"("bits:0x7fc01234","bits:0xfff0000000000000",[2024,2,29],"00112233-4455-6677-8899-aabbccddeeff"])";
    EXPECT_EQ(require_value(text.serialize(values, PayloadFormat::Json)), golden);
    const auto expectedBytes = require_value(binary.encode(values));
    for (const auto format : formats)
    {
      const auto serialized = require_value(text.serialize(values, format));
      const auto restored = require_value(text.parse(serialized, format));
      // Binary equality also checks the NaN's payload bits. Ordinary floating
      // equality cannot compare a NaN even to itself.
      EXPECT_EQ(require_value(binary.encode(restored)), expectedBytes);
    }
  }

  TEST(TextSerialization, FloatingDecimalBoundariesKeepTheirExactBits)
  {
    const auto single = field(1, "Single", EFieldBase::BASE_FLOAT32, 4);
    const auto precise = field(2, "Precise", EFieldBase::BASE_FLOAT64, 8);
    const auto text = codec(snapshot({single, precise}, {single._id, precise._id}));
    const auto* localeName = std::setlocale(LC_NUMERIC, nullptr); // Query the process locale without changing it.
    ASSERT_NE(localeName, nullptr);
    const std::string originalLocale{localeName};

    struct Boundary
    {
      std::string_view _input;
      std::uint32_t _singleBits;
      std::uint64_t _preciseBits;
    };
    const std::array boundaries{
        Boundary{"[0.0,-0.0]", 0u, 0x8000000000000000ull},
        Boundary{"[-0.0,0.0]", 0x80000000u, 0ull},
        Boundary{"[1.401298464324817e-45,4.9406564584124654e-324]", 1u, 1ull},
        Boundary{"[3.4028234663852885e38,1.7976931348623157e308]", 0x7f7fffffu, 0x7fefffffffffffffull},
        Boundary{"[0e999999,-0.000e-999999]", 0u, 0x8000000000000000ull},
        Boundary{"[-0e999999,0.000e-999999]", 0x80000000u, 0ull}};
    for (const auto& boundary : boundaries)
    {
      SCOPED_TRACE(boundary._input);
      const auto expect_bits = [&](const std::vector<PayloadValue>& values)
      {
        ASSERT_EQ(values.size(), 2u);
        EXPECT_EQ(std::bit_cast<std::uint32_t>(std::get<float>(values[0])), boundary._singleBits);
        EXPECT_EQ(std::bit_cast<std::uint64_t>(std::get<double>(values[1])), boundary._preciseBits);
      };
      const auto values = require_value(text.parse(boundary._input, PayloadFormat::Json));
      expect_bits(values);
      for (const auto format : formats)
      {
        const auto encoded = require_value(text.serialize(values, format));
        expect_bits(require_value(text.parse(encoded, format)));
      }
    }

    // The parser rejects nonzero decimals that overflow to infinity or
    // underflow to zero.
    for (const std::string_view invalid : {"[-1e39,0]", "[0,-1e309]", "[1e-46,0]", "[0,1e-325]"})
    {
      expect_error(text.parse(invalid, PayloadFormat::Json), ErrorCode::InvalidArgument);
    }
#if defined(__APPLE__)
    // Darwin's C conversion uses the thread's rounding mode. The codec
    // rounds this halfway value to even and returns the caller's mode.
    std::fenv_t environment;
    ASSERT_EQ(std::fegetenv(&environment), 0);
    ASSERT_EQ(std::fesetround(FE_UPWARD), 0);
    const auto halfway = text.parse("[1.000000059604644775390625,0.0]", PayloadFormat::Json);
    const auto restoredRounding = std::fegetround();
    ASSERT_EQ(std::fesetenv(&environment), 0);
    EXPECT_EQ(restoredRounding, FE_UPWARD);
    EXPECT_EQ(std::bit_cast<std::uint32_t>(std::get<float>(require_value(halfway)[0])), 0x3f800000u);
#endif
    const auto* finalLocale = std::setlocale(LC_NUMERIC, nullptr);
    ASSERT_NE(finalLocale, nullptr);
    EXPECT_EQ(std::string_view{finalLocale}, originalLocale);
  }

  TEST(TextSerialization, AppliesTheTextByteAndNodeBudgetsToEveryFormat)
  {
    const auto count = field(1, "Count", EFieldBase::BASE_INT64, 8);
    const auto definitions = snapshot({count}, {count._id});
    const std::array<std::string_view, 4> golden{"[7]", "<message><number>7</number></message>",
                                                  "7\r\n", "\"Count\"=7\n"};
    const std::vector<PayloadValue> values{std::int64_t{7}};
    for (std::size_t index = 0; index < formats.size(); ++index)
    {
      const auto format = formats[index];
      SCOPED_TRACE(static_cast<unsigned>(format));
      const auto size = golden[index].size();
      const auto exact = codec(definitions, {._maxTextBytes = size, ._maxNodes = 2});
      EXPECT_EQ(require_value(exact.serialize(values, format)), golden[index]);
      EXPECT_EQ(require_value(exact.parse(golden[index], format)), values);

      const auto shortText = codec(definitions, {._maxTextBytes = size - 1, ._maxNodes = 2});
      expect_error(shortText.serialize(values, format), ErrorCode::CapacityExceeded);
      expect_error(shortText.parse(golden[index], format), ErrorCode::CapacityExceeded);

      // The message itself counts as one node, and its value counts as one.
      const auto shortNodes = codec(definitions, {._maxTextBytes = size, ._maxNodes = 1});
      expect_error(shortNodes.serialize(values, format), ErrorCode::CapacityExceeded);
      expect_error(shortNodes.parse(golden[index], format), ErrorCode::CapacityExceeded);
    }

    std::string tooDeep(42, '[');
    tooDeep.append(42, ']');
    expect_error(codec(definitions).parse(tooDeep, PayloadFormat::Json), ErrorCode::CapacityExceeded);
  }

  TEST(TextSerialization, RejectsMalformedRepresentationsBeforeReturningValues)
  {
    const auto count = field(1, "Count", EFieldBase::BASE_INT64, 8);
    const auto text = codec(snapshot({count}, {count._id}));
    for (const std::string_view invalid : {R"({"Count":7})", "[null]", "[01]", "[7,]", "[7] extra", "[7.1]"})
    {
      expect_error(text.parse(invalid, PayloadFormat::Json), ErrorCode::InvalidArgument);
    }
    for (const std::string_view invalid : {"<message><number>7</boolean></message>",
        "<message id='1'><number>7</number></message>", "<message><number>7</number></message><message></message>",
        "<!DOCTYPE message[]><message><number>7</number></message>",
        "<message><string>&quot;7&unknown;&quot;</string></message>"})
    {
      expect_error(text.parse(invalid, PayloadFormat::Xml), ErrorCode::InvalidArgument);
    }
    for (const std::string_view invalid : {"\"7", "7,\r\n", "7\n", "7\r\n8\r\n", "\"7\"x"})
    {
      expect_error(text.parse(invalid, PayloadFormat::Csv), ErrorCode::InvalidArgument);
    }
    for (const std::string_view invalid : {"\"Other\"=7\n", "\"Count\" 7\n", "\"Count\"=7",
                                           "\"Count\"=7\n\"Count\"=8\n", "Count=7\n"})
    {
      expect_error(text.parse(invalid, PayloadFormat::Text), ErrorCode::InvalidArgument);
    }
    for (const auto format : {PayloadFormat::Binary, PayloadFormat::OpaqueBytes, PayloadFormat::FixTagValue, PayloadFormat::Sbe})
    {
      expect_error(text.serialize({std::int64_t{7}}, format), ErrorCode::UnsupportedPolicy);
      expect_error(text.parse("[7]", format), ErrorCode::UnsupportedPolicy);
    }
  }

  TEST(TextSerialization, XmlPreservesUnicodeThroughEscapingAndRestrictsReferences)
  {
    auto label = field(1, "Label", EFieldBase::BASE_STRING, 8, FieldLogicalKind::Utf8String);
    label._logical._textLimit = 64;
    const auto text = codec(snapshot({label}, {label._id}));

    // XML numeric references may encode a single legal scalar. An entity
    // reference that produces an ampersand is resolved only once.
    constexpr std::string_view references =
        "\n<message>\r\n<string>&quot;&#65;&#x00e9;&#x20ac;&#x1f642;&amp;amp;&quot;</string>\r\n</message>\t";
    const std::vector<PayloadValue> decoded{Utf8StringValue{"A\xc3\xa9\xe2\x82\xac\xf0\x9f\x99\x82&amp;"}};
    EXPECT_EQ(require_value(text.parse(references, PayloadFormat::Xml)), decoded);

    // The JSON-quoted string token protects controls and the two BMP
    // noncharacters excluded from literal XML, preserving the Field value.
    const std::vector<PayloadValue> values{
        Utf8StringValue{std::string{"<&>'\"\r\n\0", 8} + "\xef\xbf\xbe\xef\xbf\xbf\xf0\x9f\x99\x82"}};
    constexpr std::string_view golden = R"(<message><string>&quot;&lt;&amp;&gt;&apos;\&quot;\r\n\u0000\ufffe\uffff)"
                                        "\xf0\x9f\x99\x82&quot;</string></message>";
    EXPECT_EQ(require_value(text.serialize(values, PayloadFormat::Xml)), golden);
    EXPECT_EQ(require_value(text.parse(golden, PayloadFormat::Xml)), values);

    for (const std::string_view invalid : {"<message><string>&quot;&#0;&quot;</string></message>",
        "<message><string>&quot;&#xD800;&quot;</string></message>",
        "<message><string>&quot;&#xFFFE;&quot;</string></message>",
        "<message><string>&quot;&#x110000;&quot;</string></message>",
        "<message><string>&quot;\xef\xbf\xbf&quot;</string></message>",
        "<message><string>&quot;]]>&quot;</string></message>"})
    {
      expect_error(text.parse(invalid, PayloadFormat::Xml), ErrorCode::InvalidArgument);
    }
  }

  TEST(TextSerialization, SupportsEmptyFixedSchemasAndRejectsBoundedOpaqueSchemas)
  {
    auto definitions = snapshot({}, {});
    const auto empty = codec(definitions, {._maxTextBytes = 64, ._maxNodes = 1});
    const std::array<std::string_view, 4> golden{"[]", "<message></message>", "\r\n", ""};
    for (std::size_t index = 0; index < formats.size(); ++index)
    {
      EXPECT_EQ(require_value(empty.serialize({}, formats[index])), golden[index]);
      EXPECT_TRUE(require_value(empty.parse(golden[index], formats[index])).empty());
    }
    auto& message = definitions._messages.front()._descriptor;
    message._payloadProfile = PayloadProfile::BoundedBytes;
    message._maxPayloadBytes = 64;
    expect_error(TextPayloadCodec::from_snapshot(definitions, sample_schema), ErrorCode::UnsupportedPolicy);
  }

  TEST(TextSerialization, TextValuesDoNotNeedInterningAndStillObeyFieldConstraints)
  {
    test_support::PublicRuntimeFixture fixture({._symbols = 1, ._stringBytes = 64});
    auto& created = fixture.created();
    auto registry = created._creator.registry();
    auto price = field(2, "Price", EFieldBase::BASE_INT64, 8);
    price._constraints._minimum = std::int64_t{0};
    price._constraints._maximum = std::int64_t{7};
    auto symbol = field(3, "Code", EFieldBase::BASE_SYMBOL, 4, FieldLogicalKind::Symbol);
    symbol._logical._textLimit = 2;
    symbol._constraints._pattern = "\xce\xa9[0-9]";
    auto string = field(4, "Note", EFieldBase::BASE_STRING, 8, FieldLogicalKind::Utf8String);
    string._logical._textLimit = 16;
    MessageDescriptor message{sample_schema, "Pooled sample",
        {require_value(registry.register_field(price)), require_value(registry.register_field(symbol)),
         require_value(registry.register_field(string))}};
    const auto schema = require_value(registry.register_message(message));
    const auto text = require_value(TextPayloadCodec::from_registry(registry, schema));
    const auto offline = codec(require_value(registry.snapshot()));
    const auto binary = require_value(BinaryPayloadCodec::from_registry(registry, schema, 20));
    auto pools = require_value(created._session.text_pools());
    const std::string code = "\xce\xa9" "0";
    const std::string note{"a\0\xef\xbf\xbe\xef\xbf\xbf", 8};
    const std::vector<PayloadValue> values{std::int64_t{7}, SymbolValue{code}, Utf8StringValue{note}};

    // The text schema carries the actual characters, so a prior Binary pool
    // entry is optional for text serialization and parsing.
    expect_error(binary.encode(values), ErrorCode::NotFound);
    for (const auto format : formats)
    {
      const auto serialized = require_value(text.serialize(values, format));
      EXPECT_EQ(require_value(offline.parse(serialized, format)), values);
      EXPECT_NE(serialized.find("\\u0000\\ufffe\\uffff"), std::string::npos);
    }
    const auto usage = require_value(pools.usage());
    EXPECT_EQ(usage._symbols, 0u);
    EXPECT_EQ(usage._strings, 0u);
    expect_error(text.serialize({std::int64_t{8}, SymbolValue{code}, Utf8StringValue{note}}, PayloadFormat::Json),
                 ErrorCode::InvalidArgument);
    expect_error(text.parse(R"([7,"A0","foo"])", PayloadFormat::Json), ErrorCode::InvalidArgument);
    expect_error(text.parse(R"([7,"\u03A90","17 bytes of text!"])", PayloadFormat::Json), ErrorCode::InvalidArgument);
    expect_error(text.parse(R"([7,"\u03A90","\uD800"])", PayloadFormat::Json), ErrorCode::InvalidArgument);
    expect_error(text.parse(R"([7,"\u03A90","\uDC00"])", PayloadFormat::Json), ErrorCode::InvalidArgument);
    expect_error(text.parse("[7,\"\\u03A90\",\"\xc0\x80\"]", PayloadFormat::Json), ErrorCode::InvalidArgument);
    const auto escaped = require_value(text.parse(R"([7,"\u03A90","\uD83D\uDD25"])", PayloadFormat::Json));
    EXPECT_EQ(std::get<SymbolValue>(escaped[1])._text, code);
    EXPECT_EQ(std::get<Utf8StringValue>(escaped[2])._text, "\xf0\x9f\x94\xa5");

    // Applications can explicitly bridge the parsed values to Binary later.
    require_value(pools.intern_symbol(code));
    require_value(pools.intern_string(note));
    EXPECT_EQ(require_value(binary.decode(require_value(binary.encode(values)))), values);
  }
}
