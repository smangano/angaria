// Exercise Linux readiness through public receive and independently launched
// producers. Private observers place messages on exact arm and park boundaries.
#include "angaria/detail/byte_operations.h"
#include "native_process.h"
#include "public_multi_source_fixture.h"
#include "recorded_wait_fixture.h"
#include "source_access.h"
#include "source_notification.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <csignal>
#include <functional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

#include <fcntl.h>
#include <pthread.h>
#include <sys/resource.h>
#include <unistd.h>

namespace
{
  using namespace angaria;
  using namespace std::chrono_literals;
  namespace support = angaria::test_support;
  namespace recorded = angaria::detail::recorded;
  namespace mapped = angaria::detail::mapped;
  using Checkpoint = recorded::RecordedQueueCheckpoint;
  using support::require_value;

  volatile std::sig_atomic_t receive_signal_seen{};

  void record_receive_signal(int) noexcept
  {
    receive_signal_seen = 1;
  }

  support::MultiSourceConfiguration eventfd_configuration()
  {
    support::MultiSourceConfiguration configuration;
    configuration._priorities = {1, 1};
    configuration._wait = WaitPolicy::EventFd;
    return configuration;
  }

  class ReceiveBoundary final : public recorded::RecordedQueueObserver
  {
  public:
    explicit ReceiveBoundary(Checkpoint boundary) : _boundary(boundary)
    {
    }

    OperationResult checkpoint(Checkpoint point) override
    {
      if (point == Checkpoint::ReceiveEventReady)
      {
        ++_readable;
      }
      if (point == _boundary && _action)
      {
        auto action = std::exchange(_action, {});
        action();
      }
      return std::monostate{};
    }

    std::function<void()> _action;
    std::size_t _readable{};

  private:
    Checkpoint _boundary;
  };

  void observe_source(SourceQueueSet& source, ReceiveBoundary& observer)
  {
    auto& state = *detail::SourceAccess::state(source);
    auto resources = detail::runtime_task_resources(state._task, {}, source.id());
    require_value(state._consumer.close());
    state._consumer = require_value(recorded::RecordedSource::open(
        resources->_sources.at(source.id()), &observer, nullptr, state._reservation->_claim));
  }

  std::uint64_t readiness_word(const std::filesystem::path& directory, QueueId queue)
  {
    const auto name = "queue-" + std::to_string(static_cast<std::uint16_t>(queue)) + ".transport.ang";
    auto file = require_value(mapped::NativeFile::open_existing(directory / name, mapped::FileAccess::ReadOnly));
    // Inspect only while both producer and consumer are quiescent.
    std::array<std::byte, 8> bytes{};
    require_value(file.read_exact(1024, bytes));
    return detail::read_unsigned_le<std::uint64_t>(bytes, 0);
  }

  void check_delivery(SourceQueueSet& source, const ReceiveResult& result, QueueId queue, std::uint64_t sequence,
                      const support::PublicMultiSourceFixture& fixture)
  {
    ASSERT_TRUE(std::holds_alternative<Delivery>(result));
    const auto& delivery = std::get<Delivery>(result);
    const auto payload = fixture.payload(static_cast<std::int64_t>(sequence));
    EXPECT_EQ(delivery._message._header._queue, queue);
    EXPECT_EQ(delivery._message._header._queueSequence, sequence);
    EXPECT_TRUE(std::ranges::equal(delivery._message._payload, payload));
    require_value(source.acknowledge(delivery._token));
  }
}

TEST(PublicEventFd, RechecksACommitBeforeArmAndDuringMultiInputArm)
{
  for (const auto checkpoint : {Checkpoint::ReceiveBeforeArm, Checkpoint::ReceiveAfterArmInput})
  {
    support::PublicMultiSourceFixture fixture{eventfd_configuration()};
    ReceiveBoundary observer{checkpoint};
    auto source = fixture.open_source();
    observe_source(source, observer);
    support::NativeProcess producer{{ANGARIA_RECORDED_WAIT_WORKER, "producer", fixture.directory().string(), "1", "1"}};
    producer.expect('O');
    observer._action = [&]
    {
      producer.proceed();
      producer.expect('S');
    };
    // Queue 1 is the second word. A commit between the two arm updates must
    // appear in the fresh Source scan even if that input had no armed peer yet.
    check_delivery(source, source.receive(1s), fixture.queues()[1], 1, fixture);
    EXPECT_FALSE(observer._action);
    producer.wait_success();
  }
}

