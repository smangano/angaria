// These private endpoints exercise the new fixed-topology transport. Their
// catalog has real schema definitions, but no public Session is constructed.
#include "recorded_queue_fixture.h"
#include "native_file.h"
#include "native_process.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <optional>
#include <span>
#include <stop_token>
#include <thread>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef ANGARIA_RECORDED_QUEUE_WORKER
#error ANGARIA_RECORDED_QUEUE_WORKER must name the independent recorded Queue worker
#endif

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace mapped = angaria::detail::mapped;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;
  using support::require_recorded_send;

  constexpr std::uint64_t credit_offset = 256;

  std::vector<std::byte> file_bytes(const std::filesystem::path& path)
  {
    auto file = require_value(mapped::NativeFile::open_existing(path, mapped::FileAccess::ReadOnly));
    std::vector<std::byte> bytes(static_cast<std::size_t>(require_value(file.size())));
    require_value(file.read_exact(0, bytes));
    return bytes;
  }

  std::uint64_t control_word(const std::filesystem::path& path, std::uint64_t offset)
  {
    auto file = require_value(mapped::NativeFile::open_existing(path, mapped::FileAccess::ReadOnly));
    auto region = require_value(file.map_read_only(offset, 8));
    return require_value(mapped::AtomicReadWord::bind(require_value(region.bytes()), 0)).load_acquire();
  }

  void expect_send_error(const recorded::RecordedSendResult& result, ErrorCode code)
  {
    const auto* error = std::get_if<Error>(&result);
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->_code, code);
  }

  class ErrorAtBoundary final : public recorded::RecordedQueueObserver
  {
  public:
    explicit ErrorAtBoundary(recorded::ProducerLogCheckpoint point) : _point(point)
    {
    }

    explicit ErrorAtBoundary(recorded::RecordedQueueCheckpoint point) : _point(point)
    {
    }

    OperationResult checkpoint(recorded::ProducerLogCheckpoint point) override
    {
      return interrupt(point);
    }

    OperationResult checkpoint(recorded::RecordedQueueCheckpoint point) override
    {
      return interrupt(point);
    }

    bool fired() const noexcept
    {
      return _fired;
    }

  private:
    template <typename Point>
    OperationResult interrupt(Point point)
    {
      const auto* selected = std::get_if<Point>(&_point);
      if (!_fired && selected && *selected == point)
      {
        _fired = true;
        return Error{ErrorCode::IoError, "Injected recorded Queue interruption", "recorded_queue.test"};
      }
      return std::monostate{};
    }

    std::variant<recorded::ProducerLogCheckpoint, recorded::RecordedQueueCheckpoint> _point;
    bool _fired{};
  };

  class StopReceiveAt final : public recorded::RecordedQueueObserver
  {
  public:
    StopReceiveAt(recorded::RecordedQueueCheckpoint point, std::stop_source& stop) : _point(point), _stop(stop)
    {
    }

    OperationResult checkpoint(recorded::RecordedQueueCheckpoint point) override
    {
      if (point == _point)
      {
        _stop.request_stop();
      }
      return std::monostate{};
    }

  private:
    recorded::RecordedQueueCheckpoint _point;
    std::stop_source& _stop;
  };

  class RecordedQueueTest : public testing::Test
  {
  protected:
    void create()
    {
      require_value(recorded::create_recorded_queue(_options));
    }

    recorded::RecordedProducer producer()
    {
      return require_value(recorded::RecordedProducer::open(_options));
    }

    recorded::RecordedConsumer consumer()
    {
      return require_value(recorded::RecordedConsumer::open(_options));
    }

    MessageView outgoing(std::span<const std::byte> bytes)
    {
      return support::recorded_queue_message(_options, bytes);
    }

    std::uint64_t received_value(const MessageView& message)
    {
      return std::get<std::uint64_t>(require_value(_codec.decode(message._payload)).at(0));
    }

    support::ProducerLogDirectory _directory;
    recorded::RecordedQueueOptions _options{support::recorded_queue_options(_directory.path())};
    BinaryPayloadCodec _codec{support::recorded_queue_codec(_options)};
  };

  static_assert(!std::is_copy_constructible_v<recorded::RecordedProducer>);
  static_assert(!std::is_copy_constructible_v<recorded::RecordedConsumer>);
  static_assert(std::is_nothrow_move_constructible_v<recorded::RecordedProducer>);
  static_assert(std::is_nothrow_move_constructible_v<recorded::RecordedConsumer>);
}

TEST_F(RecordedQueueTest, OrderedRoundTripsKeepQueueSequenceAcrossSmallRingWraps)
{
  create();
  auto sender = producer();
  auto receiver = consumer();
  EXPECT_FALSE(require_value(receiver.try_receive()));
  for (std::uint64_t value = 1; value <= 12; ++value)
  {
    const auto bytes = support::recorded_queue_payload(_codec, value);
    const auto id = require_value(sender.next_publication_id());
    const auto accepted = require_recorded_send(sender.try_send(id, outgoing(bytes)));
    EXPECT_EQ(accepted._queueSequence, value);
    const auto message = require_value(receiver.try_receive());
    ASSERT_TRUE(message);
    EXPECT_EQ(received_value(*message), value);
    EXPECT_EQ(message->_header._publication, id);
    EXPECT_EQ(message->_header._queue, _options._queue);
    EXPECT_EQ(message->_header._queueSequence, value);
    EXPECT_EQ(message->_header._consumer, require_value(receiver.claim()));
    EXPECT_TRUE(message->_header._enqueuedAt);
    EXPECT_TRUE(message->_header._dequeuedAt);
    EXPECT_EQ(message->_header._flags, 0xa55a33ccu);
    EXPECT_FALSE(require_value(receiver.try_receive()));
  }
  EXPECT_EQ(control_word(_options._connectionPath, credit_offset), 12u);
}

TEST_F(RecordedQueueTest, FullCreditPreservesTheUnacceptedIdAndStillResolvesAcceptedRetries)
{
  create();
  auto sender = producer();
  auto receiver = consumer();
  const auto bytes = support::recorded_queue_payload(_codec, 7);
  const auto message = outgoing(bytes);
  const auto firstId = require_value(sender.next_publication_id());
  const auto first = require_recorded_send(sender.try_send(firstId, message));
  const auto secondId = require_value(sender.next_publication_id());
  require_recorded_send(sender.try_send(secondId, message));
  const auto waitingId = require_value(sender.next_publication_id());
  const auto logBefore = file_bytes(_options._producerPaths._log);
  const auto queueBefore = file_bytes(_options._connectionPath);
  EXPECT_TRUE(std::holds_alternative<recorded::QueueCreditFull>(sender.try_send(waitingId, message)));
  EXPECT_FALSE(require_value(sender.lookup(waitingId)));
  EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
  EXPECT_EQ(file_bytes(_options._connectionPath), queueBefore);

  // Acceptance lookup precedes fresh credit admission. Retrying an accepted
  // ID never consumes a second slot, even while the logical Queue is full.
  const auto duplicate = require_recorded_send(sender.try_send(firstId, message));
  EXPECT_TRUE(duplicate._duplicate);
  EXPECT_EQ(duplicate._reference, first._reference);
  // Resolving sequence one must preserve the latest accepted sequence.
  EXPECT_TRUE(std::holds_alternative<recorded::QueueCreditFull>(sender.try_send(waitingId, message)));
  const auto changed = support::recorded_queue_payload(_codec, 8);
  expect_send_error(sender.try_send(firstId, outgoing(changed)), ErrorCode::Conflict);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
  EXPECT_EQ(file_bytes(_options._connectionPath), queueBefore);

  ASSERT_TRUE(require_value(receiver.try_receive()));
  const auto accepted = require_recorded_send(sender.try_send(waitingId, message));
  EXPECT_EQ(accepted._queueSequence, 3u);
  const auto second = require_value(receiver.try_receive());
  ASSERT_TRUE(second);
  EXPECT_EQ(second->_header._publication, secondId);
  const auto third = require_value(receiver.try_receive());
  ASSERT_TRUE(third);
  EXPECT_EQ(third->_header._publication, waitingId);
  EXPECT_FALSE(require_value(receiver.try_receive()));
}

