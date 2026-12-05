// Public sends and receives exercise real credit. Private checkpoints
// coordinate concurrent and interrupted operations at their native boundaries.
#include "native_process.h"
#include "public_multi_source_fixture.h"
#include "public_wait_frame_fixture.h"
#include "result_assertions.h"
#include "writer_access.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <semaphore>
#include <span>
#include <stop_token>
#include <thread>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  using namespace std::chrono_literals;
  namespace support = angaria::test_support;
  namespace recorded = angaria::detail::recorded;
  using WaitPoint = recorded::RecordedQueueCheckpoint;
  using LogPoint = recorded::ProducerLogCheckpoint;
  using support::expect_error;
  using support::require_value;

  support::MultiSourceConfiguration configuration(WaitPolicy backend = WaitPolicy::Spin,
      AcknowledgmentMode acknowledgment = AcknowledgmentMode::None)
  {
    support::MultiSourceConfiguration options;
    options._priorities = {1, 1};
    options._sharedProducer = true;
    options._ringCapacity = 1;
    options._acknowledgment = acknowledgment;
    options._wait = backend;
    return options;
  }

  auto backends()
  {
#if defined(__linux__)
    return std::array{WaitPolicy::Spin, WaitPolicy::EventFd};
#else
    return std::array{WaitPolicy::Spin};
#endif
  }

  class ObserveSend final : public recorded::RecordedQueueObserver
  {
  public:
    OperationResult checkpoint(WaitPoint point) override
    {
      _watchdog += point == WaitPoint::CreditWaitWatchdog;
      if (_waitAction && _waitPoint == point)
      {
        auto action = std::exchange(_waitAction, nullptr);
        action();
      }
      return std::monostate{};
    }

    OperationResult checkpoint(LogPoint point) override
    {
      if (_logAction && _logPoint == point)
      {
        auto action = std::exchange(_logAction, nullptr);
        return action();
      }
      return std::monostate{};
    }

    void install(QueueWriter& writer)
    {
      detail::WriterAccess::state(writer)->_producer.set_observer(this);
    }

    WaitPoint _waitPoint{WaitPoint::CreditWaitBlocked};
    LogPoint _logPoint{LogPoint::BeforeCommit};
    std::function<void()> _waitAction;
    std::function<OperationResult()> _logAction;
    unsigned _watchdog{};
  };

  void confirm_delivery(SourceQueueSet& source, PublicationId id, QueueId queue, std::uint64_t sequence)
  {
    const auto received = source.receive(1s);
    ASSERT_TRUE(std::holds_alternative<Delivery>(received) || std::holds_alternative<MessageView>(received));
    const auto& view = support::public_message(received);
    EXPECT_EQ(view._header._publication, id);
    EXPECT_EQ(view._header._queue, queue);
    EXPECT_EQ(view._header._queueSequence, sequence);
    if (const auto* delivery = std::get_if<Delivery>(&received))
    {
      require_value(source.acknowledge(delivery->_token));
    }
  }

  void expect_accepted(Result<PublicationOutcome> result, PublicationId id, QueueId queue, std::uint64_t sequence)
  {
    const auto sent = require_value(std::move(result));
    EXPECT_EQ(sent._publication, id);
    EXPECT_EQ(sent._status, AcceptanceStatus::Accepted);
    ASSERT_EQ(sent._destinations.size(), 1u);
    EXPECT_EQ(sent._destinations[0]._queue, queue);
    EXPECT_EQ(sent._destinations[0]._status, DestinationStatus::Accepted);
    EXPECT_EQ(sent._destinations[0]._queueSequence, sequence);
  }
}

