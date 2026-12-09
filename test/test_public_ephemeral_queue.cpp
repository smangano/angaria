// Configure, send and receive through the public API. The process worker uses
// test pipes only to report when an independently attached peer can be killed.
#include "allocation_capture.h"
#include "angaria/log.h"
#include "angaria/runtime.h"
#include "ephemeral_broker.h"
#include "native_process.h"
#include "producer_log_fixture.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <latch>
#include <thread>
#include <optional>
#include <span>
#include <stop_token>
#include <string>
#include <variant>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>

namespace
{
  using namespace angaria;
  using namespace std::chrono_literals;
  using test_support::expect_error;
  using test_support::require_value;
  namespace fs = std::filesystem;

  CreatedSession create_session(const fs::path& directory)
  {
    SessionOptions options;
    options._name = "Ephemeral Queue test";
    options._directory = directory;
    options._maxLogBytes = 16 * 1024 * 1024;
    options._producerLogBytes = 1048576;
    options._producerLogPublications = 32;
    options._limits = CapacityLimits::empty().tasks(3).queues(1).source_sets(1)
                         .memberships_per_set(1).message_schemas(1);
    return require_value(Session::create(options, TaskDescriptor{"Setup"}));
  }

  class EphemeralTopology
  {
  public:
    explicit EphemeralTopology(std::uint64_t slots = 2, std::optional<PayloadFormat> format = {})
        : _created(create_session(directory())), _format(format.value_or(PayloadFormat::OpaqueBytes))
    {
      auto registry = _created._creator.registry();
      _producer = require_value(registry.register_task(TaskDescriptor{"Producer"}));
      const auto consumer = require_value(registry.register_task(TaskDescriptor{"Consumer"}));
      SourceQueueSetDescriptor source;
      source._name = "Input";
      source._owner = consumer;
      source._acknowledgment = AcknowledgmentMode::None;
      _source = require_value(registry.register_source_set(source));
      QueueDescriptor queue;
      queue._name = "Feed";
      queue._producer = _producer;
      queue._sourceSet = _source;
      queue._delivery = DeliveryPolicy::Ephemeral;
      queue._ringCapacity = slots;
      queue._ephemeralPayloadBytes = 8;
      _queue = require_value(registry.register_queue(queue));
      MessageDescriptor frame;
      frame._name = "Frame";
      frame._schema = {MessageType{1}, 1};
      frame._payloadProfile = PayloadProfile::BoundedBytes;
      frame._maxPayloadBytes = 16;
      frame._payloadFormat = format;
      _schema = require_value(registry.register_message(frame));
      require_value(registry.activate_source_set(_source));
      require_value(registry.activate_queue(_queue));
    }

    fs::path directory() const
    {
      return _temporary.path() / "session";
    }

    MessageView frame(std::span<const std::byte> bytes) const
    {
      MessageHeader header;
      header._schema = _schema;
      header._payloadBytes = bytes.size();
      header._format = _format;
      header._flags = 0x12345678;
      return {header, bytes};
    }

    test_support::ProducerLogDirectory _temporary;
    CreatedSession _created;
    TaskId _producer{};
    SourceQueueSetId _source{};
    QueueId _queue{};
    SchemaId _schema{};
    PayloadFormat _format;
  };