TEST(PublicEventFd, IndependentProducerSignalsAnArmedSourceAndTracksSameClaimReopen)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  ReceiveBoundary observer{Checkpoint::ReceiveBeforePoll};
  auto source = fixture.open_source();
  observe_source(source, observer);
  const auto queue = fixture.queues()[1];
  support::NativeProcess producer{{ANGARIA_RECORDED_WAIT_WORKER, "producer", fixture.directory().string(), "1", "8"}};
  producer.expect('O');
  const auto send = [&]
  {
    producer.proceed();
    producer.expect('S');
  };
  const auto firstGeneration = readiness_word(fixture.directory(), queue) >> 2;
  const auto firstClaim = detail::SourceAccess::state(source)->_reservation->_claim;
  for (std::uint64_t sequence = 1; sequence <= 8; ++sequence)
  {
    if (sequence == 5)
    {
      EXPECT_GT(observer._readable, 0u);
      require_value(source.close());
      EXPECT_EQ(readiness_word(fixture.directory(), queue) & 3u, 0u);
      source = fixture.open_source();
      observe_source(source, observer);
      EXPECT_GT(readiness_word(fixture.directory(), queue) >> 2, firstGeneration);
      EXPECT_EQ(detail::SourceAccess::state(source)->_reservation->_claim, firstClaim);
      observer._readable = 0;
    }
    observer._action = send;
    // The commit occurs after final authoritative recheck and before poll.
    // Record actual POLLIN and allow bounded cache discovery across sends.
    check_delivery(source, source.receive(1s), queue, sequence, fixture);
    EXPECT_FALSE(observer._action);
  }
  EXPECT_GT(observer._readable, 0u);
  producer.wait_success();
}

TEST(PublicEventFd, PublishingMarksEachNewlyAcceptedRouteAndRetryMarksOnlyItsNewRoute)
{
  auto configuration = eventfd_configuration();
  configuration._sharedProducer = true;
  configuration._ringCapacity = 1;
  support::PublicMultiSourceFixture fixture{configuration};
  auto& producer = fixture.created()._creator;
  auto registry = producer.registry();
  const auto register_publisher = [&](std::string_view name, AcceptancePolicy acceptance)
  {
    PublishingQueueSetDescriptor descriptor;
    descriptor._name = name;
    descriptor._owner = producer.claim()._task;
    descriptor._destinations = fixture.queues();
    descriptor._acceptance = acceptance;
    const auto id = require_value(registry.register_publishing_set(descriptor));
    require_value(registry.activate_publishing_set(id));
    return id;
  };
  const auto allId = register_publisher("All", AcceptancePolicy::AllDestinations);
  const auto partialId = register_publisher("Partial", AcceptancePolicy::Partial);
  ReceiveBoundary observer{Checkpoint::ReceiveBeforePoll};
  auto source = fixture.open_source();
  observe_source(source, observer);
  auto all = require_value(producer.open_publishing_set(allId));
  auto partial = require_value(producer.open_publishing_set(partialId));
  const auto queue0 = fixture.queues()[0];
  const auto queue1 = fixture.queues()[1];
  const auto phase = [&](QueueId queue) { return readiness_word(fixture.directory(), queue) & 3u; };
  const auto bytes = fixture.payload(1);
  const auto first = require_value(producer.next_publication_id());
  observer._action = [&]
  {
    EXPECT_EQ(require_value(all.publish(first, fixture.message(bytes)))._status, AcceptanceStatus::Accepted);
    EXPECT_EQ(phase(queue0), 3u);
    EXPECT_EQ(phase(queue1), 3u);
  };
  check_delivery(source, source.receive(1s), queue0, 1, fixture);
  check_delivery(source, source.receive(), queue1, 1, fixture);

  // Leave one input full. Partial publication changes the other input's
  // phase only. Drain both, then retry the blocked route while both are armed.
  EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive(20ms)));
  fixture.send_value(0, 2);
  ASSERT_EQ(phase(queue1), 1u);
  const auto second = require_value(producer.next_publication_id());
  const auto nextBytes = fixture.payload(2);
  EXPECT_EQ(require_value(partial.publish(second, fixture.message(nextBytes)))._status, AcceptanceStatus::Partial);
  EXPECT_EQ(phase(queue1), 3u);
  check_delivery(source, source.receive(), queue0, 2, fixture);
  check_delivery(source, source.receive(), queue1, 2, fixture);
  observer._action = [&]
  {
    std::array<DestinationOutcome, 2> rows;
    EXPECT_EQ(partial.retry(second, std::array{queue0}, rows)._status, PublicationStatus::Accepted);
    EXPECT_EQ(phase(queue0), 3u);
    EXPECT_EQ(phase(queue1), 2u);
  };
  const auto retried = source.receive(1s);
  ASSERT_TRUE(std::holds_alternative<Delivery>(retried));
  const auto& delivery = std::get<Delivery>(retried);
  EXPECT_EQ(delivery._message._header._queue, queue0);
  EXPECT_EQ(delivery._message._header._queueSequence, 3u);
  EXPECT_EQ(delivery._message._header._publication, second);
  EXPECT_TRUE(std::ranges::equal(delivery._message._payload, nextBytes));
  require_value(source.acknowledge(delivery._token));
}