TEST(PublicCreditWait, ReplacementProducerResolvesTheIDHandedOffBeforeTheCall)
{
  for (const auto backend : backends())
  {
    for (const bool committed : {false, true})
    {
      auto options = configuration(backend);
      options._sharedProducer = false;
      support::PublicMultiSourceFixture fixture{options};
      support::NativeProcess child{{ANGARIA_RECORDED_CREDIT_WAIT_WORKER,
          committed ? "producer-after-commit" : "producer-before-commit", fixture.directory().string()}};
      child.expect('O');
      const auto retainedID = child.receive<PublicationId>();
      child.proceed();
      child.expect('R');
      child.terminate();

      auto& replacement = fixture.producer(1);
      if (committed)
      {
        expect_accepted(replacement.publication_status(retainedID), retainedID, fixture.queues()[1], 1);
        auto source = fixture.open_source();
        confirm_delivery(source, retainedID, fixture.queues()[1], 1);
      }
      else
      {
        EXPECT_EQ(require_value(replacement.publication_status(retainedID))._status, AcceptanceStatus::Rejected);
        auto& writer = fixture.writer(1);
        const auto bytes = fixture.payload(32);
        expect_error(writer.send_wait(retainedID, fixture.message(bytes), 0ns), ErrorCode::InvalidArgument);
        const auto replacementID = require_value(replacement.next_publication_id());
        expect_accepted(writer.send_wait(replacementID, fixture.message(bytes), 0ns), replacementID, fixture.queues()[1], 1);
      }
    }
  }
}

TEST(PublicCreditWait, RequiredReplacementRepairsCreditWhenConsumerDiesBeforeTheStore)
{
  for (const auto backend : backends())
  {
    support::PublicMultiSourceFixture fixture{configuration(backend, AcknowledgmentMode::Required)};
    const auto first = fixture.send_value(0, 1);
    support::NativeProcess child{{ANGARIA_RECORDED_CREDIT_WAIT_WORKER, "consumer-before-credit", fixture.directory().string()}};
    child.expect('O');
    std::optional<SourceQueueSet> replacement;
    ObserveSend observer;
    auto& writer = fixture.writer(0);
    observer.install(writer);
    observer._waitPoint = backend == WaitPolicy::EventFd ? WaitPoint::CreditWaitBeforePoll : WaitPoint::CreditWaitBlocked;
    observer._waitAction = [&]
    {
      child.proceed();
      child.expect('R');
      child.terminate();
      replacement.emplace(fixture.open_source());
    };
    const auto next = require_value(fixture.producer(0).next_publication_id());
    const auto bytes = fixture.payload(2);
    expect_accepted(writer.send_wait(next, fixture.message(bytes), 3s), next, fixture.queues()[0], 2);
    ASSERT_TRUE(replacement);
    // Credit repair gave the producer room even though the interrupted
    // delivery still needs processing under the replacement's own token.
    confirm_delivery(*replacement, first, fixture.queues()[0], 1);
    confirm_delivery(*replacement, next, fixture.queues()[0], 2);
  }
}

TEST(PublicCreditWait, ADeathAfterCreditStoreStillLetsTheProducerSend)
{
  for (const auto backend : backends())
  {
    support::PublicMultiSourceFixture fixture{configuration(backend)};
    fixture.send_value(0, 1);
    const auto role = backend == WaitPolicy::EventFd ? "consumer-before-notify" : "consumer-after-credit";
    support::NativeProcess child{{ANGARIA_RECORDED_CREDIT_WAIT_WORKER, role, fixture.directory().string()}};
    child.expect('O');
    ObserveSend observer;
    auto& writer = fixture.writer(0);
    observer.install(writer);
    observer._waitPoint = backend == WaitPolicy::EventFd ? WaitPoint::CreditWaitBeforePoll : WaitPoint::CreditWaitBlocked;
    observer._waitAction = [&]
    {
      child.proceed();
      child.expect('R');
      child.terminate();
    };
    const auto next = require_value(fixture.producer(0).next_publication_id());
    const auto bytes = fixture.payload(2);
    expect_accepted(writer.send_wait(next, fixture.message(bytes), 3s), next, fixture.queues()[0], 2);
    EXPECT_FALSE(observer._waitAction);
    if (backend == WaitPolicy::EventFd)
    {
      EXPECT_GT(observer._watchdog, 0u);
    }
  }
}

