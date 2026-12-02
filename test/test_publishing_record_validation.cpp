// Public sends create a valid committed prefix and delivery hints. The
// negative cases then change only immutable bytes in a private fixture
// directory, after the producer has closed and before the affected record
// has been read. These mutations model malformed stored input through the
// private fixture.
#include "angaria/log.h"
#include "native_atomic.h"
#include "native_file.h"
#include "producer_log_format.h"
#include "public_runtime_fixture.h"
#include "result_assertions.h"
#include "wire_fixture.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  namespace mapped = detail::mapped;
  namespace recorded = detail::recorded;
  namespace support = test_support;
  using support::expect_error;
  using support::require_value;

  std::filesystem::path producer_log_path(const support::PublicRuntimeFixture& fixture)
  {
    const auto task = static_cast<std::uint16_t>(fixture.producer_id());
    return fixture.directory() / ("producer-" + std::to_string(task) + ".messages.ang");
  }

  std::uint64_t committed_end(const std::filesystem::path& path)
  {
    auto file = require_value(mapped::NativeFile::open_existing(path, mapped::FileAccess::ReadOnly));
    auto mapping = require_value(file.map_read_only(recorded::committed_tail_offset, sizeof(std::uint64_t)));
    auto tail = require_value(mapped::AtomicReadWord::bind(require_value(mapping.bytes()), 0));
    return tail.load_acquire();
  }

  PublishingQueueSetId register_set(support::PublicRuntimeFixture& fixture, const char* name,
                                    AcceptancePolicy policy)
  {
    auto registry = fixture.created()._creator.registry();
    PublishingQueueSetDescriptor descriptor;
    descriptor._name = name;
    descriptor._owner = fixture.producer_id();
    descriptor._destinations = fixture.queues();
    descriptor._acceptance = policy;
    const auto set = require_value(registry.register_publishing_set(descriptor));
    require_value(registry.activate_publishing_set(set));
    return set;
  }

  void expect_receive_error(SourceQueueSet& source)
  {
    const auto result = source.receive();
    const auto* error = std::get_if<Error>(&result);
    ASSERT_NE(error, nullptr);
    EXPECT_EQ(error->_code, ErrorCode::IoError) << error->_path << ": " << error->_message;
  }

  enum class RetryDamage
  {
    InteriorReference,
    ForeignPublication,
    SnapshotSet,
    SnapshotRevision,
    AlreadyAcceptedRoute,
    DuplicateSequence,
    ExtentBeyondTail
  };

  struct DamageCase
  {
    RetryDamage _damage;
    const char* _name;
  };

  class PublishingRecordValidation : public testing::TestWithParam<DamageCase>
  {
  };

  TEST_P(PublishingRecordValidation, MalformedCommittedRetryCannotReachDeliveryOrReplay)
  {
    support::PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 2, ._ringCapacity = 1});
    auto& created = fixture.created();
    const auto blocked = fixture.queues()[0];
    const auto ready = fixture.queues()[1];
    const auto set = register_set(fixture, "Partial", AcceptancePolicy::Partial);
    const auto alternate = register_set(fixture, "Alternate", AcceptancePolicy::Partial);
    const auto path = producer_log_path(fixture);
    auto peer = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
    std::optional source{require_value(peer.open_source_set(fixture.sources()[0]))};

    PublicationId filler;
    PublicationId publication;
    std::uint64_t originalOffset{};
    std::uint64_t retryOffset{};
    std::optional<LogArchive> beforeRetry;
    {
      auto producer = std::move(created._creator);
      auto writer = require_value(producer.open_writer(blocked));
      auto publisher = require_value(producer.open_publishing_set(set));
      const auto fillerBytes = fixture.payload(17);
      filler = require_value(producer.next_publication_id());
      ASSERT_EQ(require_value(writer.send(filler, fixture.message(fillerBytes)))._status, AcceptanceStatus::Accepted);
      originalOffset = committed_end(path);
      const auto originalBytes = fixture.payload(29);
      publication = require_value(producer.next_publication_id());
      const auto accepted = require_value(publisher.publish(publication, fixture.message(originalBytes)));
      ASSERT_EQ(accepted._status, AcceptanceStatus::Partial);
      ASSERT_EQ(accepted._destinations[0]._status, DestinationStatus::Rejected);
      ASSERT_EQ(accepted._destinations[1]._queueSequence, 1u);

      // Return only the blocked route's credit, then freeze this cut before a
      // new retry record can extend it. The live Source has consumed the filler.
      const auto observed = source->receive();
      ASSERT_EQ(support::public_message(observed)._header._publication, filler);
      beforeRetry.emplace(require_value(LogArchive::capture_live(created._session)));
      retryOffset = committed_end(path);
      std::array<DestinationOutcome, 2> rows{};
      const auto retry = publisher.retry(publication, std::array{blocked}, rows);
      ASSERT_EQ(retry._error, ErrorCode::None);
      ASSERT_EQ(retry._status, PublicationStatus::Accepted);
      ASSERT_EQ(retry._destinations[0]._queueSequence, 2u);
    }

    const auto end = committed_end(path);
    constexpr std::uint64_t retryBytes = 192;
    ASSERT_EQ(end, retryOffset + retryBytes);
    std::array<std::byte, retryBytes> bytes{};
    auto file = require_value(mapped::NativeFile::open_existing(path, mapped::FileAccess::ReadWrite));
    require_value(file.read_exact(retryOffset, bytes));
    ASSERT_EQ(support::get_integer(bytes, 4, 2), 2u); // Retry record kind.
    ASSERT_EQ(support::get_integer(bytes, 76, 2), static_cast<std::uint16_t>(set));
    ASSERT_EQ(support::get_integer(bytes, 120), originalOffset);
    ASSERT_EQ(support::get_integer(bytes, 128, 2), static_cast<std::uint16_t>(blocked));
    ASSERT_EQ(support::get_integer(bytes, 136), 2u);

    switch (GetParam()._damage)
    {
    case RetryDamage::InteriorReference:
      support::put_integer(bytes, 120, originalOffset + 64); // Aligned, inside the original.
      break;
    case RetryDamage::ForeignPublication:
      support::put_integer(bytes, 120, 4096); // The valid boundary of the filler.
      break;
    case RetryDamage::SnapshotSet:
      support::put_integer(bytes, 76, static_cast<std::uint16_t>(alternate), 2);
      break;
    case RetryDamage::SnapshotRevision:
      support::put_integer(bytes, 80, support::get_integer(bytes, 80) + 1);
      break;
    case RetryDamage::AlreadyAcceptedRoute:
      support::put_integer(bytes, 128, static_cast<std::uint16_t>(ready), 2);
      break;
    case RetryDamage::DuplicateSequence:
      support::put_integer(bytes, 136, 1);
      break;
    case RetryDamage::ExtentBeyondTail:
      support::put_integer(bytes, 8, retryBytes + 64);
      break;
    }

    // Every case apart from the enlarged extent is a valid local byte shape.
    // The runtime must still check the physical boundary and original context.
    recorded::ProducerLogHeaderBytes headerBytes{};
    require_value(file.read_exact(0, headerBytes));
    const auto header = require_value(recorded::decode_producer_header(headerBytes));
    const recorded::LogReference reference{header._session, header._producer, retryOffset, end};
    const auto decoded = recorded::decode_publication_record(bytes, header, reference);
    if (GetParam()._damage == RetryDamage::ExtentBeyondTail)
    {
      expect_error(decoded, ErrorCode::IoError);
    }
    else
    {
      ASSERT_TRUE(std::holds_alternative<recorded::PublicationRecordView>(decoded));
    }
    require_value(file.write_exact(retryOffset, bytes));

    // A live Source must validate the referenced record before delivering
    // against its real ring hint. The same input also fails a cold open.
    expect_receive_error(*source);
    expect_receive_error(*source);
    // Discard the fenced handle before asking the same Task for a cold open.
    source.reset();
    expect_error(peer.open_source_set(fixture.sources()[0]), ErrorCode::IoError);
    expect_error(LogArchive::capture_live(created._session), ErrorCode::IoError);
    auto replacement = require_value(created._session.attach_task(fixture.producer_id()));
    expect_error(replacement.open_publishing_set(set), ErrorCode::IoError);

    // The older archive still reaches only its previously validated prefix.
    auto old = require_value(beforeRetry->publications());
    const auto held = require_value(old.read_next());
    ASSERT_TRUE(held);
    EXPECT_EQ(held->_message._header._publication, filler);
    const auto original = require_value(old.read_next());
    ASSERT_TRUE(original);
    EXPECT_EQ(original->_message._header._publication, publication);
    EXPECT_EQ(original->_destinations[0]._acceptance, DestinationStatus::Rejected);
    EXPECT_EQ(original->_destinations[1]._acceptance, DestinationStatus::Accepted);
    EXPECT_FALSE(require_value(old.read_next()));
    EXPECT_EQ(committed_end(path), end);
  }

  INSTANTIATE_TEST_SUITE_P(
      StoredRetryDamage, PublishingRecordValidation,
      testing::Values(DamageCase{RetryDamage::InteriorReference, "InteriorReference"},
          DamageCase{RetryDamage::ForeignPublication, "ForeignPublication"},
          DamageCase{RetryDamage::SnapshotSet, "SnapshotSet"},
          DamageCase{RetryDamage::SnapshotRevision, "SnapshotRevision"},
          DamageCase{RetryDamage::AlreadyAcceptedRoute, "AlreadyAcceptedRoute"},
          DamageCase{RetryDamage::DuplicateSequence, "DuplicateSequence"},
          DamageCase{RetryDamage::ExtentBeyondTail, "ExtentBeyondTail"}),
      [](const testing::TestParamInfo<DamageCase>& param)
      {
        return param.param._name;
      });

  TEST(PublishingRecordValidation, ReorderedInitialSnapshotCannotReachEitherDestination)
  {
    support::PublicRuntimeFixture fixture({._mode = AcknowledgmentMode::None, ._outputs = 2});
    auto& created = fixture.created();
    const auto set = register_set(fixture, "All", AcceptancePolicy::AllDestinations);
    auto left = require_value(created._session.attach_task(fixture.consumer_ids()[0]));
    auto right = require_value(created._session.attach_task(fixture.consumer_ids()[1]));
    auto leftSource = require_value(left.open_source_set(fixture.sources()[0]));
    auto rightSource = require_value(right.open_source_set(fixture.sources()[1]));
    const auto path = producer_log_path(fixture);
    const auto beginning = committed_end(path);
    {
      auto producer = std::move(created._creator);
      auto publisher = require_value(producer.open_publishing_set(set));
      const auto bytes = fixture.payload(41);
      const auto report = require_value(publisher.publish(
          require_value(producer.next_publication_id()), fixture.message(bytes)));
      ASSERT_EQ(report._status, AcceptanceStatus::Accepted);
    }
    const auto end = committed_end(path);
    ASSERT_EQ(end - beginning, 256u);
    std::array<std::byte, 256> bytes{};
    auto file = require_value(mapped::NativeFile::open_existing(path, mapped::FileAccess::ReadWrite));
    require_value(file.read_exact(beginning, bytes));
    // Both rows still have valid and unique Queue IDs, and both sequences
    // are one. Only the frozen set snapshot requires this specific order.
    support::put_integer(bytes, 128, static_cast<std::uint16_t>(fixture.queues()[1]), 2);
    support::put_integer(bytes, 160, static_cast<std::uint16_t>(fixture.queues()[0]), 2);
    recorded::ProducerLogHeaderBytes headerBytes{};
    require_value(file.read_exact(0, headerBytes));
    const auto header = require_value(recorded::decode_producer_header(headerBytes));
    const recorded::LogReference reference{header._session, header._producer, beginning, end};
    ASSERT_TRUE(std::holds_alternative<recorded::PublicationRecordView>(
        recorded::decode_publication_record(bytes, header, reference)));
    require_value(file.write_exact(beginning, bytes));

    expect_receive_error(leftSource);
    expect_receive_error(rightSource);
    expect_error(LogArchive::capture_live(created._session), ErrorCode::IoError);
    auto replacement = require_value(created._session.attach_task(fixture.producer_id()));
    expect_error(replacement.open_publishing_set(set), ErrorCode::IoError);
    EXPECT_EQ(committed_end(path), end);
  }
}