TEST(PublicEventFd, ReplacementConsumerRetiresTheKilledOwnersGeneration)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  const auto queue = fixture.queues()[1];
  support::NativeProcess consumer{{ANGARIA_RECORDED_WAIT_WORKER, "consumer", fixture.directory().string()}};
  consumer.expect('O');
  const auto incarnation = consumer.receive<std::uint64_t>();
  const auto generation = readiness_word(fixture.directory(), queue) >> 2;
  consumer.terminate();
  auto source = fixture.open_source();
  EXPECT_GT(detail::SourceAccess::state(source)->_reservation->_claim._incarnation, incarnation);
  EXPECT_GT(readiness_word(fixture.directory(), queue) >> 2, generation);
  support::NativeProcess producer{{ANGARIA_RECORDED_WAIT_WORKER, "producer", fixture.directory().string(), "1", "1"}};
  producer.expect('O');
  producer.proceed();
  producer.expect('S');
  check_delivery(source, source.receive(1s), queue, 1, fixture);
  producer.wait_success();
}

TEST(PublicEventFd, AStopRequestEndsAnActiveParkAndAllowsASecondReceive)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  ReceiveBoundary observer{Checkpoint::ReceiveBeforePoll};
  auto source = fixture.open_source();
  observe_source(source, observer);
  std::binary_semaphore parking{0};
  std::stop_source cancel;
  std::jthread stopper([&]
  {
    if (parking.try_acquire_for(1s))
    {
      std::this_thread::sleep_for(2ms);
      cancel.request_stop();
    }
  });
  observer._action = [&]
  {
    parking.release();
  };
  const auto stopped = source.receive(250ms, cancel.get_token());
  ASSERT_TRUE(std::holds_alternative<Error>(stopped));
  EXPECT_EQ(std::get<Error>(stopped)._code, ErrorCode::Cancelled);
  stopper.join();
  EXPECT_FALSE(observer._action);
  EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive(2ms)));
  require_value(source.close());
}