TEST(PublicCreditWait, FullQueueTimeoutCancellationAndRetainedIDLeaveTheSequenceExact)
{
  for (const auto backend : backends())
  {
    support::PublicMultiSourceFixture fixture{configuration(backend)};
    auto& writer = fixture.writer(0);
    auto& producer = fixture.producer(0);
    auto source = fixture.open_source();
    const auto first = fixture.send_value(0, 1);
    const auto next = require_value(producer.next_publication_id());
    const auto firstBytes = fixture.payload(1);
    const auto nextBytes = fixture.payload(2);

    std::stop_source stopped;
    stopped.request_stop();
    expect_accepted(writer.send_wait(first, fixture.message(firstBytes), 0ns, stopped.get_token()), first,
        fixture.queues()[0], 1);
    expect_error(writer.send_wait(first, fixture.message(nextBytes), 0ns, stopped.get_token()), ErrorCode::Conflict);
    expect_error(writer.send_wait(next, fixture.message(nextBytes), 1s, stopped.get_token()), ErrorCode::Cancelled);
    expect_error(writer.send_wait(next, fixture.message(nextBytes), 0ns), ErrorCode::SendTimeout);
    expect_error(writer.send_wait(next, fixture.message(nextBytes), 2ms), ErrorCode::SendTimeout);
    expect_error(writer.send_wait(next, fixture.message(nextBytes), -1ns), ErrorCode::InvalidArgument);
    expect_error(writer.send_wait(next, fixture.message(nextBytes), std::chrono::nanoseconds::max()), ErrorCode::InvalidArgument);
    EXPECT_EQ(require_value(producer.publication_status(next))._status, AcceptanceStatus::Rejected);

    confirm_delivery(source, first, fixture.queues()[0], 1);
    expect_accepted(writer.send_wait(next, fixture.message(nextBytes), 0ns), next, fixture.queues()[0], 2);
    confirm_delivery(source, next, fixture.queues()[0], 2);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
  }
}

TEST(PublicCreditWait, BoundedFramesCrossBothWaitsAndConsumerReplacement)
{
  for (const auto backend : backends())
  {
    for (const auto acknowledgment : {AcknowledgmentMode::None, AcknowledgmentMode::Required})
    {
      SCOPED_TRACE(static_cast<int>(backend));
      SCOPED_TRACE(static_cast<int>(acknowledgment));
      auto options = configuration(backend, acknowledgment);
      options._priorities = {1};
      ObserveSend observer;
      support::PublicMultiSourceFixture fixture{options};
      auto& producer = fixture.producer(0);
      const auto queue = fixture.queues()[0];
      MessageDescriptor frame;
      frame._name = "Frame";
      frame._schema = support::wait_frame_schema;
      frame._payloadProfile = PayloadProfile::BoundedBytes;
      frame._maxPayloadBytes = support::wait_frame_max;
      const auto schema = require_value(producer.registry().register_message(frame));
      auto& writer = fixture.writer(0);
      const auto message = [schema](std::size_t size)
      {
        MessageHeader header;
        header._schema = schema;
        header._format = PayloadFormat::OpaqueBytes;
        header._flags = support::wait_frame_flags;
        header._payloadBytes = size;
        return MessageView{header, std::span{support::wait_frame_bytes}.first(size)};
      };
      const auto mode = acknowledgment == AcknowledgmentMode::Required ? "required" : "none";
      const auto directory = fixture.directory().string();
      support::NativeProcess original{{ANGARIA_RECORDED_CREDIT_WAIT_WORKER, "consume-composed", directory,
          "original", mode}};
      original.expect('O');

      // A one-credit Queue has room for only the first frame. The same
      // prefix at a different length is a conflicting retry even while full.
      const auto first = require_value(producer.next_publication_id());
      expect_accepted(writer.send_wait(first, message(32), 0ns), first, queue, 1);
      expect_error(writer.send_wait(first, message(support::wait_frame_max), 0ns), ErrorCode::Conflict);
      const auto second = require_value(producer.next_publication_id());
      expect_error(writer.send_wait(second, message(support::wait_frame_max + 1), 1s), ErrorCode::PayloadTooLarge);
      expect_error(writer.send_wait(second, message(support::wait_frame_max), 2ms), ErrorCode::SendTimeout);
      observer.install(writer);
      std::stop_source stop;
      observer._waitAction = [&] { stop.request_stop(); };
      expect_error(writer.send_wait(second, message(support::wait_frame_max), 1s, stop.get_token()),
          ErrorCode::Cancelled);
      EXPECT_EQ(require_value(producer.publication_status(second))._status, AcceptanceStatus::Rejected);

      // The pipe opens the independent consumer's receive after the producer
      // observes full credit, and after arm/recheck on the EventFd backend.
      observer._waitPoint = backend == WaitPolicy::EventFd ? WaitPoint::CreditWaitBeforePoll : WaitPoint::CreditWaitBlocked;
      observer._waitAction = [&] { original.proceed(); };
      expect_accepted(writer.send_wait(second, message(support::wait_frame_max), 2s), second, queue, 2);
      const auto expect_delivery = [](support::NativeProcess& consumer, PublicationId id)
      {
        consumer.expect('D');
        EXPECT_EQ(consumer.receive<PublicationId>(), id);
      };
      expect_delivery(original, first);
      original.expect('R');
      original.terminate();

      support::NativeProcess replacement{{ANGARIA_RECORDED_CREDIT_WAIT_WORKER, "consume-composed", directory,
          "replacement", mode}};
      replacement.expect('O');
      expect_delivery(replacement, first);
      expect_delivery(replacement, second);
      replacement.expect('C');
      replacement.proceed();
      replacement.expect('W');
      const auto third = require_value(producer.next_publication_id());
      expect_accepted(writer.send_wait(third, message(0), 1s), third, queue, 3);
      expect_delivery(replacement, third);
      replacement.wait_success();
    }
  }
}

