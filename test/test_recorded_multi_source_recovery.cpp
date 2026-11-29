// Private fault qualification: independent processes execute the production
// Source against a sealed fixture. The pipes carry barriers/tokens, never data.
#include "recorded_multi_source_recovery_fixture.h"
#include "native_process.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <array>
#include <string>
#include <vector>

#ifndef ANGARIA_RECORDED_MULTI_SOURCE_RECOVERY_WORKER
#error ANGARIA_RECORDED_MULTI_SOURCE_RECOVERY_WORKER must name the independent Source worker
#endif

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace mapped = angaria::detail::mapped;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;

  struct SourceStop
  {
    SelectionPolicy _selection;
    bool _shared;
    std::string _operation;
    const char* _point;
    bool _committed;
    std::string _name;
  };

  std::vector<SourceStop> source_stops()
  {
    struct Boundary
    {
      const char* _point;
      const char* _name;
      bool _committed;
    };
    const std::array boundaries{
        Boundary{"partial-image", "PartialImage", false}, Boundary{"image", "ImageWritten", false},
        Boundary{"before-selector", "BeforeSelector", false}, Boundary{"selector", "SelectorPublished", true},
        Boundary{"partial-receipt", "PartialReceipt", true}, Boundary{"receipt", "ReceiptInstalled", true},
        Boundary{"partial-input", "PartialInput", true}, Boundary{"input", "InputInstalled", true},
        Boundary{"partial-group", "PartialGroup", true}, Boundary{"group", "GroupInstalled", true},
        Boundary{"partial-source", "PartialSource", true}, Boundary{"source", "SourceInstalled", true},
        Boundary{"before-applied", "BeforeApplied", true}, Boundary{"applied", "AppliedPublished", true}};
    std::vector<SourceStop> result;
    for (const auto selection : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin})
    {
      for (const bool shared : {false, true})
      {
        const std::string profile = std::string{selection == SelectionPolicy::Strict ? "Strict" : "RoundRobin"} +
            (shared ? "Shared" : "Distinct");
        for (const auto* operation : {"issue", "ack", "release", "close"})
        {
          for (const auto& boundary : boundaries)
          {
            const bool group = std::string{boundary._point} == "group" || std::string{boundary._point} == "partial-group";
            if (group && (selection != SelectionPolicy::Strict || std::string{operation} != "issue"))
            {
              continue;
            }
            // Release/close use the same primitive as ACK and add focused
            // precommit, selected and torn Source-row death cases.
            if ((std::string{operation} == "release" || std::string{operation} == "close") &&
                std::string{boundary._point} != "before-selector" && std::string{boundary._point} != "selector" &&
                std::string{boundary._point} != "partial-source")
            {
              continue;
            }
            result.push_back({selection, shared, operation, boundary._point, boundary._committed,
                profile + "_" + operation + "_" + boundary._name});
          }
        }
        result.push_back({selection, shared, "credit", "unused", true, profile + "_CreditBeforeHint"});
        result.push_back({selection, shared, "credit-after", "unused", true, profile + "_CreditAfterHint"});
        result.push_back({selection, shared, "ack-hint", "unused", true, profile + "_AcknowledgmentBeforeHint"});
        result.push_back({selection, shared, "ack-hint-after", "unused", true, profile + "_AcknowledgmentAfterHint"});
      }
    }
    return result;
  }

  std::vector<std::string> worker(const std::filesystem::path& directory, const SourceStop& stop,
      const std::string& operation = {}, const char* point = nullptr)
  {
    return {ANGARIA_RECORDED_MULTI_SOURCE_RECOVERY_WORKER, directory.string(),
        stop._selection == SelectionPolicy::Strict ? "strict" :
            stop._selection == SelectionPolicy::Fair ? "fair" :
            stop._selection == SelectionPolicy::WeightedRandom ? "weighted_random" : "round_robin",
        stop._shared ? "shared" : "distinct",
        operation.empty() ? stop._operation : operation, point ? point : stop._point};
  }

  struct PreviousOwner
  {
    std::uint64_t _incarnation;
    DeliveryToken _first;
    std::optional<DeliveryToken> _second;
    std::uint64_t _generation;
  };

  PreviousOwner advance_to_boundary(support::NativeProcess& child, const SourceStop& stop)
  {
    child.expect('O');
    PreviousOwner result{};
    result._incarnation = child.receive<std::uint64_t>();
    child.expect('D');
    result._first = child.receive<DeliveryToken>();
    if (stop._operation != "issue" && stop._operation != "credit" && stop._operation != "credit-after")
    {
      child.expect('D');
      result._second = child.receive<DeliveryToken>();
    }
    child.expect('P');
    result._generation = child.receive<std::uint64_t>();
    child.proceed();
    child.expect('R');
    return result;
  }

  class RecordedMultiSourceDeath : public testing::TestWithParam<SourceStop>
  {
  };
}