TEST(PublicEventFd, InterruptedPollingHonorsTheOriginalReceiveDeadline)
{
  using Clock = std::chrono::steady_clock;
  constexpr auto timeout = 80ms;
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  ReceiveBoundary observer{Checkpoint::ReceiveBeforePoll};
  auto source = fixture.open_source();
  observe_source(source, observer);

  struct SignalScope
  {
    struct sigaction _previousAction{};
    sigset_t _receiveSignal{};
    sigset_t _previousMask{};
    bool _actionInstalled{};
    bool _maskInstalled{};

    ~SignalScope()
    {
      if (_maskInstalled)
      {
        // The sender has joined. Drain any last targeted signal before
        // restoring its original disposition and this thread's mask.
        ::pthread_sigmask(SIG_BLOCK, &_receiveSignal, nullptr);
        const timespec immediate{};
        while (::sigtimedwait(&_receiveSignal, nullptr, &immediate) == SIGUSR1)
        {
        }
      }
      if (_actionInstalled)
      {
        EXPECT_EQ(::sigaction(SIGUSR1, &_previousAction, nullptr), 0);
      }
      if (_maskInstalled)
      {
        EXPECT_EQ(::pthread_sigmask(SIG_SETMASK, &_previousMask, nullptr), 0);
      }
    }
  } signals;
  receive_signal_seen = 0;
  struct sigaction action{};
  action.sa_handler = record_receive_signal;
  ASSERT_EQ(::sigemptyset(&action.sa_mask), 0);
  ASSERT_EQ(::sigaction(SIGUSR1, &action, &signals._previousAction), 0);
  signals._actionInstalled = true;
  ASSERT_EQ(::sigemptyset(&signals._receiveSignal), 0);
  ASSERT_EQ(::sigaddset(&signals._receiveSignal, SIGUSR1), 0);
  ASSERT_EQ(::pthread_sigmask(SIG_UNBLOCK, &signals._receiveSignal, &signals._previousMask), 0);
  signals._maskInstalled = true;

  std::binary_semaphore parking{0};
  observer._action = [&] { parking.release(); };
  const auto receiver = ::pthread_self();
  int signalError{};
  std::jthread interrupter([&](std::stop_token stop)
  {
    if (!parking.try_acquire_for(1s))
    {
      return;
    }
    // Keep interrupting longer than the receive budget. The finite campaign
    // also lets this test finish if interrupted polls restart their timers.
    const auto end = Clock::now() + 1200ms;
    while (!stop.stop_requested() && Clock::now() < end)
    {
      signalError = ::pthread_kill(receiver, SIGUSR1);
      if (signalError != 0)
      {
        return;
      }
      std::this_thread::sleep_for(1ms);
    }
  });
  const auto start = Clock::now();
  const auto expired = source.receive(timeout);
  const auto elapsed = Clock::now() - start;
  interrupter.request_stop();
  interrupter.join();
  EXPECT_FALSE(observer._action);
  EXPECT_EQ(signalError, 0);
  EXPECT_NE(receive_signal_seen, 0);
  EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(expired));
  EXPECT_GE(elapsed, timeout);
  EXPECT_LT(elapsed, 800ms);
}

TEST(PublicEventFd, CancellationDescriptorExhaustionLeavesTheSourceUsable)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  ReceiveBoundary observer{Checkpoint::ReceiveBeforePoll};
  auto source = fixture.open_source();
  observe_source(source, observer);
  std::stop_source cancel;

  {
    struct DescriptorScope
    {
      rlimit _previous{};
      std::array<int, 65> _fillers{};
      std::size_t _opened{};
      bool _limited{};

      ~DescriptorScope()
      {
        for (std::size_t index = 0; index != _opened; ++index)
        {
          ::close(_fillers[index]);
        }
        if (_limited)
        {
          EXPECT_EQ(::setrlimit(RLIMIT_NOFILE, &_previous), 0);
        }
      }
    } descriptors;
    ASSERT_EQ(::getrlimit(RLIMIT_NOFILE, &descriptors._previous), 0);
    auto limited = descriptors._previous;
    limited.rlim_cur = std::min(limited.rlim_cur, rlim_t{64});
    ASSERT_EQ(::setrlimit(RLIMIT_NOFILE, &limited), 0);
    descriptors._limited = true;
    int openError{};
    for (auto& filler : descriptors._fillers)
    {
      filler = ::open("/dev/null", O_RDONLY | O_CLOEXEC);
      if (filler == -1)
      {
        openError = errno;
        break;
      }
      ++descriptors._opened;
    }
    ASSERT_EQ(openError, EMFILE);

    // The Source's readiness descriptor is already open. The first park
    // with a stop token needs a new local descriptor to signal cancellation.
    const auto failed = source.receive(2s, cancel.get_token());
    ASSERT_TRUE(std::holds_alternative<Error>(failed));
    EXPECT_EQ(std::get<Error>(failed)._code, ErrorCode::IoError);
    EXPECT_EQ(std::get<Error>(failed)._path, "source.notification");
  }

  // Park the same Source again with the same token. Publish after the final
  // recheck so receive must enter the wait path with resources restored.
  observer._action = [&] { fixture.send_value(1, 1); };
  check_delivery(source, source.receive(1s, cancel.get_token()), fixture.queues()[1], 1, fixture);
  EXPECT_FALSE(observer._action);
  require_value(source.close());
}