TEST(PublicCreditWait, PermanentLogFullAndUnsupportedLossReturnBeforeParking)
{
  auto oneRecord = configuration();
  oneRecord._publications = 1;
  support::PublicMultiSourceFixture full{oneRecord};
  full.send_value(0, 1);
  const auto id = require_value(full.producer(0).next_publication_id());
  const auto payload = full.payload(2);
  expect_error(full.writer(0).send_wait(id, full.message(payload), 0ns), ErrorCode::LogFull);
  expect_error(full.writer(0).send_wait(id, full.message(payload), 1s), ErrorCode::LogFull);

  auto allowLoss = configuration();
  allowLoss._deliveries = {DeliveryPolicy::AllowLoss, DeliveryPolicy::RecoverFromLog};
  support::PublicMultiSourceFixture lossy{allowLoss};
  const auto unsupported = require_value(lossy.producer(0).next_publication_id());
  const auto bytes = lossy.payload(1);
  expect_error(lossy.writer(0).send_wait(unsupported, lossy.message(bytes), 0ns), ErrorCode::UnsupportedPolicy);
}

TEST(PublicCreditWait, RetryingAnAcceptedOriginalLeavesTheWaitingIDEligible)
{
  auto options = configuration();
  options._priorities = {1, 1, 1};
  support::PublicMultiSourceFixture fixture{options};
  auto& producer = fixture.producer(0);
  auto registry = producer.registry();
  PublishingQueueSetDescriptor descriptor;
  descriptor._name = "Partial";
  descriptor._owner = producer.claim()._task;
  descriptor._destinations = {fixture.queues()[1], fixture.queues()[2]};
  descriptor._acceptance = AcceptancePolicy::Partial;
  const auto publisherID = require_value(registry.register_publishing_set(descriptor));
  require_value(registry.activate_publishing_set(publisherID));
  auto publisher = require_value(producer.open_publishing_set(publisherID));
  auto source = fixture.open_source();

  const auto first = fixture.send_value(0, 1);
  const auto second = fixture.send_value(1, 2);
  const auto original = require_value(producer.next_publication_id());
  const auto originalBytes = fixture.payload(3);
  ASSERT_EQ(require_value(publisher.publish(original, fixture.message(originalBytes)))._status, AcceptanceStatus::Partial);
  const auto waiting = require_value(producer.next_publication_id());
  const auto waitingBytes = fixture.payload(4);
  auto& writer = fixture.writer(0);
  ObserveSend observer;
  observer.install(writer);
  observer._waitAction = [&]
  {
    confirm_delivery(source, first, fixture.queues()[0], 1);
    confirm_delivery(source, second, fixture.queues()[1], 1);
    std::array<DestinationOutcome, 2> outcomes;
    const auto retried = publisher.retry(original, std::array{fixture.queues()[1]}, outcomes);
    EXPECT_EQ(retried._error, ErrorCode::None);
    EXPECT_EQ(retried._status, PublicationStatus::Accepted);
  };
  expect_accepted(writer.send_wait(waiting, fixture.message(waitingBytes), 1s), waiting, fixture.queues()[0], 2);
  EXPECT_FALSE(observer._waitAction);
}