TEST_P(RecordedMultiSourceDeath, ReplacementRepairsTheSelectedInputWithoutCertifyingOrCreditingAnother)
{
  const auto stop = GetParam();
  support::ProducerLogDirectory directory;
  const auto options = support::recovery_source_options(directory.path(), stop._selection, stop._shared);
  auto senders = support::create_recovery_senders(options);
  std::array<std::vector<PublicationId>, 2> publications;
  for (std::size_t input = 0; input != 2; ++input)
  {
    for (std::uint64_t sequence = 1; sequence <= 2; ++sequence)
    {
      publications[input].push_back(support::send_recovery_value(senders[input], options._inputs[input], 100 * input + sequence));
    }
  }
  support::NativeProcess child{worker(directory.path(), stop)};
  const auto previous = advance_to_boundary(child, stop);
  expect_error(recorded::RecordedSource::open(options), ErrorCode::OwnershipBusy);
  child.terminate();

  const bool issue = stop._operation == "issue" || stop._operation == "credit" || stop._operation == "credit-after";
  const bool terminal = (stop._operation == "ack" || stop._operation == "ack-hint" ||
      stop._operation == "ack-hint-after") && stop._committed;
  const bool issued = !issue || stop._committed;
  {
    // Inspect before replacement releases the predecessor's pin. Otherwise a
    // correct cleanup could hide an incorrect selected/unselected outcome.
    auto progress = require_value(recorded::ProgressStore::open(support::recovery_progress_options(options)));
    const auto snapshot = require_value(progress.snapshot());
    EXPECT_EQ(snapshot._generation, previous._generation + (stop._committed ? 1u : 0u));
    EXPECT_EQ(require_value(progress.input(0))._acknowledged, 1u);
    EXPECT_EQ(require_value(progress.input(0))._lastAcknowledgedAt, support::recorded_test_time(-29));
    EXPECT_EQ(require_value(progress.input(1))._acknowledged, terminal ? 1u : 0u);
    EXPECT_EQ(require_value(progress.input(1))._credit, issued ? 1u : 0u);
    const auto receipt = require_value(progress.receipt(1, 1));
    const bool pin = stop._committed ? issue : !issue;
    EXPECT_EQ(snapshot._source._pinInput, pin ? 1u : recorded::progress_no_index);
    EXPECT_EQ(receipt._state, terminal ? recorded::ProgressReceiptState::Acknowledged :
        pin ? recorded::ProgressReceiptState::Issued : recorded::ProgressReceiptState::Pending);
    EXPECT_EQ(receipt._dequeuedAt, issued ? std::optional{support::recorded_test_time(-23)} : std::nullopt);
    EXPECT_EQ(receipt._acknowledgedAt, terminal ? std::optional{support::recorded_test_time(-17)} : std::nullopt);
  }
  auto source = require_value(recorded::RecordedSource::open(options));
  EXPECT_GT(require_value(source.claim())._incarnation, previous._incarnation);
  EXPECT_EQ(require_value(senders[0].acknowledged_sequence()), 1u);
  EXPECT_EQ(require_value(senders[1].acknowledged_sequence()), terminal ? 1u : 0u);
  EXPECT_EQ(support::recorded_queue_credit(options._inputs[0]), 1u);
  EXPECT_EQ(support::recorded_queue_credit(options._inputs[1]), issued ? 1u : 0u);
  expect_error(source.acknowledge(previous._first), ErrorCode::StaleDelivery);
  if (previous._second)
  {
    expect_error(source.acknowledge(*previous._second), ErrorCode::StaleDelivery);
    expect_error(source.release(*previous._second), ErrorCode::StaleDelivery);
  }

  // Returned credit permits exactly one replacement descriptor. Reopening or
  // redelivering an old pin must not create another unit of transport credit.
  for (std::size_t input = 0; input != 2; ++input)
  {
    if (input == 0 || issued)
    {
      publications[input].push_back(support::send_recovery_value(senders[input], options._inputs[input], 100 * input + 3));
    }
    const auto codec = support::recorded_queue_codec(options._inputs[input]);
    const auto bytes = support::recorded_queue_payload(codec, 999);
    EXPECT_TRUE(std::holds_alternative<recorded::QueueCreditFull>(senders[input].try_send(
        require_value(senders[input].next_publication_id()), support::recorded_queue_message(options._inputs[input], bytes))));
  }
  require_value(source.close());
  source = require_value(recorded::RecordedSource::open(options));
  EXPECT_EQ(support::recorded_queue_credit(options._inputs[0]), 1u);
  EXPECT_EQ(support::recorded_queue_credit(options._inputs[1]), issued ? 1u : 0u);
  std::array<std::uint64_t, 2> expected{2, terminal ? 2u : 1u};
  for (;;)
  {
    const auto result = require_value(source.try_receive(support::recorded_test_time(-47)));
    if (!result)
    {
      break;
    }
    const auto delivery = std::get<Delivery>(*result);
    const std::size_t input = delivery._token._queue == options._inputs[0]._queue ? 0 : 1;
    const auto sequence = expected[input]++;
    ASSERT_LE(sequence, publications[input].size());
    EXPECT_EQ(delivery._token._sequence, sequence);
    EXPECT_EQ(delivery._message._header._publication, publications[input][sequence - 1]);
    const auto copied = require_value(delivery._message.copy_message(8));
    EXPECT_EQ(std::get<Delivery>(*require_value(source.try_receive()))._token, delivery._token);
    require_value(source.acknowledge(delivery._token));
    EXPECT_EQ(copied._header, delivery._message._header);
  }
  for (std::size_t input = 0; input != 2; ++input)
  {
    EXPECT_EQ(expected[input], publications[input].size() + 1);
    EXPECT_EQ(require_value(senders[input].acknowledged_sequence()), publications[input].size());
    EXPECT_EQ(support::recorded_queue_credit(options._inputs[input]), publications[input].size());
  }
}

