// Public constraint examples cover immutable Field definitions, typed and raw
// Binary values, and the catalog carried by live and replayed messages.
#include "angaria/capture.h"
#include "angaria/inspection.h"
#include "angaria/log.h"
#include "angaria/message_record.h"
#include "angaria/serialization.h"
#include "public_runtime_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using test_support::expect_error;
  using test_support::PublicRuntimeFixture;
  using test_support::require_value;

  TEST(FieldConstraintsTest, AttachedCatalogPreservesBoundsPatternsAndUnitsAsExactIdentity)
  {
    PublicRuntimeFixture fixture;
    auto registry = fixture.created()._creator.registry();
    FieldDescriptor price{FieldId{0xee000002}, "Price", EFieldBase::BASE_INT64, 8};
    price._constraints._minimum = std::int64_t{-5};
    price._constraints._maximum = std::int64_t{7};
    price._constraints._units = "ticks";
    FieldDescriptor venue{FieldId{0xee000003}, "Venue", EFieldBase::BASE_CHARS, 4};
    venue._logical._kind = FieldLogicalKind::FixedAscii;
    venue._constraints._pattern = "[A-Z]{2}  ";
    FieldDescriptor fraction{FieldId{0xee000004}, "Fraction", EFieldBase::BASE_FLOAT32, 4};
    fraction._constraints._minimum = 0.1;

    auto reversed = price;
    reversed._constraints._minimum = std::int64_t{8};
    expect_error(registry.register_field(reversed), ErrorCode::InvalidArgument);
    auto wrongType = price;
    wrongType._constraints._maximum = std::uint64_t{7};
    expect_error(registry.register_field(wrongType), ErrorCode::InvalidArgument);
    auto invalidPattern = venue;
    invalidPattern._constraints._pattern = "(?=AB)AB  "; // RE2 does not support lookahead.
    expect_error(registry.register_field(invalidPattern), ErrorCode::InvalidArgument);

    EXPECT_EQ(require_value(registry.register_field(price)), price._id);
    EXPECT_EQ(require_value(registry.register_field(venue)), venue._id);
    EXPECT_EQ(require_value(registry.register_field(fraction)), fraction._id);
    const auto registered = require_value(registry.snapshot());

    // Every change is individually valid and the Field's byte width is the
    // same. Exact retries remain idempotent and keep the catalog revision.
    auto changed = price;
    changed._constraints._minimum = std::int64_t{-6};
    expect_error(registry.register_field(changed), ErrorCode::Conflict);
    changed = price;
    changed._constraints._maximum.reset();
    expect_error(registry.register_field(changed), ErrorCode::Conflict);
    changed = price;
    changed._constraints._units = "lots";
    expect_error(registry.register_field(changed), ErrorCode::Conflict);
    changed = venue;
    changed._constraints._pattern = "[A-Z][A-Z]  "; // Same language, different definition.
    expect_error(registry.register_field(changed), ErrorCode::Conflict);
    EXPECT_EQ(require_value(registry.register_field(price)), price._id);
    EXPECT_EQ(require_value(registry.register_field(venue)), venue._id);
    // Repeating the original double bound is exact after rounding to Float32.
    EXPECT_EQ(require_value(registry.register_field(fraction)), fraction._id);
    EXPECT_EQ(require_value(registry.snapshot())._revision, registered._revision);

    auto attached = require_value(Session::attach(fixture.directory()));
    const auto reopened = attached.registry();
    const auto restoredPrice = require_value(reopened.describe_field(price._id));
    EXPECT_EQ(restoredPrice._constraints._minimum, price._constraints._minimum);
    EXPECT_EQ(restoredPrice._constraints._maximum, price._constraints._maximum);
    EXPECT_EQ(restoredPrice._constraints._units, price._constraints._units);
    EXPECT_EQ(require_value(reopened.describe_field(venue._id))._constraints._pattern,
              venue._constraints._pattern);
    const auto restoredFraction = require_value(reopened.describe_field(fraction._id));
    ASSERT_TRUE(restoredFraction._constraints._minimum);
    EXPECT_EQ(std::get<double>(*restoredFraction._constraints._minimum), static_cast<double>(0.1f));
  }

  TEST(FieldConstraintsTest, NumericBoundsUseExactValuesAndUnitsDoNotScaleTheWire)
  {
    PublicRuntimeFixture fixture;
    auto registry = fixture.created()._creator.registry();
    constexpr auto first = (std::uint64_t{1} << 53) + 1;
    FieldDescriptor count{FieldId{0xee000002}, "Count", EFieldBase::BASE_UINT64, 8};
    count._constraints._minimum = first;
    count._constraints._maximum = first + 1;
    count._constraints._units = "orders";
    FieldDescriptor ratio{FieldId{0xee000003}, "Ratio", EFieldBase::BASE_FLOAT64, 8};
    ratio._constraints._maximum = 2.5;
    MessageDescriptor sample;
    sample._schema = {MessageType{2}, 1};
    sample._name = "Count and ratio";
    sample._fields = {require_value(registry.register_field(count)), require_value(registry.register_field(ratio))};
    const auto schema = require_value(registry.register_message(sample));
    const auto codec = require_value(BinaryPayloadCodec::from_registry(registry, schema, 16));

    // An order count above 2^53 and the inclusive maximum 2.5 retain their
    // ordinary little-endian representations. A double intermediate would
    // round the count down to the immediately preceding, forbidden value.
    const std::vector<std::byte> golden{std::byte{1}, {}, {}, {}, {}, {}, std::byte{0x20}, {},
                                      {}, {}, {}, {}, {}, {}, std::byte{4}, std::byte{0x40}};
    const std::vector<PayloadValue> values{first, 2.5};
    EXPECT_EQ(require_value(codec.encode(values)), golden);
    require_value(codec.validate(golden));
    EXPECT_EQ(require_value(codec.decode(golden)), values);
    require_value(codec.encode({first + 1, -std::numeric_limits<double>::infinity()}));
    expect_error(codec.encode({first - 1, 2.5}), ErrorCode::InvalidArgument);
    expect_error(codec.encode({first + 2, 2.5}), ErrorCode::InvalidArgument);
    expect_error(codec.encode({first, std::numeric_limits<double>::infinity()}), ErrorCode::InvalidArgument);
    expect_error(codec.encode({first, std::numeric_limits<double>::quiet_NaN()}), ErrorCode::InvalidArgument);
    auto belowMinimum = golden;
    belowMinimum[0] = std::byte{0};
    expect_error(codec.validate(belowMinimum), ErrorCode::InvalidArgument);
    expect_error(codec.decode(belowMinimum), ErrorCode::InvalidArgument);
  }

  TEST(FieldConstraintsTest, TextPatternsMatchFullStoredAsciiAndInternedSymbol)
  {
    PublicRuntimeFixture fixture({._symbols = 2});
    auto& created = fixture.created();
    auto registry = created._creator.registry();
    FieldDescriptor venue{FieldId{0xee000002}, "Venue", EFieldBase::BASE_CHARS, 4};
    venue._logical._kind = FieldLogicalKind::FixedAscii;
    venue._constraints._pattern = "[A-Z]{2}  ";
    FieldDescriptor symbol{FieldId{0xee000003}, "Symbol", EFieldBase::BASE_SYMBOL, 4};
    symbol._logical._kind = FieldLogicalKind::Symbol;
    symbol._logical._textLimit = 8;
    symbol._constraints._pattern = "(?:\xc3\xa9|Z)[0-9]";
    MessageDescriptor sample;
    sample._schema = {MessageType{2}, 1};
    sample._name = "Venue and symbol";
    sample._fields = {require_value(registry.register_field(venue)), require_value(registry.register_field(symbol))};
    const auto schema = require_value(registry.register_message(sample));
    auto pools = require_value(created._session.text_pools());
    const std::string matching = "\xc3\xa9" "7";
    const std::string substring = "\xc3\xa9" "7Z";
    require_value(pools.intern_symbol(matching));
    require_value(pools.intern_symbol(substring));
    const auto codec = require_value(BinaryPayloadCodec::from_registry(registry, schema, 8));
    const std::array<PayloadValue, 2> values{FixedAsciiValue{"AB  "}, SymbolValue{matching}};
    const auto encoded = require_value(codec.encode(values));
    EXPECT_EQ(require_value(codec.decode(encoded)), (std::vector<PayloadValue>{values[0], values[1]}));
    expect_error(codec.encode({FixedAsciiValue{"AB C"}, SymbolValue{matching}}), ErrorCode::InvalidArgument);

    // An otherwise valid existing reference must pass the Field's pattern.
    // A mismatch in the last Field leaves every caller output byte intact.
    const std::array<PayloadValue, 2> invalid{values[0], SymbolValue{substring}};
    std::array<std::byte, 8> output;
    output.fill(std::byte{0xa5});
    const auto original = output;
    expect_error(codec.encode_into(invalid, output), ErrorCode::InvalidArgument);
    EXPECT_EQ(output, original);
    auto wrongSymbol = encoded;
    wrongSymbol[4] = std::byte{2};
    expect_error(codec.validate(wrongSymbol), ErrorCode::InvalidArgument);
    expect_error(codec.decode(wrongSymbol), ErrorCode::InvalidArgument);
  }

  TEST(FieldConstraintsTest, NestedConstraintsGuardLiveAdmissionAndSurviveReplay)
  {
    PublicRuntimeFixture fixture({._stringBytes = 128});
    auto& created = fixture.created();
    auto registry = created._creator.registry();
    FieldDescriptor price{FieldId{0xee000002}, "Price", EFieldBase::BASE_INT32, 4};
    price._constraints._minimum = std::int64_t{-5};
    price._constraints._units = "ticks";
    FieldDescriptor note{FieldId{0xee000003}, "Note", EFieldBase::BASE_STRING, 8};
    note._logical._kind = FieldLogicalKind::Utf8String;
    note._logical._textLimit = 16;
    note._constraints._pattern = "[A-Z][0-9]";
    FieldDescriptor entry{FieldId{0xee000004}, "Entry", EFieldBase::BASE_BYTES, 12};
    entry._logical._kind = FieldLogicalKind::Tuple;
    entry._logical._compoundFields = {require_value(registry.register_field(price)),
                                      require_value(registry.register_field(note))};
    entry._constraints._units = "entries";
    MessageDescriptor sample;
    sample._schema = {MessageType{2}, 1};
    sample._name = "EntryMessage";
    sample._fields = {require_value(registry.register_field(entry))};
    const auto schema = require_value(registry.register_message(sample));
    auto pools = require_value(created._session.text_pools());
    require_value(pools.intern_string("R2"));
    require_value(pools.intern_string("xR2"));
    const auto codec = require_value(BinaryPayloadCodec::from_registry(registry, schema, 12));
    const std::vector<PayloadValue> values{TupleValue{{std::int32_t{-5}, Utf8StringValue{"R2"}}}};
    const auto payload = require_value(codec.encode(values));
    expect_error(codec.encode({TupleValue{{std::int32_t{-6}, Utf8StringValue{"R2"}}}}), ErrorCode::InvalidArgument);
    expect_error(codec.encode({TupleValue{{std::int32_t{-5}, Utf8StringValue{"xR2"}}}}), ErrorCode::InvalidArgument);

    auto writer = require_value(created._creator.open_writer(fixture.queues().front()));
    auto consumer = require_value(created._session.attach_task(fixture.consumer_ids().front()));
    auto source = require_value(consumer.open_source_set(fixture.sources().front()));
    const auto id = require_value(created._creator.next_publication_id());
    MessageHeader header;
    header._schema = schema;
    header._payloadBytes = payload.size();
    auto belowMinimum = payload;
    belowMinimum[0] = std::byte{0xfa}; // -6 as a two's-complement little-endian Int32.
    auto wrongString = payload;
    wrongString[4] = std::byte{2}; // Second string exists and fails the whole-text pattern.
    expect_error(writer.send(id, MessageView{header, belowMinimum}), ErrorCode::InvalidArgument);
    expect_error(writer.send(id, MessageView{header, wrongString}), ErrorCode::InvalidArgument);

    const auto sent = require_value(writer.send(id, MessageView{header, payload}));
    ASSERT_EQ(sent._status, AcceptanceStatus::Accepted);
    expect_error(writer.send(id, MessageView{header, wrongString}), ErrorCode::Conflict);
    const auto received = source.receive();
    const auto* delivery = std::get_if<Delivery>(&received);
    ASSERT_NE(delivery, nullptr);
    EXPECT_EQ(delivery->_message._header._queueSequence, 1u);
    const auto copy = require_value(delivery->_message.copy_message(12));
    EXPECT_EQ(require_value(copy.decode(codec)), values);
    require_value(source.acknowledge(delivery->_token));
    require_value(source.close());

    auto attached = require_value(Session::attach(fixture.directory()));
    const auto archive = require_value(LogArchive::capture_live(attached));
    EXPECT_EQ(archive.publication_count(), 1u);
    auto cursor = require_value(archive.publications());
    const auto replay = require_value(cursor.read_next());
    ASSERT_TRUE(replay);
    EXPECT_EQ(replay->_message._header._publication, id);
    EXPECT_EQ(replay->_message._payload, payload);
    auto exact = require_value(archive.catalog());
    auto readPools = require_value(archive.text_pools());
    const auto replayCodec = require_value(BinaryPayloadCodec::from_snapshot(exact, schema, 12, readPools));
    EXPECT_EQ(require_value(replay->_message.decode(replayCodec)), values);
    std::stringstream capture;
    require_value(archive.export_capture(capture));
    auto reader = require_value(MessageCaptureReader::create(capture, 512, 1024));
    const auto exported = require_value(reader.read_next());
    ASSERT_TRUE(exported);
    const auto capturedValues = require_value(
        MessageRecordCodec::decode_binary(exported->view(), replayCodec, attached.identity()));
    EXPECT_EQ(capturedValues, values);

    // Use the archive's definitions to exchange the captured values as text.
    // The resolved string can round-trip through text before Binary encoding
    // refers to its original Session pool entry again.
    const auto textCodec = require_value(TextPayloadCodec::from_snapshot(exact, schema));
    for (const auto format : {PayloadFormat::Json, PayloadFormat::Xml, PayloadFormat::Csv, PayloadFormat::Text})
    {
      SCOPED_TRACE(static_cast<int>(format));
      const auto serialized = require_value(textCodec.serialize(capturedValues, format));
      const auto parsed = require_value(textCodec.parse(serialized, format));
      EXPECT_EQ(parsed, capturedValues);
      EXPECT_EQ(require_value(replayCodec.encode(parsed)), exported->_payload);
    }
    const auto invalidNote = textCodec.parse(R"([[-5,"xR2"]])", PayloadFormat::Json);
    const auto* patternError = std::get_if<Error>(&invalidNote);
    ASSERT_NE(patternError, nullptr);
    EXPECT_EQ(patternError->_code, ErrorCode::InvalidArgument);
    EXPECT_NE(patternError->_message.find("whole-Field pattern"), std::string::npos);

    const auto inspector = require_value(MessageInspector::from_snapshot(attached.identity(), exact, {}, readPools));
    const auto rendered = require_value(inspector.inspect(exported->view()));
    EXPECT_NE(rendered.find("minimum=-5"), std::string::npos);
    EXPECT_NE(rendered.find("pattern=\""), std::string::npos);
    EXPECT_NE(rendered.find("units=\"entries\""), std::string::npos);

    // An alternate snapshot with identical values, sizes and root Field still
    // cannot reinterpret a bound message if the nested Field definition differs.
    const auto nested = std::ranges::find_if(exact._fields, [&](const auto& item)
    {
      return item._descriptor._id == price._id;
    });
    ASSERT_NE(nested, exact._fields.end());
    EXPECT_EQ(nested->_descriptor._constraints._units, price._constraints._units);
    nested->_descriptor._constraints._units = "cents";
    const auto other = require_value(BinaryPayloadCodec::from_snapshot(exact, schema, 12, readPools));
    EXPECT_EQ(require_value(other.decode(payload)), values);
    expect_error(copy.decode(other), ErrorCode::SchemaConflict);
    expect_error(replay->_message.decode(other), ErrorCode::SchemaConflict);
  }
}
