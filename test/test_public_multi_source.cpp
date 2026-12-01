// These are application-level examples: all setup, sends, receives, copies and
// token operations use public Angaria calls. Private fault injection belongs
// to the progress/transport suites, not these ordinary consumer loops.
#include "public_multi_source_fixture.h"
#include "result_assertions.h"
#include "angaria/log.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  using namespace angaria::test_support;

  ReceiveResult next_result(SourceQueueSet& source)
  {
    return source.receive(std::chrono::seconds{1});
  }

  void complete(SourceQueueSet& source, const ReceiveResult& result)
  {
    if (const auto* delivery = std::get_if<Delivery>(&result))
    {
      require_value(source.acknowledge(delivery->_token));
    }
  }

  void expect_input(const ReceiveResult& result, QueueId queue, std::uint64_t sequence)
  {
    const auto message = public_message(result);
    ASSERT_TRUE(message._header._queue);
    ASSERT_TRUE(message._header._queueSequence);
    EXPECT_EQ(*message._header._queue, queue);
    EXPECT_EQ(*message._header._queueSequence, sequence);
  }

  void expect_full(PublicMultiSourceFixture& fixture, std::size_t input)
  {
    const auto bytes = fixture.payload(-1);
    const auto id = require_value(fixture.producer(input).next_publication_id());
    const auto result = require_value(fixture.writer(input).send(id, fixture.message(bytes)));
    EXPECT_EQ(result._status, AcceptanceStatus::Rejected);
    ASSERT_EQ(result._destinations.size(), 1u);
    EXPECT_EQ(result._destinations.front()._reason, ErrorCode::QueueFull);
  }

  TEST(PublicMultiSource, RoundRobinPreservesEveryInputFifoAndIgnoresPriorityInBothModes)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      for (const auto shared : {false, true})
      {
        for (const std::size_t count : {1u, 2u, 4u, 8u})
        {
          SCOPED_TRACE(::testing::Message{} << "inputs=" << count << " shared=" << shared
              << " acknowledged=" << (mode == AcknowledgmentMode::Required));
          MultiSourceConfiguration configuration;
          configuration._acknowledgment = mode;
          configuration._sharedProducer = shared;
          configuration._priorities.resize(count);
          for (std::size_t input = 0; input < count; ++input)
          {
            configuration._priorities[input] = input % 2 == 0 ? 0 : 255;
          }
          PublicMultiSourceFixture fixture(configuration);
          for (std::size_t input = 0; input < count; ++input)
          {
            for (std::size_t round = 0; round < 3; ++round)
            {
              fixture.send_value(input, static_cast<std::int64_t>(100 * input + round));
            }
          }
          auto source = fixture.open_source();
          for (std::size_t round = 0; round < 3; ++round)
          {
            for (std::size_t input = 0; input < count; ++input)
            {
              const auto result = next_result(source);
              expect_input(result, fixture.queues()[input], round + 1);
              const auto decoded = require_value(fixture.codec().decode(public_message(result)._payload));
              EXPECT_EQ(std::get<std::int64_t>(decoded[0]), static_cast<std::int64_t>(100 * input + round));
              complete(source, result);
            }
          }
          EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
          if (mode == AcknowledgmentMode::Required)
          {
            for (std::size_t input = 0; input < count; ++input)
            {
              EXPECT_EQ(require_value(fixture.writer(input).acknowledged_sequence()), 3u);
            }
          }
        }
      }
    }
  }

  TEST(PublicMultiSource, StrictRetainsTieRotationAcrossHigherPriorityPreemption)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::Strict;
    configuration._priorities = {7, 8, 7};
    configuration._sharedProducer = true;
    PublicMultiSourceFixture fixture(configuration);
    for (const auto input : {0u, 2u})
    {
      fixture.send_value(input, 1);
      fixture.send_value(input, 2);
    }
    auto source = fixture.open_source();
    const std::array<std::size_t, 5> expected{0, 1, 2, 1, 0};
    std::array<std::uint64_t, 3> sequence{};
    for (const auto input : expected)
    {
      if (input == 1)
      {
        fixture.send_value(input, 10);
      }
      const auto result = next_result(source);
      expect_input(result, fixture.queues()[input], ++sequence[input]);
      complete(source, result);
    }
  }

  TEST(PublicMultiSource, FairIssuesRankedMessageQuotasAndPreservesFifoInBothModes)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      for (const bool shared : {false, true})
      {
        SCOPED_TRACE(::testing::Message{} << "shared=" << shared
            << " acknowledged=" << (mode == AcknowledgmentMode::Required));
        MultiSourceConfiguration configuration;
        configuration._selection = SelectionPolicy::Fair;
        configuration._acknowledgment = mode;
        configuration._sharedProducer = shared;
        configuration._priorities = {2, 1, 1, 2};
        PublicMultiSourceFixture fixture(configuration);
        // All inputs are backlogged at the start of each of three rounds.
        // The high-priority inputs alternate until both exhaust their quotas
        // before either low-priority input can take a turn.
        for (std::size_t input = 0; input < 4; ++input)
        {
          for (std::uint64_t sequence = 1; sequence <= 3u * configuration._priorities[input]; ++sequence)
          {
            fixture.send_value(input, static_cast<std::int64_t>(100 * input + sequence));
          }
        }
        auto source = fixture.open_source();
        std::array<std::uint64_t, 4> sequences{};
        for (unsigned round = 0; round < 3; ++round)
        {
          for (const auto input : {0u, 3u, 0u, 3u, 1u, 2u})
          {
            const auto result = next_result(source);
            const auto sequence = ++sequences[input];
            EXPECT_EQ(std::holds_alternative<Delivery>(result), mode == AcknowledgmentMode::Required);
            EXPECT_EQ(std::holds_alternative<MessageView>(result), mode == AcknowledgmentMode::None);
            expect_input(result, fixture.queues()[input], sequence);
            const auto decoded = require_value(fixture.codec().decode(public_message(result)._payload));
            EXPECT_EQ(std::get<std::int64_t>(decoded[0]), static_cast<std::int64_t>(100 * input + sequence));
            complete(source, result);
          }
        }
        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
      }
    }
  }

  TEST(PublicMultiSource, FairResetsOnlyWhenReadyAllowancesAreSpentAndIdleAllowanceDoesNotAccumulate)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      SCOPED_TRACE(mode == AcknowledgmentMode::Required ? "required" : "none");
      MultiSourceConfiguration configuration;
      configuration._selection = SelectionPolicy::Fair;
      configuration._acknowledgment = mode;
      configuration._priorities = {2, 1, 1};
      PublicMultiSourceFixture fixture(configuration);
      auto source = fixture.open_source();
      const auto receive = [&](std::size_t input, std::uint64_t sequence)
      {
        const auto result = next_result(source);
        expect_input(result, fixture.queues()[input], sequence);
        complete(source, result);
      };

      fixture.send_value(0, 1);
      fixture.send_value(1, 1);
      receive(0, 1);
      receive(1, 1);
      // A was briefly idle and then spends its unused round-1 allowance.
      fixture.send_value(0, 2);
      receive(0, 2);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
      fixture.send_value(0, 3);
      fixture.send_value(2, 1);
      receive(2, 1); // The empty poll did not replenish A ahead of C.
      receive(0, 3); // A is now the only ready input. B and C cannot hold round 1 open.

      fixture.send_value(0, 4);
      fixture.send_value(0, 5);
      fixture.send_value(1, 2);
      fixture.send_value(1, 3);
      receive(0, 4);
      receive(1, 2); // B gets its round-2 allowance even after missing the reset.
      receive(0, 5);
      receive(1, 3);

      fixture.send_value(2, 2);
      fixture.send_value(2, 3);
      fixture.send_value(1, 4);
      receive(2, 2);
      // C missed round 2 and has only one turn in round 3. The equal-rank
      // cursor carries across the reset to round 4 and gives B its next turn.
      receive(1, 4);
      receive(2, 3);
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    }
  }

  TEST(PublicMultiSource, FairKeepsTheTieCursorWhenTheNextRoundStarts)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::Fair;
    configuration._priorities = {1, 1};
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(1, 1);
    fixture.send_value(1, 2);
    auto source = fixture.open_source();
    for (std::uint64_t sequence = 1; sequence <= 2; ++sequence)
    {
      const auto result = next_result(source);
      expect_input(result, fixture.queues()[1], sequence);
      complete(source, result);
    }
    fixture.send_value(0, 1);
    fixture.send_value(0, 2);
    fixture.send_value(1, 3);
    // B had two consecutive turns while A was idle. A then takes the last
    // turn of round 2. Round 3 starts after A even though both are ready.
    const std::array<std::pair<std::size_t, std::uint64_t>, 3> expected{{{0, 1}, {1, 3}, {0, 2}}};
    for (const auto& [input, sequence] : expected)
    {
      const auto result = next_result(source);
      expect_input(result, fixture.queues()[input], sequence);
      complete(source, result);
    }
  }

  TEST(PublicMultiSource, FairChargesEachFreshIssuanceAndPreservesItsBudgetAcrossReplacement)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::Fair;
    configuration._priorities = {2, 1};
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(0, 11);
    fixture.send_value(1, 22);
    auto source = fixture.open_source();
    const auto first = std::get<Delivery>(next_result(source));
    expect_input(first, fixture.queues()[0], 1);
    EXPECT_EQ(std::get<Delivery>(next_result(source))._token, first._token);
    EXPECT_EQ(std::get<Delivery>(next_result(source))._token, first._token);
    require_value(source.release(first._token));
    const auto reissued = std::get<Delivery>(next_result(source));
    expect_input(reissued, fixture.queues()[0], 1);
    EXPECT_NE(reissued._token, first._token);
    // Repeating the pin and releasing it spent nothing, but the actual reissue
    // exhausted A. Closing releases the pin while preserving that debit.
    require_value(source.close());
    fixture.detach_receiver();
    auto replacement = fixture.open_source();
    for (const auto& token : {first._token, reissued._token})
    {
      expect_error(replacement.acknowledge(token), ErrorCode::StaleDelivery);
    }
    const auto other = std::get<Delivery>(next_result(replacement));
    expect_input(other, fixture.queues()[1], 1);
    require_value(replacement.acknowledge(other._token));
    const auto nextRound = std::get<Delivery>(next_result(replacement));
    expect_input(nextRound, fixture.queues()[0], 1);
    EXPECT_EQ(nextRound._message._header._publication, first._message._header._publication);
    require_value(replacement.acknowledge(nextRound._token));
  }

  TEST(PublicMultiSource, FairWithoutAcknowledgmentReopensWithInitialAllowanceAndReplays)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::Fair;
    configuration._acknowledgment = AcknowledgmentMode::None;
    configuration._priorities = {2, 1};
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(0, 11);
    fixture.send_value(0, 12);
    fixture.send_value(1, 22);
    auto source = fixture.open_source();
    expect_input(next_result(source), fixture.queues()[0], 1);
    expect_input(next_result(source), fixture.queues()[0], 2);
    require_value(source.close());
    fixture.detach_receiver();
    source = fixture.open_source();
    // A spent both turns before closing. None starts a new local scheduler
    // and replays from the retained log with both initial turns restored.
    expect_input(next_result(source), fixture.queues()[0], 1);
    expect_input(next_result(source), fixture.queues()[0], 2);
    expect_input(next_result(source), fixture.queues()[1], 1);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
  }

  TEST(PublicMultiSource, FairResolvesLowerPriorityUnknownReadinessBeforeIssuing)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::Fair;
    configuration._sharedProducer = true;
    configuration._priorities = {2, 1};
    configuration._ringCapacity = 128;
    PublicMultiSourceFixture fixture(configuration);
    for (std::int64_t value = 0; value < 31; ++value)
    {
      fixture.send_value(0, value);
    }
    fixture.send_value(1, 100);
    auto source = fixture.open_source();
    // A uses one record check. B needs 32 checks of the same shared log,
    // including A's earlier records. The aggregate 32-record probe must
    // yield with B unresolved before Fair selects from the complete set.
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    for (std::uint64_t sequence = 1; sequence <= 2; ++sequence)
    {
      const auto result = next_result(source);
      expect_input(result, fixture.queues()[0], sequence);
      complete(source, result);
    }
    const auto lower = next_result(source);
    expect_input(lower, fixture.queues()[1], 1);
    complete(source, lower);
  }

  TEST(PublicMultiSource, WeightedRandomUsesCanonicalReadyIntervalsAndSkipsEmptyAndSingletonDraws)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      for (const bool shared : {false, true})
      {
        SCOPED_TRACE(::testing::Message{} << "shared=" << shared
            << " acknowledged=" << (mode == AcknowledgmentMode::Required));
        MultiSourceConfiguration configuration;
        configuration._selection = SelectionPolicy::WeightedRandom;
        configuration._acknowledgment = mode;
        configuration._sharedProducer = shared;
        configuration._priorities = {1, 2, 3};
        configuration._randomSeed = 0;
        PublicMultiSourceFixture fixture(configuration);
        auto source = fixture.open_source();
        std::array<std::uint64_t, 3> sequences{};
        const auto receive = [&](std::size_t input)
        {
          const auto result = next_result(source);
          EXPECT_EQ(std::holds_alternative<Delivery>(result), mode == AcknowledgmentMode::Required);
          expect_input(result, fixture.queues()[input], ++sequences[input]);
          complete(source, result);
        };

        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
        fixture.send_value(1, 11);
        receive(1);
        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
        fixture.send_value(0, 21);
        fixture.send_value(2, 22);
        // The first seed-zero output ends in ...dcdaf. Bucket 3 of 4 goes
        // to input 2; empty input 1 has no interval even though it has weight.
        receive(2);
        receive(0);

        for (std::size_t input = 0; input < 3; ++input)
        {
          fixture.send_value(input, 30 + static_cast<std::int64_t>(input));
        }
        receive(0); // Seed-zero output 2 gives bucket 0 of 6.
        receive(2); // Output 3 gives bucket 4 of 5, with input 0 now empty.
        receive(1);
        fixture.send_value(0, 41);
        fixture.send_value(2, 42);
        receive(0); // Output 4 still gives bucket 0 of 4.
        receive(2);
        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
      }
    }
  }

  TEST(PublicMultiSource, WeightedRandomRetainsCommittedDrawsAcrossRequiredOwnerReplacement)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::WeightedRandom;
    configuration._priorities = {1, 1};
    configuration._randomSeed = 0;
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(0, 11);
    fixture.send_value(1, 22);
    auto source = fixture.open_source();

    // With both inputs ready, seed zero chooses B, A, then B. Repeats
    // return the pin, and closing that owner releases B without redrawing.
    const auto first = std::get<Delivery>(next_result(source));
    expect_input(first, fixture.queues()[1], 1);
    EXPECT_EQ(std::get<Delivery>(next_result(source))._token, first._token);
    EXPECT_EQ(std::get<Delivery>(next_result(source))._token, first._token);
    require_value(source.close());
    fixture.detach_receiver();

    auto replacement = fixture.open_source();
    expect_error(replacement.acknowledge(first._token), ErrorCode::StaleDelivery);
    const auto second = std::get<Delivery>(next_result(replacement));
    expect_input(second, fixture.queues()[0], 1);
    require_value(replacement.release(second._token));
    const auto third = std::get<Delivery>(next_result(replacement));
    expect_input(third, fixture.queues()[1], 1);
    EXPECT_EQ(third._message._header._publication, first._message._header._publication);
    EXPECT_NE(third._token, first._token);
    complete(replacement, third);
    const auto last = next_result(replacement);
    expect_input(last, fixture.queues()[0], 1);
    complete(replacement, last);
  }

  TEST(PublicMultiSource, WeightedRandomCommitsRejectedAndAcceptedDrawsTogether)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::WeightedRandom;
    configuration._priorities = {1, 2};
    // The first SplitMix64 state wraps to zero and produces zero, below
    // the threshold of 1 for a total weight of 3. The next output gives
    // bucket 1, and the output after that gives bucket 0.
    configuration._randomSeed = 0x61c8864680b583ebULL;
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(0, 11);
    fixture.send_value(1, 21);
    fixture.send_value(1, 22);
    auto source = fixture.open_source();

    const auto accepted = next_result(source);
    expect_input(accepted, fixture.queues()[1], 1);
    complete(source, accepted);
    const auto following = next_result(source);
    expect_input(following, fixture.queues()[0], 1);
    complete(source, following);
  }

  TEST(PublicMultiSource, WeightedRandomNoneReplaysFromItsRecordedEffectiveSeed)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::WeightedRandom;
    configuration._acknowledgment = AcknowledgmentMode::None;
    configuration._priorities = {1, 1};
    configuration._randomSeed = 0;
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(0, 11);
    fixture.send_value(1, 22);
    auto source = fixture.open_source();
    const auto first = next_result(source);
    ASSERT_TRUE(std::holds_alternative<MessageView>(first));
    expect_input(first, fixture.queues()[1], 1);
    const auto publication = public_message(first)._header._publication;
    require_value(source.close());
    fixture.detach_receiver();

    // Resetting to seed zero selects B again before A, even though B's
    // producer already has its transport credit from the prior receive.
    auto replacement = fixture.open_source();
    const auto replay = next_result(replacement);
    expect_input(replay, fixture.queues()[1], 1);
    EXPECT_EQ(public_message(replay)._header._publication, publication);
    expect_input(next_result(replacement), fixture.queues()[0], 1);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(replacement.receive()));
  }

  TEST(PublicMultiSource, WeightedRandomHonorsTheSharedLogProbeBoundBeforeDrawing)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::WeightedRandom;
    configuration._sharedProducer = true;
    configuration._priorities = {1, 1};
    configuration._randomSeed = 0;
    configuration._ringCapacity = 128;
    PublicMultiSourceFixture fixture(configuration);
    for (std::int64_t value = 0; value < 31; ++value)
    {
      fixture.send_value(0, value);
    }
    fixture.send_value(1, 100);
    auto source = fixture.open_source();
    // One check finds A. Another 32 are needed to reach B in the same
    // log, so the first probe yields before establishing the ready set.
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    const auto result = next_result(source);
    expect_input(result, fixture.queues()[1], 1);
    complete(source, result);
  }

  TEST(PublicMultiSource, WeightedRandomProducesProportionalSharesWithBothInputsReady)
  {
    MultiSourceConfiguration configuration;
    configuration._selection = SelectionPolicy::WeightedRandom;
    configuration._acknowledgment = AcknowledgmentMode::None;
    configuration._priorities = {1, 3};
    configuration._randomSeed = 0;
    configuration._publications = 1025;
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(0, 1);
    fixture.send_value(1, 1);
    auto source = fixture.open_source();

    // Refill only the input that just delivered, so every draw sees both
    // weights. Test the aggregate share without asserting a starvation bound.
    std::array<std::uint64_t, 2> counts{};
    for (std::size_t sample = 0; sample < 1024; ++sample)
    {
      const auto result = next_result(source);
      const auto queue = public_message(result)._header._queue;
      ASSERT_TRUE(queue == fixture.queues()[0] || queue == fixture.queues()[1]);
      const std::size_t input = queue == fixture.queues()[0] ? 0 : 1;
      expect_input(result, fixture.queues()[input], ++counts[input]);
      fixture.send_value(input, static_cast<std::int64_t>(counts[input] + 1));
    }
    EXPECT_GE(counts[0], 205u); // Between 20% and 30%, centered at 25%.
    EXPECT_LE(counts[0], 307u);
  }

  TEST(PublicMultiSource, OnePinReleasedHeadsAndExactHeadersRemainSourceWide)
  {
    MultiSourceConfiguration configuration;
    configuration._priorities = {1, 1};
    PublicMultiSourceFixture fixture(configuration);
    fixture.send_value(0, 11);
    fixture.send_value(1, 22);
    auto source = fixture.open_source();
    const auto first = std::get<Delivery>(next_result(source));
    const auto repeated = std::get<Delivery>(next_result(source));
    EXPECT_EQ(repeated._token, first._token);
    EXPECT_EQ(repeated._message._header, first._message._header);
    const auto copied = require_value(first._message.copy_message(64));
    require_value(source.release(first._token));
    const auto other = std::get<Delivery>(next_result(source));
    expect_input(other, fixture.queues()[1], 1);
    require_value(source.release(other._token));
    // Both input heads are Pending again, but there is still only one active
    // delivery. Round robin resumes from the member actually last issued.
    const auto redelivery = std::get<Delivery>(next_result(source));
    expect_input(redelivery, fixture.queues()[0], 1);
    EXPECT_NE(redelivery._token, first._token);
    expect_error(source.acknowledge(first._token), ErrorCode::StaleDelivery);
    require_value(source.acknowledge(redelivery._token));
    EXPECT_EQ(require_value(fixture.writer(0).acknowledged_sequence()), 1u);
    EXPECT_EQ(require_value(fixture.writer(1).acknowledged_sequence()), 0u);
    const auto last = std::get<Delivery>(next_result(source));
    expect_input(last, fixture.queues()[1], 1);
    require_value(source.acknowledge(last._token));
    require_value(source.close());
    EXPECT_EQ(copied._header, first._message._header);
    EXPECT_EQ(std::get<std::int64_t>(require_value(copied.decode(fixture.codec()))[0]), 11);
  }

  TEST(PublicMultiSource, EmptyInputsRejoinWithoutChangingTheSelectedCursorOnTimeout)
  {
    PublicMultiSourceFixture fixture;
    fixture.send_value(1, 1);
    fixture.send_value(2, 2);
    auto source = fixture.open_source();
    for (const auto input : {1u, 2u})
    {
      const auto result = next_result(source);
      expect_input(result, fixture.queues()[input], 1);
      complete(source, result);
    }
    fixture.send_value(0, 3);
    auto result = next_result(source);
    expect_input(result, fixture.queues()[0], 1);
    complete(source, result);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    fixture.send_value(0, 4);
    fixture.send_value(1, 5);
    result = next_result(source);
    expect_input(result, fixture.queues()[1], 2);
    complete(source, result);
  }

  TEST(PublicMultiSource, SharedLogScanBudgetYieldCannotSkipAnEarlierUnknownMember)
  {
    MultiSourceConfiguration configuration;
    configuration._sharedProducer = true;
    configuration._priorities = {1, 1};
    configuration._ringCapacity = 128;
    PublicMultiSourceFixture fixture(configuration);
    for (std::int64_t value = 0; value < 40; ++value)
    {
      fixture.send_value(1, value);
    }
    fixture.send_value(0, 100);
    auto source = fixture.open_source();
    // A is first in cyclic order, but its head lies beyond one 32-record
    // routing slice. B being ready does not prove A is empty.
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    const auto result = next_result(source);
    expect_input(result, fixture.queues()[0], 1);
    complete(source, result);
  }

  TEST(PublicMultiSource, RequiredClosePreservesCursorWhileNoneReopensFromItsInitialTurn)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      MultiSourceConfiguration configuration;
      configuration._priorities = {1, 1};
      configuration._acknowledgment = mode;
      PublicMultiSourceFixture fixture(configuration);
      fixture.send_value(0, 1);
      fixture.send_value(1, 2);
      auto source = fixture.open_source();
      const auto first = next_result(source);
      expect_input(first, fixture.queues()[0], 1);
      // Closing an acknowledged pin releases it, preserving its Source cursor
      // and protected Queue head. None deliberately resets/replays on reopen.
      require_value(source.close());
      auto reopened = fixture.open_source();
      const auto result = next_result(reopened);
      expect_input(result, fixture.queues()[mode == AcknowledgmentMode::Required ? 1 : 0], 1);
      if (mode == AcknowledgmentMode::Required)
      {
        expect_error(reopened.acknowledge(std::get<Delivery>(first)._token), ErrorCode::StaleDelivery);
      }
      complete(reopened, result);
    }
  }

  TEST(PublicMultiSource, ReplacingTheTaskPreservesUnequalPrefixesPendingHeadsAndPerInputCredit)
  {
    for (const auto policy : {SelectionPolicy::RoundRobin, SelectionPolicy::Strict})
    {
      for (const bool shared : {false, true})
      {
        SCOPED_TRACE(::testing::Message{} << "shared=" << shared
            << " strict=" << (policy == SelectionPolicy::Strict));
        MultiSourceConfiguration configuration;
        configuration._selection = policy;
        configuration._sharedProducer = shared;
        configuration._priorities = {7, 7, 7};
        configuration._ringCapacity = 1;
        PublicMultiSourceFixture fixture(configuration);
        std::array<PublicationId, 3> first;
        std::array<PublicationId, 3> second;
        for (std::size_t input = 0; input < first.size(); ++input)
        {
          first[input] = fixture.send_value(input, static_cast<std::int64_t>(input + 1));
        }
        auto source = fixture.open_source();
        const auto processed = std::get<Delivery>(next_result(source));
        expect_input(processed, fixture.queues()[0], 1);
        require_value(source.acknowledge(processed._token));
        const auto released = std::get<Delivery>(next_result(source));
        expect_input(released, fixture.queues()[1], 1);
        require_value(source.release(released._token));
        const auto pinned = std::get<Delivery>(next_result(source));
        expect_input(pinned, fixture.queues()[2], 1);
        const auto saved = require_value(pinned._message.copy_message(64));

        // Each initial issue returned that Queue's sole slot, even though
        // only input 0 has certified processing. New sends recycle all three
        // descriptors while the other two log-backed heads remain protected.
        for (std::size_t input = 0; input < second.size(); ++input)
        {
          second[input] = fixture.send_value(input, static_cast<std::int64_t>(10 + input));
          expect_full(fixture, input);
          EXPECT_EQ(require_value(fixture.writer(input).acknowledged_sequence()), input == 0 ? 1u : 0u);
        }
        require_value(source.close());
        fixture.detach_receiver();
        auto replacement = fixture.open_source();
        for (const auto& token : {released._token, pinned._token})
        {
          expect_error(replacement.acknowledge(token), ErrorCode::StaleDelivery);
          expect_error(replacement.release(token), ErrorCode::StaleDelivery);
        }

        const auto next = std::get<Delivery>(next_result(replacement));
        expect_input(next, fixture.queues()[0], 2);
        EXPECT_EQ(next._message._header._publication, second[0]);
        EXPECT_GT(next._token._consumer._incarnation, pinned._token._consumer._incarnation);
        require_value(replacement.acknowledge(next._token));
        for (const std::size_t input : {1u, 2u})
        {
          const auto redelivered = std::get<Delivery>(next_result(replacement));
          expect_input(redelivered, fixture.queues()[input], 1);
          EXPECT_EQ(redelivered._message._header._publication, first[input]);
          const auto repeated = std::get<Delivery>(next_result(replacement));
          EXPECT_EQ(repeated._token, redelivered._token);
          EXPECT_EQ(repeated._message._header, redelivered._message._header);
          // Redelivery and ACK of an already credited head must not free the
          // newer message's slot, nor certify any other input's pending head.
          expect_full(fixture, input);
          require_value(replacement.acknowledge(redelivered._token));
          expect_full(fixture, input);
          EXPECT_EQ(require_value(fixture.writer(input).acknowledged_sequence()), 1u);
          if (input == 1)
          {
            EXPECT_EQ(require_value(fixture.writer(2).acknowledged_sequence()), 0u);
          }
        }
        const auto nextSecond = std::get<Delivery>(next_result(replacement));
        expect_input(nextSecond, fixture.queues()[1], 2);
        EXPECT_EQ(nextSecond._message._header._publication, second[1]);
        const auto third = fixture.send_value(1, 31);
        expect_full(fixture, 1);
        require_value(replacement.acknowledge(nextSecond._token));
        const auto lastSecond = std::get<Delivery>(next_result(replacement));
        expect_input(lastSecond, fixture.queues()[2], 2);
        EXPECT_EQ(lastSecond._message._header._publication, second[2]);
        require_value(replacement.acknowledge(lastSecond._token));
        const auto final = std::get<Delivery>(next_result(replacement));
        expect_input(final, fixture.queues()[1], 3);
        EXPECT_EQ(final._message._header._publication, third);
        require_value(replacement.acknowledge(final._token));
        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(replacement.receive()));
        EXPECT_EQ(require_value(fixture.writer(0).acknowledged_sequence()), 2u);
        EXPECT_EQ(require_value(fixture.writer(1).acknowledged_sequence()), 3u);
        EXPECT_EQ(require_value(fixture.writer(2).acknowledged_sequence()), 2u);
        require_value(replacement.close());
        EXPECT_EQ(saved._header, pinned._message._header);
        EXPECT_EQ(std::get<std::int64_t>(require_value(saved.decode(fixture.codec()))[0]), 3);
      }
    }
  }

  TEST(PublicMultiSource, UnacknowledgedTaskReplacementReplaysWrappedHistoryWithoutReturningCreditTwice)
  {
    for (const auto policy : {SelectionPolicy::RoundRobin, SelectionPolicy::Strict})
    {
      for (const bool shared : {false, true})
      {
        SCOPED_TRACE(::testing::Message{} << "shared=" << shared
            << " strict=" << (policy == SelectionPolicy::Strict));
        MultiSourceConfiguration configuration;
        configuration._selection = policy;
        configuration._acknowledgment = AcknowledgmentMode::None;
        configuration._sharedProducer = shared;
        configuration._priorities = {7, 7};
        configuration._ringCapacity = 1;
        PublicMultiSourceFixture fixture(configuration);
        auto source = fixture.open_source();
        for (std::uint64_t sequence = 1; sequence <= 4; ++sequence)
        {
          for (std::size_t input = 0; input < 2; ++input)
          {
            fixture.send_value(input, static_cast<std::int64_t>(100 * input + sequence));
          }
          for (std::size_t input = 0; input < 2; ++input)
          {
            const auto result = next_result(source);
            ASSERT_TRUE(std::holds_alternative<MessageView>(result));
            expect_input(result, fixture.queues()[input], sequence);
          }
        }
        std::array<PublicationId, 2> fifth;
        for (std::size_t input = 0; input < 2; ++input)
        {
          fifth[input] = fixture.send_value(input, static_cast<std::int64_t>(100 * input + 5));
        }
        // Each Queue is full at accepted=5, credit=4. Two separate replacement
        // Tasks replay sequences 1..4 from the log after their descriptors have
        // been overwritten. Replaying old history must keep both Queues full.
        for (unsigned replacement = 0; replacement < 2; ++replacement)
        {
          require_value(source.close());
          fixture.detach_receiver();
          source = fixture.open_source();
          for (std::uint64_t sequence = 1; sequence <= 4; ++sequence)
          {
            for (std::size_t input = 0; input < 2; ++input)
            {
              const auto result = next_result(source);
              ASSERT_TRUE(std::holds_alternative<MessageView>(result));
              expect_input(result, fixture.queues()[input], sequence);
              const auto decoded = require_value(fixture.codec().decode(public_message(result)._payload));
              EXPECT_EQ(std::get<std::int64_t>(decoded[0]), static_cast<std::int64_t>(100 * input + sequence));
              expect_full(fixture, input);
            }
          }
        }
        for (std::size_t input = 0; input < 2; ++input)
        {
          const auto result = next_result(source);
          expect_input(result, fixture.queues()[input], 5);
          EXPECT_EQ(public_message(result)._header._publication, fifth[input]);
          // Only a newly consumed sequence returns the next absolute credit.
          fixture.send_value(input, static_cast<std::int64_t>(100 * input + 6));
          expect_full(fixture, input);
        }
        for (std::size_t input = 0; input < 2; ++input)
        {
          expect_input(next_result(source), fixture.queues()[input], 6);
        }
        EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
      }
    }
  }
}