TEST(PublicEventFd, ARecheckReportsLossThenDeliversTheRetainedSuffix)
{
  auto configuration = eventfd_configuration();
  configuration._ringCapacity = 2;
  configuration._deliveries = {DeliveryPolicy::RecoverFromLog, DeliveryPolicy::AllowLoss};
  support::PublicMultiSourceFixture fixture{configuration};
  ReceiveBoundary observer{Checkpoint::ReceiveBeforeArm};
  auto source = fixture.open_source();
  observe_source(source, observer);
  support::NativeProcess producer{{ANGARIA_RECORDED_WAIT_WORKER, "producer", fixture.directory().string(), "1", "4"}};
  producer.expect('O');
  observer._action = [&]
  {
    for (int count = 0; count < 4; ++count)
    {
      producer.proceed();
      producer.expect('S');
    }
  };
  auto result = source.receive(1s);
  ASSERT_TRUE(std::holds_alternative<DeliveryGap>(result));
  const auto& gap = std::get<DeliveryGap>(result);
  EXPECT_EQ(gap._queue, fixture.queues()[1]);
  EXPECT_EQ(gap._firstSequence, 1u);
  EXPECT_EQ(gap._lastSequence, 2u);
  check_delivery(source, source.receive(1s), fixture.queues()[1], 3, fixture);
  check_delivery(source, source.receive(1s), fixture.queues()[1], 4, fixture);
  producer.wait_success();
}

TEST(RecordedEventFd, WatchdogSeesAProducerKilledAfterCommitBeforeNotify)
{
  support::ProducerLogDirectory directory;
  const SessionId identity{static_cast<std::uint64_t>(::getpid()), static_cast<std::uint64_t>(
      std::chrono::steady_clock::now().time_since_epoch().count())};
  const auto options = support::wait_crash_options(directory.path(), identity);
  (void)support::create_recovery_senders(options);
  ReceiveBoundary observer{Checkpoint::ReceiveBeforePoll};
  auto source = require_value(recorded::RecordedSource::open(options, &observer));
  support::NativeProcess producer{{ANGARIA_RECORDED_WAIT_WORKER, "crash-publisher", directory.path().string(),
                                  std::to_string(identity._high), std::to_string(identity._low)}};
  producer.expect('O');
  auto& notification = *source.notification();
  require_value(notification.arm());
  const auto before = require_value(source.probe(nullptr));
  ASSERT_EQ(std::get<recorded::ReceiveProbeState>(before), recorded::ReceiveProbeState::Empty);
  producer.proceed();
  producer.expect('R');
  producer.terminate();
  // No later producer can send an event. The timed park returns through its
  // watchdog and the authoritative log still supplies the accepted message.
  const auto parked = std::chrono::steady_clock::now();
  require_value(notification.park(parked + 1s, {}, &observer));
  const auto waited = std::chrono::steady_clock::now() - parked;
  notification.disarm();
  RecordProperty("watchdog_park_us", std::to_string(std::chrono::duration_cast<std::chrono::microseconds>(waited).count()));
  EXPECT_EQ(observer._readable, 0u);
  EXPECT_LT(waited, 1s);
  const auto delivery = support::recovery_delivery(source);
  EXPECT_EQ(delivery._message._header._queue, options._inputs[1]._queue);
  EXPECT_EQ(delivery._message._header._queueSequence, 1u);
  require_value(source.acknowledge(delivery._token));
}