TEST_F(RecordedQueueTest, RetiredPublicationIsRejectedInsteadOfWaitingForQueueCredit)
{
  create();
  auto sender = producer();
  auto receiver = consumer();
  const auto bytes = support::recorded_queue_payload(_codec, 7);
  const auto message = outgoing(bytes);
  const auto retiredId = require_value(sender.next_publication_id());
  // Accepting a later ID retires this skipped ID. Additional ring credit
  // cannot make it eligible for a first acceptance again.
  const auto firstId = require_value(sender.next_publication_id());
  const auto first = require_recorded_send(sender.try_send(firstId, message));
  const auto secondId = require_value(sender.next_publication_id());
  require_recorded_send(sender.try_send(secondId, message));
  const auto waitingId = require_value(sender.next_publication_id());
  const auto logBefore = file_bytes(_options._producerPaths._log);
  const auto ownerBefore = file_bytes(_options._producerPaths._owner);
  const auto queueBefore = file_bytes(_options._connectionPath);
  expect_send_error(sender.try_send(retiredId, message), ErrorCode::InvalidArgument);
  EXPECT_FALSE(require_value(sender.lookup(retiredId)));
  EXPECT_TRUE(std::holds_alternative<recorded::QueueCreditFull>(sender.try_send(waitingId, message)));
  const auto duplicate = require_recorded_send(sender.try_send(firstId, message));
  EXPECT_TRUE(duplicate._duplicate);
  EXPECT_EQ(duplicate._reference, first._reference);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
  EXPECT_EQ(file_bytes(_options._producerPaths._owner), ownerBefore);
  EXPECT_EQ(file_bytes(_options._connectionPath), queueBefore);

  ASSERT_TRUE(require_value(receiver.try_receive()));
  const auto queueWithCredit = file_bytes(_options._connectionPath);
  expect_send_error(sender.try_send(retiredId, message), ErrorCode::InvalidArgument);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
  EXPECT_EQ(file_bytes(_options._producerPaths._owner), ownerBefore);
  EXPECT_EQ(file_bytes(_options._connectionPath), queueWithCredit);
  const auto accepted = require_recorded_send(sender.try_send(waitingId, message));
  EXPECT_FALSE(accepted._duplicate);
  EXPECT_EQ(accepted._queueSequence, 3u);
  const auto second = require_value(receiver.try_receive());
  ASSERT_TRUE(second);
  EXPECT_EQ(second->_header._publication, secondId);
  const auto third = require_value(receiver.try_receive());
  ASSERT_TRUE(third);
  EXPECT_EQ(third->_header._publication, waitingId);
  EXPECT_FALSE(require_value(receiver.try_receive()));
}

TEST_F(RecordedQueueTest, PreviousClaimUnacceptedPublicationIsRejectedEvenWhenQueueIsFull)
{
  create();
  auto receiver = consumer();
  const auto bytes = support::recorded_queue_payload(_codec, 7);
  const auto message = outgoing(bytes);
  PublicationId firstId;
  PublicationId abandonedId;
  recorded::ProducerAppendResult first;
  {
    auto original = producer();
    firstId = require_value(original.next_publication_id());
    first = require_recorded_send(original.try_send(firstId, message));
    abandonedId = require_value(original.next_publication_id());
  }
  // A replacement claim can resolve the old claim's accepted IDs, but cannot
  // accept an ID that the old claim merely issued before it closed.
  auto sender = producer();
  const auto secondId = require_value(sender.next_publication_id());
  ASSERT_NE(secondId._producer._incarnation, abandonedId._producer._incarnation);
  require_recorded_send(sender.try_send(secondId, message));
  const auto waitingId = require_value(sender.next_publication_id());
  const auto logBefore = file_bytes(_options._producerPaths._log);
  const auto ownerBefore = file_bytes(_options._producerPaths._owner);
  const auto queueBefore = file_bytes(_options._connectionPath);
  expect_send_error(sender.try_send(abandonedId, message), ErrorCode::InvalidArgument);
  EXPECT_FALSE(require_value(sender.lookup(abandonedId)));
  EXPECT_TRUE(std::holds_alternative<recorded::QueueCreditFull>(sender.try_send(waitingId, message)));
  const auto duplicate = require_recorded_send(sender.try_send(firstId, message));
  EXPECT_TRUE(duplicate._duplicate);
  EXPECT_EQ(duplicate._reference, first._reference);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
  EXPECT_EQ(file_bytes(_options._producerPaths._owner), ownerBefore);
  EXPECT_EQ(file_bytes(_options._connectionPath), queueBefore);

  ASSERT_TRUE(require_value(receiver.try_receive()));
  const auto queueWithCredit = file_bytes(_options._connectionPath);
  expect_send_error(sender.try_send(abandonedId, message), ErrorCode::InvalidArgument);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
  EXPECT_EQ(file_bytes(_options._producerPaths._owner), ownerBefore);
  EXPECT_EQ(file_bytes(_options._connectionPath), queueWithCredit);
  const auto accepted = require_recorded_send(sender.try_send(waitingId, message));
  EXPECT_FALSE(accepted._duplicate);
  EXPECT_EQ(accepted._queueSequence, 3u);
  const auto second = require_value(receiver.try_receive());
  ASSERT_TRUE(second);
  EXPECT_EQ(second->_header._publication, secondId);
  const auto third = require_value(receiver.try_receive());
  ASSERT_TRUE(third);
  EXPECT_EQ(third->_header._publication, waitingId);
  EXPECT_FALSE(require_value(receiver.try_receive()));
}

TEST_F(RecordedQueueTest, EmptyPollsDoNotChangeTheLogOrConnection)
{
  create();
  auto receiver = consumer();
  const auto logBefore = file_bytes(_options._producerPaths._log);
  const auto queueBefore = file_bytes(_options._connectionPath);
  for (unsigned poll = 0; poll != 64; ++poll)
  {
    EXPECT_FALSE(require_value(receiver.try_receive()));
  }
  EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
  EXPECT_EQ(file_bytes(_options._connectionPath), queueBefore);
  EXPECT_EQ(control_word(_options._connectionPath, credit_offset), 0u);
}

TEST_F(RecordedQueueTest, ExactSchemaAndBinaryPayloadAdmissionRejectBeforeAnyAcceptance)
{
  create();
  auto sender = producer();
  const auto bytes = support::recorded_queue_payload(_codec, 17);
  const auto id = require_value(sender.next_publication_id());
  const auto logBefore = file_bytes(_options._producerPaths._log);
  const auto queueBefore = file_bytes(_options._connectionPath);
  for (unsigned invalid = 0; invalid != 4; ++invalid)
  {
    SCOPED_TRACE(invalid);
    auto message = outgoing(bytes);
    switch (invalid)
    {
    case 0:
      ++message._header._schema._version;
      break;
    case 1:
      message._header._format = PayloadFormat::Text;
      break;
    case 2:
      --message._header._payloadBytes;
      break;
    default:
      message._payload = message._payload.first(7);
      message._header._payloadBytes = 7;
      break;
    }
    EXPECT_TRUE(std::holds_alternative<Error>(sender.try_send(id, message)));
    EXPECT_FALSE(require_value(sender.lookup(id)));
    EXPECT_EQ(file_bytes(_options._producerPaths._log), logBefore);
    EXPECT_EQ(file_bytes(_options._connectionPath), queueBefore);
  }
  // Rejection does not consume the publication identity; corrected input may
  // still use it for its first acceptance.
  EXPECT_FALSE(require_recorded_send(sender.try_send(id, outgoing(bytes)))._duplicate);
}

