// Public Publishing examples use real Queue credit and the same producer
// stream as direct sends. Required Sources acknowledge explicitly; None
// Sources return borrowed MessageViews without processing receipts.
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
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using angaria::test_support::expect_error;
  using angaria::test_support::PublicRuntimeFixture;
  using angaria::test_support::public_message;
  using angaria::test_support::require_value;

  PublishingQueueSetId register_publishing(PublicRuntimeFixture& fixture, std::string name,
      std::vector<QueueId> destinations, bool active = true)
  {
    auto registry = fixture.created()._creator.registry();
    PublishingQueueSetDescriptor descriptor;
    descriptor._name = std::move(name);
    descriptor._owner = fixture.producer_id();
    descriptor._destinations = std::move(destinations);
    const auto id = require_value(registry.register_publishing_set(descriptor));
    if (active)
    {
      require_value(registry.activate_publishing_set(id));
    }
    return id;
  }

  void expect_accepted_rows(const PublicationReport& report, PublicationId publication,
      std::span<const QueueId> queues, std::span<const std::uint64_t> sequences)
  {
    EXPECT_EQ(report._error, ErrorCode::None);
    EXPECT_EQ(report._publication, publication);
    EXPECT_EQ(report._status, PublicationStatus::Accepted);
    EXPECT_EQ(report._requiredCapacity, queues.size());
    ASSERT_EQ(report._destinations.size(), queues.size());
    ASSERT_EQ(queues.size(), sequences.size());
    for (std::size_t index = 0; index != queues.size(); ++index)
    {
      const auto& row = report._destinations[index];
      EXPECT_EQ(row._queue, queues[index]);
      EXPECT_EQ(row._status, DestinationStatus::Accepted);
      EXPECT_EQ(row._reason, ErrorCode::None);
      EXPECT_EQ(row._queueSequence, sequences[index]);
    }
  }

  void expect_rejected_row(const DestinationOutcome& row, QueueId queue, ErrorCode reason)
  {
    EXPECT_EQ(row._queue, queue);
    EXPECT_EQ(row._status, DestinationStatus::Rejected);
    EXPECT_EQ(row._reason, reason);
    EXPECT_FALSE(row._queueSequence);
  }

  void expect_message(const MessageView& message, const MessageView& sent, PublicationId publication,
                      QueueId queue, std::uint64_t sequence, TaskClaim consumer)
  {
    EXPECT_EQ(message._header._publication, publication);
    EXPECT_EQ(message._header._schema, sent._header._schema);
    EXPECT_EQ(message._header._format, sent._header._format);
    EXPECT_EQ(message._header._flags, sent._header._flags);
    EXPECT_EQ(message._header._payloadBytes, sent._header._payloadBytes);
    EXPECT_EQ(message._header._queue, queue);
    EXPECT_EQ(message._header._queueSequence, sequence);
    EXPECT_EQ(message._header._consumer, consumer);
    EXPECT_TRUE(message._header._enqueuedAt);
    EXPECT_TRUE(message._header._dequeuedAt);
    EXPECT_TRUE(std::ranges::equal(message._payload, sent._payload));
  }

  TEST(PublicPublishing, InvalidOpeningsLeaveTheCatalogAvailableForActivation)
  {
    PublicRuntimeFixture fixture({._outputs = 2});
    auto& producer = fixture.created()._creator;
    auto consumer = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[0]));
    const auto publishing = register_publishing(fixture, "Broadcast", fixture.queues(), false);

    expect_error(producer.open_publishing_set(PublishingQueueSetId::Invalid), ErrorCode::InvalidArgument);
    expect_error(producer.open_publishing_set(PublishingQueueSetId{60000}), ErrorCode::NotFound);
    expect_error(producer.open_publishing_set("UnknownBroadcast"), ErrorCode::NotFound);
    expect_error(consumer.open_publishing_set(publishing), ErrorCode::WrongOwner);
    expect_error(consumer.open_publishing_set("Broadcast"), ErrorCode::WrongOwner);
    expect_error(producer.open_publishing_set(publishing), ErrorCode::NotActive);
    // A rejected opening must leave the Registry editable. The producer
    // activates the same set and then opens it by either public identifier.
    require_value(producer.registry().activate_publishing_set(publishing));
    EXPECT_EQ(require_value(producer.open_publishing_set(publishing)).id(), publishing);
    EXPECT_EQ(require_value(producer.open_publishing_set("Broadcast")).id(), publishing);
    expect_error(consumer.open_publishing_set(publishing), ErrorCode::WrongOwner);
  }

  TEST(PublicPublishing, RejectedPartialRegistrationLeavesAllDestinationAndDirectAdmissionAvailable)
  {
    PublicRuntimeFixture fixture({._outputs = 2});
    auto& producer = fixture.created()._creator;
    auto registry = producer.registry();
    PublishingQueueSetDescriptor descriptor;
    descriptor._name = "LaterPolicy";
    descriptor._owner = fixture.producer_id();
    descriptor._destinations = fixture.queues();
    descriptor._acceptance = AcceptancePolicy::Partial;
    expect_error(registry.register_publishing_set(descriptor), ErrorCode::UnsupportedPolicy);
    const auto active = register_publishing(fixture, "AllDestinations", fixture.queues());
    // The unsupported definition leaves no registered set and the same
    // producer can still open its eligible direct and Publishing endpoints.
    expect_error(registry.find_publishing_set(descriptor._name), ErrorCode::NotFound);
    EXPECT_EQ(require_value(producer.open_writer(fixture.queues()[0])).id(), fixture.queues()[0]);
    EXPECT_EQ(require_value(producer.open_publishing_set(active)).id(), active);
  }

  TEST(PublicPublishing, OneFullDestinationRejectsAllAndReturnedCreditAllowsTheSameId)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      SCOPED_TRACE(static_cast<unsigned>(mode));
      PublicRuntimeFixture fixture({._mode = mode, ._outputs = 2, ._ringCapacity = 1});
      const auto q0 = fixture.queues()[0];
      const auto q1 = fixture.queues()[1];
      const std::array order{q1, q0};
      const auto publishing = register_publishing(fixture, "ReverseOrder", {q1, q0});
      auto& producer = fixture.created()._creator;
      auto publisher = require_value(producer.open_publishing_set(publishing));
      auto direct0 = require_value(producer.open_writer(q0));
      auto direct1 = require_value(producer.open_writer(q1));
      auto consumer0 = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[0]));
      auto consumer1 = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[1]));
      auto source0 = require_value(consumer0.open_source_set(fixture.sources()[0]));
      auto source1 = require_value(consumer1.open_source_set(fixture.sources()[1]));
      const auto originalBytes = fixture.payload(11);
      const auto publishedBytes = fixture.payload(22);
      const auto originalId = require_value(producer.next_publication_id());
      const auto original = require_value(direct0.send(originalId, fixture.message(originalBytes)));
      ASSERT_EQ(original._status, AcceptanceStatus::Accepted);
      ASSERT_EQ(original._destinations.size(), 1u);
      EXPECT_EQ(original._destinations[0]._queueSequence, 1u);

      const auto publication = require_value(producer.next_publication_id());
      const auto message = fixture.message(publishedBytes);
      std::array<DestinationOutcome, 2> rows;
      const auto blocked = publisher.publish(publication, message, rows);
      ASSERT_EQ(blocked._error, ErrorCode::None);
      EXPECT_EQ(blocked._publication, publication);
      EXPECT_EQ(blocked._status, PublicationStatus::Rejected);
      EXPECT_EQ(blocked._requiredCapacity, 2u);
      ASSERT_EQ(blocked._destinations.size(), 2u);
      expect_rejected_row(rows[0], q1, ErrorCode::AcceptanceAborted);
      expect_rejected_row(rows[1], q0, ErrorCode::QueueFull);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source1.receive()));
      const auto unaccepted = require_value(producer.publication_status(publication));
      EXPECT_EQ(unaccepted._status, AcceptanceStatus::Rejected);
      EXPECT_TRUE(unaccepted._destinations.empty());

      // The first receive returns transport credit. With Required processing
      // the original message stays pinned until its own token is acknowledged.
      const auto initial = source0.receive();
      EXPECT_EQ(public_message(initial)._header._publication, originalId);
      EXPECT_EQ(std::holds_alternative<Delivery>(initial), mode == AcknowledgmentMode::Required);
      constexpr DestinationOutcome sentinel{QueueId{99}, DestinationStatus::Unknown, ErrorCode::IoError, 999};
      std::array shortOutput{sentinel};
      const auto tooSmall = publisher.publish(publication, message, shortOutput);
      EXPECT_EQ(tooSmall._error, ErrorCode::OutputBufferTooSmall);
      EXPECT_EQ(tooSmall._requiredCapacity, 2u);
      EXPECT_TRUE(tooSmall._destinations.empty());
      EXPECT_EQ(shortOutput[0]._queue, sentinel._queue);
      EXPECT_EQ(shortOutput[0]._status, sentinel._status);
      EXPECT_EQ(shortOutput[0]._reason, sentinel._reason);
      EXPECT_EQ(shortOutput[0]._queueSequence, sentinel._queueSequence);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source1.receive()));
      // The frozen accepted prefix still contains only the original direct
      // send after both the credit rejection and the short-buffer error.
      EXPECT_EQ(require_value(LogArchive::capture_live(fixture.created()._session)).publication_count(), 1u);

      const std::array<std::uint64_t, 2> sequences{1, 2};
      expect_accepted_rows(publisher.publish(publication, message, rows), publication, order, sequences);
      const auto delivered1 = source1.receive();
      const auto observation1 = public_message(delivered1);
      expect_message(observation1, message, publication, q1, 1, consumer1.claim());
      if (mode == AcknowledgmentMode::Required)
      {
        ASSERT_TRUE(std::holds_alternative<Delivery>(delivered1));
        EXPECT_EQ(require_value(direct0.acknowledged_sequence()), 0u);
        EXPECT_EQ(require_value(direct1.acknowledged_sequence()), 0u);
        require_value(source1.acknowledge(std::get<Delivery>(delivered1)._token));
        EXPECT_EQ(require_value(direct1.acknowledged_sequence()), 1u);
        EXPECT_EQ(require_value(direct0.acknowledged_sequence()), 0u);
        require_value(source0.acknowledge(std::get<Delivery>(initial)._token));
        EXPECT_EQ(require_value(direct0.acknowledged_sequence()), 1u);
      }
      else
      {
        EXPECT_TRUE(std::holds_alternative<MessageView>(delivered1));
        expect_error(direct0.acknowledged_sequence(), ErrorCode::UnsupportedPolicy);
        expect_error(direct1.acknowledged_sequence(), ErrorCode::UnsupportedPolicy);
      }
      const auto delivered0 = source0.receive();
      const auto observation0 = public_message(delivered0);
      expect_message(observation0, message, publication, q0, 2, consumer0.claim());
      EXPECT_EQ(observation0._header._publishedAt, observation1._header._publishedAt);
      if (mode == AcknowledgmentMode::Required)
      {
        ASSERT_TRUE(std::holds_alternative<Delivery>(delivered0));
        require_value(source0.acknowledge(std::get<Delivery>(delivered0)._token));
        EXPECT_EQ(require_value(direct0.acknowledged_sequence()), 2u);
        EXPECT_EQ(require_value(direct1.acknowledged_sequence()), 1u);
      }
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source0.receive()));
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source1.receive()));
    }
  }

  TEST(PublicPublishing, AcceptedIdsKeepTheirEndpointAndOrderedSnapshotAcrossStatusAndDuplicates)
  {
    PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 2, ._ringCapacity = 4});
    const auto q0 = fixture.queues()[0];
    const auto q1 = fixture.queues()[1];
    const std::array ordered{q1, q0};
    const std::array singleton{q0};
    const auto firstSet = register_publishing(fixture, "Both", {q1, q0});
    const auto secondSet = register_publishing(fixture, "OnlyFirst", {q0});
    auto& producer = fixture.created()._creator;
    const auto snapshot = require_value(producer.registry().snapshot());
    const auto definition = std::ranges::find(snapshot._publishing, firstSet, &PublishingSnapshot::_id);
    ASSERT_NE(definition, snapshot._publishing.end());
    ASSERT_GT(definition->_topologyRevision, 0u);
    auto direct = require_value(producer.open_writer(q0));
    auto publisher = require_value(producer.open_publishing_set(firstSet));
    auto other = require_value(producer.open_publishing_set(secondSet));
    const auto bytes = fixture.payload(43);
    const auto changed = fixture.payload(44);
    const auto message = fixture.message(bytes);
    const auto publication = require_value(producer.next_publication_id());
    std::array<DestinationOutcome, 3> rows;
    rows[2] = {QueueId{99}, DestinationStatus::Unknown, ErrorCode::IoError, 999};
    const auto accepted = publisher.publish(publication, message, rows);
    const std::array<std::uint64_t, 2> initialSequences{1, 1};
    expect_accepted_rows(accepted, publication, ordered, initialSequences);
    EXPECT_EQ(accepted._topologyRevision, definition->_topologyRevision);
    EXPECT_EQ(rows[2]._queue, QueueId{99});
    EXPECT_EQ(rows[2]._queueSequence, 999u);

    const auto later = require_value(producer.next_publication_id());
    expect_accepted_rows(other.publish(later, message, rows), later, singleton,
                         std::array<std::uint64_t, 1>{2});
    const auto directId = require_value(producer.next_publication_id());
    const auto directOutcome = require_value(direct.send(directId, message));
    ASSERT_EQ(directOutcome._status, AcceptanceStatus::Accepted);
    ASSERT_EQ(directOutcome._destinations.size(), 1u);
    EXPECT_EQ(directOutcome._destinations[0]._queueSequence, 3u);

    // Accepted IDs can be checked after newer IDs have consumed credit.
    // Duplicate success compares message content and endpoint identity.
    const auto ownedDuplicate = require_value(publisher.publish(publication, message));
    EXPECT_EQ(ownedDuplicate._status, AcceptanceStatus::Accepted);
    EXPECT_EQ(ownedDuplicate._publication, publication);
    EXPECT_EQ(ownedDuplicate._topologyRevision, definition->_topologyRevision);
    ASSERT_EQ(ownedDuplicate._destinations.size(), 2u);
    EXPECT_EQ(ownedDuplicate._destinations[0]._queueSequence, 1u);
    EXPECT_EQ(ownedDuplicate._destinations[1]._queueSequence, 1u);
    EXPECT_EQ(publisher.publish(publication, fixture.message(changed), rows)._error, ErrorCode::Conflict);
    EXPECT_EQ(publisher.publish(publication, fixture.message(bytes, 0, 0u), rows)._error, ErrorCode::Conflict);
    EXPECT_EQ(other.publish(publication, message, rows)._error, ErrorCode::Conflict);
    EXPECT_EQ(publisher.publish(directId, message, rows)._error, ErrorCode::Conflict);
    expect_error(direct.send(publication, message), ErrorCode::Conflict);

    std::array<DestinationOutcome, 1> tooShort;
    const auto smallStatus = producer.publication_status(publication, tooShort);
    EXPECT_EQ(smallStatus._error, ErrorCode::OutputBufferTooSmall);
    EXPECT_EQ(smallStatus._requiredCapacity, 2u);
    const auto status = producer.publication_status(publication, rows);
    EXPECT_EQ(status._topologyRevision, definition->_topologyRevision);
    expect_accepted_rows(status, publication, ordered, initialSequences);
    const auto owned = require_value(producer.publication_status(publication));
    EXPECT_EQ(owned._status, AcceptanceStatus::Accepted);
    ASSERT_EQ(owned._destinations.size(), 2u);
    EXPECT_EQ(owned._destinations[0]._queue, q1);
    EXPECT_EQ(owned._destinations[1]._queue, q0);

    const auto finalId = require_value(producer.next_publication_id());
    expect_accepted_rows(publisher.publish(finalId, message, rows), finalId, ordered,
                         std::array<std::uint64_t, 2>{2, 4});
  }

  TEST(PublicPublishing, ArchiveCapturesOneFanoutRecordInBothDestinationFilters)
  {
    PublicRuntimeFixture fixture({._outputs = 2});
    const auto q0 = fixture.queues()[0];
    const auto q1 = fixture.queues()[1];
    auto& created = fixture.created();
    auto& producer = created._creator;
    const auto publishing = register_publishing(fixture, "Broadcast", {q1, q0});
    auto publisher = require_value(producer.open_publishing_set(publishing));
    auto direct = require_value(producer.open_writer(q0));
    const auto bytes = fixture.payload(31);
    const auto message = fixture.message(bytes);
    const auto first = require_value(producer.next_publication_id());
    EXPECT_EQ(require_value(direct.send(first, message))._status, AcceptanceStatus::Accepted);
    const auto broadcast = require_value(producer.next_publication_id());
    const auto published = require_value(publisher.publish(broadcast, message));
    ASSERT_EQ(published._status, AcceptanceStatus::Accepted);

    auto archive = require_value(LogArchive::capture_live(created._session));
    EXPECT_EQ(archive.publication_count(), 2u);
    // Each Queue filter selects the same immutable Publishing record. The
    // filtered record retains both routes and the original single payload.
    for (const auto queue : {q0, q1})
    {
      SCOPED_TRACE(static_cast<unsigned>(queue));
      LogFilter filter;
      filter._queue = queue;
      auto cursor = require_value(archive.publications(filter));
      if (queue == q0)
      {
        const auto prior = require_value(cursor.read_next());
        ASSERT_TRUE(prior);
        EXPECT_EQ(prior->_message._header._publication, first);
        EXPECT_EQ(prior->_publishingSet, PublishingQueueSetId::Invalid);
      }
      const auto record = require_value(cursor.read_next());
      ASSERT_TRUE(record);
      EXPECT_EQ(record->_message._header._publication, broadcast);
      EXPECT_EQ(record->_publishingSet, publishing);
      EXPECT_EQ(record->_message._payload, bytes);
      EXPECT_FALSE(record->_message._header._queue);
      EXPECT_FALSE(record->_message._header._consumer);
      EXPECT_EQ(record->_topologyRevision, published._topologyRevision);
      ASSERT_EQ(record->_destinations.size(), 2u);
      EXPECT_EQ(record->_destinations[0]._queue, q1);
      EXPECT_EQ(record->_destinations[0]._queueSequence, 1u);
      EXPECT_EQ(record->_destinations[1]._queue, q0);
      EXPECT_EQ(record->_destinations[1]._queueSequence, 2u);
      EXPECT_FALSE(require_value(cursor.read_next()));
    }
  }

  TEST(PublicPublishing, ByteAndRecordExhaustionPreserveKnownOutcomesAndCreditRejection)
  {
    // An eight-byte payload with two routes occupies 256 bytes after record
    // alignment. The byte-limited Session has 576 bytes after its 4 KiB log
    // header, so its third record slot is available but the record will not fit.
    for (const bool byteLimit : {false, true})
    {
      SCOPED_TRACE(byteLimit);
      PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 2,
          ._ringCapacity = 1, ._publications = byteLimit ? 3u : 2u,
          ._producerBytes = byteLimit ? 4672u : 1048576u});
      const auto q0 = fixture.queues()[0];
      const auto q1 = fixture.queues()[1];
      const std::array order{q0, q1};
      auto& producer = fixture.created()._creator;
      auto publisher = require_value(producer.open_publishing_set(register_publishing(fixture, "Both", {q0, q1})));
      auto consumer0 = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[0]));
      auto consumer1 = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[1]));
      auto source0 = require_value(consumer0.open_source_set(fixture.sources()[0]));
      auto source1 = require_value(consumer1.open_source_set(fixture.sources()[1]));
      const auto bytes = fixture.payload(83);
      ASSERT_EQ(bytes.size(), 8u);
      const auto message = fixture.message(bytes);
      std::array<DestinationOutcome, 2> rows;
      const auto first = require_value(producer.next_publication_id());
      expect_accepted_rows(publisher.publish(first, message, rows), first, order,
                           std::array<std::uint64_t, 2>{1, 1});
      EXPECT_EQ(public_message(source0.receive())._header._publication, first);
      EXPECT_EQ(public_message(source1.receive())._header._publication, first);
      const auto second = require_value(producer.next_publication_id());
      expect_accepted_rows(publisher.publish(second, message, rows), second, order,
                           std::array<std::uint64_t, 2>{2, 2});
      const auto third = require_value(producer.next_publication_id());
      const auto blocked = publisher.publish(third, message, rows);
      ASSERT_EQ(blocked._error, ErrorCode::None);
      EXPECT_EQ(blocked._status, PublicationStatus::Rejected);
      ASSERT_EQ(blocked._destinations.size(), 2u);
      expect_rejected_row(rows[0], q0, ErrorCode::QueueFull);
      expect_rejected_row(rows[1], q1, ErrorCode::QueueFull);
      expect_accepted_rows(publisher.publish(second, message, rows), second, order,
                           std::array<std::uint64_t, 2>{2, 2});
      EXPECT_EQ(public_message(source0.receive())._header._publication, second);
      EXPECT_EQ(public_message(source1.receive())._header._publication, second);
      EXPECT_EQ(publisher.publish(third, message, rows)._error, ErrorCode::LogFull);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source0.receive()));
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source1.receive()));
      const auto absent = require_value(producer.publication_status(third));
      EXPECT_EQ(absent._status, AcceptanceStatus::Rejected);
      EXPECT_TRUE(absent._destinations.empty());
      expect_accepted_rows(producer.publication_status(first, rows), first, order,
                           std::array<std::uint64_t, 2>{1, 1});
    }
  }

  TEST(PublicPublishing, ThreadPublisherRetainsItsClaimAndRejectsUseFromAnotherThread)
  {
    PublicRuntimeFixture fixture({._outputs = 2, ._threadProducer = true});
    const auto q0 = fixture.queues()[0];
    const auto q1 = fixture.queues()[1];
    const auto publishing = register_publishing(fixture, "ThreadBroadcast", {q0, q1});
    std::optional<Task> owner(require_value(fixture.created()._session.attach_task(fixture.producer_id())));
    auto publisher = require_value(owner->open_publishing_set(publishing));
    const auto publication = require_value(owner->next_publication_id());
    const auto bytes = fixture.payload(3);
    const auto message = fixture.message(bytes);
    owner.reset();
    // Dropping the Task wrapper leaves its endpoint and original claim alive.
    // The second thread may see the handle, but may not use a Thread claim.
    std::array<DestinationOutcome, 2> rows;
    ErrorCode wrongThread{};
    std::thread other([&]
    {
      wrongThread = publisher.publish(publication, message, rows)._error;
    });
    other.join();
    EXPECT_EQ(wrongThread, ErrorCode::WrongOwner);
    expect_accepted_rows(publisher.publish(publication, message, rows), publication, std::array{q0, q1},
                         std::array<std::uint64_t, 2>{1, 1});
  }
}
