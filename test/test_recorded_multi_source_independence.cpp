// Private fixed-topology qualification. The affected multi-input Source and
// unrelated exec peers share one actual Session identity and administrative
// gate. Pipe barriers coordinate the test; messages use the mapped transport.
#include "angaria/runtime.h"
#include "recorded_multi_source_recovery_fixture.h"
#include "recorded_queue_independence_fixture.h"
#include "native_process.h"
#include "result_assertions.h"
#include "session_controller.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

namespace
{
  using namespace angaria;
  namespace mapped = angaria::detail::mapped;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;

  struct SourceIndependenceCase
  {
    SelectionPolicy _selection;
    bool _sharedProducer;
    bool _pauseRecovery;
  };

  class RecordedMultiSourceIndependence : public testing::TestWithParam<SourceIndependenceCase>
  {
  };

  void expect_established(support::NativeProcess& peer)
  {
    peer.expect('O');
    EXPECT_NE(peer.receive<std::uint64_t>(), 0u);
  }

  void expect_complete(support::NativeProcess& peer)
  {
    peer.expect('A');
    EXPECT_EQ(peer.receive<std::uint64_t>(), support::independence_message_count);
    EXPECT_EQ(peer.receive<std::uint64_t>(),
        support::independence_message_count * (support::independence_message_count + 1) / 2);
    peer.wait_success();
  }

