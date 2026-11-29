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
}
