// Application-level loss examples. All setup, sends, gap notifications, replay
// and processing operations use public APIs; no receipt bytes are fabricated.
#include "angaria/log.h"
#include "public_multi_source_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using namespace angaria::test_support;

  ReceiveResult receive_result(SourceQueueSet& source)
  {
    return source.receive(std::chrono::seconds{1});
  }

  void expect_gap(const ReceiveResult& result, QueueId queue, std::uint64_t first, std::uint64_t last)
  {
    const auto* gap = std::get_if<DeliveryGap>(&result);
    ASSERT_NE(gap, nullptr);
    EXPECT_EQ(gap->_queue, queue);
    EXPECT_EQ(gap->_firstSequence, first);
    EXPECT_EQ(gap->_lastSequence, last);
  }

  void expect_sequence(const ReceiveResult& result, QueueId queue, std::uint64_t sequence)
  {
    const auto message = public_message(result);
    EXPECT_EQ(message._header._queue, queue);
    EXPECT_EQ(message._header._queueSequence, sequence);
  }

  void acknowledge_if_required(SourceQueueSet& source, const ReceiveResult& result)
  {
    if (const auto* delivery = std::get_if<Delivery>(&result))
    {
      require_value(source.acknowledge(delivery->_token));
    }
  }

  MultiSourceConfiguration loss_configuration(AcknowledgmentMode mode, std::uint64_t capacity = 2)
  {
    MultiSourceConfiguration configuration;
    configuration._priorities = {1};
    configuration._acknowledgment = mode;
    configuration._ringCapacity = capacity;
    configuration._deliveries = {DeliveryPolicy::AllowLoss};
    return configuration;
  }

  TEST(PublicAllowedLoss, FreshnessWindowReportsExactGapButReplayKeepsEveryAcceptedMessage)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      PublicMultiSourceFixture fixture(loss_configuration(mode, 3));
      std::vector<PublicationId> publications;
      for (std::int64_t value = 1; value <= 8; ++value)
      {
        publications.push_back(fixture.send_value(0, value));
      }
      auto source = fixture.open_source();
      expect_gap(receive_result(source), fixture.queues()[0], 1, 5);
      for (std::uint64_t sequence = 6; sequence <= 8; ++sequence)
      {
        const auto result = receive_result(source);
        expect_sequence(result, fixture.queues()[0], sequence);
        EXPECT_EQ(public_message(result)._header._publication, publications[sequence - 1]);
        acknowledge_if_required(source, result);
      }
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
      if (mode == AcknowledgmentMode::Required)
      {
        // The lost prefix was never processed. Later exact ACKs cannot turn
        // that gap into a contiguous certified processing prefix.
        EXPECT_EQ(require_value(fixture.writer(0).acknowledged_sequence()), 0u);
      }

      auto archive = require_value(LogArchive::capture_live(fixture.created()._session));
      EXPECT_EQ(archive.publication_count(), 8u);
      LogFilter filter;
      filter._queue = fixture.queues()[0];
      auto cursor = require_value(archive.publications(filter));
      for (std::size_t index = 0; index < publications.size(); ++index)
      {
        const auto record = require_value(cursor.read_next());
        ASSERT_TRUE(record);
        EXPECT_EQ(record->_message._header._publication, publications[index]);
        ASSERT_EQ(record->_destinations.size(), 1u);
        EXPECT_EQ(record->_destinations[0]._queueSequence, index + 1);
        EXPECT_EQ(std::get<std::int64_t>(require_value(record->_message.decode(fixture.codec()))[0]),
            static_cast<std::int64_t>(index + 1));
      }
      EXPECT_FALSE(require_value(cursor.read_next()));
    }
  }

  TEST(PublicAllowedLoss, OperatorPressureReportsLagWithoutAnAdmissionCreditLimit)
  {
    PublicMultiSourceFixture fixture(loss_configuration(AcknowledgmentMode::None, 2));
    for (std::int64_t value = 1; value <= 4; ++value)
    {
      fixture.send_value(0, value);
    }
    auto observer = require_value(Session::attach(fixture.directory()));
    const auto queue = fixture.queues()[0];
    const auto initial = require_value(observer.queue_pressure(queue));
    EXPECT_EQ(initial._delivery, DeliveryPolicy::AllowLoss);
    EXPECT_EQ(initial._ringCapacity, 2u);
    EXPECT_EQ(initial._acceptedSequence, 4u);
    EXPECT_EQ(initial._returnedSequence, 0u);
    EXPECT_EQ(initial._unreturned, 4u);
    EXPECT_FALSE(initial._availableCredits);

    // Inspecting the lossy Queue leaves its exact missing range for the
    // real Source to discover and resolve.
    auto source = fixture.open_source();
    expect_gap(receive_result(source), queue, 1, 2);
    expect_sequence(receive_result(source), queue, 3);
    const auto after = require_value(observer.queue_pressure(queue));
    EXPECT_EQ(after._acceptedSequence, 4u);
    EXPECT_EQ(after._returnedSequence, 3u);
    EXPECT_EQ(after._unreturned, 1u);
    EXPECT_FALSE(after._availableCredits);
  }

  TEST(PublicAllowedLoss, GapRepeatsAfterReplacementAndItsAnchorSurvivesNewerArrivals)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      PublicMultiSourceFixture fixture(loss_configuration(mode));
      for (std::int64_t value = 1; value <= 5; ++value)
      {
        fixture.send_value(0, value);
      }
      auto source = fixture.open_source();
      expect_gap(receive_result(source), fixture.queues()[0], 1, 3);
      require_value(source.close());
      fixture.detach_receiver();
      source = fixture.open_source();
      expect_gap(receive_result(source), fixture.queues()[0], 1, 3);
      for (std::int64_t value = 6; value <= 10; ++value)
      {
        fixture.send_value(0, value);
      }
      // Sequence 4 was committed as the resume anchor with the gap. Even
      // though the new freshness window starts at 9, it must be delivered.
      auto result = receive_result(source);
      expect_sequence(result, fixture.queues()[0], 4);
      acknowledge_if_required(source, result);
      expect_gap(receive_result(source), fixture.queues()[0], 5, 8);
      for (const std::uint64_t sequence : {9u, 10u})
      {
        result = receive_result(source);
        expect_sequence(result, fixture.queues()[0], sequence);
        acknowledge_if_required(source, result);
      }
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    }
  }

  TEST(PublicAllowedLoss, ReleasedAcknowledgedHeadRemainsProtectedAndLaterAcksDoNotCrossAHole)
  {
    PublicMultiSourceFixture fixture(loss_configuration(AcknowledgmentMode::Required));
    const auto firstId = fixture.send_value(0, 1);
    auto source = fixture.open_source();
    const auto original = std::get<Delivery>(receive_result(source));
    const auto saved = require_value(original._message.copy_message(64));
    for (std::int64_t value = 2; value <= 10; ++value)
    {
      fixture.send_value(0, value);
    }
    const auto repeated = std::get<Delivery>(receive_result(source));
    EXPECT_EQ(repeated._token, original._token);
    EXPECT_EQ(repeated._message._header, original._message._header);
    require_value(source.release(original._token));
    require_value(source.close());
    fixture.detach_receiver();
    source = fixture.open_source();
    const auto redelivery = std::get<Delivery>(receive_result(source));
    expect_sequence(redelivery, fixture.queues()[0], 1);
    EXPECT_EQ(redelivery._message._header._publication, firstId);
    EXPECT_NE(redelivery._token, original._token);
    expect_error(source.acknowledge(original._token), ErrorCode::StaleDelivery);
    expect_error(source.release(original._token), ErrorCode::StaleDelivery);
    require_value(source.acknowledge(redelivery._token));
    EXPECT_EQ(require_value(fixture.writer(0).acknowledged_sequence()), 1u);
    expect_gap(receive_result(source), fixture.queues()[0], 2, 8);
    for (const std::uint64_t sequence : {9u, 10u})
    {
      const auto result = receive_result(source);
      expect_sequence(result, fixture.queues()[0], sequence);
      acknowledge_if_required(source, result);
      EXPECT_EQ(require_value(fixture.writer(0).acknowledged_sequence()), 1u);
    }
    require_value(source.close());
    source = fixture.open_source();
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    fixture.send_value(0, 11);
    const auto next = receive_result(source);
    expect_sequence(next, fixture.queues()[0], 11);
    acknowledge_if_required(source, next);
    EXPECT_EQ(require_value(fixture.writer(0).acknowledged_sequence()), 1u);
    EXPECT_EQ(saved._header, original._message._header);
    EXPECT_EQ(std::get<std::int64_t>(require_value(saved.decode(fixture.codec()))[0]), 1);
  }

  TEST(PublicAllowedLoss, UnacknowledgedRestartReplaysFromTheCommittedLossFloor)
  {
    PublicMultiSourceFixture fixture(loss_configuration(AcknowledgmentMode::None));
    for (std::int64_t value = 1; value <= 6; ++value)
    {
      fixture.send_value(0, value);
    }
    auto source = fixture.open_source();
    expect_gap(receive_result(source), fixture.queues()[0], 1, 4);
    expect_sequence(receive_result(source), fixture.queues()[0], 5);
    require_value(source.close());
    fixture.detach_receiver();
    source = fixture.open_source();
    // The message was unacknowledged and can repeat. The declared lost
    // sequences 1..4 cannot reappear merely because the consumer restarted.
    expect_sequence(receive_result(source), fixture.queues()[0], 5);
    expect_sequence(receive_result(source), fixture.queues()[0], 6);
    for (std::int64_t value = 7; value <= 10; ++value)
    {
      fixture.send_value(0, value);
    }
    expect_gap(receive_result(source), fixture.queues()[0], 7, 8);
    require_value(source.close());
    source = fixture.open_source();
    expect_gap(receive_result(source), fixture.queues()[0], 7, 8);
    expect_sequence(receive_result(source), fixture.queues()[0], 9);
    require_value(source.close());
    source = fixture.open_source();
    expect_sequence(receive_result(source), fixture.queues()[0], 9);
  }

  TEST(PublicAllowedLoss, MixedDeliveryPoliciesPreserveTheRecoveringInputAndIndependentFifo)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      for (const bool shared : {false, true})
      {
        auto configuration = loss_configuration(mode);
        configuration._priorities = {1, 1};
        configuration._deliveries = {DeliveryPolicy::AllowLoss, DeliveryPolicy::RecoverFromLog};
        configuration._sharedProducer = shared;
        PublicMultiSourceFixture fixture(configuration);
        for (std::int64_t value = 1; value <= 8; ++value)
        {
          fixture.send_value(0, value);
        }
        fixture.send_value(1, 101);
        fixture.send_value(1, 102);
        const auto bytes = fixture.payload(103);
        const auto full = require_value(fixture.writer(1).send(
            require_value(fixture.producer(1).next_publication_id()), fixture.message(bytes)));
        EXPECT_EQ(full._status, AcceptanceStatus::Rejected);
        ASSERT_EQ(full._destinations.size(), 1u);
        EXPECT_EQ(full._destinations.front()._reason, ErrorCode::QueueFull);
        auto source = fixture.open_source();
        expect_gap(receive_result(source), fixture.queues()[0], 1, 6);
        for (const auto& [input, sequence] : std::array<std::pair<std::size_t, std::uint64_t>, 4>{
                 {{0, 7}, {1, 1}, {0, 8}, {1, 2}}})
        {
          const auto result = receive_result(source);
          expect_sequence(result, fixture.queues()[input], sequence);
          acknowledge_if_required(source, result);
        }
        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
        if (mode == AcknowledgmentMode::Required)
        {
          EXPECT_EQ(require_value(fixture.writer(0).acknowledged_sequence()), 0u);
          EXPECT_EQ(require_value(fixture.writer(1).acknowledged_sequence()), 2u);
        }
      }
    }
  }

  TEST(PublicAllowedLoss, ANewGapCanReplaceAnotherInputsNotificationWithoutDiscardingItsAnchor)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      auto configuration = loss_configuration(mode);
      configuration._selection = SelectionPolicy::Strict;
      configuration._priorities = {1, 2};
      configuration._deliveries = {DeliveryPolicy::AllowLoss, DeliveryPolicy::AllowLoss};
      PublicMultiSourceFixture fixture(configuration);
      for (std::int64_t value = 1; value <= 5; ++value)
      {
        fixture.send_value(0, value);
      }
      auto source = fixture.open_source();
      expect_gap(receive_result(source), fixture.queues()[0], 1, 3);
      for (std::int64_t value = 1; value <= 5; ++value)
      {
        fixture.send_value(1, 100 + value);
      }
      expect_gap(receive_result(source), fixture.queues()[1], 1, 3);
      // More input0 data arrives while input1 is selected. Its old anchor4
      // stays protected, even after input1's message consumes the marker.
      for (std::int64_t value = 6; value <= 12; ++value)
      {
        fixture.send_value(0, value);
      }
      for (const auto& [input, sequence] : std::array<std::pair<std::size_t, std::uint64_t>, 3>{
               {{1, 4}, {1, 5}, {0, 4}}})
      {
        const auto result = receive_result(source);
        expect_sequence(result, fixture.queues()[input], sequence);
        acknowledge_if_required(source, result);
      }
      expect_gap(receive_result(source), fixture.queues()[0], 5, 10);
    }
  }

  TEST(PublicAllowedLoss, GapNotificationDoesNotSpendFairBudgetOrAWeightedDraw)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      for (const auto policy : {SelectionPolicy::Fair, SelectionPolicy::WeightedRandom})
      {
        auto configuration = loss_configuration(mode);
        configuration._selection = policy;
        configuration._priorities = policy == SelectionPolicy::Fair ? std::vector<std::uint8_t>{2, 1} :
            std::vector<std::uint8_t>{1, 1};
        configuration._deliveries = policy == SelectionPolicy::Fair ?
            std::vector{DeliveryPolicy::AllowLoss, DeliveryPolicy::RecoverFromLog} :
            std::vector{DeliveryPolicy::RecoverFromLog, DeliveryPolicy::AllowLoss};
        if (policy == SelectionPolicy::WeightedRandom)
        {
          configuration._randomSeed = 0;
        }
        PublicMultiSourceFixture fixture(configuration);
        const std::size_t lossy = policy == SelectionPolicy::Fair ? 0 : 1;
        const std::size_t reliable = 1 - lossy;
        for (std::int64_t value = 1; value <= 4; ++value)
        {
          fixture.send_value(lossy, value);
        }
        fixture.send_value(reliable, 101);
        auto source = fixture.open_source();
        expect_gap(receive_result(source), fixture.queues()[lossy], 1, 2);
        const auto anchor = receive_result(source);
        // Seed0's first two weighted buckets are1 then0. A gap must discard
        // its tentative first draw, so the next result still chooses input1.
        expect_sequence(anchor, fixture.queues()[lossy], 3);
        acknowledge_if_required(source, anchor);
        if (policy == SelectionPolicy::Fair)
        {
          const auto second = receive_result(source);
          expect_sequence(second, fixture.queues()[lossy], 4);
          acknowledge_if_required(source, second);
          const auto other = receive_result(source);
          expect_sequence(other, fixture.queues()[reliable], 1);
          acknowledge_if_required(source, other);
        }
      }
    }
  }

  TEST(PublicAllowedLoss, FullProducerLogStillAllowsGapSettlementAndProcessingResolution)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      auto configuration = loss_configuration(mode, 1);
      configuration._publications = 4;
      PublicMultiSourceFixture fixture(configuration);
      for (std::int64_t value = 1; value <= 4; ++value)
      {
        fixture.send_value(0, value);
      }
      const auto bytes = fixture.payload(5);
      expect_error(fixture.writer(0).send(require_value(fixture.producer(0).next_publication_id()),
          fixture.message(bytes)), ErrorCode::LogFull);
      auto source = fixture.open_source();
      expect_gap(receive_result(source), fixture.queues()[0], 1, 3);
      require_value(source.close());
      source = fixture.open_source();
      expect_gap(receive_result(source), fixture.queues()[0], 1, 3);
      const auto result = receive_result(source);
      expect_sequence(result, fixture.queues()[0], 4);
      if (const auto* delivery = std::get_if<Delivery>(&result))
      {
        require_value(source.release(delivery->_token));
        const auto reissued = std::get<Delivery>(receive_result(source));
        require_value(source.acknowledge(reissued._token));
      }
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    }
  }
}