  TEST_P(RecordedMultiSourceIndependence, PausedCommitAndRepeatedRecoveryDoNotGateAnEstablishedConnection)
  {
    const auto scenario = GetParam();
    support::ProducerLogDirectory temporary;
    SessionOptions sessionOptions;
    sessionOptions._name = "Multi-input connection independence";
    sessionOptions._directory = temporary.path() / "session";
    sessionOptions._maxLogBytes = 1048576;
    sessionOptions._limits = CapacityLimits::empty().tasks(16);
    auto created = require_value(Session::create(sessionOptions, TaskDescriptor{"Administrator"}));
    const auto directory = sessionOptions._directory;
    const auto session = created._session.identity();
    auto controller = require_value(mapped::SessionController::open_existing(directory));

    const auto options = support::recovery_source_options(
        directory, scenario._selection, scenario._sharedProducer, session);
    auto senders = support::create_recovery_senders(options);
    for (std::size_t input = 0; input < options._inputs.size(); ++input)
    {
      for (std::uint64_t sequence = 1; sequence <= 2; ++sequence)
      {
        support::send_recovery_value(senders[input], options._inputs[input], 100 * input + sequence);
      }
    }
    const auto unrelated = support::recorded_independence_options(directory, session, 1, 128, true);
    require_value(recorded::create_recorded_queue(unrelated));
    const auto peer_arguments = [&](const char* mode)
    {
      return std::vector<std::string>{ANGARIA_RECORDED_QUEUE_INDEPENDENCE_WORKER,
          directory.string(), std::string{mode} + "-acknowledged", "1", "128"};
    };
    const auto source_arguments = [&](const char* operation, const char* checkpoint)
    {
      return std::vector<std::string>{ANGARIA_RECORDED_MULTI_SOURCE_RECOVERY_WORKER,
          directory.string(), scenario._selection == SelectionPolicy::Strict ? "strict" : "round_robin",
          scenario._sharedProducer ? "shared" : "distinct", operation, checkpoint,
          std::to_string(session._high), std::to_string(session._low)};
    };

    support::NativeProcess producer{peer_arguments("produce")};
    support::NativeProcess consumer{peer_arguments("consume")};
    expect_established(producer);
    expect_established(consumer);
    support::NativeProcess committing{source_arguments("ack", "selector")};
    expect_established(committing);
    committing.expect('D');
    const auto firstToken = committing.receive<DeliveryToken>();
    committing.expect('D');
    const auto secondToken = committing.receive<DeliveryToken>();
    committing.expect('P');
    (void)committing.receive<std::uint64_t>();

    support::NativeProcess administrator{peer_arguments("gate")};
    administrator.expect('G');
    expect_error(controller->try_acquire_mutation(), ErrorCode::OwnershipBusy);
    committing.proceed();
    committing.expect('R');

    // The selected ACK belongs to input 1, while input 0 already has its own
    // certified prefix. In the recovery case, kill this owner and stop another
    // process partway through reinstalling that selected image as well.
    std::unique_ptr<support::NativeProcess> recovering;
    if (scenario._pauseRecovery)
    {
      committing.terminate();
      recovering = std::make_unique<support::NativeProcess>(source_arguments("recover", "partial-source"));
      recovering->expect('R');
    }
    expect_error(recorded::RecordedSource::open(options), ErrorCode::OwnershipBusy);
    producer.proceed();
    consumer.proceed();
    expect_complete(producer);
    expect_complete(consumer);
    expect_error(controller->try_acquire_mutation(), ErrorCode::OwnershipBusy);

    // A paused Source and even repeated interrupted recovery own only their
    // own claims. Finish replacement and normal messaging while the real
    // Session administrative gate is still held by the independent process.
    if (recovering)
    {
      recovering->terminate();
    }
    else
    {
      committing.terminate();
    }
    const auto recoveryStart = std::chrono::steady_clock::now();
    auto replacement = require_value(recorded::RecordedSource::open(options));
    const auto recoveryNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now() - recoveryStart).count();
    // This measures actual cold replacement after SIGKILL, including selected
    // image repair. Resumed hot-work measurements live in the cost suite;
    // neither test uses a noisy wall-clock pass threshold.
    std::cout << "MULTI_SOURCE_RECOVERY {\"policy\":\""
              << (scenario._selection == SelectionPolicy::Strict ? "strict" : "round_robin")
              << "\",\"shared_producer\":" << (scenario._sharedProducer ? "true" : "false")
              << ",\"interrupted_recovery\":" << (scenario._pauseRecovery ? "true" : "false")
              << ",\"replacement_ns\":" << recoveryNs << "}\n";
    for (std::size_t input = 0; input < options._inputs.size(); ++input)
    {
      EXPECT_EQ(require_value(replacement.input_progress(input))._acknowledged, 1u);
      EXPECT_EQ(support::recorded_queue_credit(options._inputs[input]), 1u);
      EXPECT_EQ(require_value(senders[input].acknowledged_sequence()), 1u);
    }
    expect_error(replacement.acknowledge(firstToken), ErrorCode::StaleDelivery);
    expect_error(replacement.release(secondToken), ErrorCode::StaleDelivery);
    for (std::size_t input = 0; input < options._inputs.size(); ++input)
    {
      const auto next = support::recovery_delivery(replacement, support::recorded_test_time(0));
      EXPECT_EQ(next._token._queue, options._inputs[input]._queue);
      EXPECT_EQ(next._token._sequence, 2u);
      require_value(replacement.acknowledge(next._token));
      EXPECT_EQ(require_value(senders[input].acknowledged_sequence()), 2u);
    }
    EXPECT_FALSE(require_value(replacement.try_receive()));
    expect_error(controller->try_acquire_mutation(), ErrorCode::OwnershipBusy);
    administrator.proceed();
    administrator.wait_success();
  }

  std::vector<SourceIndependenceCase> source_independence_cases()
  {
    std::vector<SourceIndependenceCase> result;
    for (const auto policy : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin})
    {
      for (const bool shared : {false, true})
      {
        for (const bool recovery : {false, true})
        {
          result.push_back({policy, shared, recovery});
        }
      }
    }
    return result;
  }

  INSTANTIATE_TEST_SUITE_P(RealMultiInputStops, RecordedMultiSourceIndependence,
      testing::ValuesIn(source_independence_cases()),
      [](const testing::TestParamInfo<SourceIndependenceCase>& value)
      {
        const auto& scenario = value.param;
        return std::string{scenario._selection == SelectionPolicy::Strict ? "Strict" : "RoundRobin"} +
            (scenario._sharedProducer ? "Shared" : "Distinct") +
            (scenario._pauseRecovery ? "Recovery" : "Commit");
      });
}