TEST(PublicCreditWait, QueueReservationLetsAnotherWriterAndTheIssuerProgress)
{
  for (const auto backend : backends())
  {
    for (const auto acknowledgment : {AcknowledgmentMode::None, AcknowledgmentMode::Required})
    {
      for (const std::uint64_t capacity : {1u, 4u})
      {
        for (const bool commitOther : {false, true})
        {
          auto options = configuration(backend, acknowledgment);
          options._ringCapacity = capacity;
          support::PublicMultiSourceFixture fixture{options};
          auto& writer = fixture.writer(0);
          auto& other = fixture.writer(1);
          auto& producer = fixture.producer(0);
          const auto queue = fixture.queues()[0];
          const auto otherQueue = fixture.queues()[1];
          auto duplicate = require_value(producer.open_writer(queue));
          auto source = fixture.open_source();
          const auto first = fixture.send_value(0, 1);
          for (std::uint64_t sequence = 2; sequence <= capacity; ++sequence)
          {
            fixture.send_value(0, static_cast<std::int64_t>(sequence));
          }
          const auto waiting = require_value(producer.next_publication_id());
          const auto bytes = fixture.payload(9);
          const auto message = fixture.message(bytes);
          PublicationId later{};
          ObserveSend observer;
          observer.install(writer);
          observer._waitAction = [&]
          {
            // The blocked caller retains its Queue's reservation while the
            // same Task remains available to issue and send on another Queue.
            expect_error(duplicate.send_wait(waiting, message, 0ns), ErrorCode::OperationBusy);
            later = require_value(producer.next_publication_id());
            EXPECT_GT(later._sequence, waiting._sequence);
            if (commitOther)
            {
              expect_accepted(other.send(later, message), later, otherQueue, 1);
            }
            else
            {
              confirm_delivery(source, first, queue, 1);
            }
          };
          auto result = writer.send_wait(waiting, message, 2s);
          if (commitOther)
          {
            // Queue A is still full. The accepted original on Queue B makes
            // this older unaccepted ID ineligible even without returned credit.
            expect_error(std::move(result), ErrorCode::PublicationSuperseded);
            EXPECT_EQ(require_value(producer.publication_status(waiting))._status, AcceptanceStatus::Rejected);
            EXPECT_EQ(require_value(producer.publication_status(later))._status, AcceptanceStatus::Accepted);
          }
          else
          {
            expect_accepted(std::move(result), waiting, queue, capacity + 1);
            EXPECT_EQ(require_value(producer.publication_status(later))._status, AcceptanceStatus::Rejected);
          }
        }
      }
    }
  }
}

TEST(PublicCreditWait, OrdinaryWriterCanWinReturnedCreditWithTheSameID)
{
  for (const auto backend : backends())
  {
    support::PublicMultiSourceFixture fixture{configuration(backend, AcknowledgmentMode::Required)};
    auto& writer = fixture.writer(0);
    auto& producer = fixture.producer(0);
    const auto queue = fixture.queues()[0];
    auto duplicate = require_value(producer.open_writer(queue));
    auto source = fixture.open_source();
    const auto first = fixture.send_value(0, 1);
    const auto waiting = require_value(producer.next_publication_id());
    const auto bytes = fixture.payload(2);
    const auto message = fixture.message(bytes);
    ObserveSend observer;
    observer.install(writer);
    observer._waitAction = [&]
    {
      confirm_delivery(source, first, queue, 1);
      // The waiter owns the wait slot, but the ordinary writer can spend
      // the newly returned credit before the waiter makes its next attempt.
      expect_accepted(duplicate.send(waiting, message), waiting, queue, 2);
    };
    expect_accepted(writer.send_wait(waiting, message, 2s), waiting, queue, 2);
    confirm_delivery(source, waiting, queue, 2);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
  }
}