TEST_F(RecordedQueueTest, LogExhaustionDoesNotHidePreviouslyAcceptedOutcomes)
{
  _options._log._header._publicationCapacity = 2;
  create();
  auto sender = producer();
  auto receiver = consumer();
  const auto bytes = support::recorded_queue_payload(_codec, 99);
  const auto firstId = require_value(sender.next_publication_id());
  const auto first = require_recorded_send(sender.try_send(firstId, outgoing(bytes)));
  ASSERT_TRUE(require_value(receiver.try_receive()));
  require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(bytes)));
  ASSERT_TRUE(require_value(receiver.try_receive()));
  const auto before = file_bytes(_options._producerPaths._log);
  const auto thirdId = require_value(sender.next_publication_id());
  expect_send_error(sender.try_send(thirdId, outgoing(bytes)), ErrorCode::LogFull);
  EXPECT_FALSE(require_value(sender.lookup(thirdId)));
  const auto retried = require_recorded_send(sender.try_send(firstId, outgoing(bytes)));
  EXPECT_TRUE(retried._duplicate);
  EXPECT_EQ(retried._reference, first._reference);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), before);
}

TEST_F(RecordedQueueTest, OwningCopiesRetainTheExactHeaderAndCodecAfterWrapAndEndpointDestruction)
{
  create();
  Message copied;
  MessageHeader originalHeader;
  {
    auto sender = producer();
    auto receiver = consumer();
    const auto bytes = support::recorded_queue_payload(_codec, 123456789);
    const auto id = require_value(sender.next_publication_id());
    require_recorded_send(sender.try_send(id, outgoing(bytes)));
    const auto message = require_value(receiver.try_receive());
    ASSERT_TRUE(message);
    originalHeader = message->_header;
    copied = require_value(message->copy_message(8));
    EXPECT_EQ(copied._header, originalHeader);
    EXPECT_EQ(copied.schema_session(), _options._log._header._session);
    EXPECT_EQ(std::get<std::uint64_t>(require_value(copied.decode(_codec)).at(0)), 123456789u);
    for (std::uint64_t value = 0; value != 8; ++value)
    {
      const auto nextBytes = support::recorded_queue_payload(_codec, value);
      require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(nextBytes)));
      ASSERT_TRUE(require_value(receiver.try_receive()));
    }
  }
  EXPECT_EQ(copied._header, originalHeader);
  EXPECT_EQ(copied.view()._header, originalHeader);
  EXPECT_EQ(std::get<std::uint64_t>(require_value(copied.decode(_codec)).at(0)), 123456789u);
  EXPECT_EQ(require_value(copied.view().copy_message(8))._header, originalHeader);
}

TEST_F(RecordedQueueTest, ReplacingAConsumerReplaysCreditedHistoryWithoutReturningCreditTwice)
{
  create();
  auto sender = producer();
  const auto bytes = support::recorded_queue_payload(_codec, 5);
  require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(bytes)));
  require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(bytes)));
  TaskClaim priorClaim;
  {
    auto original = consumer();
    priorClaim = require_value(original.claim());
    ASSERT_TRUE(require_value(original.try_receive()));
    ASSERT_TRUE(require_value(original.try_receive()));
  }
  EXPECT_EQ(control_word(_options._connectionPath, credit_offset), 2u);
  // Freed ring slots may now contain newer descriptors. A replacement starts
  // at Queue sequence 1 and recovers older deliveries from the immutable log.
  require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(bytes)));
  require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(bytes)));
  auto replacement = consumer();
  const auto current = require_value(replacement.claim());
  EXPECT_GT(current._incarnation, priorClaim._incarnation);
  for (std::uint64_t sequence = 1; sequence <= 4; ++sequence)
  {
    const auto message = require_value(replacement.try_receive());
    ASSERT_TRUE(message);
    EXPECT_EQ(message->_header._queueSequence, sequence);
    EXPECT_EQ(message->_header._consumer, current);
    EXPECT_EQ(control_word(_options._connectionPath, credit_offset), std::max<std::uint64_t>(2, sequence));
  }
  EXPECT_FALSE(require_value(replacement.try_receive()));
}

TEST_F(RecordedQueueTest, MismatchedFrozenContextRejectsBeforeAnyOwnershipOrDataWrite)
{
  create();
  const auto data = file_bytes(_options._producerPaths._log);
  const auto owner = file_bytes(_options._producerPaths._owner);
  const auto connection = file_bytes(_options._connectionPath);
  for (unsigned mismatch = 0; mismatch != 6; ++mismatch)
  {
    SCOPED_TRACE(mismatch);
    auto options = _options;
    switch (mismatch)
    {
    case 0:
      ++options._generation;
      break;
    case 1:
      test_support::edit_recorded_catalog(options)._queues.front()._descriptor._producer = options._consumer;
      break;
    case 2:
      --options._log._header._catalogRevision;
      break;
    case 3:
      ++options._schemaReference;
      break;
    case 4:
      test_support::edit_recorded_catalog(options)._sources.front()._state = EntityState::Draft;
      break;
    default:
      options._log._queues.push_back(QueueId{5});
      break;
    }
    EXPECT_TRUE(std::holds_alternative<Error>(recorded::RecordedProducer::open(options)));
    EXPECT_TRUE(std::holds_alternative<Error>(recorded::RecordedConsumer::open(options)));
    EXPECT_EQ(file_bytes(_options._producerPaths._log), data);
    EXPECT_EQ(file_bytes(_options._producerPaths._owner), owner);
    EXPECT_EQ(file_bytes(_options._connectionPath), connection);
  }
}

TEST_F(RecordedQueueTest, DuplicateProducerAndConsumerClaimsAreBusyAcrossIndependentOpens)
{
  create();
  auto sender = producer();
  {
    auto receiver = consumer();
    expect_error(recorded::RecordedProducer::open(_options), ErrorCode::OwnershipBusy);
    expect_error(recorded::RecordedConsumer::open(_options), ErrorCode::OwnershipBusy);
  }
  support::NativeProcess worker({ANGARIA_RECORDED_QUEUE_WORKER, _directory.path().string(), "hold-consumer"});
  worker.expect('O');
  EXPECT_NE(worker.receive<std::uint64_t>(), 0u);
  expect_error(recorded::RecordedConsumer::open(_options), ErrorCode::OwnershipBusy);
  worker.proceed();
  worker.wait_success();
  auto replacement = consumer();
  EXPECT_NE(require_value(replacement.claim())._incarnation, 0u);
}

TEST_F(RecordedQueueTest, ForeignThreadCallsRejectBeforePublicationOrCreditChanges)
{
  create();
  auto sender = producer();
  auto receiver = consumer();
  const auto bytes = support::recorded_queue_payload(_codec, 1);
  const auto id = require_value(sender.next_publication_id());
  const auto data = file_bytes(_options._producerPaths._log);
  const auto connection = file_bytes(_options._connectionPath);
  bool wrongProducerClaim{};
  bool wrongPublication{};
  bool wrongSend{};
  bool wrongLookup{};
  bool wrongConsumerClaim{};
  bool wrongReceive{};
  std::thread foreign([&]
  {
    wrongProducerClaim = support::has_error(sender.claim(), ErrorCode::WrongOwner);
    wrongPublication = support::has_error(sender.next_publication_id(), ErrorCode::WrongOwner);
    const auto sent = sender.try_send(id, outgoing(bytes));
    const auto* error = std::get_if<Error>(&sent);
    wrongSend = error && error->_code == ErrorCode::WrongOwner;
    wrongLookup = support::has_error(sender.lookup(id), ErrorCode::WrongOwner);
    wrongConsumerClaim = support::has_error(receiver.claim(), ErrorCode::WrongOwner);
    wrongReceive = support::has_error(receiver.try_receive(), ErrorCode::WrongOwner);
  });
  foreign.join();
  EXPECT_TRUE(wrongProducerClaim);
  EXPECT_TRUE(wrongPublication);
  EXPECT_TRUE(wrongSend);
  EXPECT_TRUE(wrongLookup);
  EXPECT_TRUE(wrongConsumerClaim);
  EXPECT_TRUE(wrongReceive);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), data);
  EXPECT_EQ(file_bytes(_options._connectionPath), connection);
  require_recorded_send(sender.try_send(id, outgoing(bytes)));
  ASSERT_TRUE(require_value(receiver.try_receive()));
}