  void expect_receive_error(const ReceiveResult& received, ErrorCode code)
  {
    const auto* error = std::get_if<Error>(&received);
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->_code, code) << error->_path << ": " << error->_message;
  }

  TEST(PublicEphemeralQueue, BoundedLabelsAreValidatedAndPreservedInLiveSlots)
  {
    for (const auto format : {PayloadFormat::FixTagValue, PayloadFormat::Sbe})
    {
      SCOPED_TRACE(static_cast<int>(format));
      EphemeralTopology topology{1, format};
      auto& session = topology._created._session;
      auto producer = require_value(session.attach_task("Producer"));
      auto consumer = require_value(session.attach_task("Consumer"));
      auto writer = require_value(producer.open_ephemeral_writer(topology._queue));
      auto source = require_value(consumer.open_ephemeral_source(topology._source));
      const std::array bytes{std::byte{}, std::byte{0xff}, std::byte{0x42}};
      const auto frame = topology.frame(bytes);
      auto wrong = frame;
      wrong._header._format = format == PayloadFormat::Sbe ? PayloadFormat::FixTagValue : PayloadFormat::Sbe;
      const auto id = require_value(writer.next_publication_id());

      // Reject a fresh mislabeled frame before it occupies the only slot.
      expect_error(writer.send(id, wrong), ErrorCode::UnsupportedPolicy);
      expect_error(writer.publication_status(id), ErrorCode::NotFound);
      EXPECT_EQ(require_value(writer.send(id, frame)), 1u);
      EXPECT_EQ(require_value(writer.send(id, frame)), 1u);
      expect_error(writer.send(id, wrong), ErrorCode::Conflict);

      // A live slot and its owning copy retain the exact label and bytes.
      const auto received = source.receive();
      const auto* view = std::get_if<MessageView>(&received);
      ASSERT_NE(view, nullptr);
      EXPECT_EQ(view->_header._publication, id);
      EXPECT_EQ(view->_header._queueSequence, 1u);
      EXPECT_EQ(view->_header._format, format);
      auto relabeled = *view;
      relabeled._header._format = wrong._header._format;
      expect_error(relabeled.copy_message(bytes.size()), ErrorCode::UnsupportedPolicy);
      const auto owned = require_value(view->copy_message(bytes.size()));
      require_value(source.close());
      EXPECT_EQ(owned._header._format, format);
      EXPECT_TRUE(std::ranges::equal(owned._payload, bytes));
    }
  }

  TEST(PublicEphemeralQueue, OperatorPressureObservesOnlyReleasedLiveSlots)
  {
    EphemeralTopology topology{2};
    auto& session = topology._created._session;
    auto observer = require_value(Session::attach(topology.directory()));
    auto producer = require_value(session.attach_task("Producer"));
    auto consumer = require_value(session.attach_task("Consumer"));
    auto writer = require_value(producer.open_ephemeral_writer(topology._queue));
    auto source = require_value(consumer.open_ephemeral_source(topology._source));
    const std::array bytes{std::byte{42}};
    for (const auto sequence : {1u, 2u})
    {
      const auto publication = require_value(writer.next_publication_id());
      EXPECT_EQ(require_value(writer.send(publication, topology.frame(bytes))), sequence);
    }
    // The observer imports only a control view. The first borrowed slot
    // remains unavailable until the consumer advances to the next receive.
    ASSERT_TRUE(std::holds_alternative<MessageView>(source.receive()));
    const auto full = require_value(observer.queue_pressure(topology._queue));
    EXPECT_EQ(full._delivery, DeliveryPolicy::Ephemeral);
    EXPECT_EQ(full._acceptedSequence, 2u);
    EXPECT_EQ(full._returnedSequence, 0u);
    EXPECT_EQ(full._unreturned, 2u);
    EXPECT_EQ(full._availableCredits, 0u);
    const auto nextPublication = require_value(writer.next_publication_id());
    expect_error(writer.send(nextPublication, topology.frame(bytes)), ErrorCode::QueueFull);

    ASSERT_TRUE(std::holds_alternative<MessageView>(source.receive()));
    const auto released = require_value(observer.queue_pressure(topology._queue));
    EXPECT_EQ(released._acceptedSequence, 2u);
    EXPECT_EQ(released._returnedSequence, 1u);
    EXPECT_EQ(released._unreturned, 1u);
    EXPECT_EQ(released._availableCredits, 1u);
    ASSERT_TRUE(full._ephemeralGeneration.has_value());
    EXPECT_EQ(released._ephemeralGeneration, full._ephemeralGeneration);
    EXPECT_EQ(require_value(writer.send(nextPublication, topology.frame(bytes))), 3u);

    require_value(writer.close());
    // The surviving reader's broker still has a descriptor, but that
    // descriptor represents a retired generation rather than a live Queue.
    expect_error(observer.queue_pressure(topology._queue), ErrorCode::NotActive);
    require_value(source.close());
    expect_error(observer.queue_pressure(topology._queue), ErrorCode::NotActive);

    // Reopen within the same Task claims. The counters restart and the
    // generation changes even though neither Task was reattached.
    writer = require_value(producer.open_ephemeral_writer(topology._queue));
    source = require_value(consumer.open_ephemeral_source(topology._source));
    const auto reopened = require_value(observer.queue_pressure(topology._queue));
    ASSERT_TRUE(reopened._ephemeralGeneration.has_value());
    EXPECT_NE(reopened._ephemeralGeneration, full._ephemeralGeneration);
    EXPECT_EQ(reopened._acceptedSequence, 0u);
  }

  TEST(EphemeralBroker, DisconnectBeforeTransferIsDistinctFromMalformedReply)
  {
    // A private fake broker models a listener that closes an already
    // connected client during retirement, and one that sends an invalid reply.
    test_support::ProducerLogDirectory directory;
    for (const bool malformed : {false, true})
    {
      const auto path = directory.path() / (malformed ? "bad" : "closed");
      sockaddr_un address{};
      address.sun_family = AF_UNIX;
      ASSERT_LT(path.native().size(), sizeof(address.sun_path));
      std::memcpy(address.sun_path, path.c_str(), path.native().size() + 1);
      const auto length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + path.native().size() + 1);
#if defined(__APPLE__)
      address.sun_len = static_cast<decltype(address.sun_len)>(length);
#endif
      const auto listener = require_value(detail::mapped::open_fork_managed_descriptor([](void*) noexcept
      {
        return ::socket(AF_UNIX, SOCK_STREAM, 0);
      }, nullptr, path));
      ASSERT_EQ(::bind(listener->_fd, reinterpret_cast<const sockaddr*>(&address), length), 0);
      ASSERT_EQ(::listen(listener->_fd, 1), 0);
      std::jthread server([&]
      {
        pollfd listening{listener->_fd, POLLIN, 0};
        ASSERT_EQ(::poll(&listening, 1, 1000), 1);
        const auto client = ::accept(listener->_fd, nullptr, nullptr);
        ASSERT_GE(client, 0);
        if (malformed)
        {
          const char marker = '?';
          EXPECT_EQ(::write(client, &marker, 1), 1);
        }
        ::close(client);
      });
      const auto imported = detail::import_ephemeral_descriptor(path);
      if (malformed)
      {
        expect_error(imported, ErrorCode::IoError);
      }
      else
      {
        const auto* error = std::get_if<Error>(&imported);
        ASSERT_EQ(error, nullptr) << (error ? error->_message : "");
        EXPECT_EQ(std::get<std::unique_ptr<detail::mapped::CoordinationDescriptor>>(imported), nullptr);
      }
    }
  }

  TEST(PublicEphemeralQueue, PressureSamplesTrackSlotReturnsAndConcurrentRetirement)
  {
    constexpr std::uint64_t count = 64;
    EphemeralTopology topology{count};
    auto& session = topology._created._session;
    auto producer = require_value(session.attach_task("Producer"));
    auto consumer = require_value(session.attach_task("Consumer"));
    auto writer = require_value(producer.open_ephemeral_writer(topology._queue));
    auto source = require_value(consumer.open_ephemeral_source(topology._source));
    auto observer = require_value(Session::attach(topology.directory()));
    const std::array bytes{std::byte{42}};
    for (std::uint64_t sequence = 1; sequence <= count; ++sequence)
    {
      EXPECT_EQ(require_value(writer.send(require_value(writer.next_publication_id()), topology.frame(bytes))), sequence);
    }
    const auto initial = require_value(observer.queue_pressure(topology._queue));
    ASSERT_TRUE(initial._ephemeralGeneration);
    EXPECT_EQ(initial._returnedSequence, 0u);

    std::latch sampling{1};
    bool consumerValid = true;
    std::jthread receiver([&]
    {
      sampling.wait();
      for (std::uint64_t sequence = 1; sequence <= count; ++sequence)
      {
        const auto event = source.receive();
        const auto* message = std::get_if<MessageView>(&event);
        consumerValid = consumerValid && message && message->_header._queueSequence == sequence;
        std::this_thread::yield();
      }
      consumerValid = consumerValid && std::holds_alternative<std::monostate>(source.close());
    });
    sampling.count_down();
    for (unsigned i = 0; i != 32; ++i)
    {
      const auto result = observer.queue_pressure(topology._queue);
      if (const auto* error = std::get_if<Error>(&result))
      {
        EXPECT_TRUE(error->_code == ErrorCode::OperationBusy || error->_code == ErrorCode::NotActive)
            << error->_path << ": " << error->_message;
      }
      else
      {
        const auto& sample = std::get<QueuePressureStatus>(result);
        EXPECT_EQ(sample._ephemeralGeneration, initial._ephemeralGeneration);
        EXPECT_EQ(sample._acceptedSequence, count);
        EXPECT_LE(sample._returnedSequence, count);
        EXPECT_EQ(sample._unreturned, count - sample._returnedSequence);
        EXPECT_EQ(sample._availableCredits, sample._returnedSequence);
      }
    }
    receiver.join();
    EXPECT_TRUE(consumerValid);
    expect_error(observer.queue_pressure(topology._queue), ErrorCode::NotActive);
  }

  TEST(PublicEphemeralQueue, RepeatedFullResultsAllocateNoDiagnosticStorage)
  {
    EphemeralTopology topology{1};
    auto producer = require_value(topology._created._session.attach_task("Producer"));
    auto writer = require_value(producer.open_ephemeral_writer(topology._queue));
    const std::array bytes{std::byte{42}};
    const auto frame = topology.frame(bytes);
    ASSERT_EQ(require_value(writer.send(require_value(writer.next_publication_id()), frame)), 1u);
    const auto pending = require_value(writer.next_publication_id());
    std::size_t full{};
    test_support::AllocationCapture allocations;
    for (std::size_t retry = 0; retry != 1000; ++retry)
    {
      const auto sent = writer.send(pending, frame);
      const auto* error = std::get_if<Error>(&sent);
      full += error && error->_code == ErrorCode::QueueFull;
    }
    EXPECT_EQ(allocations.stop(), 0u);
    EXPECT_EQ(full, 1000u);
  }

  TEST(PublicEphemeralQueue, FullAndBorrowedSlotsPreserveFifoAndTheLiveOutcome)
  {
    EphemeralTopology topology;
    auto& session = topology._created._session;
    auto producer = require_value(session.attach_task("Producer"));
    auto consumer = require_value(session.attach_task("Consumer"));
    auto writer = require_value(producer.open_ephemeral_writer(topology._queue));
    auto source = require_value(consumer.open_ephemeral_source(topology._source));
    expect_error(producer.open_writer(topology._queue), ErrorCode::NotActive);
    expect_error(consumer.open_source_set(topology._source), ErrorCode::NotActive);
    const std::array firstBytes{std::byte{1}, std::byte{0}, std::byte{0xff}};
    const std::array secondBytes{std::byte{2}};
    const std::array thirdBytes{std::byte{3}};
    const auto first = require_value(writer.next_publication_id());
    EXPECT_EQ(require_value(writer.send(first, topology.frame(firstBytes))), 1u);
    const auto second = require_value(writer.next_publication_id());
    EXPECT_EQ(require_value(writer.send(second, topology.frame(secondBytes))), 2u);
    EXPECT_EQ(require_value(writer.publication_status(second)), 2u);
    EXPECT_EQ(require_value(writer.send(second, topology.frame(secondBytes))), 2u);
    expect_error(writer.send(second, topology.frame(thirdBytes)), ErrorCode::Conflict);
    expect_error(writer.publication_status(first), ErrorCode::HistoryUnavailable);

    const auto third = require_value(writer.next_publication_id());
    const auto rejected = writer.send(third, topology.frame(thirdBytes));
    const auto* full = std::get_if<Error>(&rejected);
    ASSERT_NE(full, nullptr);
    EXPECT_EQ(full->_code, ErrorCode::QueueFull);
    EXPECT_EQ(full->_path, "queue.credit");
    EXPECT_EQ(full->_message, "Queue is full");
    expect_error(writer.publication_status(third), ErrorCode::NotFound);
    const auto received = source.receive();
    const auto* borrowed = std::get_if<MessageView>(&received);
    ASSERT_NE(borrowed, nullptr);
    EXPECT_EQ(borrowed->_header._publication, first);
    EXPECT_EQ(borrowed->_header._queueSequence, 1u);
    EXPECT_EQ(borrowed->_header._flags, 0x12345678u);
    // Receipt borrows a ring slot. A full send cannot overwrite its live bytes.
    expect_error(writer.send(third, topology.frame(thirdBytes)), ErrorCode::QueueFull);
    ASSERT_TRUE(std::ranges::equal(borrowed->_payload, firstBytes));
    const auto saved = require_value(borrowed->copy_message(firstBytes.size()));

    const auto next = source.receive();
    const auto* secondView = std::get_if<MessageView>(&next);
    ASSERT_NE(secondView, nullptr);
    EXPECT_EQ(secondView->_header._publication, second);
    EXPECT_EQ(secondView->_header._queueSequence, 2u);
    EXPECT_EQ(require_value(writer.send(third, topology.frame(thirdBytes))), 3u);
    EXPECT_TRUE(std::ranges::equal(secondView->_payload, secondBytes));
    const auto last = source.receive();
    const auto* thirdView = std::get_if<MessageView>(&last);
    ASSERT_NE(thirdView, nullptr);
    EXPECT_EQ(thirdView->_header._publication, third);
    EXPECT_EQ(thirdView->_header._queueSequence, 3u);
    EXPECT_TRUE(std::ranges::equal(thirdView->_payload, thirdBytes));
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));

    // The Registry still exists, and an ordinary archive can capture its
    // recorded streams. No live or consumed ephemeral payload enters that cut.
    const auto archive = require_value(LogArchive::capture_live(session));
    EXPECT_EQ(archive.publication_count(), 0u);
    LogFilter queueFilter;
    queueFilter._queue = topology._queue;
    expect_error(archive.publications(queueFilter), ErrorCode::HistoryUnavailable);
    expect_error(archive.replay_queue(topology._queue, 1), ErrorCode::HistoryUnavailable);
    expect_error(LogArchive::capture_queue_producer(session, topology._queue), ErrorCode::HistoryUnavailable);
    require_value(source.close());
    require_value(writer.close());
    EXPECT_TRUE(std::ranges::equal(saved._payload, firstBytes));

    const auto queue = std::to_string(static_cast<std::uint16_t>(topology._queue));
    const auto input = std::to_string(static_cast<std::uint16_t>(topology._source));
    const auto task = std::to_string(static_cast<std::uint16_t>(topology._producer));
    EXPECT_FALSE(fs::exists(topology.directory() / ("queue-" + queue + ".transport.ang")));
    EXPECT_FALSE(fs::exists(topology.directory() / ("source-" + input + ".progress.ang")));
    EXPECT_FALSE(fs::exists(topology.directory() / ("producer-" + task + ".messages.ang")));
  }

  TEST(PublicEphemeralQueue, SingleSlotWrapsAndEnforcesThePayloadBound)
  {
    EphemeralTopology topology{1};
    auto& session = topology._created._session;
    auto producer = require_value(session.attach_task("Producer"));
    auto consumer = require_value(session.attach_task("Consumer"));
    auto source = require_value(consumer.open_ephemeral_source("Input"));
    auto writer = require_value(producer.open_ephemeral_writer("Feed"));
    const std::array<std::byte, 9> oversized{};
    auto publication = require_value(writer.next_publication_id());
    expect_error(writer.send(publication, topology.frame(oversized)), ErrorCode::PayloadTooLarge);
    expect_error(writer.publication_status(publication), ErrorCode::NotFound);
    for (std::uint64_t sequence = 1; sequence <= 9; ++sequence)
    {
      const std::array<std::byte, 8> bytes{static_cast<std::byte>(sequence), std::byte{0xff}};
      EXPECT_EQ(require_value(writer.send(publication, topology.frame(bytes))), sequence);
      if (sequence == 1)
      {
        // Stopping a wait cannot silently consume a ready message.
        std::stop_source stop;
        stop.request_stop();
        expect_receive_error(source.receive(1s, stop.get_token()), ErrorCode::Cancelled);
      }
      const auto received = source.receive();
      const auto* borrowed = std::get_if<MessageView>(&received);
      ASSERT_NE(borrowed, nullptr);
      EXPECT_EQ(borrowed->_header._publication, publication);
      EXPECT_EQ(borrowed->_header._queueSequence, sequence);
      EXPECT_TRUE(std::ranges::equal(borrowed->_payload, bytes));
      publication = require_value(writer.next_publication_id());
      expect_error(writer.send(publication, topology.frame(bytes)), ErrorCode::QueueFull);
      // Even an empty receive ends the old borrow and returns its credit.
      EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
    }
    require_value(source.close());
    require_value(writer.close());
  }

  TEST(PublicEphemeralQueue, IndependentProducerReplacementRetiresUnreadDataAndPreservesABorrow)
  {
    EphemeralTopology topology;
    auto& session = topology._created._session;
    auto consumer = require_value(session.attach_task("Consumer"));
    auto source = require_value(consumer.open_ephemeral_source("Input"));
    test_support::NativeProcess child({ANGARIA_PUBLIC_EPHEMERAL_WORKER, topology.directory().string(), "producer"});
    child.expect('O');
    const auto incarnation = child.receive<std::uint64_t>();
    expect_error(session.attach_task("Producer"), ErrorCode::OwnershipBusy);
    child.proceed();
    child.expect('S');
    const PublicationId retired{{session.identity(), topology._producer, child.receive<std::uint64_t>()},
                                 child.receive<std::uint64_t>()};
    child.expect('R');
    const auto first = source.receive();
    const auto* borrowed = std::get_if<MessageView>(&first);
    ASSERT_NE(borrowed, nullptr);
    EXPECT_EQ(borrowed->_header._queueSequence, 1u);
    child.terminate();

    auto replacement = require_value(session.attach_task("Producer"));
    EXPECT_GT(replacement.claim()._incarnation, incarnation);
    // Opening the replacement endpoint retires the still-mapped old Queue.
    auto writer = require_value(replacement.open_ephemeral_writer("Feed"));
    const std::array firstBytes{std::byte{1}};
    EXPECT_TRUE(std::ranges::equal(borrowed->_payload, firstBytes));
    expect_receive_error(source.receive(), ErrorCode::QueueReset);
    require_value(source.close());

    auto fresh = require_value(consumer.open_ephemeral_source("Input"));
    expect_error(writer.publication_status(retired), ErrorCode::HistoryUnavailable);
    expect_error(writer.send(retired, topology.frame(firstBytes)), ErrorCode::HistoryUnavailable);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(fresh.receive()));
    const auto publication = require_value(writer.next_publication_id());
    EXPECT_EQ(require_value(writer.send(publication, topology.frame(firstBytes))), 1u);
    const auto live = fresh.receive();
    const auto* message = std::get_if<MessageView>(&live);
    ASSERT_NE(message, nullptr);
    EXPECT_EQ(message->_header._publication, publication);
    EXPECT_NE(publication, retired);
    require_value(fresh.close());
    require_value(writer.close());
  }

  TEST(PublicEphemeralQueue, IndependentConsumerReplacementMakesOldAcceptanceUnavailable)
  {
    EphemeralTopology topology;
    auto& session = topology._created._session;
    auto producer = require_value(session.attach_task("Producer"));
    auto writer = require_value(producer.open_ephemeral_writer("Feed"));
    test_support::NativeProcess child({ANGARIA_PUBLIC_EPHEMERAL_WORKER, topology.directory().string(), "consumer"});
    child.expect('O');
    const auto incarnation = child.receive<std::uint64_t>();
    expect_error(session.attach_task("Consumer"), ErrorCode::OwnershipBusy);
    const std::array bytes{std::byte{1}};
    const auto first = require_value(writer.next_publication_id());
    EXPECT_EQ(require_value(writer.send(first, topology.frame(bytes))), 1u);
    const auto retired = require_value(writer.next_publication_id());
    EXPECT_EQ(require_value(writer.send(retired, topology.frame(bytes))), 2u);
    child.proceed();
    child.expect('R');
    child.terminate();

    auto replacement = require_value(session.attach_task("Consumer"));
    EXPECT_GT(replacement.claim()._incarnation, incarnation);
    auto fresh = require_value(replacement.open_ephemeral_source("Input"));
    expect_error(writer.send(retired, topology.frame(bytes)), ErrorCode::QueueReset);
    expect_error(writer.publication_status(retired), ErrorCode::HistoryUnavailable);
    require_value(writer.close());

    auto current = require_value(producer.open_ephemeral_writer("Feed"));
    expect_error(current.publication_status(retired), ErrorCode::HistoryUnavailable);
    EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(fresh.receive()));
    const auto next = require_value(current.next_publication_id());
    ASSERT_NE(next, retired);
    EXPECT_EQ(require_value(current.send(next, topology.frame(bytes))), 1u);
    const auto received = fresh.receive();
    const auto* message = std::get_if<MessageView>(&received);
    ASSERT_NE(message, nullptr);
    EXPECT_EQ(message->_header._publication, next);
    require_value(fresh.close());
    require_value(current.close());
  }
}