TEST(PublicCreditWait, ProducerSerializationHonorsZeroPositiveAndCancelledWaits)
{
  support::PublicMultiSourceFixture fixture{configuration()};
  auto& writer = fixture.writer(0);
  auto& producer = fixture.producer(0);
  const auto id = require_value(producer.next_publication_id());
  const auto bytes = fixture.payload(1);
  const auto message = fixture.message(bytes);
  const auto& state = detail::WriterAccess::state(writer);
  std::binary_semaphore locked{0};
  std::jthread holder([&](std::stop_token stop)
  {
    std::lock_guard lock(state->_task->_producerMutex);
    locked.release();
    while (!stop.stop_requested())
    {
      std::this_thread::yield();
    }
  });
  ASSERT_TRUE(locked.try_acquire_for(1s));
  expect_error(writer.send_wait(id, message, 0ns), ErrorCode::OperationBusy);
  expect_error(writer.send_wait(id, message, 2ms), ErrorCode::SendTimeout);
  std::stop_source cancel;
  std::jthread stopper([&]
  {
    std::this_thread::sleep_for(2ms);
    cancel.request_stop();
  });
  expect_error(writer.send_wait(id, message, 1s, cancel.get_token()), ErrorCode::Cancelled);
  holder.request_stop();
  holder.join();
  const auto rejected = require_value(producer.publication_status(id));
  EXPECT_EQ(rejected._status, AcceptanceStatus::Rejected);
  expect_accepted(writer.send_wait(id, message, 0ns), id, fixture.queues()[0], 1);
}

TEST(PublicCreditWait, StopBeforeCommittedTailAbortsAndLateStopPreservesAcceptance)
{
  support::PublicMultiSourceFixture fixture{configuration()};
  auto& writer = fixture.writer(0);
  auto& producer = fixture.producer(0);
  auto source = fixture.open_source();
  const auto queue = fixture.queues()[0];
  const auto id = require_value(producer.next_publication_id());
  const auto bytes = fixture.payload(1);
  const auto message = fixture.message(bytes);
  ObserveSend observer;
  observer.install(writer);
  std::stop_source early;
  observer._logAction = [&]() -> OperationResult
  {
    early.request_stop();
    return std::monostate{};
  };
  // The body was prepared before this stop. Its ID and sequence remain
  // available because the producer has not released the committed tail.
  expect_error(writer.send_wait(id, message, 0ns, early.get_token()), ErrorCode::Cancelled);
  EXPECT_FALSE(observer._logAction);
  EXPECT_EQ(require_value(producer.publication_status(id))._status, AcceptanceStatus::Rejected);
  EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
  expect_accepted(writer.send_wait(id, message, 0ns), id, queue, 1);
  confirm_delivery(source, id, queue, 1);

  const auto next = require_value(producer.next_publication_id());
  std::stop_source late;
  observer._logPoint = LogPoint::AfterCommit;
  observer._logAction = [&]() -> OperationResult
  {
    late.request_stop();
    return std::monostate{};
  };
  expect_accepted(writer.send_wait(next, message, 0ns, late.get_token()), next, queue, 2);
  EXPECT_TRUE(late.stop_requested());
  confirm_delivery(source, next, queue, 2);
}

TEST(PublicCreditWait, DeadlineBeforeCommittedTailAbortsAndLateFailureUsesRetainedID)
{
  support::PublicMultiSourceFixture fixture{configuration()};
  auto& writer = fixture.writer(0);
  auto& producer = fixture.producer(0);
  auto source = fixture.open_source();
  const auto queue = fixture.queues()[0];
  const auto id = require_value(producer.next_publication_id());
  const auto bytes = fixture.payload(1);
  const auto message = fixture.message(bytes);
  ObserveSend observer;
  observer.install(writer);
  constexpr auto budget = 100ms;
  observer._logAction = [&]() -> OperationResult
  {
    std::this_thread::sleep_for(budget);
    return std::monostate{};
  };
  expect_error(writer.send_wait(id, message, budget), ErrorCode::SendTimeout);
  EXPECT_FALSE(observer._logAction);
  EXPECT_EQ(require_value(producer.publication_status(id))._status, AcceptanceStatus::Rejected);
  EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));

  observer._logPoint = LogPoint::AfterCommit;
  observer._logAction = [&]() -> OperationResult
  {
    std::this_thread::sleep_for(budget);
    return Error{ErrorCode::IoError, "Test interrupted the committed append's return", "test"};
  };
  expect_error(writer.send_wait(id, message, budget), ErrorCode::OutcomeUnknown);
  EXPECT_FALSE(observer._logAction);
  expect_accepted(producer.publication_status(id), id, queue, 1);
  confirm_delivery(source, id, queue, 1);
  EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
}