TEST_F(RecordedQueueTest, InheritedForkHandlesRejectWithoutReleasingParentClaims)
{
  create();
  auto sender = producer();
  auto receiver = consumer();
  const auto child = ::fork();
  ASSERT_GE(child, 0);
  if (child == 0)
  {
    ::alarm(3);
    const bool producerRejected = support::has_error(sender.next_publication_id(), ErrorCode::WrongOwner);
    const bool consumerRejected = support::has_error(receiver.try_receive(), ErrorCode::WrongOwner);
    sender = recorded::RecordedProducer{};
    receiver = recorded::RecordedConsumer{};
    ::_exit((producerRejected ? 1 : 0) | (consumerRejected ? 2 : 0));
  }
  const auto status = support::wait_for_exit(child, "Cannot reap recorded Queue child", "Recorded Queue fork deadline");
  EXPECT_EQ(support::exit_code(status), 3);
  expect_error(recorded::RecordedProducer::open(_options), ErrorCode::OwnershipBusy);
  expect_error(recorded::RecordedConsumer::open(_options), ErrorCode::OwnershipBusy);
  const auto bytes = support::recorded_queue_payload(_codec, 42);
  require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(bytes)));
  ASSERT_TRUE(require_value(receiver.try_receive()));
}

TEST_F(RecordedQueueTest, IndependentExecConsumerReceivesTheActualMappedMessage)
{
  create();
  support::NativeProcess worker({ANGARIA_RECORDED_QUEUE_WORKER, _directory.path().string(), "consume"});
  worker.expect('O');
  EXPECT_NE(worker.receive<std::uint64_t>(), 0u);
  auto sender = producer();
  const auto bytes = support::recorded_queue_payload(_codec, 8675309);
  require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), outgoing(bytes)));
  worker.proceed();
  worker.expect('A');
  EXPECT_EQ(worker.receive<std::uint64_t>(), 8675309u);
  EXPECT_EQ(worker.receive<std::uint64_t>(), 1u);
  worker.wait_success();
  EXPECT_EQ(control_word(_options._connectionPath, credit_offset), 1u);
}

TEST_F(RecordedQueueTest, AConsumerFindsCommittedDataBeforeTheLiveProducerPublishesItsHint)
{
  // A descriptor is an acceleration hint. Every checkpoint has already passed
  // the log commit, so a paused writer cannot hide acceptance from its consumer.
  for (const char* mode : {"commit", "stamp", "published"})
  {
    SCOPED_TRACE(mode);
    support::ProducerLogDirectory directory;
    const auto options = support::recorded_queue_options(directory.path());
    require_value(recorded::create_recorded_queue(options));
    auto receiver = require_value(recorded::RecordedConsumer::open(options));
    support::NativeProcess worker({ANGARIA_RECORDED_QUEUE_WORKER, directory.path().string(), mode});
    worker.expect('O');
    const auto incarnation = worker.receive<std::uint64_t>();
    worker.expect('R');
    const auto first = require_value(receiver.try_receive());
    ASSERT_TRUE(first);
    EXPECT_EQ(received_value(*first), 42u);
    EXPECT_EQ(first->_header._publication._producer._incarnation, incarnation);
    EXPECT_EQ(first->_header._queueSequence, 1u);
    EXPECT_EQ(control_word(options._connectionPath, credit_offset), 1u);
    // Returning credit before a late descriptor arrives must neither redeliver
    // that old hint nor prevent the same live producer's next message.
    worker.proceed();
    worker.expect('A');
    EXPECT_EQ(worker.receive<std::uint64_t>(), 1u);
    EXPECT_FALSE(require_value(receiver.try_receive()));
    worker.proceed();
    worker.expect('A');
    EXPECT_EQ(worker.receive<std::uint64_t>(), 2u);
    const auto second = require_value(receiver.try_receive());
    ASSERT_TRUE(second);
    EXPECT_EQ(received_value(*second), 84u);
    EXPECT_EQ(second->_header._queueSequence, 2u);
    EXPECT_EQ(control_word(options._connectionPath, credit_offset), 2u);
    EXPECT_FALSE(require_value(receiver.try_receive()));
    worker.wait_success();
  }
}

TEST_F(RecordedQueueTest, ACopiedConnectionCannotCreateAnIndependentCreditAndConsumerHistory)
{
  create();
  auto copied = _options;
  copied._connectionPath = _directory.path() / "copied.connection";
  std::filesystem::copy_file(_options._connectionPath, copied._connectionPath);
  std::filesystem::copy_file(std::filesystem::path{_options._connectionPath.string() + ".progress"},
                             std::filesystem::path{copied._connectionPath.string() + ".progress"});
  const auto data = file_bytes(_options._producerPaths._log);
  const auto owner = file_bytes(_options._producerPaths._owner);
  const auto connection = file_bytes(_options._connectionPath);
  const auto alias = file_bytes(copied._connectionPath);
  const auto source = file_bytes(std::filesystem::path{_options._connectionPath.string() + ".progress"});
  const auto copiedSource = file_bytes(std::filesystem::path{copied._connectionPath.string() + ".progress"});
  // These native resources are bound to their physical files. Copying an
  // individual connection cannot fork its credit or ownership control plane.
  expect_error(recorded::RecordedProducer::open(copied), ErrorCode::ConfigurationMismatch);
  expect_error(recorded::RecordedConsumer::open(copied), ErrorCode::ConfigurationMismatch);
  EXPECT_EQ(file_bytes(_options._producerPaths._log), data);
  EXPECT_EQ(file_bytes(_options._producerPaths._owner), owner);
  EXPECT_EQ(file_bytes(_options._connectionPath), connection);
  EXPECT_EQ(file_bytes(copied._connectionPath), alias);
  EXPECT_EQ(file_bytes(std::filesystem::path{_options._connectionPath.string() + ".progress"}), source);
  EXPECT_EQ(file_bytes(std::filesystem::path{copied._connectionPath.string() + ".progress"}), copiedSource);
}

TEST_F(RecordedQueueTest, AnUncertainCommittedSendResolvesAndTheSameProducerContinues)
{
  create();
  ErrorAtBoundary interruption{recorded::ProducerLogCheckpoint::AfterCommit};
  auto sender = require_value(recorded::RecordedProducer::open(_options, &interruption));
  auto receiver = consumer();
  const auto bytes = support::recorded_queue_payload(_codec, 42);
  const auto firstId = require_value(sender.next_publication_id());
  expect_send_error(sender.try_send(firstId, outgoing(bytes)), ErrorCode::OutcomeUnknown);
  ASSERT_TRUE(interruption.fired());
  const auto outcome = require_value(sender.lookup(firstId));
  ASSERT_TRUE(outcome);
  EXPECT_EQ(outcome->_queueSequence, 1u);
  const auto first = require_value(receiver.try_receive());
  ASSERT_TRUE(first);
  EXPECT_EQ(first->_header._publication, firstId);
  EXPECT_EQ(first->_header._queueSequence, 1u);
  EXPECT_EQ(control_word(_options._connectionPath, credit_offset), 1u);

  // The endpoint must reconcile accepted progress even when append's normal
  // return was interrupted. Otherwise this next credit check uses stale state.
  const auto secondId = require_value(sender.next_publication_id());
  const auto second = require_recorded_send(sender.try_send(secondId, outgoing(bytes)));
  EXPECT_EQ(second._queueSequence, 2u);
  const auto message = require_value(receiver.try_receive());
  ASSERT_TRUE(message);
  EXPECT_EQ(message->_header._publication, secondId);
  EXPECT_EQ(message->_header._queueSequence, 2u);
  EXPECT_FALSE(require_value(receiver.try_receive()));
}