INSTANTIATE_TEST_SUITE_P(RealMultiInputStops, RecordedMultiSourceDeath, testing::ValuesIn(source_stops()),
    [](const testing::TestParamInfo<SourceStop>& info)
    {
      return info.param._name;
    });

TEST(RecordedMultiSourceRecovery, FairRoundResetAndDebitSurviveInterruptionAsOneIssuance)
{
  struct Boundary
  {
    const char* _point;
    bool _committed;
  };
  for (const auto boundary : {Boundary{"before-selector", false}, Boundary{"selector", true},
      Boundary{"partial-input", true}, Boundary{"partial-group", true}, Boundary{"partial-source", true}})
  {
    SCOPED_TRACE(boundary._point);
    support::ProducerLogDirectory directory;
    const SourceStop stop{SelectionPolicy::Fair, true, "fair-reset", boundary._point, boundary._committed, {}};
    const auto options = support::recovery_source_options(directory.path(), stop._selection, stop._shared);
    auto senders = support::create_recovery_senders(options);
    for (std::size_t input = 0; input < 2; ++input)
    {
      ASSERT_EQ(options._inputs[input]._priority, 1u);
      for (std::uint64_t sequence = 1; sequence <= 2; ++sequence)
      {
        support::send_recovery_value(senders[input], options._inputs[input], 100 * input + sequence);
      }
    }
    support::NativeProcess child{worker(directory.path(), stop)};
    const auto previous = advance_to_boundary(child, stop);
    ASSERT_TRUE(previous._second);
    EXPECT_EQ(previous._first._queue, options._inputs[0]._queue);
    EXPECT_EQ(previous._second->_queue, options._inputs[1]._queue);
    child.terminate();
    {
      // Inspect after repair and before attachment can release an old pin.
      // The unselected input retains its old epoch even after a round reset.
      auto progress = require_value(recorded::ProgressStore::open(support::recovery_progress_options(options)));
      const auto snapshot = require_value(progress.snapshot());
      const auto round = boundary._committed ? 2u : 1u;
      EXPECT_EQ(snapshot._generation, previous._generation + (boundary._committed ? 1u : 0u));
      EXPECT_EQ(snapshot._source._fairRound, round);
      EXPECT_EQ(snapshot._source._pinInput, boundary._committed ? 0u : recorded::progress_no_index);
      for (std::size_t input = 0; input < 2; ++input)
      {
        const auto row = require_value(progress.input(input));
        EXPECT_EQ(row._budgetRound, input == 0 ? round : 1u);
        EXPECT_EQ(row._remainingBudget, 0u);
        EXPECT_EQ(row._acknowledged, 1u);
      }
    }
    auto replacement = require_value(recorded::RecordedSource::open(options));
    const std::size_t first = boundary._committed ? 1u : 0u;
    // A committed A2 issuance spent A's new allowance even if its owner
    // died before returning. That protected head waits while B2 gets its turn.
    for (const auto input : {first, 1u - first})
    {
      const auto delivery = support::recovery_delivery(replacement);
      EXPECT_EQ(delivery._token._queue, options._inputs[input]._queue);
      EXPECT_EQ(delivery._token._sequence, 2u);
      EXPECT_GT(delivery._token._consumer._incarnation, previous._incarnation);
      require_value(replacement.acknowledge(delivery._token));
    }
    EXPECT_EQ(require_value(replacement.progress())._source._fairRound, boundary._committed ? 3u : 2u);
  }
}

