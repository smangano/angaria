// Public producer status observes committed storage separately from Queue
// credit and processing. All capacity changes come from real endpoint sends.
// An independent Session can observe the storage while the Task stays attached.
#include "public_multi_source_fixture.h"
#include "public_runtime_fixture.h"
#include "queue_pressure_sampling.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <latch>
#include <thread>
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

  TEST(PublicProducerCapacity, ObserverKeepsLiveProducerOwnershipAndAppliesReservationLimits)
  {
    PublicRuntimeFixture fixture;
    auto& producer = fixture.created()._creator;
    const auto producerId = fixture.producer_id();
    auto observer = require_value(Session::attach(fixture.directory()));
    expect_error(observer.recorded_producer_status(producerId), ErrorCode::InvalidState);
    // An operator query during setup did not seal the catalog.
    require_value(producer.registry().register_task(TaskDescriptor{"MoreSetup"}));
    auto writer = require_value(producer.open_writer(fixture.queues().front()));
    expect_error(observer.recorded_producer_status(TaskId{}), ErrorCode::InvalidArgument);
    expect_error(observer.recorded_producer_status(producerId, {._maxRecords = 0}), ErrorCode::InvalidArgument);
    expect_error(observer.recorded_producer_status(TaskId{255}), ErrorCode::NotFound);
    expect_error(observer.recorded_producer_status(fixture.consumer_ids().front()), ErrorCode::NotActive);
    // An empty log still reserves its full bounded index at reader open.
    expect_error(observer.recorded_producer_status(producerId, {._maxBytes = 1048575}), ErrorCode::CapacityExceeded);
    expect_error(observer.recorded_producer_status(producerId, {._maxRecords = 255}), ErrorCode::CapacityExceeded);
    const auto empty = require_value(observer.recorded_producer_status(producerId, {1048576, 256}));
    EXPECT_EQ(empty._capacity._usedBytes, 0u);
    EXPECT_EQ(empty._capacity._usedRecords, 0u);
    EXPECT_EQ(empty._capacity._remainingBytes, empty._capacity._reservedBytes);
    EXPECT_EQ(empty._capacity._remainingRecords, 256u);
    EXPECT_FALSE(empty._firstPublication);
    EXPECT_FALSE(empty._lastPublication);
    ASSERT_EQ(empty._queues.size(), 1u);
    EXPECT_EQ(empty._queues[0]._firstSequence, 0u);
    EXPECT_EQ(empty._queues[0]._lastSequence, 0u);

    const auto payload = fixture.payload(29);
    const auto id = require_value(producer.next_publication_id());
    ASSERT_EQ(require_value(writer.send(id, fixture.message(payload)))._status, AcceptanceStatus::Accepted);
    const auto observed = require_value(observer.recorded_producer_status(producerId));
    const auto owned = require_value(producer.producer_capacity());
    EXPECT_EQ(observed._capacity._usedBytes, owned._usedBytes);
    EXPECT_EQ(observed._capacity._remainingBytes, owned._remainingBytes);
    EXPECT_EQ(observed._capacity._usedRecords, 1u);
    EXPECT_EQ(observed._capacity._remainingRecords, 255u);
    EXPECT_EQ(observed._firstPublication, id);
    EXPECT_EQ(observed._lastPublication, id);
    ASSERT_EQ(observed._queues.size(), 1u);
    EXPECT_EQ(observed._queues[0]._queue, writer.id());
    EXPECT_EQ(observed._queues[0]._firstSequence, 1u);
    EXPECT_EQ(observed._queues[0]._lastSequence, 1u);
    EXPECT_FALSE(observed._queues[0]._hasExpiredHistory);
    EXPECT_EQ(require_value(producer.next_publication_id())._producer, id._producer);
  }

  TEST(QueuePressureSampling, ExhaustsRetriesOnChangingCreditAndStopsOnRetirement)
  {
    std::uint64_t reads{};
    const auto changing = [&] { return ++reads; };
    const auto busy = detail::sample_credit(changing, [] { return true; });
    EXPECT_EQ(busy._state, detail::CreditSampleState::Busy);
    EXPECT_EQ(reads, 8u);

    reads = 0;
    const auto retired = detail::sample_credit(changing, [] { return false; });
    EXPECT_EQ(retired._state, detail::CreditSampleState::Retired);
    EXPECT_EQ(reads, 1u);

    const std::array snapshots{1u, 2u, 3u, 3u};
    reads = 0;
    const auto stable = detail::sample_credit([&] { return snapshots.at(reads++); }, [] { return true; });
    EXPECT_EQ(stable._state, detail::CreditSampleState::Stable);
    EXPECT_EQ(stable._returned, 3u);
    EXPECT_EQ(reads, 4u);
  }

  TEST(PublicProducerCapacity, PressureSamplesKeepCoherentCreditWhileConsumerAdvances)
  {
    constexpr std::uint64_t count = 128;
    PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._ringCapacity = count});
    auto& session = fixture.created()._session;
    auto& producer = fixture.created()._creator;
    const auto queue = fixture.queues().front();
    auto writer = require_value(producer.open_writer(queue));
    auto consumer = require_value(session.attach_task(fixture.consumer_ids().front()));
    auto input = require_value(consumer.open_source_set(fixture.sources().front()));
    auto observer = require_value(Session::attach(fixture.directory()));
    const auto payload = fixture.payload(11);
    for (std::uint64_t i = 0; i < count; ++i)
    {
      const auto sent = require_value(writer.send(require_value(producer.next_publication_id()), fixture.message(payload)));
      ASSERT_EQ(sent._status, AcceptanceStatus::Accepted);
    }

    // The observer takes an independent attachment while the peer returns
    // transport slots. A stable cut must conserve the original credits.
    std::latch sampleStarted{1};
    bool consumerValid = true;
    std::jthread receiver([&]
    {
      sampleStarted.wait();
      for (std::uint64_t sequence = 1; sequence <= count; ++sequence)
      {
        const auto event = input.receive();
        const auto* message = std::get_if<MessageView>(&event);
        consumerValid = consumerValid && message && message->_header._queueSequence == sequence;
        std::this_thread::yield();
      }
    });
    sampleStarted.count_down();
    for (unsigned i = 0; i != 32; ++i)
    {
      const auto sample = observer.queue_pressure(queue);
      if (const auto* error = std::get_if<Error>(&sample))
      {
        EXPECT_EQ(error->_code, ErrorCode::OperationBusy);
      }
      else
      {
        const auto& status = std::get<QueuePressureStatus>(sample);
        EXPECT_EQ(status._acceptedSequence, count);
        EXPECT_LE(status._returnedSequence, count);
        EXPECT_EQ(status._unreturned, count - status._returnedSequence);
        EXPECT_EQ(status._availableCredits, status._returnedSequence);
        EXPECT_FALSE(status._ephemeralGeneration);
      }
    }
    receiver.join();
    EXPECT_TRUE(consumerValid);
    EXPECT_EQ(require_value(observer.queue_pressure(queue))._availableCredits, count);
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
    const auto first = require_value(producer.next_publication_id());
    ASSERT_EQ(require_value(writer.send(first, message))._status, AcceptanceStatus::Accepted);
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

    auto observer = require_value(Session::attach(fixture.directory()));
    const auto status = require_value(observer.recorded_producer_status(fixture.producer_id()));
    EXPECT_EQ(status._capacity._usedRecords, 3u);
    EXPECT_EQ(status._firstPublication, first);
    EXPECT_EQ(status._lastPublication, publication);
    ASSERT_EQ(status._queues.size(), 2u);
    EXPECT_EQ(status._queues[0]._queue, blocked);
    EXPECT_EQ(status._queues[0]._firstSequence, 1u);
    EXPECT_EQ(status._queues[0]._lastSequence, 2u);
    EXPECT_EQ(status._queues[1]._queue, fixture.queues().back());
    EXPECT_EQ(status._queues[1]._firstSequence, 1u);
    EXPECT_EQ(status._queues[1]._lastSequence, 1u);
  }

  TEST(PublicProducerCapacity, ObserverShowsTheRetainedDiskFloorWithoutHoldingItOpen)
  {
    PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._diskLimitedSegmentBytes = 8192});
    auto& created = fixture.created();
    auto& producer = created._creator;
    auto writer = require_value(producer.open_writer(fixture.queues().front()));
    auto consumer = require_value(created._session.attach_task(fixture.consumer_ids().front()));
    auto source = require_value(consumer.open_source_set(fixture.sources().front()));
    auto observer = require_value(Session::attach(fixture.directory()));
    const auto payload = fixture.payload(31);
    const auto message = fixture.message(payload);
    for (std::uint64_t sequence = 1; sequence <= 64; ++sequence)
    {
      const auto id = require_value(producer.next_publication_id());
      ASSERT_EQ(require_value(writer.send(id, message))._destinations.front()._queueSequence, sequence);
      ASSERT_TRUE(std::holds_alternative<MessageView>(source.receive()));
    }
    const auto before = require_value(observer.recorded_producer_status(fixture.producer_id()));
    EXPECT_EQ(before._capacity._usedRecords, 64u);
    expect_error(observer.recorded_producer_status(fixture.producer_id(), {._maxRecords = 63}),
                 ErrorCode::CapacityExceeded);
    require_value(source.close());
    // The returned status owns scalar observations, not a retention guard.
    const auto reclaimed = require_value(writer.reclaim_recorded_prefix(63));
    ASSERT_GT(reclaimed._reclaimedBytes, 0u);
    const auto after = require_value(observer.recorded_producer_status(fixture.producer_id()));
    const auto owned = require_value(producer.producer_capacity());
    EXPECT_TRUE(after._capacity._diskLimited);
    EXPECT_FALSE(after._capacity._allocatedBytes);
    EXPECT_EQ(after._capacity._usedBytes, owned._usedBytes);
    EXPECT_EQ(after._capacity._usedRecords, owned._usedRecords);
    EXPECT_LT(after._capacity._usedRecords, before._capacity._usedRecords);
    EXPECT_EQ(after._firstPublication, reclaimed._retained._firstPublication);
    EXPECT_EQ(after._lastPublication, reclaimed._retained._lastPublication);
    ASSERT_EQ(after._queues.size(), 1u);
    EXPECT_EQ(after._queues[0]._firstSequence, reclaimed._retained._firstQueueSequence);
    EXPECT_EQ(after._queues[0]._lastSequence, 64u);
    EXPECT_TRUE(after._queues[0]._hasExpiredHistory);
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