TEST_F(RecordedQueueTest, InterruptedDeliveryClosesTheHandleAndReplacementNeverReturnsCreditTwice)
{
  for (const auto point : {recorded::RecordedQueueCheckpoint::DeliveryBeforeCredit,
                           recorded::RecordedQueueCheckpoint::DeliveryAfterCredit})
  {
    SCOPED_TRACE(static_cast<int>(point));
    support::ProducerLogDirectory directory;
    const auto options = support::recorded_queue_options(directory.path());
    require_value(recorded::create_recorded_queue(options));
    auto sender = require_value(recorded::RecordedProducer::open(options));
    const auto bytes = support::recorded_queue_payload(_codec, 42);
    const auto message = support::recorded_queue_message(options, bytes);
    const auto firstId = require_value(sender.next_publication_id());
    require_recorded_send(sender.try_send(firstId, message));
    require_recorded_send(sender.try_send(require_value(sender.next_publication_id()), message));
    const auto waiting = require_value(sender.next_publication_id());
    EXPECT_TRUE(std::holds_alternative<recorded::QueueCreditFull>(sender.try_send(waiting, message)));
    const auto data = file_bytes(options._producerPaths._log);
    ErrorAtBoundary interruption{point};
    auto original = require_value(recorded::RecordedConsumer::open(options, &interruption));
    const auto priorClaim = require_value(original.claim());
    expect_error(original.try_receive(), ErrorCode::IoError);
    ASSERT_TRUE(interruption.fired());
    const std::uint64_t returned = point == recorded::RecordedQueueCheckpoint::DeliveryAfterCredit ? 1 : 0;
    EXPECT_EQ(control_word(options._connectionPath, credit_offset), returned);
    expect_error(original.try_receive(), ErrorCode::IoError);
    expect_error(original.claim(), ErrorCode::IoError);
    EXPECT_EQ(control_word(options._connectionPath, credit_offset), returned);
    EXPECT_EQ(file_bytes(options._producerPaths._log), data);
    original = recorded::RecordedConsumer{};

    // Unacknowledged credit is transport capacity, not a processing receipt.
    // A replacement deliberately replays from sequence 1 in either outcome.
    auto replacement = require_value(recorded::RecordedConsumer::open(options));
    EXPECT_GT(require_value(replacement.claim())._incarnation, priorClaim._incarnation);
    const auto first = require_value(replacement.try_receive());
    ASSERT_TRUE(first);
    EXPECT_EQ(first->_header._publication, firstId);
    EXPECT_EQ(first->_header._queueSequence, 1u);
    EXPECT_EQ(control_word(options._connectionPath, credit_offset), 1u);
    EXPECT_EQ(require_recorded_send(sender.try_send(waiting, message))._queueSequence, 3u);
    for (std::uint64_t sequence = 2; sequence <= 3; ++sequence)
    {
      const auto next = require_value(replacement.try_receive());
      ASSERT_TRUE(next);
      EXPECT_EQ(next->_header._queueSequence, sequence);
      EXPECT_EQ(control_word(options._connectionPath, credit_offset), sequence);
    }
    EXPECT_FALSE(require_value(replacement.try_receive()));
  }
}

TEST_F(RecordedQueueTest, StopAndDeadlineCheckPrecedesFreshCreditAndPinMutation)
{
  using Clock = std::chrono::steady_clock;
  for (const bool acknowledged : {false, true})
  {
    for (const auto point : {recorded::RecordedQueueCheckpoint::ReceiveBeforeMutation,
                             recorded::RecordedQueueCheckpoint::DeliveryAfterCredit})
    {
      SCOPED_TRACE(::testing::Message{} << "acknowledged=" << acknowledged << " checkpoint=" << static_cast<int>(point));
      support::ProducerLogDirectory directory;
      auto options = support::recorded_queue_options(directory.path());
      options._acknowledged = acknowledged;
      require_value(recorded::create_recorded_queue(options));
      auto sender = require_value(recorded::RecordedProducer::open(options));
      const auto bytes = support::recorded_queue_payload(_codec, 42);
      const auto id = require_value(sender.next_publication_id());
      require_recorded_send(sender.try_send(id, support::recorded_queue_message(options, bytes)));

      // The private observer injects stop on either side of the transport
      // mutation. Credit and the returned publication show which side won.
      std::stop_source stop;
      StopReceiveAt observer{point, stop};
      const recorded::RecordedSourceOptions binding{{options}, SelectionPolicy::Strict, {}};
      auto receiver = require_value(recorded::RecordedSource::open(binding, &observer));
      const std::stop_token token = stop.get_token();
      const recorded::ReceiveControl live{Clock::time_point::max(), token};
      auto probed = receiver.probe(&live);
      ASSERT_TRUE(token.stop_requested());
      if (point == recorded::RecordedQueueCheckpoint::ReceiveBeforeMutation)
      {
        expect_error(probed, ErrorCode::Cancelled);
        EXPECT_EQ(control_word(options._connectionPath, credit_offset), 0u);
        EXPECT_EQ(require_value(receiver.progress())._source._pinSequence, 0u);
        const std::stop_token unstopped;
        const recorded::ReceiveControl expired{Clock::now(), unstopped};
        EXPECT_EQ(std::get<recorded::ReceiveProbeState>(require_value(receiver.probe(&expired))),
                  recorded::ReceiveProbeState::TimedOut);
        EXPECT_EQ(control_word(options._connectionPath, credit_offset), 0u);
        EXPECT_EQ(require_value(receiver.progress())._source._pinSequence, 0u);
        probed = receiver.probe(nullptr);
      }
      const auto received = std::get<recorded::RecordedReceive>(require_value(std::move(probed)));
      EXPECT_EQ(control_word(options._connectionPath, credit_offset), 1u);
      if (acknowledged)
      {
        const auto& delivery = std::get<Delivery>(received);
        EXPECT_EQ(delivery._message._header._publication, id);
        require_value(receiver.acknowledge(delivery._token));
      }
      else
      {
        EXPECT_EQ(std::get<MessageView>(received)._header._publication, id);
      }
    }
  }
}