TEST(RecordedMultiSourceRecovery, WeightedRandomDrawCommitsWithItsPinAcrossProcessDeath)
{
  struct Boundary
  {
    const char* _point;
    bool _committed;
  };
  for (const bool shared : {false, true})
  {
    for (const auto boundary : {Boundary{"before-selector", false}, Boundary{"selector", true},
        Boundary{"partial-input", true}, Boundary{"partial-source", true}})
    {
      SCOPED_TRACE(::testing::Message{} << boundary._point << " shared=" << shared);
      support::ProducerLogDirectory directory;
      const SourceStop stop{SelectionPolicy::WeightedRandom, shared, "issue", boundary._point, boundary._committed, {}};
      const auto options = support::recovery_source_options(directory.path(), stop._selection, stop._shared);
      auto senders = support::create_recovery_senders(options);
      for (std::size_t input = 0; input < 2; ++input)
      {
        ASSERT_EQ(options._inputs[input]._priority, 1u);
        support::send_recovery_value(senders[input], options._inputs[input], 100 * input + 1);
        support::send_recovery_value(senders[input], options._inputs[input], 100 * input + 2);
      }
      support::NativeProcess child{worker(directory.path(), stop)};
      const auto previous = advance_to_boundary(child, stop);
      // Seed zero selects B, A, B with both inputs continuously ready.
      // The worker acknowledged B1 and is now interrupted while issuing A1.
      ASSERT_EQ(previous._first._queue, options._inputs[1]._queue);
      ASSERT_EQ(previous._first._sequence, 1u);
      child.terminate();
      {
        auto progress = require_value(recorded::ProgressStore::open(support::recovery_progress_options(options)));
        const auto snapshot = require_value(progress.snapshot());
        EXPECT_EQ(snapshot._generation, previous._generation + (boundary._committed ? 1u : 0u));
        EXPECT_EQ(snapshot._source._randomState, boundary._committed ?
            0x3c6ef372fe94f82aULL : 0x9e3779b97f4a7c15ULL);
        EXPECT_EQ(snapshot._source._pinInput, boundary._committed ? 0u : recorded::progress_no_index);
        EXPECT_EQ(require_value(progress.input(0))._acknowledged, 0u);
        EXPECT_EQ(require_value(progress.input(1))._acknowledged, 1u);
      }
      auto replacement = require_value(recorded::RecordedSource::open(options));
      const auto next = support::recovery_delivery(replacement);
      EXPECT_EQ(next._token._queue, options._inputs[boundary._committed ? 1u : 0u]._queue);
      EXPECT_EQ(next._token._sequence, boundary._committed ? 2u : 1u);
      EXPECT_GT(next._token._consumer._incarnation, previous._incarnation);
      expect_error(replacement.acknowledge(previous._first), ErrorCode::StaleDelivery);
      require_value(replacement.acknowledge(next._token));
    }
  }
}

