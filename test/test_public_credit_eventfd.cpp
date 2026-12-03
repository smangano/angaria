// Linux-only credit tests use public writers and real Sources. Private
// transport checkpoints and mapped-word inspection expose wake boundaries.
#include "native_atomic.h"
#include "native_file.h"
#include "native_process.h"
#include "public_multi_source_fixture.h"
#include "result_assertions.h"
#include "wire_fixture.h"
#include "writer_access.h"

#include <gtest/gtest.h>

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <semaphore>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <variant>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace
{
  using namespace angaria;
  using namespace std::chrono_literals;
  namespace mapped = angaria::detail::mapped;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;
  using Checkpoint = recorded::RecordedQueueCheckpoint;
  using support::expect_error;
  using support::require_value;

  support::MultiSourceConfiguration eventfd_configuration()
  {
    support::MultiSourceConfiguration configuration;
    configuration._priorities = {1};
    configuration._ringCapacity = 1;
    configuration._wait = WaitPolicy::EventFd;
    return configuration;
  }

  std::uint64_t credit_word(const support::PublicMultiSourceFixture& fixture)
  {
    const auto name = "queue-" + std::to_string(static_cast<std::uint16_t>(fixture.queues().front())) + ".transport.ang";
    auto file = require_value(mapped::NativeFile::open_existing(fixture.directory() / name, mapped::FileAccess::ReadOnly));
    auto mapping = require_value(file.map_read_only(0, 4096));
    const auto bytes = require_value(mapping.bytes());
    return require_value(mapped::AtomicReadWord::bind(bytes, 1280)).load_acquire();
  }

  class ObserveCreditWait final : public recorded::RecordedQueueObserver
  {
  public:
    OperationResult checkpoint(Checkpoint point) override
    {
      if (point == Checkpoint::CreditWaitEventReady)
      {
        ++_events;
      }
      if (point == Checkpoint::CreditWaitWatchdog)
      {
        ++_watchdogs;
      }
      if (point == Checkpoint::CreditWaitBeforePoll && _beforePoll)
      {
        auto action = std::exchange(_beforePoll, {});
        action();
      }
      return std::monostate{};
    }

    std::function<void()> _beforePoll;
    std::size_t _events{};
    std::size_t _watchdogs{};
  };

  void observe_writer(QueueWriter& writer, ObserveCreditWait& observer)
  {
    detail::WriterAccess::state(writer)->_producer.set_observer(&observer);
  }

  void expect_accepted(const PublicationOutcome& outcome, QueueId queue, std::uint64_t sequence)
  {
    ASSERT_EQ(outcome._status, AcceptanceStatus::Accepted);
    ASSERT_EQ(outcome._destinations.size(), 1u);
    EXPECT_EQ(outcome._destinations[0]._queue, queue);
    EXPECT_EQ(outcome._destinations[0]._queueSequence, sequence);
  }

  void request_credit_descriptor(const TaskClaim& producer, SourceQueueSetId source, QueueId queue,
      std::uint64_t generation, bool allowed)
  {
    // This test-only client uses the versioned wire contract directly. The
    // exact same peer credentials and packet must be rejected before the
    // consumer connection claim is held and accepted once it is held.
    struct Connection
    {
      const int _socket;
      ~Connection()
      {
        if (_socket >= 0)
        {
          ::close(_socket);
        }
      }
    } client{::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0)};
    ASSERT_GE(client._socket, 0);
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    const auto copied = std::snprintf(address.sun_path + 1, sizeof(address.sun_path) - 1,
        "angaria-c1-%016llx-%016llx-%04x-%016llx",
        static_cast<unsigned long long>(producer._session._high), static_cast<unsigned long long>(producer._session._low),
        static_cast<unsigned int>(queue), static_cast<unsigned long long>(generation));
    ASSERT_GT(copied, 0);
    ASSERT_LT(static_cast<std::size_t>(copied), sizeof(address.sun_path) - 1);
    const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + copied);
    ASSERT_EQ(::connect(client._socket, reinterpret_cast<const sockaddr*>(&address), length), 0);
    std::array<std::byte, 40> request{};
    support::put_integer(request, 0, 1);
    support::put_integer(request, 8, producer._session._high);
    support::put_integer(request, 16, producer._session._low);
    support::put_integer(request, 24, generation);
    support::put_integer(request, 32, static_cast<std::uint16_t>(source), 2);
    support::put_integer(request, 34, static_cast<std::uint16_t>(queue), 2);
    support::put_integer(request, 36, static_cast<std::uint16_t>(producer._task), 2);
    support::put_integer(request, 38, 1, 2);
    ASSERT_EQ(::send(client._socket, request.data(), request.size(), MSG_NOSIGNAL),
              static_cast<ssize_t>(request.size()));
    pollfd ready{client._socket, POLLIN, 0};
    ASSERT_EQ(::poll(&ready, 1, 1000), 1);
    // An ordinary receive discards the ancillary descriptor. Its byte still
    // identifies a successful bind without leaving the test an owned copy.
    char response{};
    const auto bytes = ::recv(client._socket, &response, sizeof(response), 0);
    if (allowed)
    {
      EXPECT_EQ(bytes, 1);
      EXPECT_EQ(response, 'R');
    }
    else
    {
      EXPECT_EQ(bytes, 0);
    }
  }
}

