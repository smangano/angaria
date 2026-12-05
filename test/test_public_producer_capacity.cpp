// Public producer status observes committed storage separately from Queue
// credit and processing. All capacity changes come from real endpoint sends.
#include "public_multi_source_fixture.h"
#include "public_runtime_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  using test_support::expect_error;
  using test_support::PublicMultiSourceFixture;
  using test_support::PublicRuntimeFixture;
  using test_support::require_value;

  void expect_capacity(const Task& task, std::uint64_t usedBytes, std::uint64_t reservedBytes,
                       std::uint64_t usedRecords, std::uint64_t reservedRecords)
  {
    const auto capacity = require_value(task.producer_capacity());
    EXPECT_EQ(capacity._usedBytes, usedBytes);
    EXPECT_EQ(capacity._reservedBytes, reservedBytes);
    EXPECT_EQ(capacity._remainingBytes, reservedBytes - usedBytes);
    EXPECT_EQ(capacity._usedRecords, usedRecords);
    EXPECT_EQ(capacity._reservedRecords, reservedRecords);
    EXPECT_EQ(capacity._remainingRecords, reservedRecords - usedRecords);
  }

  TEST(PublicProducerCapacity, QueryDuringSetupDoesNotSealAndIdOnlyTasksHaveNoCapacity)
  {
    PublicRuntimeFixture fixture;
    auto& created = fixture.created();
    auto& producer = created._creator;
    expect_error(producer.producer_capacity(), ErrorCode::InvalidState);
    // The caller can still register a Task after the failed setup query.
    require_value(producer.registry().register_task(TaskDescriptor{"MoreSetup"}));
    auto writer = require_value(producer.open_writer(fixture.queues().front()));
    EXPECT_EQ(writer.id(), fixture.queues().front());
    expect_capacity(producer, 0, 1044480, 0, 256);
    EXPECT_EQ(require_value(producer.next_publication_id())._sequence, 1u);
    expect_capacity(producer, 0, 1044480, 0, 256);

    auto consumer = require_value(created._session.attach_task(fixture.consumer_ids().front()));
    expect_error(consumer.producer_capacity(), ErrorCode::NotActive);
    EXPECT_EQ(require_value(consumer.next_publication_id())._sequence, 1u);
    expect_error(consumer.producer_capacity(), ErrorCode::NotActive);
  }

  TEST(PublicProducerCapacity, RecordLimitRemainsAfterReceiptAcknowledgmentAndProducerReplacement)
  {
    PublicRuntimeFixture fixture({._ringCapacity = 1, ._publications = 2});
    auto& created = fixture.created();
    auto& producer = created._creator;
    const auto producerId = producer.claim()._task;
    std::optional<QueueWriter> writer(require_value(producer.open_writer(fixture.queues().front())));
    auto consumer = require_value(created._session.attach_task(fixture.consumer_ids().front()));
    auto source = require_value(consumer.open_source_set(fixture.sources().front()));
    const auto payload = fixture.payload(17);
    const auto message = fixture.message(payload);
    const auto first = require_value(producer.next_publication_id());
    ASSERT_EQ(require_value(writer->send(first, message))._status, AcceptanceStatus::Accepted);
    expect_capacity(producer, 192, 1044480, 1, 2);

    // Exact repeats resolve the previous acceptance. A fresh ID with no
    // Queue credit remains unaccepted. Neither attempt consumes storage.
    const auto pending = require_value(producer.next_publication_id());
    EXPECT_EQ(require_value(writer->send(first, message))._destinations.front()._queueSequence, 1u);
    EXPECT_EQ(require_value(writer->send(pending, message))._destinations.front()._reason, ErrorCode::QueueFull);
    expect_capacity(producer, 192, 1044480, 1, 2);
    const auto delivery = std::get<Delivery>(source.receive());
    expect_capacity(producer, 192, 1044480, 1, 2);
    require_value(source.acknowledge(delivery._token));
    expect_capacity(producer, 192, 1044480, 1, 2);

    ASSERT_EQ(require_value(writer->send(pending, message))._status, AcceptanceStatus::Accepted);
    require_value(source.acknowledge(std::get<Delivery>(source.receive())._token));
    const auto extra = require_value(producer.next_publication_id());
    expect_error(writer->send(extra, message), ErrorCode::LogFull);
    expect_capacity(producer, 384, 1044480, 2, 2);

    writer.reset();
    {
      auto closing = std::move(created._creator);
    }
    auto replacement = require_value(created._session.attach_task(producerId));
    EXPECT_GT(replacement.claim()._incarnation, first._producer._incarnation);
    // A replacement can reconstruct status before opening any Queue writer.
    expect_capacity(replacement, 384, 1044480, 2, 2);
    EXPECT_EQ(require_value(replacement.next_publication_id())._sequence, 1u);
  }

  TEST(PublicProducerCapacity, ByteLimitCanBeExhaustedWithARecordSlotAndQueueCreditRemaining)
  {
    // One 128-byte direct payload occupies 320 aligned bytes including record
    // framing. Reserve room for two such records and three record slots.
    PublicRuntimeFixture fixture({._ringCapacity = 3, ._publications = 3, ._producerBytes = 4736});
    auto& producer = fixture.created()._creator;
    MessageDescriptor descriptor;
    descriptor._schema = {MessageType{2}, 1};
    descriptor._name = "Frame";
    descriptor._payloadProfile = PayloadProfile::BoundedBytes;
    descriptor._maxPayloadBytes = 128;
    MessageHeader header;
    header._schema = require_value(producer.registry().register_message(descriptor));
    header._format = PayloadFormat::OpaqueBytes;
    const std::array<std::byte, 128> payload{};
    header._payloadBytes = payload.size();
    const MessageView message{header, payload};
    auto writer = require_value(producer.open_writer(fixture.queues().front()));

    expect_capacity(producer, 0, 640, 0, 3);
    ASSERT_EQ(require_value(writer.send(require_value(producer.next_publication_id()), message))._status,
              AcceptanceStatus::Accepted);
    expect_capacity(producer, 320, 640, 1, 3);
    ASSERT_EQ(require_value(writer.send(require_value(producer.next_publication_id()), message))._status,
              AcceptanceStatus::Accepted);
    expect_capacity(producer, 640, 640, 2, 3);
    expect_error(writer.send(require_value(producer.next_publication_id()), message), ErrorCode::LogFull);
    expect_capacity(producer, 640, 640, 2, 3);
  }

  TEST(PublicProducerCapacity, PartialRetryWithANewDestinationAddsOnePhysicalRecord)
  {
    PublicRuntimeFixture fixture({._outputs = 2, ._ringCapacity = 1});
    auto& created = fixture.created();
    auto& producer = created._creator;
    auto registry = producer.registry();
    PublishingQueueSetDescriptor set;
    set._name = "Partial";
    set._owner = fixture.producer_id();
    set._destinations = fixture.queues();
    set._acceptance = AcceptancePolicy::Partial;
    const auto id = require_value(registry.register_publishing_set(set));
    require_value(registry.activate_publishing_set(id));
    auto publisher = require_value(producer.open_publishing_set(id));
    const auto blocked = fixture.queues().front();
    auto writer = require_value(producer.open_writer(blocked));
    auto consumer = require_value(created._session.attach_task(fixture.consumer_ids().front()));
    auto source = require_value(consumer.open_source_set(fixture.sources().front()));
    const auto payload = fixture.payload(22);
    const auto message = fixture.message(payload);
    ASSERT_EQ(require_value(writer.send(require_value(producer.next_publication_id()), message))._status,
              AcceptanceStatus::Accepted);
    const auto publication = require_value(producer.next_publication_id());
    std::array<DestinationOutcome, 2> outcomes{};
    ASSERT_EQ(publisher.publish(publication, message, outcomes)._status, PublicationStatus::Partial);
    expect_capacity(producer, 448, 1044480, 2, 256);
    EXPECT_EQ(publisher.retry(publication, std::array{blocked}, outcomes)._status, PublicationStatus::Partial);
    expect_capacity(producer, 448, 1044480, 2, 256);

    require_value(source.acknowledge(std::get<Delivery>(source.receive())._token));
    // A successful retry adds a route record under the original publication ID.
    ASSERT_EQ(publisher.retry(publication, std::array{blocked}, outcomes)._status, PublicationStatus::Accepted);
    expect_capacity(producer, 640, 1044480, 3, 256);
    EXPECT_EQ(publisher.retry(publication, std::array{blocked}, outcomes)._status, PublicationStatus::Accepted);
    expect_capacity(producer, 640, 1044480, 3, 256);
  }

  TEST(PublicProducerCapacity, DistinctProducersKeepIndependentOccupancyWhileOnePeerStalls)
  {
    angaria::test_support::MultiSourceConfiguration configuration;
    configuration._priorities = {1, 2};
    configuration._ringCapacity = 2;
    configuration._publications = 2;
    PublicMultiSourceFixture fixture(configuration);
    // Leave the shared Source unopened so both Queues retain their credit use.
    fixture.send_value(0, 1);
    fixture.send_value(0, 2);
    expect_capacity(fixture.producer(0), 384, 1044480, 2, 2);
    expect_capacity(fixture.producer(1), 0, 1044480, 0, 2);
    fixture.send_value(1, 3);
    expect_capacity(fixture.producer(0), 384, 1044480, 2, 2);
    expect_capacity(fixture.producer(1), 192, 1044480, 1, 2);
  }
}