TEST(RecordedMultiSourceRecovery, RepeatedKilledRepairPreservesBothInputsAndRepairsHintsOutsideTheLastImage)
{
  for (const auto selection : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin})
  {
    for (const bool shared : {false, true})
    {
      SCOPED_TRACE(selection == SelectionPolicy::Strict ? "strict" : "round_robin");
      SCOPED_TRACE(shared ? "shared" : "distinct");
      support::ProducerLogDirectory directory;
      const auto options = support::recovery_source_options(directory.path(), selection, shared);
      auto senders = support::create_recovery_senders(options);
      for (std::size_t input = 0; input != 2; ++input)
      {
        support::send_recovery_value(senders[input], options._inputs[input], 10 + input);
        support::send_recovery_value(senders[input], options._inputs[input], 20 + input);
      }
      const SourceStop stop{selection, shared, "ack", "selector", true, {}};
      support::NativeProcess child{worker(directory.path(), stop)};
      const auto previous = advance_to_boundary(child, stop);
      child.terminate();

      // Deliberately stage a lagging derived hint for input zero, which is not
      // in input one's selected image. This private fixture mutation occurs
      // with no consumer owner; it is not a claim that messaging moves hints
      // backwards. Replacement must rebuild every input from authoritative
      // rows, rather than only the final operation's input.
      {
        auto file = require_value(mapped::NativeFile::open_existing(options._inputs[0]._connectionPath,
            mapped::FileAccess::ReadWrite));
        auto mapping = require_value(file.map_read_write(0, 1024));
        auto bytes = require_value(mapping.writable_bytes());
        require_value(mapped::AtomicWord::bind(bytes, 256)).store_release(0);
        require_value(mapped::AtomicWord::bind(bytes, 768)).store_release(0);
      }
      for (const auto* point : {"partial-receipt", "partial-input", "before-applied", "applied"})
      {
        support::NativeProcess repair{worker(directory.path(), stop, "recover", point)};
        repair.expect('R');
        repair.terminate();
      }
      auto source = require_value(recorded::RecordedSource::open(options));
      for (std::size_t input = 0; input != 2; ++input)
      {
        EXPECT_EQ(support::recorded_queue_credit(options._inputs[input]), 1u);
        EXPECT_EQ(require_value(senders[input].acknowledged_sequence()), 1u);
        EXPECT_EQ(require_value(source.input_progress(input))._acknowledged, 1u);
        EXPECT_EQ(require_value(source.receipt(input, 1))._acknowledgedAt,
            support::recorded_test_time(input == 0 ? -29 : -17));
      }
      expect_error(source.acknowledge(previous._first), ErrorCode::StaleDelivery);
      expect_error(source.release(*previous._second), ErrorCode::StaleDelivery);
      for (unsigned reopen = 0; reopen != 3; ++reopen)
      {
        require_value(source.close());
        source = require_value(recorded::RecordedSource::open(options));
        for (const auto& input : options._inputs)
        {
          EXPECT_EQ(support::recorded_queue_credit(input), 1u);
        }
      }
      for (std::size_t input = 0; input != 2; ++input)
      {
        const auto next = support::recovery_delivery(source);
        EXPECT_EQ(next._token._queue, options._inputs[input]._queue);
        EXPECT_EQ(next._token._sequence, 2u);
        require_value(source.acknowledge(next._token));
      }
      EXPECT_FALSE(require_value(source.try_receive()));
    }
  }
}