namespace
{
  // These fixtures exercise one real Source owner over several connections.
  // A shared producer deliberately interleaves Queue records in one log.
  recorded::RecordedSourceOptions shared_source_options(const std::filesystem::path& directory,
      SelectionPolicy selection, bool acknowledged, std::span<const std::uint8_t> priorities,
      std::uint64_t capacity = 16, std::uint64_t publications = 512)
  {
    auto base = support::recorded_queue_options(directory, capacity, publications);
    auto& catalog = test_support::edit_recorded_catalog(base);
    catalog._sources.front()._descriptor._selection = selection;
    catalog._sources.front()._descriptor._acknowledgment = acknowledged ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
    catalog._sources.front()._members.clear();
    const auto queue = catalog._queues.front();
    catalog._queues.clear();
    base._log._queues.clear();
    for (std::size_t index = 0; index != priorities.size(); ++index)
    {
      const auto id = QueueId{static_cast<std::uint16_t>(4 + index)};
      auto member = queue;
      member._id = id;
      member._descriptor._name += std::to_string(index);
      member._descriptor._priority = priorities[index];
      catalog._queues.push_back(std::move(member));
      catalog._sources.front()._members.push_back(id);
      base._log._queues.push_back(id);
    }
    recorded::RecordedSourceOptions source;
    source._selection = selection;
    source._progressPath = directory / "source.progress";
    for (std::size_t index = 0; index != priorities.size(); ++index)
    {
      auto options = base;
      options._queue = QueueId{static_cast<std::uint16_t>(4 + index)};
      options._connectionPath = directory / ("queue-" + std::to_string(index));
      options._progressPath = source._progressPath;
      options._acknowledged = acknowledged;
      options._priority = priorities[index];
      source._inputs.push_back(std::move(options));
    }
    return source;
  }

  std::vector<recorded::RecordedProducer> create_shared_senders(const recorded::RecordedSourceOptions& options)
  {
    const auto& first = options._inputs.front();
    require_value(recorded::ProducerLog::create(first._producerPaths, first._log));
    require_value(recorded::create_recorded_source(options));
    auto log = std::make_shared<recorded::ProducerLog>(require_value(
        recorded::ProducerLog::open_writer(first._producerPaths, first._log)));
    std::vector<recorded::RecordedProducer> senders;
    for (const auto& binding : options._inputs)
    {
      senders.push_back(require_value(recorded::RecordedProducer::open_shared(binding, log)));
    }
    return senders;
  }

  void shared_send(recorded::RecordedProducer& sender, const recorded::RecordedQueueOptions& options,
                     std::uint64_t number)
  {
    const auto codec = support::recorded_queue_codec(options);
    const auto bytes = support::recorded_queue_payload(codec, number);
    require_recorded_send(sender.try_send(require_value(sender.next_publication_id()),
                                         support::recorded_queue_message(options, bytes)));
  }

  Message receive_source_message(recorded::RecordedSource& source, bool acknowledged, bool resolve = true)
  {
    auto received = require_value(source.try_receive());
    if (!received)
    {
      throw std::runtime_error("Expected a ready Source message");
    }
    if (!acknowledged)
    {
      return require_value(std::get<MessageView>(*received).copy_message(8));
    }
    const auto delivery = std::get<Delivery>(*received);
    auto message = require_value(delivery._message.copy_message(8));
    if (resolve)
    {
      require_value(source.acknowledge(delivery._token));
    }
    return message;
  }

  class SourceFailureAt final : public recorded::ProgressObserver
  {
  public:
    OperationResult checkpoint(recorded::ProgressCheckpoint point) override
    {
      if (_armed && point == _point)
      {
        _armed = false;
        return Error{ErrorCode::IoError, "Interrupted multi-input Source installation", "test"};
      }
      return std::monostate{};
    }
    bool _armed{};
    recorded::ProgressCheckpoint _point{recorded::ProgressCheckpoint::SelectorPublished};
  };

  constexpr PublishingQueueSetId publishing_set{12};
  constexpr std::uint64_t publishing_revision = 7;
  constexpr std::array publishing_queues{QueueId{4}, QueueId{5}};

  std::array<recorded::RecordedSourceOptions, 2> publishing_sources(const std::filesystem::path& directory,
      bool acknowledged, DeliveryPolicy secondDelivery = DeliveryPolicy::RecoverFromLog)
  {
    const std::array<std::uint8_t, 2> priorities{1, 1};
    auto shared = shared_source_options(directory, SelectionPolicy::RoundRobin, acknowledged, priorities, 2);
    auto catalog = *shared._inputs.front()._catalog;
    auto secondSource = catalog._sources.front();
    catalog._sources.front()._members = {publishing_queues[0]};
    secondSource._id = SourceQueueSetId{3};
    secondSource._descriptor._name = "SecondInputs";
    secondSource._descriptor._owner = TaskId{7};
    secondSource._members = {publishing_queues[1]};
    catalog._sources.push_back(secondSource);
    auto secondTask = catalog._tasks.back();
    secondTask._id = secondSource._descriptor._owner;
    secondTask._descriptor._name = "SecondConsumer";
    catalog._tasks.push_back(secondTask);
    catalog._queues.back()._descriptor._sourceSet = secondSource._id;
    catalog._queues.back()._registration._revision = 8;
    catalog._queues.back()._descriptor._delivery = secondDelivery;

    PublishingQueueSetDescriptor publisher;
    publisher._name = "PublishBoth";
    publisher._owner = shared._inputs.front()._log._header._producer;
    publisher._destinations.assign(publishing_queues.begin(), publishing_queues.end());
    publisher._acceptance = AcceptancePolicy::AllDestinations;
    catalog._publishing.push_back({publishing_set, std::move(publisher), catalog._queues.front()._registration,
                                  EntityState::Active, publishing_revision});

    auto& second = shared._inputs.back();
    second._source = secondSource._id;
    second._consumer = secondSource._descriptor._owner;
    second._topologyRevision = catalog._queues.back()._registration._revision;
    second._delivery = secondDelivery;
    second._progressPath = directory / "second.progress";
    for (auto& input : shared._inputs)
    {
      input._catalog = std::make_shared<const RegistrySnapshot>(catalog);
      support::enable_producer_publishing(input._log, publishing_set, publishing_queues, publishing_revision);
    }
    return {recorded::RecordedSourceOptions{{shared._inputs.front()}, shared._selection, shared._progressPath},
            recorded::RecordedSourceOptions{{second}, shared._selection, second._progressPath}};
  }

  void install_test_hint(const recorded::RecordedQueueOptions& options, std::uint64_t sequence,
      const recorded::LogReference& reference)
  {
    // The private log append has no public fan-out writer yet. Populate one
    // existing ring slot as a qualification fixture, with its stamp last.
    constexpr std::uint64_t prefix = 4096;
    constexpr std::uint64_t stride = 64;
    auto file = require_value(mapped::NativeFile::open_existing(options._connectionPath, mapped::FileAccess::ReadWrite));
    auto mapping = require_value(file.map_read_write(prefix + (sequence - 1) % options._capacity * stride, stride));
    const auto bytes = require_value(mapping.writable_bytes());
    require_value(mapped::AtomicWord::bind(bytes, 8)).store_release(reference._offset);
    require_value(mapped::AtomicWord::bind(bytes, 16)).store_release(reference._end);
    require_value(mapped::AtomicWord::bind(bytes, 24)).store_release(options._generation);
    require_value(mapped::AtomicWord::bind(bytes, 0)).store_release(sequence);
  }

  recorded::LogReference append_test_publication(recorded::ProducerLog& log, PublicationId publication,
      std::span<const std::byte> payload, UtcTimestamp timestamp)
  {
    auto request = support::producer_publishing_append_request(publication, payload, publishing_set,
        publishing_queues, timestamp);
    request._topologyRevision = publishing_revision;
    return require_value(log.append(request))._reference;
  }
}

