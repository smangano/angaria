// Exercise bounded bytes through admitted public endpoints and archives. The
// test fixture supplies only the Registry setup and temporary Session.
#include "angaria/capture.h"
#include "angaria/inspection.h"
#include "angaria/log.h"
#include "public_runtime_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <sstream>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using test_support::expect_error;
  using test_support::PublicRuntimeFixture;
  using test_support::require_value;

  SchemaId register_frame(PublicRuntimeFixture& fixture, std::uint64_t limit,
                          std::optional<PayloadFormat> format = std::nullopt)
  {
    MessageDescriptor frame;
    frame._schema = {MessageType{2}, 1};
    frame._name = "Frame";
    frame._payloadProfile = PayloadProfile::BoundedBytes;
    frame._maxPayloadBytes = limit;
    frame._payloadFormat = format;
    return require_value(fixture.created()._creator.registry().register_message(frame));
  }

  MessageView frame_view(SchemaId schema, std::span<const std::byte> bytes,
                         PayloadFormat format = PayloadFormat::OpaqueBytes)
  {
    MessageHeader header;
    header._schema = schema;
    header._payloadBytes = bytes.size();
    header._format = format;
    header._flags = 0x12345678;
    return {header, bytes};
  }

  TEST(PublicBoundedBytes, BothReceiveModesPreserveActualLengthsAndCopyLifetime)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      SCOPED_TRACE(static_cast<int>(mode));
      PublicRuntimeFixture fixture({._mode = mode, ._ringCapacity = 2});
      auto& created = fixture.created();
      const auto schema = register_frame(fixture, 66);
      auto writer = require_value(created._creator.open_writer(fixture.queues()[0]));
      auto consumer = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
      auto source = require_value(consumer.open_source_set(fixture.sources()[0]));
      expect_error(BinaryPayloadCodec::from_registry(created._session.registry(), schema, 66),
                   ErrorCode::UnsupportedPolicy);
      const std::array<std::byte, 66> raw{std::byte{0}, std::byte{0xff}, std::byte{0x81}};
      // A one-route record has 160 bytes of framing before the payload.
      // Payload lengths 31, 32 and 33 straddle the 192-byte aligned extent.
      const std::array<std::size_t, 9> lengths{0, 1, 31, 32, 33, 63, 64, 65, 66};
      std::uint64_t sequence{};
      Message saved;
      for (const auto length : lengths)
      {
        SCOPED_TRACE(length);
        const auto payload = std::span{raw}.first(length);
        const auto id = require_value(created._creator.next_publication_id());
        const auto accepted = require_value(writer.send(id, frame_view(schema, payload)));
        EXPECT_EQ(accepted._status, AcceptanceStatus::Accepted);
        EXPECT_EQ(accepted._destinations.at(0)._queueSequence, ++sequence);
        const auto result = source.receive();
        const auto* delivery = std::get_if<Delivery>(&result);
        const auto* message = mode == AcknowledgmentMode::Required
            ? (delivery ? &delivery->_message : nullptr) : std::get_if<MessageView>(&result);
        ASSERT_NE(message, nullptr);
        EXPECT_EQ(message->_header._publication, id);
        EXPECT_EQ(message->_header._schema, schema);
        EXPECT_EQ(message->_header._format, PayloadFormat::OpaqueBytes);
        EXPECT_EQ(message->_header._flags, 0x12345678u);
        EXPECT_EQ(message->_header._payloadBytes, length);
        EXPECT_TRUE(std::ranges::equal(message->_payload, payload));
        if (length == 1)
        {
          // Copy before either acknowledgment or another receive ends the borrow.
          expect_error(message->copy_message(0), ErrorCode::CapacityExceeded);
          saved = require_value(message->copy_message(1));
        }
        if (delivery)
        {
          require_value(source.acknowledge(delivery->_token));
        }
      }
      const auto fixed = fixture.payload(42);
      require_value(writer.send(require_value(created._creator.next_publication_id()), fixture.message(fixed)));
      const auto result = source.receive();
      if (const auto* delivery = std::get_if<Delivery>(&result))
      {
        EXPECT_EQ(delivery->_message._header._format, PayloadFormat::Binary);
        require_value(source.acknowledge(delivery->_token));
      }
      else
      {
        ASSERT_TRUE(std::holds_alternative<MessageView>(result));
        EXPECT_EQ(std::get<MessageView>(result)._header._format, PayloadFormat::Binary);
      }
      require_value(source.close());
      EXPECT_EQ(saved._payload, (std::vector<std::byte>{std::byte{0}}));
      EXPECT_EQ(saved.schema_session(), created._session.identity());
      expect_error(saved.decode(fixture.codecs().front()), ErrorCode::UnsupportedPolicy);
    }
  }

  TEST(PublicBoundedBytes, FreshOversizePrecedesCreditButRetainedComparisonUsesExactBytes)
  {
    PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._ringCapacity = 1, ._publications = 2});
    auto& created = fixture.created();
    const auto schema = register_frame(fixture, 3);
    auto writer = require_value(created._creator.open_writer(fixture.queues()[0]));
    auto consumer = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
    auto source = require_value(consumer.open_source_set(fixture.sources()[0]));
    const std::array base{std::byte{0}, std::byte{1}, std::byte{0xff}, std::byte{0}};
    const auto short_frame = frame_view(schema, std::span{base}.first(3));
    const auto oversized = frame_view(schema, base);
    const auto first = require_value(created._creator.next_publication_id());
    require_value(writer.send(first, short_frame));
    const auto pending = require_value(created._creator.next_publication_id());
    expect_error(writer.send(pending, oversized), ErrorCode::PayloadTooLarge);
    std::array<DestinationOutcome, 1> rows;
    EXPECT_EQ(writer.send(pending, oversized, rows)._error, ErrorCode::PayloadTooLarge);
    auto bad_length = short_frame;
    ++bad_length._header._payloadBytes;
    expect_error(writer.send(pending, bad_length), ErrorCode::InvalidArgument);
    auto wrong_format = short_frame;
    wrong_format._header._format = PayloadFormat::Binary;
    expect_error(writer.send(pending, wrong_format), ErrorCode::UnsupportedPolicy);

    // An exact repeat resolves even with a full Queue. Changed bytes or length
    // conflict with that retained ID, including an oversized equal prefix.
    EXPECT_EQ(require_value(writer.send(first, short_frame))._destinations[0]._queueSequence, 1u);
    expect_error(writer.send(first, oversized), ErrorCode::Conflict);
    auto changed = base;
    changed[2] = std::byte{0x7f};
    expect_error(writer.send(first, frame_view(schema, std::span{changed}.first(3))), ErrorCode::Conflict);
    EXPECT_EQ(require_value(writer.send(pending, short_frame))._destinations[0]._reason, ErrorCode::QueueFull);
    ASSERT_TRUE(std::holds_alternative<MessageView>(source.receive()));
    EXPECT_EQ(require_value(writer.send(pending, short_frame))._destinations[0]._queueSequence, 2u);
    ASSERT_TRUE(std::holds_alternative<MessageView>(source.receive()));
    const auto third = require_value(created._creator.next_publication_id());
    expect_error(writer.send(third, short_frame), ErrorCode::LogFull);
    EXPECT_EQ(require_value(LogArchive::capture_live(created._session)).publication_count(), 2u);
  }

  TEST(PublicBoundedBytes, ArchiveBudgetsAndCaptureKeepActualLengthAndExactSchema)
  {
    PublicRuntimeFixture fixture;
    auto& created = fixture.created();
    const auto schema = register_frame(fixture, 2 * 1048576);
    auto writer = require_value(created._creator.open_writer(fixture.queues()[0]));
    const std::array small{std::byte{0xff}, std::byte{0}, std::byte{0x7f}};
    const std::array<std::byte, 33> large{std::byte{0xff}};
    require_value(writer.send(require_value(created._creator.next_publication_id()), frame_view(schema, small)));
    require_value(writer.send(require_value(created._creator.next_publication_id()), frame_view(schema, large)));
    ArchiveLimits limits;
    limits._maxRecordBytes = 192;
    auto restricted = require_value(LogArchive::capture_live(created._session, limits));
    auto restricted_cursor = require_value(restricted.publications());
    const auto first = require_value(restricted_cursor.read_next());
    ASSERT_TRUE(first);
    EXPECT_TRUE(std::ranges::equal(first->_message._payload, small));
    expect_error(restricted_cursor.read_next(), ErrorCode::CapacityExceeded);

    auto archive = require_value(LogArchive::capture_live(created._session));
    const auto catalog = require_value(archive.catalog());
    auto inspector = require_value(MessageInspector::from_snapshot(archive.session(), catalog));
    std::stringstream stream;
    require_value(archive.export_capture(stream));
    auto reader = require_value(MessageCaptureReader::create(stream, 512, 1024));
    for (const auto span : std::array<std::span<const std::byte>, 2>{small, large})
    {
      const auto record = require_value(reader.read_next());
      ASSERT_TRUE(record);
      EXPECT_EQ(record->_header._format, PayloadFormat::OpaqueBytes);
      EXPECT_EQ(record->_header._schema, schema);
      EXPECT_EQ(record->_header._payloadBytes, span.size());
      EXPECT_TRUE(std::ranges::equal(record->_payload, span));
      const MessageRecordView view{record->_header, record->_payload};
      EXPECT_NE(require_value(inspector.inspect(view)).find("format=opaque_bytes bytes=" + std::to_string(span.size())),
                std::string::npos);
    }
    EXPECT_FALSE(require_value(reader.read_next()));
  }

  TEST(PublicBoundedBytes, ApplicationLabelsSurviveDirectSendRetryReplayAndCapture)
  {
    const std::array original{std::byte{0x38}, std::byte{0x01}, std::byte{0}, std::byte{0xff}};
    for (const auto format : {PayloadFormat::FixTagValue, PayloadFormat::Sbe})
    {
      SCOPED_TRACE(static_cast<int>(format));
      PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._ringCapacity = 1});
      auto& created = fixture.created();
      const auto schema = register_frame(fixture, 8, format);
      EXPECT_EQ(require_value(created._session.registry().describe_message(schema)).payload_format(), format);
      auto writer = require_value(created._creator.open_writer(fixture.queues()[0]));
      auto consumer = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
      auto source = require_value(consumer.open_source_set(fixture.sources()[0]));
      const auto id = require_value(created._creator.next_publication_id());
      const auto frame = frame_view(schema, original, format);

      // The application owns the encoding. Transport checks label and length,
      // then preserves the span even when it contains zeroes or non-text bytes.
      const auto other_format = format == PayloadFormat::FixTagValue ? PayloadFormat::Sbe : PayloadFormat::FixTagValue;
      expect_error(writer.send(id, frame_view(schema, original, other_format)), ErrorCode::UnsupportedPolicy);
      const std::array<std::byte, 9> oversized{};
      expect_error(writer.send(id, frame_view(schema, oversized, format)), ErrorCode::PayloadTooLarge);
      auto wrong_length = frame;
      ++wrong_length._header._payloadBytes;
      expect_error(writer.send(id, wrong_length), ErrorCode::InvalidArgument);

      const auto accepted = require_value(writer.send(id, frame));
      EXPECT_EQ(accepted._status, AcceptanceStatus::Accepted);
      ASSERT_EQ(accepted._destinations.size(), 1u);
      EXPECT_EQ(require_value(writer.send(id, frame))._destinations.at(0)._queueSequence,
                accepted._destinations.at(0)._queueSequence);
      auto changed = original;
      changed.back() = std::byte{0x7f};
      expect_error(writer.send(id, frame_view(schema, changed, format)), ErrorCode::Conflict);
      expect_error(writer.send(id, frame_view(schema, original, other_format)), ErrorCode::Conflict);

      const auto received = source.receive();
      const auto* message = std::get_if<MessageView>(&received);
      ASSERT_NE(message, nullptr);
      EXPECT_EQ(message->_header._publication, id);
      EXPECT_EQ(message->_header._schema, schema);
      EXPECT_EQ(message->_header._format, format);
      EXPECT_EQ(message->_header._payloadBytes, original.size());
      EXPECT_TRUE(std::ranges::equal(message->_payload, original));
      require_value(source.close());

      // Closing ends the live borrow. Replay and capture read the single
      // committed publication, with the original ID and actual payload length.
      auto archive = require_value(LogArchive::capture_live(created._session));
      EXPECT_EQ(archive.publication_count(), 1u);
      auto cursor = require_value(archive.publications());
      const auto replayed = require_value(cursor.read_next());
      ASSERT_TRUE(replayed);
      EXPECT_EQ(replayed->_message._header._publication, id);
      EXPECT_EQ(replayed->_message._header._schema, schema);
      EXPECT_EQ(replayed->_message._header._format, format);
      EXPECT_EQ(replayed->_message._header._payloadBytes, original.size());
      EXPECT_TRUE(std::ranges::equal(replayed->_message._payload, original));

      std::stringstream stream;
      require_value(archive.export_capture(stream));
      auto reader = require_value(MessageCaptureReader::create(stream, 512, 1024));
      const auto captured = require_value(reader.read_next());
      ASSERT_TRUE(captured);
      EXPECT_EQ(captured->_header._publication, id);
      EXPECT_EQ(captured->_header._schema, schema);
      EXPECT_EQ(captured->_header._format, format);
      EXPECT_EQ(captured->_header._payloadBytes, original.size());
      EXPECT_TRUE(std::ranges::equal(captured->_payload, original));
      EXPECT_FALSE(require_value(reader.read_next()));
    }
  }

  TEST(PublicBoundedBytes, PublishingRetryRecoversOriginalBytesAcrossProducerReplacement)
  {
    // Keep the omitted-label cases and exercise each new label through a
    // different retry policy, including the retained-context Partial retry.
    const std::array scenarios{
        std::pair{AcceptancePolicy::AllDestinations, std::optional<PayloadFormat>{}},
        std::pair{AcceptancePolicy::Partial, std::optional<PayloadFormat>{}},
        std::pair{AcceptancePolicy::AllDestinations, std::optional{PayloadFormat::FixTagValue}},
        std::pair{AcceptancePolicy::Partial, std::optional{PayloadFormat::Sbe}}};
    for (const auto& [policy, label] : scenarios)
    {
      const auto format = label.value_or(PayloadFormat::OpaqueBytes);
      SCOPED_TRACE(static_cast<int>(policy));
      SCOPED_TRACE(static_cast<int>(format));
      PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 2, ._ringCapacity = 1});
      auto& created = fixture.created();
      const auto schema = register_frame(fixture, 32, label);
      PublishingQueueSetDescriptor set;
      set._name = "Frames";
      set._owner = fixture.producer_id();
      set._destinations = fixture.queues();
      set._acceptance = policy;
      const auto set_id = require_value(created._creator.registry().register_publishing_set(set));
      require_value(created._creator.registry().activate_publishing_set(set_id));
      auto primary = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
      auto secondary = require_value(created._session.attach_task(fixture.consumer_ids()[1]));
      auto first = require_value(primary.open_source_set(fixture.sources()[0]));
      auto second = require_value(secondary.open_source_set(fixture.sources()[1]));
      const std::array original{std::byte{0}, std::byte{0x90}, std::byte{0xff}};
      const auto view = frame_view(schema, original, format);
      PublicationId id;
      std::optional<LogArchive> frozen;
      {
        auto producer = std::move(created._creator);
        auto blocker = require_value(producer.open_writer(fixture.queues()[1]));
        auto publishing = require_value(producer.open_publishing_set(set_id));
        const auto fixed = fixture.payload(5);
        require_value(blocker.send(require_value(producer.next_publication_id()), fixture.message(fixed)));
        id = require_value(producer.next_publication_id());
        const auto pressured = require_value(publishing.publish(id, view));
        EXPECT_EQ(pressured._destinations.at(1)._reason, ErrorCode::QueueFull);
        ASSERT_TRUE(std::holds_alternative<MessageView>(second.receive()));
        if (policy == AcceptancePolicy::AllDestinations)
        {
          EXPECT_EQ(pressured._status, AcceptanceStatus::Rejected);
          EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(first.receive()));
          EXPECT_EQ(require_value(publishing.publish(id, view))._status, AcceptanceStatus::Accepted);
        }
        else
        {
          EXPECT_EQ(pressured._status, AcceptanceStatus::Partial);
        }
        auto delivered = first.receive();
        ASSERT_TRUE(std::holds_alternative<MessageView>(delivered));
        EXPECT_EQ(std::get<MessageView>(delivered)._header._format, format);
        EXPECT_TRUE(std::ranges::equal(std::get<MessageView>(delivered)._payload, original));
        frozen.emplace(require_value(LogArchive::capture_live(created._session)));
      }
      auto replacement = require_value(created._session.attach_task(fixture.producer_id()));
      auto publisher = require_value(replacement.open_publishing_set(set_id));
      if (policy == AcceptancePolicy::Partial)
      {
        std::array<DestinationOutcome, 2> rows;
        EXPECT_EQ(publisher.retry(id, std::array{fixture.queues()[1]}, rows)._status, PublicationStatus::Accepted);
      }
      EXPECT_EQ(require_value(publisher.publish(id, view))._status, AcceptanceStatus::Accepted);
      auto delivered = second.receive();
      ASSERT_TRUE(std::holds_alternative<MessageView>(delivered));
      EXPECT_EQ(std::get<MessageView>(delivered)._header._format, format);
      EXPECT_TRUE(std::ranges::equal(std::get<MessageView>(delivered)._payload, original));
      EXPECT_EQ(std::get<MessageView>(delivered)._header._publication, id);

      LogFilter filter;
      filter._schema = schema;
      auto before = require_value(frozen->publications(filter));
      const auto original_record = require_value(before.read_next());
      ASSERT_TRUE(original_record);
      EXPECT_EQ(original_record->_message._header._format, format);
      EXPECT_EQ(original_record->_destinations.at(1)._acceptance,
                policy == AcceptancePolicy::Partial ? DestinationStatus::Rejected : DestinationStatus::Accepted);
      auto after = require_value(LogArchive::capture_live(created._session));
      filter._queue = fixture.queues()[1];
      auto cursor = require_value(after.publications(filter));
      const auto accepted = require_value(cursor.read_next());
      ASSERT_TRUE(accepted);
      EXPECT_EQ(accepted->_message._header._format, format);
      EXPECT_TRUE(std::ranges::equal(accepted->_message._payload, original));
      EXPECT_EQ(accepted->_message._header._publication, id);
      EXPECT_EQ(accepted->_destinations.at(1)._queueSequence, 2u);
      EXPECT_FALSE(require_value(cursor.read_next()));
    }
  }
}