TEST(RecordedMultiSourceRecovery, UnacknowledgedDeathReplaysBothInputsWithoutReturningWrappedCreditTwice)
{
  for (const auto selection : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin})
  {
    for (const bool shared : {false, true})
    {
      for (const bool afterCredit : {false, true})
      {
        SCOPED_TRACE(selection == SelectionPolicy::Strict ? "strict" : "round_robin");
        SCOPED_TRACE(shared ? "shared" : "distinct");
        SCOPED_TRACE(afterCredit ? "after-credit" : "before-credit");
        support::ProducerLogDirectory directory;
        const auto options = support::recovery_source_options(directory.path(), selection, shared,
            SessionId{0x0102030405060708, 0x1112131415161718}, false);
        auto senders = support::create_recovery_senders(options);
        std::array<std::vector<PublicationId>, 2> publications;
        for (std::size_t input = 0; input != 2; ++input)
        {
          for (std::uint64_t sequence = 1; sequence <= 2; ++sequence)
          {
            publications[input].push_back(support::send_recovery_value(senders[input], options._inputs[input], 100 * input + sequence));
          }
        }
        const SourceStop stop{selection, shared, afterCredit ? "none-after-credit" : "none-before-credit", "unused", false, {}};
        support::NativeProcess child{worker(directory.path(), stop)};
        child.expect('O');
        const auto incarnation = child.receive<std::uint64_t>();
        child.expect('P');
        (void)child.receive<std::uint64_t>();
        child.proceed();
        child.expect('R');
        EXPECT_EQ(support::recorded_queue_credit(options._inputs[0]), afterCredit ? 1u : 0u);
        child.terminate();
        if (afterCredit)
        {
          // This overwrites sequence one's descriptor while retaining its
          // immutable message. Restart must replay that message from the log.
          publications[0].push_back(support::send_recovery_value(senders[0], options._inputs[0], 3));
        }
        auto source = require_value(recorded::RecordedSource::open(options));
        EXPECT_GT(require_value(source.claim())._incarnation, incarnation);
        const auto generation = require_value(source.progress())._generation;
        const auto first = std::get<MessageView>(*require_value(source.try_receive()));
        EXPECT_EQ(first._header._queue, options._inputs[0]._queue);
        EXPECT_EQ(first._header._publication, publications[0][0]);
        EXPECT_EQ(first._header._queueSequence, 1u);
        EXPECT_EQ(support::recorded_queue_credit(options._inputs[0]), 1u);
        if (!afterCredit)
        {
          publications[0].push_back(support::send_recovery_value(senders[0], options._inputs[0], 3));
        }
        const auto codec = support::recorded_queue_codec(options._inputs[0]);
        const auto bytes = support::recorded_queue_payload(codec, 4);
        EXPECT_TRUE(std::holds_alternative<recorded::QueueCreditFull>(senders[0].try_send(
            require_value(senders[0].next_publication_id()), support::recorded_queue_message(options._inputs[0], bytes))));
        std::array<std::uint64_t, 2> expected{2, 1};
        for (;;)
        {
          const auto received = require_value(source.try_receive());
          if (!received)
          {
            break;
          }
          const auto message = std::get<MessageView>(*received);
          const std::size_t input = message._header._queue == options._inputs[0]._queue ? 0 : 1;
          const auto sequence = expected[input]++;
          ASSERT_LE(sequence, publications[input].size());
          EXPECT_EQ(message._header._queueSequence, sequence);
          EXPECT_EQ(message._header._publication, publications[input][sequence - 1]);
        }
        for (std::size_t input = 0; input != 2; ++input)
        {
          EXPECT_EQ(expected[input], publications[input].size() + 1);
          EXPECT_EQ(support::recorded_queue_credit(options._inputs[input]), publications[input].size());
        }
        EXPECT_EQ(require_value(source.progress())._generation, generation);
      }
    }
  }
}