TEST(RecordedPublishingRoutes, OneCommittedPayloadReachesIndependentSourcesWithOrWithoutAHint)
{
  support::ProducerLogDirectory directory;
  const auto sources = publishing_sources(directory.path(), true);
  const auto& first = sources[0]._inputs.front();
  const auto& second = sources[1]._inputs.front();
  require_value(recorded::ProducerLog::create(first._producerPaths, first._log));
  for (const auto& source : sources)
  {
    require_value(recorded::create_recorded_source(source));
  }
  auto log = std::make_shared<recorded::ProducerLog>(require_value(
      recorded::ProducerLog::open_writer(first._producerPaths, first._log)));
  auto firstWriter = require_value(recorded::RecordedProducer::open_shared(first, log));
  auto secondWriter = require_value(recorded::RecordedProducer::open_shared(second, log));
  auto firstReceiver = require_value(recorded::RecordedSource::open(sources[0]));
  auto secondReceiver = require_value(recorded::RecordedSource::open(sources[1]));

  // Put the first Queue one sequence ahead before publishing the same message
  // to both Queues. The second Queue has a hint to destination row 1; the first
  // discovers its accepted row through the immutable log instead.
  shared_send(firstWriter, first, 10);
  EXPECT_EQ(receive_source_message(firstReceiver, true)._header._queueSequence, 1u);
  const auto codec = support::recorded_queue_codec(first);
  const auto bytes = support::recorded_queue_payload(codec, 42);
  const auto id = require_value(log->next_publication_id());
  const auto time = UtcTimestamp{std::chrono::nanoseconds{1234}};
  const auto reference = append_test_publication(*log, id, bytes, time);
  install_test_hint(second, 1, reference);

  const auto firstMessage = receive_source_message(firstReceiver, true, false);
  const auto secondMessage = receive_source_message(secondReceiver, true);
  EXPECT_EQ(firstMessage._payload, secondMessage._payload);
  EXPECT_EQ(firstMessage._payload, (std::vector<std::byte>(bytes.begin(), bytes.end())));
  EXPECT_EQ(firstMessage._header._publication, id);
  EXPECT_EQ(secondMessage._header._publication, id);
  EXPECT_EQ(firstMessage._header._queue, first._queue);
  EXPECT_EQ(secondMessage._header._queue, second._queue);
  EXPECT_EQ(firstMessage._header._queueSequence, 2u);
  EXPECT_EQ(secondMessage._header._queueSequence, 1u);
  EXPECT_EQ(firstMessage._header._consumer, require_value(firstReceiver.claim()));
  EXPECT_EQ(secondMessage._header._consumer, require_value(secondReceiver.claim()));
  EXPECT_EQ(secondMessage._header._publishedAt, time);
  EXPECT_EQ(secondMessage._header._enqueuedAt, time);
  EXPECT_EQ(require_value(firstWriter.acknowledged_sequence()), 1u);
  EXPECT_EQ(require_value(secondWriter.acknowledged_sequence()), 1u);
  const auto firstOutcome = require_value(firstWriter.lookup(id));
  const auto secondOutcome = require_value(secondWriter.lookup(id));
  ASSERT_TRUE(firstOutcome);
  ASSERT_TRUE(secondOutcome);
  EXPECT_EQ(firstOutcome->_queueSequence, 2u);
  EXPECT_EQ(secondOutcome->_queueSequence, 1u);

  EXPECT_EQ(receive_source_message(firstReceiver, true)._header, firstMessage._header);
  EXPECT_EQ(require_value(firstWriter.acknowledged_sequence()), 2u);
  require_value(secondReceiver.close());
  auto replacement = require_value(recorded::RecordedSource::open(sources[1]));
  // Reopen must resolve the already acknowledged destination from row 1.
  EXPECT_FALSE(require_value(replacement.try_receive()));
}

TEST(RecordedPublishingRoutes, LossSourceScansItsOwnFanoutRowsAndSkipsOnlyStaleSequences)
{
  support::ProducerLogDirectory directory;
  const auto sources = publishing_sources(directory.path(), false, DeliveryPolicy::AllowLoss);
  const auto& first = sources[0]._inputs.front();
  require_value(recorded::ProducerLog::create(first._producerPaths, first._log));
  for (const auto& source : sources)
  {
    require_value(recorded::create_recorded_source(source));
  }
  auto log = require_value(recorded::ProducerLog::open_writer(first._producerPaths, first._log));
  auto firstReceiver = require_value(recorded::RecordedSource::open(sources[0]));
  const auto codec = support::recorded_queue_codec(first);
  const auto bytes = support::recorded_queue_payload(codec, 42);
  std::array<PublicationId, 3> ids{};
  for (auto& id : ids)
  {
    id = require_value(log.next_publication_id());
    (void)append_test_publication(log, id, bytes, UtcTimestamp{});
    // The reliable peer returns credit as it receives each publication.
    EXPECT_EQ(receive_source_message(firstReceiver, false)._header._publication, id);
  }

  auto lossReceiver = require_value(recorded::RecordedSource::open(sources[1]));
  const auto gap = require_value(lossReceiver.try_receive());
  ASSERT_TRUE(gap);
  ASSERT_TRUE(std::holds_alternative<DeliveryGap>(*gap));
  const auto skipped = std::get<DeliveryGap>(*gap);
  EXPECT_EQ(skipped._queue, publishing_queues[1]);
  EXPECT_EQ(skipped._firstSequence, 1u);
  EXPECT_EQ(skipped._lastSequence, 1u);
  for (std::size_t index = 1; index != ids.size(); ++index)
  {
    const auto message = receive_source_message(lossReceiver, false);
    EXPECT_EQ(message._header._queue, publishing_queues[1]);
    EXPECT_EQ(message._header._queueSequence, index + 1);
    EXPECT_EQ(message._header._publication, ids[index]);
  }
  EXPECT_FALSE(require_value(lossReceiver.try_receive()));
}

TEST(RecordedMultiInputSource, PlainRoundRobinIgnoresPrioritiesAndPreservesEachInputFifoInBothModes)
{
  for (const bool acknowledged : {false, true})
  {
    support::ProducerLogDirectory directory;
    const std::array<std::uint8_t, 3> priorities{0, 255, 7};
    const auto options = shared_source_options(directory.path(), SelectionPolicy::RoundRobin, acknowledged, priorities);
    auto senders = create_shared_senders(options);
    for (std::uint64_t sequence = 1; sequence <= 3; ++sequence)
    {
      for (std::size_t index = 0; index != senders.size(); ++index)
      {
        shared_send(senders[index], options._inputs[index], sequence * 10 + index);
      }
    }
    auto source = require_value(recorded::RecordedSource::open(options));
    const auto before = require_value(source.progress())._generation;
    for (std::uint64_t sequence = 1; sequence <= 3; ++sequence)
    {
      for (std::size_t index = 0; index != senders.size(); ++index)
      {
        const auto message = receive_source_message(source, acknowledged);
        EXPECT_EQ(message._header._queue, options._inputs[index]._queue);
        EXPECT_EQ(message._header._queueSequence, sequence);
      }
    }
    EXPECT_FALSE(require_value(source.try_receive()));
    if (!acknowledged)
    {
      // None has no hidden per-message Source image or processing receipt.
      EXPECT_EQ(require_value(source.progress())._generation, before);
    }
  }
}

TEST(RecordedMultiInputSource, StrictKeepsSeparateTieCursorsAcrossHigherPriorityPreemption)
{
  for (const bool acknowledged : {false, true})
  {
    support::ProducerLogDirectory directory;
    const std::array<std::uint8_t, 3> priorities{7, 8, 7};
    const auto options = shared_source_options(directory.path(), SelectionPolicy::Strict, acknowledged, priorities);
    auto senders = create_shared_senders(options);
    for (const auto index : {std::size_t{0}, std::size_t{2}})
    {
      shared_send(senders[index], options._inputs[index], 1);
      shared_send(senders[index], options._inputs[index], 2);
    }
    auto source = require_value(recorded::RecordedSource::open(options));
    EXPECT_EQ(receive_source_message(source, acknowledged)._header._queue, QueueId{4});
    shared_send(senders[1], options._inputs[1], 9);
    EXPECT_EQ(receive_source_message(source, acknowledged)._header._queue, QueueId{5});
    EXPECT_EQ(receive_source_message(source, acknowledged)._header._queue, QueueId{6});
    shared_send(senders[1], options._inputs[1], 10);
    EXPECT_EQ(receive_source_message(source, acknowledged)._header._queue, QueueId{5});
    EXPECT_EQ(receive_source_message(source, acknowledged)._header._queue, QueueId{4});
  }
}