TEST(PublicCreditEventFd, IndependentConsumerSignalsAndDuplicateWritersShareOneGeneration)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  auto& producer = fixture.producer(0);
  const auto queue = fixture.queues().front();
  ObserveCreditWait observer;
  std::optional first{require_value(producer.open_writer(queue))};
  std::optional second{require_value(producer.open_writer(queue))};
  observe_writer(*first, observer);
  observe_writer(*second, observer);
  const auto payload = fixture.payload(1);
  const auto message = fixture.message(payload);
  const auto initial = require_value(producer.next_publication_id());
  expect_accepted(require_value(first->send(initial, message)), queue, 1);

  auto next = require_value(producer.next_publication_id());
  expect_error(first->send_wait(next, message, 0ns), ErrorCode::SendTimeout);
  EXPECT_EQ(credit_word(fixture), 0u);
  support::NativeProcess consumer{{ANGARIA_RECORDED_CREDIT_WAIT_WORKER, "consume", fixture.directory().string(), "8"}};
  consumer.expect('O');

  std::uint64_t generation{};
  for (std::uint64_t sequence = 2; sequence <= 9; ++sequence)
  {
    if (sequence == 4)
    {
      // Closing the writer that first mapped the word leaves the other
      // writer's registration and the consumer's cached duplicate live.
      first.reset();
      EXPECT_EQ(credit_word(fixture) >> 2, generation);
    }
    if (sequence == 6)
    {
      EXPECT_GT(observer._events, 0u);
      second.reset();
      EXPECT_EQ(credit_word(fixture), generation << 2);
      second.emplace(require_value(producer.open_writer(queue)));
      observe_writer(*second, observer);
      observer._events = 0;
    }
    observer._beforePoll = [&]
    {
      // Receipt happens after the producer has armed and finished its
      // authoritative recheck, while the same Task claim owns both writers.
      EXPECT_EQ(credit_word(fixture) & 3u, 2u);
      consumer.proceed();
      consumer.expect('D');
    };
    auto& writer = sequence == 2 ? *first : *second;
    expect_accepted(require_value(writer.send_wait(next, message, 2s)), queue, sequence);
    EXPECT_FALSE(observer._beforePoll);
    const auto current = credit_word(fixture) >> 2;
    if (sequence == 2 || sequence == 6)
    {
      EXPECT_GT(current, generation);
      generation = current;
    }
    EXPECT_EQ(current, generation);
    next = require_value(producer.next_publication_id());
  }
  EXPECT_GT(observer._events, 0u);
  consumer.wait_success();
}

