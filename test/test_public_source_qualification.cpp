// Supported-profile qualification through public Session/Task/endpoints only.
// The fixture creates distinct registered producer Tasks/logs or one Task/log
// shared by several Queues, all in this test process. Actual independent
// processes and termination checkpoints have separate integration suites.
// Exact policy schedules are taught in test_public_multi_source.cpp; this matrix
// checks the same delivery/progress guarantees across the supported geometry.
#include "public_multi_source_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using namespace angaria::test_support;

  enum class DeliveryProfile
  {
    Recover,
    Loss,
    Mixed
  };

  struct QualificationCase
  {
    SelectionPolicy _selection;
    AcknowledgmentMode _acknowledgment;
    DeliveryProfile _delivery;
  };

  std::string case_name(const QualificationCase& value)
  {
    const std::string policy = value._selection == SelectionPolicy::Strict ? "Strict" :
        value._selection == SelectionPolicy::RoundRobin ? "RoundRobin" :
        value._selection == SelectionPolicy::Fair ? "Fair" : "WeightedRandom";
    return policy + (value._acknowledgment == AcknowledgmentMode::Required ? "Required" : "None") +
        (value._delivery == DeliveryProfile::Recover ? "Recover" :
            value._delivery == DeliveryProfile::Loss ? "Loss" : "Mixed");
  }

  std::vector<QualificationCase> qualification_cases()
  {
    std::vector<QualificationCase> cases;
    for (const auto policy : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin,
        SelectionPolicy::Fair, SelectionPolicy::WeightedRandom})
    {
      for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
      {
        for (const auto delivery : {DeliveryProfile::Recover, DeliveryProfile::Loss, DeliveryProfile::Mixed})
        {
          cases.push_back({policy, mode, delivery});
        }
      }
    }
    return cases;
  }

  MultiSourceConfiguration configuration_for(const QualificationCase& value, std::size_t count, bool shared)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = value._selection;
    configuration._acknowledgment = value._acknowledgment;
    configuration._sharedProducer = shared;
    configuration._ringCapacity = 2;
    // Positive, unequal priorities exercise ranked/weighted selection while
    // leaving RoundRobin free to ignore that metadata. Some ranks also tie.
    configuration._priorities.clear();
    for (std::size_t input = 0; input < count; ++input)
    {
      configuration._priorities.push_back(static_cast<std::uint8_t>(input % 3 + 1));
      const bool lossy = value._delivery == DeliveryProfile::Loss ||
          (value._delivery == DeliveryProfile::Mixed && input % 2 == 0);
      configuration._deliveries.push_back(lossy ? DeliveryPolicy::AllowLoss : DeliveryPolicy::RecoverFromLog);
    }
    if (value._selection == SelectionPolicy::WeightedRandom)
    {
      configuration._randomSeed = 0;
    }
    return configuration;
  }

  std::int64_t payload_value(std::size_t input, std::uint64_t sequence)
  {
    return static_cast<std::int64_t>(100 * (input + 1) + sequence);
  }

  std::size_t input_for(PublicMultiSourceFixture& fixture, QueueId queue)
  {
    const auto found = std::find(fixture.queues().begin(), fixture.queues().end(), queue);
    if (found == fixture.queues().end())
    {
      throw std::runtime_error("Source returned a Queue outside its registered membership");
    }
    return static_cast<std::size_t>(found - fixture.queues().begin());
  }

  void expect_queue_full(PublicMultiSourceFixture& fixture, std::size_t input)
  {
    const auto bytes = fixture.payload(-1);
    const auto publication = require_value(fixture.producer(input).next_publication_id());
    const auto outcome = require_value(fixture.writer(input).send(publication, fixture.message(bytes)));
    EXPECT_EQ(outcome._status, AcceptanceStatus::Rejected);
    ASSERT_EQ(outcome._destinations.size(), 1u);
    EXPECT_EQ(outcome._destinations.front()._reason, ErrorCode::QueueFull);
    EXPECT_FALSE(outcome._destinations.front()._queueSequence);
  }

  void drain(PublicMultiSourceFixture& fixture, SourceQueueSet& source,
      const MultiSourceConfiguration& configuration, const std::vector<std::vector<PublicationId>>& publications,
      std::vector<std::uint64_t> next, bool expectGaps, std::optional<ReceiveResult> first = {})
  {
    std::uint64_t remaining = 0;
    std::vector<unsigned> gaps(next.size());
    for (std::size_t input = 0; input < next.size(); ++input)
    {
      remaining += publications[input].size() + 1 - next[input];
    }
    bool checkedPin = false;
    while (remaining != 0)
    {
      auto result = first ? std::move(*first) : source.receive(std::chrono::seconds{1});
      first.reset();
      if (const auto* gap = std::get_if<DeliveryGap>(&result))
      {
        const auto input = input_for(fixture, gap->_queue);
        ASSERT_TRUE(expectGaps);
        ASSERT_EQ(configuration._deliveries[input], DeliveryPolicy::AllowLoss);
        ASSERT_EQ(gap->_firstSequence, next[input]);
        ASSERT_EQ(gap->_firstSequence, 1u);
        ASSERT_EQ(gap->_lastSequence, publications[input].size() - configuration._ringCapacity);
        ASSERT_EQ(++gaps[input], 1u);
        remaining -= gap->_lastSequence - gap->_firstSequence + 1;
        next[input] = gap->_lastSequence + 1;
        continue;
      }
      const bool required = configuration._acknowledgment == AcknowledgmentMode::Required;
      ASSERT_TRUE(required ? std::holds_alternative<Delivery>(result) : std::holds_alternative<MessageView>(result));
      const auto message = public_message(result);
      ASSERT_TRUE(message._header._queue);
      ASSERT_TRUE(message._header._queueSequence);
      const auto input = input_for(fixture, *message._header._queue);
      const auto sequence = *message._header._queueSequence;
      ASSERT_EQ(sequence, next[input]);
      ASSERT_LE(sequence, publications[input].size());
      EXPECT_EQ(message._header._publication, publications[input][sequence - 1]);
      EXPECT_EQ(message._header._flags, 0x80000001u);
      const auto decoded = require_value(fixture.codec().decode(message._payload));
      ASSERT_EQ(decoded.size(), 1u);
      EXPECT_EQ(std::get<std::int64_t>(decoded.front()), payload_value(input, sequence));
      if (required)
      {
        const auto& delivery = std::get<Delivery>(result);
        if (!checkedPin)
        {
          // Any other ready Queue still waits behind this Source-wide pin.
          // Repeating receive does not create an extra delivery obligation.
          const auto repeated = source.receive();
          ASSERT_TRUE(std::holds_alternative<Delivery>(repeated));
          EXPECT_EQ(std::get<Delivery>(repeated)._token, delivery._token);
          EXPECT_EQ(public_message(repeated)._header, message._header);
          checkedPin = true;
        }
        require_value(source.acknowledge(delivery._token));
      }
      ++next[input];
      --remaining;
    }
    for (std::size_t input = 0; input < next.size(); ++input)
    {
      EXPECT_EQ(next[input], publications[input].size() + 1);
      EXPECT_EQ(gaps[input], expectGaps && configuration._deliveries[input] == DeliveryPolicy::AllowLoss ? 1u : 0u);
    }
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
  }

  void expect_processing(PublicMultiSourceFixture& fixture, const MultiSourceConfiguration& configuration,
      const std::vector<std::vector<PublicationId>>& publications)
  {
    for (std::size_t input = 0; input < publications.size(); ++input)
    {
      if (configuration._acknowledgment == AcknowledgmentMode::Required)
      {
        // Successful later ACKs on a lossy Queue cannot certify its skipped
        // prefix; each reliable Queue has its own independently advanced prefix.
        EXPECT_EQ(require_value(fixture.writer(input).acknowledged_sequence()),
            configuration._deliveries[input] == DeliveryPolicy::AllowLoss ? 0u : publications[input].size());
      }
      else
      {
        expect_error(fixture.writer(input).acknowledged_sequence(), ErrorCode::UnsupportedPolicy);
      }
    }
  }

  class PublicSourceQualification : public testing::TestWithParam<QualificationCase>
  {
  };

  TEST_P(PublicSourceQualification, OrderGapCoverageColdReplacementAndCreditAgreeAcrossInputLayouts)
  {
    const auto scenario = GetParam();
    for (const std::size_t count : {1u, 2u, 4u, 8u})
    {
      if (count == 1 && scenario._delivery == DeliveryProfile::Mixed)
      {
        continue; // A single Queue cannot mix two delivery policies.
      }
      for (const bool shared : {true, false})
      {
        if (count == 1 && !shared)
        {
          continue; // One input has exactly one producer in either layout.
        }
        SCOPED_TRACE(testing::Message{} << "inputs=" << count << " shared_log=" << shared);
        const auto configuration = configuration_for(scenario, count, shared);
        PublicMultiSourceFixture fixture(configuration);
        std::vector<std::vector<PublicationId>> publications(count);
        for (std::size_t input = 0; input < count; ++input)
        {
          const std::uint64_t accepted = configuration._deliveries[input] == DeliveryPolicy::AllowLoss ? 6 : 2;
          for (std::uint64_t sequence = 1; sequence <= accepted; ++sequence)
          {
            publications[input].push_back(fixture.send_value(input, payload_value(input, sequence)));
          }
          if (configuration._deliveries[input] == DeliveryPolicy::RecoverFromLog)
          {
            expect_queue_full(fixture, input);
          }
        }
        auto source = fixture.open_source();
        const auto first = source.receive(std::chrono::seconds{1});
        std::optional<Message> saved;
        std::optional<DeliveryToken> stale;
        if (!std::holds_alternative<DeliveryGap>(first))
        {
          ASSERT_TRUE(scenario._acknowledgment == AcknowledgmentMode::Required ?
              std::holds_alternative<Delivery>(first) : std::holds_alternative<MessageView>(first));
          saved.emplace(require_value(public_message(first).copy_message(64)));
          EXPECT_EQ(saved->_header, public_message(first)._header);
          if (const auto* delivery = std::get_if<Delivery>(&first))
          {
            stale = delivery->_token;
          }
        }
        // Stop before certifying any message or settling the first gap. This
        // replaces the owning Task claim, not just the Source handle.
        require_value(source.close());
        fixture.detach_receiver();
        source = fixture.open_source();
        if (stale)
        {
          expect_error(source.acknowledge(*stale), ErrorCode::StaleDelivery);
          expect_error(source.release(*stale), ErrorCode::StaleDelivery);
        }
        std::optional<ReceiveResult> repeatedGap;
        if (const auto* gap = std::get_if<DeliveryGap>(&first))
        {
          repeatedGap.emplace(source.receive(std::chrono::seconds{1}));
          const auto* repeated = std::get_if<DeliveryGap>(&*repeatedGap);
          ASSERT_NE(repeated, nullptr);
          EXPECT_EQ(repeated->_queue, gap->_queue);
          EXPECT_EQ(repeated->_firstSequence, gap->_firstSequence);
          EXPECT_EQ(repeated->_lastSequence, gap->_lastSequence);
        }
        drain(fixture, source, configuration, publications, std::vector<std::uint64_t>(count, 1),
            scenario._delivery != DeliveryProfile::Recover, std::move(repeatedGap));
        ASSERT_FALSE(HasFatalFailure());
        expect_processing(fixture, configuration, publications);

        require_value(source.close());
        fixture.detach_receiver();
        source = fixture.open_source();
        std::vector<std::uint64_t> restart(count);
        for (std::size_t input = 0; input < count; ++input)
        {
          // Required resumes resolved progress. None may repeat messages,
          // but its loss floor must never reintroduce an already declared gap.
          restart[input] = scenario._acknowledgment == AcknowledgmentMode::Required ? publications[input].size() + 1 :
              configuration._deliveries[input] == DeliveryPolicy::AllowLoss ? 5 : 1;
        }
        drain(fixture, source, configuration, publications, restart, false);
        ASSERT_FALSE(HasFatalFailure());
        expect_processing(fixture, configuration, publications);

        // Credit returned by either mode permits a new accepted message per
        // Queue. Known QueueFull rejections above did not consume its sequence.
        for (std::size_t input = 0; input < count; ++input)
        {
          restart[input] = publications[input].size() + 1;
          publications[input].push_back(fixture.send_value(input, payload_value(input, restart[input])));
        }
        drain(fixture, source, configuration, publications, restart, false);
        ASSERT_FALSE(HasFatalFailure());
        expect_processing(fixture, configuration, publications);
        require_value(source.close());
        if (saved)
        {
          const auto queue = saved->_header._queue;
          ASSERT_TRUE(queue);
          const auto input = input_for(fixture, *queue);
          EXPECT_EQ(std::get<std::int64_t>(require_value(saved->decode(fixture.codec())).front()),
              payload_value(input, *saved->_header._queueSequence));
        }
      }
    }
  }

  TEST(PublicSourceQualificationCredit, FairAndWeightedReplayCannotFreeANewerReliableMessagesSlot)
  {
    // Strict/RoundRobin already have the longer wrapped-history replacement
    // example. Add the same full-slot observation for the two later policies;
    // it tests absolute credit, not a particular cross-input selection order.
    for (const auto policy : {SelectionPolicy::Fair, SelectionPolicy::WeightedRandom})
    {
      for (const bool shared : {true, false})
      {
        SCOPED_TRACE(testing::Message{} << "weighted=" << (policy == SelectionPolicy::WeightedRandom)
            << " shared_log=" << shared);
        MultiSourceConfiguration configuration;
        configuration._selection = policy;
        configuration._acknowledgment = AcknowledgmentMode::None;
        configuration._priorities = {1, 1};
        configuration._sharedProducer = shared;
        configuration._ringCapacity = 1;
        if (policy == SelectionPolicy::WeightedRandom)
        {
          configuration._randomSeed = 0;
        }
        PublicMultiSourceFixture fixture(configuration);
        auto source = fixture.open_source();
        std::vector<std::vector<PublicationId>> publications(2);
        for (std::uint64_t sequence = 1; sequence <= 3; ++sequence)
        {
          for (std::size_t input = 0; input < 2; ++input)
          {
            publications[input].push_back(fixture.send_value(input, payload_value(input, sequence)));
          }
          drain(fixture, source, configuration, publications, std::vector<std::uint64_t>(2, sequence), false);
          ASSERT_FALSE(HasFatalFailure());
        }
        for (std::size_t input = 0; input < 2; ++input)
        {
          publications[input].push_back(fixture.send_value(input, payload_value(input, 4)));
          expect_queue_full(fixture, input);
        }
        require_value(source.close());
        fixture.detach_receiver();
        source = fixture.open_source();
        std::vector<std::uint64_t> sequences(2);
        for (std::size_t received = 0; received < 8; ++received)
        {
          const auto result = source.receive(std::chrono::seconds{1});
          ASSERT_TRUE(std::holds_alternative<MessageView>(result));
          const auto message = public_message(result);
          ASSERT_TRUE(message._header._queue);
          const auto input = input_for(fixture, *message._header._queue);
          const auto sequence = ++sequences[input];
          ASSERT_LE(sequence, 4u);
          EXPECT_EQ(message._header._queueSequence, sequence);
          EXPECT_EQ(message._header._publication, publications[input][sequence - 1]);
          if (sequence <= 3)
          {
            // Sequence4 still occupies the only slot. Replaying old immutable
            // log records must not return that newer message's transport credit.
            expect_queue_full(fixture, input);
          }
        }
        EXPECT_EQ(sequences, (std::vector<std::uint64_t>{4, 4}));
        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
        for (std::size_t input = 0; input < 2; ++input)
        {
          fixture.send_value(input, payload_value(input, 5));
        }
      }
    }
  }

  INSTANTIATE_TEST_SUITE_P(SupportedProfile, PublicSourceQualification,
      testing::ValuesIn(qualification_cases()), [](const testing::TestParamInfo<QualificationCase>& information)
      {
        return case_name(information.param);
      });
}
