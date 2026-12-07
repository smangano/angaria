// Public Publishing examples fill real Queue credit and share a producer
// stream with direct sends. They exercise both acceptance policies, explicit
// retry, and the outcomes retained by the log independently of live delivery.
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
      std::vector<QueueId> destinations, bool active = true,
      std::optional<AcceptancePolicy> acceptance = {})
  {
    auto registry = fixture.created()._creator.registry();
    PublishingQueueSetDescriptor descriptor;
    descriptor._name = std::move(name);
    descriptor._owner = fixture.producer_id();
    descriptor._destinations = std::move(destinations);
    descriptor._acceptance = acceptance;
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

  void expect_partial_rows(std::span<const DestinationOutcome> rows,
      std::span<const QueueId> queues, std::span<const std::uint64_t> sequences)
  {
    ASSERT_EQ(rows.size(), queues.size());
    ASSERT_EQ(queues.size(), sequences.size());
    for (std::size_t index = 0; index != queues.size(); ++index)
    {
      if (sequences[index] == 0)
      {
        expect_rejected_row(rows[index], queues[index], ErrorCode::QueueFull);
      }
      else
      {
        EXPECT_EQ(rows[index]._queue, queues[index]);
        EXPECT_EQ(rows[index]._status, DestinationStatus::Accepted);
        EXPECT_EQ(rows[index]._reason, ErrorCode::None);
        EXPECT_EQ(rows[index]._queueSequence, sequences[index]);
      }
    }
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

  TEST(PublicPublishing, PartialAcceptanceDeliversToReadyReliableAndAllowedLossDestinations)
  {
    PublicRuntimeFixture fixture({._outputs = 3, ._ringCapacity = 1, ._lastQueueDelivery = DeliveryPolicy::AllowLoss});
    const auto blocked = fixture.queues()[0];
    const auto ready = fixture.queues()[1];
    const auto lossy = fixture.queues()[2];
    const std::array order{blocked, lossy, ready};
    const std::array<std::uint64_t, 3> mixedSequences{0, 2, 1};
    const auto publishing = register_publishing(fixture, "PartialBroadcast", {blocked, lossy, ready}, true,
        AcceptancePolicy::Partial);
    const auto allDestinations = register_publishing(fixture, "AllDestinations", {blocked, ready});
    auto& producer = fixture.created()._creator;
    auto publisher = require_value(producer.open_publishing_set("PartialBroadcast"));
    auto allPublisher = require_value(producer.open_publishing_set(allDestinations));
    auto blockedWriter = require_value(producer.open_writer(blocked));
    auto readyWriter = require_value(producer.open_writer(ready));
    auto lossyWriter = require_value(producer.open_writer(lossy));
    EXPECT_EQ(publisher.id(), publishing);
    EXPECT_EQ(require_value(producer.registry().describe_publishing_set(publishing))._acceptance,
              AcceptancePolicy::Partial);

    auto blockedConsumer = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[0]));
    auto readyConsumer = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[1]));
    auto lossyConsumer = require_value(fixture.created()._session.attach_task(fixture.consumer_ids()[2]));
    auto blockedSource = require_value(blockedConsumer.open_source_set(fixture.sources()[0]));
    auto readySource = require_value(readyConsumer.open_source_set(fixture.sources()[1]));
    auto lossySource = require_value(lossyConsumer.open_source_set(fixture.sources()[2]));
    const auto priorBytes = fixture.payload(11);
    const auto mixedBytes = fixture.payload(22);
    const auto message = fixture.message(mixedBytes);
    const auto blockedFirst = require_value(producer.next_publication_id());
    const auto lossyFirst = require_value(producer.next_publication_id());
    ASSERT_EQ(require_value(blockedWriter.send(blockedFirst, fixture.message(priorBytes)))._status,
              AcceptanceStatus::Accepted);
    ASSERT_EQ(require_value(lossyWriter.send(lossyFirst, fixture.message(priorBytes)))._status,
              AcceptanceStatus::Accepted);
    const auto allId = require_value(producer.next_publication_id());
    const auto allRejected = require_value(allPublisher.publish(allId, message));
    EXPECT_EQ(allRejected._status, AcceptanceStatus::Rejected);
    ASSERT_EQ(allRejected._destinations.size(), 2u);
    expect_rejected_row(allRejected._destinations[0], blocked, ErrorCode::QueueFull);
    expect_rejected_row(allRejected._destinations[1], ready, ErrorCode::AcceptanceAborted);
    const auto publication = require_value(producer.next_publication_id());

    // Both filled Queues have one pending publication. Only the reliable one
    // spends transport credit. Its failure leaves the other routes eligible.
    std::array<DestinationOutcome, 2> shortOutput;
    const auto tooSmall = publisher.publish(publication, message, shortOutput);
    EXPECT_EQ(tooSmall._error, ErrorCode::OutputBufferTooSmall);
    EXPECT_EQ(tooSmall._requiredCapacity, order.size());
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(readySource.receive()));
    std::array<DestinationOutcome, 3> rows;
    const auto report = publisher.publish(publication, message, rows);
    ASSERT_EQ(report._error, ErrorCode::None);
    EXPECT_EQ(report._publication, publication);
    EXPECT_EQ(report._status, PublicationStatus::Partial);
    EXPECT_EQ(report._requiredCapacity, order.size());
    expect_partial_rows(report._destinations, order, mixedSequences);

    const auto readyDelivery = readySource.receive();
    const auto lossyGap = lossySource.receive();
    const auto* gap = std::get_if<DeliveryGap>(&lossyGap);
    ASSERT_NE(gap, nullptr);
    EXPECT_EQ(gap->_queue, lossy);
    EXPECT_EQ(gap->_firstSequence, 1u);
    EXPECT_EQ(gap->_lastSequence, 1u);
    const auto lossyDelivery = lossySource.receive();
    ASSERT_TRUE(std::holds_alternative<Delivery>(readyDelivery));
    ASSERT_TRUE(std::holds_alternative<Delivery>(lossyDelivery));
    expect_message(public_message(readyDelivery), message, publication, ready, 1, readyConsumer.claim());
    expect_message(public_message(lossyDelivery), message, publication, lossy, 2, lossyConsumer.claim());
    EXPECT_EQ(public_message(readyDelivery)._header._publishedAt, public_message(lossyDelivery)._header._publishedAt);
    require_value(readySource.acknowledge(std::get<Delivery>(readyDelivery)._token));
    require_value(lossySource.acknowledge(std::get<Delivery>(lossyDelivery)._token));
    EXPECT_EQ(require_value(readyWriter.acknowledged_sequence()), 1u);
    EXPECT_EQ(require_value(blockedWriter.acknowledged_sequence()), 0u);

    const auto stillBlocked = publisher.retry(publication, std::array{blocked}, rows);
    ASSERT_EQ(stillBlocked._error, ErrorCode::None);
    EXPECT_EQ(stillBlocked._status, PublicationStatus::Partial);
    expect_partial_rows(stillBlocked._destinations, order, mixedSequences);
    const auto blockedDelivery = blockedSource.receive();
    ASSERT_TRUE(std::holds_alternative<Delivery>(blockedDelivery));
    EXPECT_EQ(public_message(blockedDelivery)._header._publication, blockedFirst);
    require_value(blockedSource.acknowledge(std::get<Delivery>(blockedDelivery)._token));
    const auto duplicate = require_value(publisher.publish(publication, message));
    EXPECT_EQ(duplicate._status, AcceptanceStatus::Partial);
    EXPECT_EQ(duplicate._topologyRevision, report._topologyRevision);
    expect_partial_rows(duplicate._destinations, order, mixedSequences);
    const auto shortStatus = producer.publication_status(publication, shortOutput);
    EXPECT_EQ(shortStatus._error, ErrorCode::OutputBufferTooSmall);
    EXPECT_EQ(shortStatus._requiredCapacity, order.size());
    const auto status = producer.publication_status(publication, rows);
    ASSERT_EQ(status._error, ErrorCode::None);
    EXPECT_EQ(status._publication, publication);
    EXPECT_EQ(status._status, PublicationStatus::Partial);
    EXPECT_EQ(status._topologyRevision, report._topologyRevision);
    expect_partial_rows(status._destinations, order, mixedSequences);
    const auto ownedStatus = require_value(producer.publication_status(publication));
    EXPECT_EQ(ownedStatus._publication, publication);
    EXPECT_EQ(ownedStatus._status, AcceptanceStatus::Partial);
    expect_partial_rows(ownedStatus._destinations, order, mixedSequences);
    EXPECT_EQ(publisher.publish(publication, fixture.message(priorBytes), rows)._error, ErrorCode::Conflict);
    EXPECT_EQ(allPublisher.publish(publication, message, rows)._error, ErrorCode::Conflict);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(blockedSource.receive()));
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(readySource.receive()));

    // A fresh ID can now use every route. Each Queue increments from its
    // own last accepted sequence, including the earlier rejected route.
    const auto next = require_value(producer.next_publication_id());
    const std::array<std::uint64_t, 3> nextSequences{2, 3, 2};
    expect_accepted_rows(publisher.publish(next, message, rows), next, order, nextSequences);

    // In Required mode, the original retry gets its own delivery token after
    // the newer publication. Each acknowledgment names its Queue sequence.
    const auto nextBlocked = blockedSource.receive();
    ASSERT_TRUE(std::holds_alternative<Delivery>(nextBlocked));
    EXPECT_EQ(public_message(nextBlocked)._header._publication, next);
    require_value(blockedSource.acknowledge(std::get<Delivery>(nextBlocked)._token));
    expect_accepted_rows(publisher.retry(publication, std::array{blocked}, rows), publication, order,
                         std::array<std::uint64_t, 3>{3, 2, 1});
    const auto retried = blockedSource.receive();
    ASSERT_TRUE(std::holds_alternative<Delivery>(retried));
    expect_message(public_message(retried), message, publication, blocked, 3, blockedConsumer.claim());
    require_value(blockedSource.acknowledge(std::get<Delivery>(retried)._token));
    EXPECT_EQ(require_value(blockedWriter.acknowledged_sequence()), 3u);
  }

  TEST(PublicPublishing, PartialAllRejectedConsumesNoLogSpaceAndCanResubmitTheSameId)
  {
    for (const bool byteLimit : {false, true})
    {
      SCOPED_TRACE(byteLimit);
      PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 2,
          ._ringCapacity = 1, ._publications = byteLimit ? 3u : 2u,
          ._producerBytes = byteLimit ? 4672u : 1048576u});
      const std::array order{fixture.queues()[1], fixture.queues()[0]};
      const std::array<std::uint64_t, 2> firstSequences{1, 1};
      const std::array<std::uint64_t, 2> secondSequences{2, 2};
      auto& created = fixture.created();
      auto& producer = created._creator;
      const auto publishing = register_publishing(fixture, "PartialWithQuota", {order[0], order[1]}, true,
          AcceptancePolicy::Partial);
      auto publisher = require_value(producer.open_publishing_set(publishing));
      auto consumer0 = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
      auto consumer1 = require_value(created._session.attach_task(fixture.consumer_ids()[1]));
      auto source0 = require_value(consumer0.open_source_set(fixture.sources()[0]));
      auto source1 = require_value(consumer1.open_source_set(fixture.sources()[1]));
      const auto bytes = fixture.payload(44);
      const auto message = fixture.message(bytes);
      std::array<DestinationOutcome, 2> rows;
      const auto first = require_value(producer.next_publication_id());
      expect_accepted_rows(publisher.publish(first, message, rows), first, order, firstSequences);
      const auto second = require_value(producer.next_publication_id());
      const auto rejected = publisher.publish(second, message, rows);
      ASSERT_EQ(rejected._error, ErrorCode::None);
      EXPECT_EQ(rejected._publication, second);
      EXPECT_EQ(rejected._status, PublicationStatus::Rejected);
      EXPECT_EQ(rejected._requiredCapacity, 2u);
      ASSERT_EQ(rejected._destinations.size(), 2u);
      expect_rejected_row(rows[0], order[0], ErrorCode::QueueFull);
      expect_rejected_row(rows[1], order[1], ErrorCode::QueueFull);
      const auto absentSecond = require_value(producer.publication_status(second));
      EXPECT_EQ(absentSecond._status, AcceptanceStatus::Rejected);
      EXPECT_TRUE(absentSecond._destinations.empty());
      EXPECT_EQ(require_value(LogArchive::capture_live(created._session)).publication_count(), 1u);

      // Both consumers return their own credit. The same eligible ID can use
      // the remaining record space because the earlier rejection wrote nothing.
      EXPECT_EQ(public_message(source0.receive())._header._publication, first);
      EXPECT_EQ(public_message(source1.receive())._header._publication, first);
      expect_accepted_rows(publisher.publish(second, message, rows), second, order, secondSequences);
      const auto third = require_value(producer.next_publication_id());
      const auto full = require_value(publisher.publish(third, message));
      EXPECT_EQ(full._status, AcceptanceStatus::Rejected);
      ASSERT_EQ(full._destinations.size(), 2u);
      expect_rejected_row(full._destinations[0], order[0], ErrorCode::QueueFull);
      expect_rejected_row(full._destinations[1], order[1], ErrorCode::QueueFull);

      // One returned credit now makes a partial commit possible in principle.
      // The independent producer quota prevents it and leaves both routes exact.
      EXPECT_EQ(public_message(source0.receive())._header._publication, second);
      EXPECT_EQ(publisher.publish(third, message, rows)._error, ErrorCode::LogFull);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source0.receive()));
      EXPECT_EQ(public_message(source1.receive())._header._publication, second);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source1.receive()));
      const auto absentThird = require_value(producer.publication_status(third));
      EXPECT_EQ(absentThird._status, AcceptanceStatus::Rejected);
      EXPECT_TRUE(absentThird._destinations.empty());
      EXPECT_EQ(require_value(LogArchive::capture_live(created._session)).publication_count(), 2u);
    }
  }

  TEST(PublicPublishing, RetryChecksTheWholeSubsetAndOnlyAcceptsRequestedRoutesWithCredit)
  {
    PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 4, ._ringCapacity = 1});
    auto& created = fixture.created();
    auto& producer = created._creator;
    const auto alreadyAccepted = fixture.queues()[0];
    const auto newlyEligible = fixture.queues()[1];
    const auto stillFull = fixture.queues()[2];
    const auto omitted = fixture.queues()[3];
    const std::array order{stillFull, alreadyAccepted, omitted, newlyEligible};
    const auto set = register_publishing(fixture, "RetrySubset", std::vector(order.begin(), order.end()), true,
        AcceptancePolicy::Partial);
    const auto otherSet = register_publishing(fixture, "OtherSubset", {newlyEligible}, true,
        AcceptancePolicy::Partial);
    auto publisher = require_value(producer.open_publishing_set(set));
    auto other = require_value(producer.open_publishing_set(otherSet));
    auto eligibleConsumer = require_value(created._session.attach_task(fixture.consumer_ids()[1]));
    auto omittedConsumer = require_value(created._session.attach_task(fixture.consumer_ids()[3]));
    auto eligibleSource = require_value(eligibleConsumer.open_source_set(fixture.sources()[1]));
    auto omittedSource = require_value(omittedConsumer.open_source_set(fixture.sources()[3]));
    const auto heldBytes = fixture.payload(101);
    const auto bytes = fixture.payload(102);
    const auto message = fixture.message(bytes);

    // One direct send spends every route's only credit except for the first
    // consumer. Its acceptance lets the original partial publication commit.
    for (const auto queue : {newlyEligible, stillFull, omitted})
    {
      auto writer = require_value(producer.open_writer(queue));
      const auto id = require_value(producer.next_publication_id());
      ASSERT_EQ(require_value(writer.send(id, fixture.message(heldBytes)))._status, AcceptanceStatus::Accepted);
    }
    const auto publication = require_value(producer.next_publication_id());
    const std::array<std::uint64_t, 4> initialSequences{0, 1, 0, 0};
    std::array<DestinationOutcome, 4> rows;
    const auto initial = publisher.publish(publication, message, rows);
    ASSERT_EQ(initial._error, ErrorCode::None);
    ASSERT_EQ(initial._status, PublicationStatus::Partial);
    expect_partial_rows(initial._destinations, order, initialSequences);
    EXPECT_EQ(public_message(eligibleSource.receive())._header._queueSequence, 1u);
    EXPECT_EQ(public_message(omittedSource.receive())._header._queueSequence, 1u);

    // A valid first Queue in an invalid request must not be accepted before
    // the implementation discovers the bad second Queue or output capacity.
    const auto unsent = require_value(producer.next_publication_id());
    EXPECT_EQ(publisher.retry(unsent, std::array{newlyEligible}, rows)._error, ErrorCode::NotFound);
    EXPECT_EQ(other.retry(publication, std::array{newlyEligible}, rows)._error, ErrorCode::Conflict);
    EXPECT_EQ(publisher.retry(publication, {}, rows)._error, ErrorCode::InvalidArgument);
    EXPECT_EQ(publisher.retry(publication, std::array{newlyEligible, newlyEligible}, rows)._error,
              ErrorCode::InvalidArgument);
    EXPECT_EQ(publisher.retry(publication, std::array{newlyEligible, QueueId{99}}, rows)._error,
              ErrorCode::InvalidArgument);
    constexpr DestinationOutcome sentinel{QueueId{99}, DestinationStatus::Unknown, ErrorCode::IoError, 999};
    std::array shortOutput{sentinel};
    const auto shortReport = publisher.retry(publication, std::array{newlyEligible}, shortOutput);
    EXPECT_EQ(shortReport._error, ErrorCode::OutputBufferTooSmall);
    EXPECT_EQ(shortReport._requiredCapacity, order.size());
    EXPECT_TRUE(shortReport._destinations.empty());
    EXPECT_EQ(shortOutput[0]._queue, sentinel._queue);
    EXPECT_EQ(shortOutput[0]._queueSequence, sentinel._queueSequence);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(eligibleSource.receive()));
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(omittedSource.receive()));
    EXPECT_EQ(require_value(LogArchive::capture_live(created._session)).publication_count(), 4u);
    const auto unchanged = require_value(producer.publication_status(publication));
    expect_partial_rows(unchanged._destinations, order, initialSequences);

    // Returns the full original order even though the subset uses a different
    // order. A prior acceptance and a full Queue produce no new delivery.
    const std::array request{newlyEligible, alreadyAccepted, stillFull};
    const std::array<std::uint64_t, 4> retrySequences{0, 1, 0, 2};
    const auto retried = publisher.retry(publication, request, rows);
    ASSERT_EQ(retried._error, ErrorCode::None);
    EXPECT_EQ(retried._status, PublicationStatus::Partial);
    EXPECT_EQ(retried._topologyRevision, initial._topologyRevision);
    expect_partial_rows(retried._destinations, order, retrySequences);
    const auto delivery = eligibleSource.receive();
    expect_message(public_message(delivery), message, publication, newlyEligible, 2, eligibleConsumer.claim());
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(omittedSource.receive()));

    const auto repeated = publisher.retry(publication, request, rows);
    ASSERT_EQ(repeated._error, ErrorCode::None);
    EXPECT_EQ(repeated._status, PublicationStatus::Partial);
    expect_partial_rows(repeated._destinations, order, retrySequences);
    const auto duplicate = require_value(publisher.publish(publication, message));
    EXPECT_EQ(duplicate._status, AcceptanceStatus::Partial);
    expect_partial_rows(duplicate._destinations, order, retrySequences);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(eligibleSource.receive()));

    // The late consumer releases its held credit. One retry can now accept
    // both remaining routes while preserving the two prior acceptances.
    auto fullConsumer = require_value(created._session.attach_task(fixture.consumer_ids()[2]));
    auto fullSource = require_value(fullConsumer.open_source_set(fixture.sources()[2]));
    EXPECT_EQ(public_message(fullSource.receive())._header._queueSequence, 1u);
    const auto completed = publisher.retry(publication, std::array{omitted, stillFull}, rows);
    const std::array<std::uint64_t, 4> completedSequences{2, 1, 2, 2};
    expect_accepted_rows(completed, publication, order, completedSequences);
    const auto formerlyFull = fullSource.receive();
    expect_message(public_message(formerlyFull), message, publication, stillFull, 2, fullConsumer.claim());
    const auto formerlyOmitted = omittedSource.receive();
    expect_message(public_message(formerlyOmitted), message, publication, omitted, 2, omittedConsumer.claim());
    expect_accepted_rows(producer.publication_status(publication, rows), publication, order, completedSequences);
  }

  TEST(PublicPublishing, RetryExhaustionLeavesRetainedOutcomesAndNoOpRetriesAvailable)
  {
    for (const bool byteLimit : {false, true})
    {
      SCOPED_TRACE(byteLimit);
      // The direct record and four-route initial partial use 512 bytes.
      // The byte-limited variant keeps a third record slot and only 64 bytes.
      PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 4,
          ._ringCapacity = 1, ._publications = byteLimit ? 3u : 2u,
          ._producerBytes = byteLimit ? 4672u : 1048576u});
      auto& created = fixture.created();
      auto& producer = created._creator;
      const auto blocked = fixture.queues()[0];
      const auto accepted = fixture.queues()[1];
      const std::array<std::uint64_t, 4> initialSequences{0, 1, 1, 1};
      const auto set = register_publishing(fixture, "RetryWithQuota", fixture.queues(), true,
          AcceptancePolicy::Partial);
      auto publisher = require_value(producer.open_publishing_set(set));
      auto writer = require_value(producer.open_writer(blocked));
      auto consumer = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
      auto source = require_value(consumer.open_source_set(fixture.sources()[0]));
      const auto bytes = fixture.payload(42);
      const auto message = fixture.message(bytes);
      const auto first = require_value(producer.next_publication_id());
      ASSERT_EQ(require_value(writer.send(first, message))._status, AcceptanceStatus::Accepted);
      const auto publication = require_value(producer.next_publication_id());
      std::array<DestinationOutcome, 4> rows;
      const auto initial = publisher.publish(publication, message, rows);
      ASSERT_EQ(initial._error, ErrorCode::None);
      ASSERT_EQ(initial._status, PublicationStatus::Partial);
      expect_partial_rows(initial._destinations, fixture.queues(), initialSequences);

      const auto noCredit = publisher.retry(publication, std::array{blocked}, rows);
      ASSERT_EQ(noCredit._error, ErrorCode::None);
      EXPECT_EQ(noCredit._status, PublicationStatus::Partial);
      expect_partial_rows(noCredit._destinations, fixture.queues(), initialSequences);
      EXPECT_EQ(public_message(source.receive())._header._publication, first);
      EXPECT_EQ(publisher.retry(publication, std::array{blocked}, rows)._error, ErrorCode::LogFull);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));

      const auto acceptedEarlier = publisher.retry(publication, std::array{accepted}, rows);
      ASSERT_EQ(acceptedEarlier._error, ErrorCode::None);
      EXPECT_EQ(acceptedEarlier._status, PublicationStatus::Partial);
      expect_partial_rows(acceptedEarlier._destinations, fixture.queues(), initialSequences);
      const auto status = require_value(producer.publication_status(publication));
      EXPECT_EQ(status._status, AcceptanceStatus::Partial);
      expect_partial_rows(status._destinations, fixture.queues(), initialSequences);
      EXPECT_EQ(require_value(LogArchive::capture_live(created._session)).publication_count(), 2u);
    }
  }

  TEST(PublicPublishing, ReplacementRetriesAnOlderIdAndReplayUsesEachCutsAcceptanceOrder)
  {
    PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 2, ._ringCapacity = 1});
    auto& created = fixture.created();
    const auto producerId = fixture.producer_id();
    const auto blocked = fixture.queues()[0];
    const auto eligible = fixture.queues()[1];
    const std::array order{blocked, eligible};
    const std::array<std::uint64_t, 2> mixedSequences{0, 1};
    const auto publishing = register_publishing(fixture, "RetainedPartial", {blocked, eligible}, true,
        AcceptancePolicy::Partial);
    const auto originalBytes = fixture.payload(71);
    const auto mixedBytes = fixture.payload(72);
    const auto laterBytes = fixture.payload(73, 1);
    const auto message = fixture.message(mixedBytes);
    PublicationId originalId;
    PublicationId mixedId;
    std::uint64_t topologyRevision{};
    std::array<DestinationOutcome, 2> rows;
    {
      auto producer = std::move(created._creator);
      auto writer = require_value(producer.open_writer(blocked));
      auto publisher = require_value(producer.open_publishing_set(publishing));
      originalId = require_value(producer.next_publication_id());
      ASSERT_EQ(require_value(writer.send(originalId, fixture.message(originalBytes)))._status,
                AcceptanceStatus::Accepted);
      mixedId = require_value(producer.next_publication_id());
      const auto report = publisher.publish(mixedId, message, rows);
      ASSERT_EQ(report._error, ErrorCode::None);
      ASSERT_EQ(report._status, PublicationStatus::Partial);
      topologyRevision = report._topologyRevision;
      expect_partial_rows(report._destinations, order, mixedSequences);
    }

    // Endpoints keep their producer claim alive. Let both endpoints and the
    // old Task close together before asking for a replacement incarnation.
    auto blockedConsumer = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
    auto eligibleConsumer = require_value(created._session.attach_task(fixture.consumer_ids()[1]));
    auto blockedSource = require_value(blockedConsumer.open_source_set(fixture.sources()[0]));
    auto eligibleSource = require_value(eligibleConsumer.open_source_set(fixture.sources()[1]));
    EXPECT_EQ(public_message(blockedSource.receive())._header._publication, originalId);
    const auto delivery = eligibleSource.receive();
    expect_message(public_message(delivery), message, mixedId, eligible, 1, eligibleConsumer.claim());
    const auto publishedAt = public_message(delivery)._header._publishedAt;
    const auto firstEnqueue = public_message(delivery)._header._enqueuedAt;
    const std::array<std::uint64_t, 2> completedSequences{3, 1};
    PublicationId laterId;
    std::optional<LogArchive> beforeRetry;
    std::optional<UtcTimestamp> retryEnqueue;
    {
      auto replacement = require_value(created._session.attach_task(producerId));
      EXPECT_GT(replacement.claim()._incarnation, mixedId._producer._incarnation);
      auto publisher = require_value(replacement.open_publishing_set(publishing));
      auto writer = require_value(replacement.open_writer(blocked));
      const auto recovered = require_value(replacement.publication_status(mixedId));
      EXPECT_EQ(recovered._status, AcceptanceStatus::Partial);
      EXPECT_EQ(recovered._topologyRevision, topologyRevision);
      expect_partial_rows(recovered._destinations, order, mixedSequences);

      // The replacement first accepts a new ID on the formerly full Queue.
      // Retrying the old ID must then place it after this newer publication.
      laterId = require_value(replacement.next_publication_id());
      const auto later = fixture.message(laterBytes, 1);
      ASSERT_EQ(require_value(writer.send(laterId, later))._status, AcceptanceStatus::Accepted);
      const auto laterDelivery = blockedSource.receive();
      expect_message(public_message(laterDelivery), later, laterId, blocked, 2, blockedConsumer.claim());
      beforeRetry.emplace(require_value(LogArchive::capture_live(created._session)));

      const auto retried = publisher.retry(mixedId, std::array{blocked}, rows);
      expect_accepted_rows(retried, mixedId, order, completedSequences);
      EXPECT_EQ(retried._topologyRevision, topologyRevision);
      expect_accepted_rows(publisher.publish(mixedId, message, rows), mixedId, order, completedSequences);
      const auto retryDelivery = blockedSource.receive();
      const auto observation = public_message(retryDelivery);
      expect_message(observation, message, mixedId, blocked, 3, blockedConsumer.claim());
      EXPECT_EQ(observation._header._publishedAt, publishedAt);
      retryEnqueue = observation._header._enqueuedAt;
    }

    // A second attachment rebuilds both the earlier publication and its later
    // retry. Repeating the retry consumes neither credit nor another sequence.
    auto recovered = require_value(created._session.attach_task(producerId));
    auto recoveredPublisher = require_value(recovered.open_publishing_set(publishing));
    expect_accepted_rows(recovered.publication_status(mixedId, rows), mixedId, order, completedSequences);
    expect_accepted_rows(recoveredPublisher.retry(mixedId, std::array{blocked}, rows), mixedId, order,
                         completedSequences);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(blockedSource.receive()));
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(eligibleSource.receive()));

    // Both cuts refer to the same immutable payload. Only the later cut can
    // see the added acceptance; Queue replay places it at that Queue's tail.
    const auto afterRetry = require_value(LogArchive::capture_live(created._session));
    ASSERT_TRUE(beforeRetry);
    EXPECT_EQ(beforeRetry->publication_count(), 3u);
    EXPECT_EQ(afterRetry.publication_count(), 3u);
    // The bounded view names the destination's acceptance sequence, even
    // when the original publication came from a previous incarnation.
    expect_error(beforeRetry->replay_queue(blocked, 3, 3), ErrorCode::NotFound);
    auto replayedRetry = require_value(afterRetry.replay_queue(blocked, 3, 3));
    const auto selected = require_value(replayedRetry.read_next());
    ASSERT_TRUE(selected);
    EXPECT_EQ(selected->_message._header._publication, mixedId);
    EXPECT_EQ(selected->_message._payload, mixedBytes);
    ASSERT_EQ(selected->_destinations.size(), 2u);
    EXPECT_EQ(selected->_destinations.front()._queue, blocked);
    EXPECT_EQ(selected->_destinations.front()._queueSequence, 3u);
    EXPECT_FALSE(require_value(replayedRetry.read_next()));
    const std::array<const LogArchive*, 2> cuts{&*beforeRetry, &afterRetry};
    const LogFilter blockedFilter{{}, {}, blocked};
    for (const auto* cut : cuts)
    {
      auto cursor = require_value(cut->publications(blockedFilter));
      for (const auto expected : {originalId, laterId})
      {
        const auto record = require_value(cursor.read_next());
        ASSERT_TRUE(record);
        EXPECT_EQ(record->_message._header._publication, expected);
      }
      if (cut == &afterRetry)
      {
        const auto record = require_value(cursor.read_next());
        ASSERT_TRUE(record);
        EXPECT_EQ(record->_message._header._publication, mixedId);
        EXPECT_EQ(record->_message._payload, mixedBytes);
      }
      EXPECT_FALSE(require_value(cursor.read_next()));
    }

    for (const auto* cut : cuts)
    {
      const LogFilter filter{{}, {}, eligible};
      auto cursor = require_value(cut->publications(filter));
      const auto record = require_value(cursor.read_next());
      ASSERT_TRUE(record);
      EXPECT_EQ(record->_message._header._publication, mixedId);
      EXPECT_EQ(record->_message._header._publishedAt, publishedAt);
      EXPECT_EQ(record->_message._payload, mixedBytes);
      EXPECT_EQ(record->_publishingSet, publishing);
      EXPECT_EQ(record->_topologyRevision, topologyRevision);
      ASSERT_EQ(record->_destinations.size(), 2u);
      const auto& retriedRow = record->_destinations[0];
      const auto& originallyAccepted = record->_destinations[1];
      EXPECT_EQ(retriedRow._queue, blocked);
      EXPECT_EQ(originallyAccepted._queue, eligible);
      EXPECT_EQ(originallyAccepted._acceptance, DestinationStatus::Accepted);
      EXPECT_EQ(originallyAccepted._queueSequence, 1u);
      EXPECT_EQ(originallyAccepted._enqueuedAt, firstEnqueue);
      if (cut == &afterRetry)
      {
        EXPECT_EQ(retriedRow._acceptance, DestinationStatus::Accepted);
        EXPECT_EQ(retriedRow._reason, ErrorCode::None);
        EXPECT_EQ(retriedRow._queueSequence, 3u);
        EXPECT_EQ(retriedRow._enqueuedAt, retryEnqueue);
      }
      else
      {
        EXPECT_EQ(retriedRow._acceptance, DestinationStatus::Rejected);
        EXPECT_EQ(retriedRow._reason, ErrorCode::QueueFull);
        EXPECT_EQ(retriedRow._queueSequence, 0u);
        EXPECT_EQ(retriedRow._enqueuedAt, UtcTimestamp{});
      }
      EXPECT_FALSE(require_value(cursor.read_next()));
    }

    // Producer and schema replay keep original publication order and collapse
    // retry records into the matched publication's cumulative outcomes.
    auto producerReplay = require_value(afterRetry.publications(LogFilter{producerId, {}, {}}));
    for (const auto expected : {originalId, mixedId, laterId})
    {
      const auto record = require_value(producerReplay.read_next());
      ASSERT_TRUE(record);
      EXPECT_EQ(record->_message._header._publication, expected);
    }
    EXPECT_FALSE(require_value(producerReplay.read_next()));
    auto schemaReplay = require_value(afterRetry.publications(LogFilter{{}, fixture.schemas()[0], {}}));
    for (const auto expected : {originalId, mixedId})
    {
      const auto record = require_value(schemaReplay.read_next());
      ASSERT_TRUE(record);
      EXPECT_EQ(record->_message._header._publication, expected);
    }
    EXPECT_FALSE(require_value(schemaReplay.read_next()));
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
    EXPECT_EQ(publisher.retry(publication, std::array{q0}, rows)._error, ErrorCode::UnsupportedPolicy);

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
    ErrorCode wrongThreadPublish{};
    ErrorCode wrongThreadRetry{};
    std::thread other([&]
    {
      wrongThreadPublish = publisher.publish(publication, message, rows)._error;
      wrongThreadRetry = publisher.retry(publication, std::array{q0}, rows)._error;
    });
    other.join();
    EXPECT_EQ(wrongThreadPublish, ErrorCode::WrongOwner);
    EXPECT_EQ(wrongThreadRetry, ErrorCode::WrongOwner);
    expect_accepted_rows(publisher.publish(publication, message, rows), publication, std::array{q0, q1},
                         std::array<std::uint64_t, 2>{1, 1});
  }
}