TEST(PublicCreditEventFd, BrokerRequiresTheConsumersConnectionClaim)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  auto& producer = fixture.producer(0);
  const auto queue = fixture.queues().front();
  ObserveCreditWait observer;
  auto writer = require_value(producer.open_writer(queue));
  observe_writer(writer, observer);
  const auto payload = fixture.payload(1);
  const auto message = fixture.message(payload);
  const auto initial = require_value(producer.next_publication_id());
  expect_accepted(require_value(writer.send(initial, message)), queue, 1);
  std::optional<SourceQueueSet> source;
  observer._beforePoll = [&]
  {
    const auto generation = credit_word(fixture) & ~std::uint64_t{3};
    request_credit_descriptor(producer.claim(), fixture.source_id(), queue, generation, false);
    source.emplace(fixture.open_source());
    request_credit_descriptor(producer.claim(), fixture.source_id(), queue, generation, true);
    const auto delivered = source->receive(1s);
    ASSERT_TRUE(std::holds_alternative<Delivery>(delivered));
    require_value(source->acknowledge(std::get<Delivery>(delivered)._token));
  };
  const auto next = require_value(producer.next_publication_id());
  expect_accepted(require_value(writer.send_wait(next, message, 3s)), queue, 2);
  EXPECT_FALSE(observer._beforePoll);
}

TEST(PublicCreditEventFd, AcknowledgingAnAlreadyReceivedMessageLeavesCreditWaitArmed)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  auto& producer = fixture.producer(0);
  const auto queue = fixture.queues().front();
  ObserveCreditWait observer;
  auto writer = require_value(producer.open_writer(queue));
  observe_writer(writer, observer);
  support::NativeProcess consumer{{ANGARIA_RECORDED_CREDIT_WAIT_WORKER, "consume-hold-ack", fixture.directory().string(), "1"}};
  consumer.expect('O');
  const auto payload = fixture.payload(1);
  const auto message = fixture.message(payload);
  const auto first = require_value(producer.next_publication_id());
  expect_accepted(require_value(writer.send(first, message)), queue, 1);
  consumer.proceed();
  consumer.expect('D');
  const auto second = require_value(producer.next_publication_id());
  expect_accepted(require_value(writer.send(second, message)), queue, 2);

  // The first receipt returned its credit before the second publication.
  // Acknowledging the first pin changes processing progress only.
  observer._beforePoll = [&]
  {
    consumer.proceed();
    consumer.expect('A');
    EXPECT_EQ(credit_word(fixture) & 3u, 2u);
  };
  const auto third = require_value(producer.next_publication_id());
  expect_error(writer.send_wait(third, message, 250ms), ErrorCode::SendTimeout);
  EXPECT_FALSE(observer._beforePoll);
  EXPECT_EQ(observer._events, 0u);
  EXPECT_GT(observer._watchdogs, 0u);
  consumer.wait_success();
}

TEST(PublicCreditEventFd, CancellingAnActiveWaitLeavesCreditAndTheIssuedIdUsable)
{
  support::PublicMultiSourceFixture fixture{eventfd_configuration()};
  auto& producer = fixture.producer(0);
  const auto queue = fixture.queues().front();
  ObserveCreditWait observer;
  auto writer = require_value(producer.open_writer(queue));
  observe_writer(writer, observer);
  auto source = fixture.open_source();
  const auto payload = fixture.payload(1);
  const auto message = fixture.message(payload);
  const auto first = require_value(producer.next_publication_id());
  expect_accepted(require_value(writer.send(first, message)), queue, 1);

  const auto next = require_value(producer.next_publication_id());
  std::binary_semaphore armed{0};
  std::stop_source stop;
  observer._beforePoll = [&] { armed.release(); };
  std::jthread cancel([&]
  {
    if (armed.try_acquire_for(1s))
    {
      std::this_thread::sleep_for(2ms);
      stop.request_stop();
    }
  });
  expect_error(writer.send_wait(next, message, 2s, stop.get_token()), ErrorCode::Cancelled);
  cancel.join();
  EXPECT_FALSE(observer._beforePoll);
  EXPECT_EQ(require_value(producer.publication_status(next))._status, AcceptanceStatus::Rejected);
  const auto generation = credit_word(fixture) >> 2;
  EXPECT_GT(generation, 0u);

  // The cancelled invocation spent neither its ID nor the consumer's next
  // returned credit. A new invocation can commit it after that receipt.
  const auto delivered = source.receive(1s);
  ASSERT_TRUE(std::holds_alternative<Delivery>(delivered));
  require_value(source.acknowledge(std::get<Delivery>(delivered)._token));
  expect_accepted(require_value(writer.send_wait(next, message, 0ns)), queue, 2);
  EXPECT_EQ(credit_word(fixture) >> 2, generation);
}