TEST(RecordedMultiInputSource, ReleasedHeadsAreProtectedWhileOnlyOneSourceWidePinIsIssued)
{
  support::ProducerLogDirectory directory;
  const std::array<std::uint8_t, 2> priorities{1, 1};
  const auto options = shared_source_options(directory.path(), SelectionPolicy::RoundRobin, true, priorities);
  auto senders = create_shared_senders(options);
  shared_send(senders[0], options._inputs[0], 11);
  shared_send(senders[1], options._inputs[1], 22);
  auto source = require_value(recorded::RecordedSource::open(options));
  auto first = require_value(source.try_receive());
  const auto a = std::get<Delivery>(*first);
  EXPECT_EQ(std::get<Delivery>(*require_value(source.try_receive()))._token, a._token);
  require_value(source.release(a._token));
  const auto b = std::get<Delivery>(*require_value(source.try_receive()));
  EXPECT_EQ(b._token._queue, QueueId{5});
  require_value(source.release(b._token));
  EXPECT_EQ(require_value(source.input_progress(0))._protectedSequence, 1u);
  EXPECT_EQ(require_value(source.input_progress(1))._protectedSequence, 1u);
  require_value(source.close());

  auto replacement = require_value(recorded::RecordedSource::open(options));
  const auto again = std::get<Delivery>(*require_value(replacement.try_receive()));
  EXPECT_EQ(again._token._queue, QueueId{4});
  EXPECT_NE(again._token, a._token);
  expect_error(replacement.acknowledge(a._token), ErrorCode::StaleDelivery);
  require_value(replacement.acknowledge(again._token));
  EXPECT_EQ(require_value(senders[0].acknowledged_sequence()), 1u);
  EXPECT_EQ(require_value(senders[1].acknowledged_sequence()), 0u);
}

TEST(RecordedMultiInputSource, UnknownHigherInputRetainsItsFiniteCutAcrossBoundedScanYields)
{
  support::ProducerLogDirectory directory;
  const std::array<std::uint8_t, 2> priorities{1, 2};
  const auto options = shared_source_options(directory.path(), SelectionPolicy::Strict, false, priorities, 256);
  auto senders = create_shared_senders(options);
  for (std::uint64_t index = 0; index != 64; ++index)
  {
    shared_send(senders[0], options._inputs[0], index);
  }
  shared_send(senders[1], options._inputs[1], 999);
  auto source = require_value(recorded::RecordedSource::open(options));
  // A low-priority candidate does not make the unresolved high input empty.
  EXPECT_FALSE(require_value(source.try_receive()));
  for (std::uint64_t index = 0; index != 16; ++index)
  {
    shared_send(senders[0], options._inputs[0], 1000 + index);
  }
  EXPECT_FALSE(require_value(source.try_receive()));
  const auto high = require_value(source.try_receive());
  ASSERT_TRUE(high);
  EXPECT_EQ(std::get<MessageView>(*high)._header._queue, QueueId{5});
}

TEST(RecordedMultiInputSource, SingletonRetainsItsFiniteCutWhileSkippingAnotherSourcesRecords)
{
  for (const auto selection : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin})
  {
    for (const bool acknowledged : {false, true})
    {
      SCOPED_TRACE(acknowledged ? "required" : "none");
      SCOPED_TRACE(selection == SelectionPolicy::Strict ? "strict" : "round_robin");
      support::ProducerLogDirectory directory;
      const std::array<std::uint8_t, 2> priorities{1, 1};
      const auto bindings = shared_source_options(directory.path(), selection, acknowledged, priorities, 128);

      // Two singleton Sources share a producer log. Records for the other
      // Source consume routing work but are never this Source's deliveries.
      auto catalog = *bindings._inputs.front()._catalog;
      catalog._sources.front()._members = {QueueId{4}};
      auto otherDefinition = catalog._sources.front();
      otherDefinition._id = SourceQueueSetId{3};
      otherDefinition._descriptor._name = "OtherSource";
      otherDefinition._members = {QueueId{5}};
      catalog._sources.push_back(otherDefinition);
      catalog._queues.back()._descriptor._sourceSet = otherDefinition._id;
      auto options = bindings;
      options._inputs.resize(1);
      options._inputs.front()._catalog = std::make_shared<const RegistrySnapshot>(catalog);
      auto other = bindings;
      other._inputs = {bindings._inputs.back()};
      other._progressPath = directory.path() / "other.progress";
      other._inputs.front()._catalog = std::make_shared<const RegistrySnapshot>(catalog);
      other._inputs.front()._source = otherDefinition._id;
      other._inputs.front()._progressPath = other._progressPath;
      const auto& target = options._inputs.front();
      require_value(recorded::ProducerLog::create(target._producerPaths, target._log));
      require_value(recorded::create_recorded_source(options));
      require_value(recorded::create_recorded_source(other));
      auto log = std::make_shared<recorded::ProducerLog>(require_value(
          recorded::ProducerLog::open_writer(target._producerPaths, target._log)));
      auto sender = require_value(recorded::RecordedProducer::open_shared(target, log));
      auto unrelated = require_value(recorded::RecordedProducer::open_shared(other._inputs.front(), log));
      for (std::uint64_t index = 0; index != 64; ++index)
      {
        shared_send(unrelated, other._inputs.front(), index);
      }
      auto source = require_value(recorded::RecordedSource::open(options));

      // The first probe saves a cut containing 64 unrelated records and uses
      // one 32-record slice. The target is accepted only after that cut.
      EXPECT_FALSE(require_value(source.try_receive()));
      shared_send(sender, target, 999);
      EXPECT_FALSE(require_value(source.try_receive())); // Finish the second slice.
      EXPECT_FALSE(require_value(source.try_receive())); // Prove the saved cut empty.

      // Only the following decision may acquire the newer tail. The same
      // singleton path must preserve this boundary in both delivery modes.
      const auto message = receive_source_message(source, acknowledged);
      EXPECT_EQ(message._header._queue, target._queue);
      EXPECT_EQ(message._header._queueSequence, 1u);
      EXPECT_EQ(message._header._publication._sequence, 65u);
      EXPECT_FALSE(require_value(source.try_receive()));
    }
  }
}

TEST(RecordedMultiInputSource, CommittedPartialRowsSettleWithoutSelectingOrRotatingTwice)
{
  for (const auto point : {recorded::ProgressCheckpoint::SelectorPublished,
                           recorded::ProgressCheckpoint::PartialInput,
                           recorded::ProgressCheckpoint::PartialGroup})
  {
    support::ProducerLogDirectory directory;
    const std::array<std::uint8_t, 2> priorities{1, 1};
    const auto options = shared_source_options(directory.path(), SelectionPolicy::Strict, true, priorities);
    auto senders = create_shared_senders(options);
    shared_send(senders[0], options._inputs[0], 11);
    shared_send(senders[1], options._inputs[1], 22);
    SourceFailureAt observer;
    observer._point = point;
    auto source = require_value(recorded::RecordedSource::open(options, nullptr, &observer));
    observer._armed = true;
    expect_error(source.try_receive(), ErrorCode::OutcomeUnknown);
    const auto issued = std::get<Delivery>(*require_value(source.try_receive()));
    EXPECT_EQ(issued._token._queue, QueueId{4});
    const auto same = std::get<Delivery>(*require_value(source.try_receive()));
    EXPECT_EQ(same._token, issued._token);
    require_value(source.acknowledge(issued._token));
    EXPECT_EQ(receive_source_message(source, true)._header._queue, QueueId{5});
  }
}
