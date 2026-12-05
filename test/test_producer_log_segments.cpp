// Private record fixtures exercise actual independent producer files and tail
// publication. Public TOML admission is covered in the configuration tests.
#include "native_process.h"
#include "producer_log_fixture.h"
#include "producer_log_segments.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;

  constexpr std::array short_payload{std::byte{0x10}, std::byte{0x20}};
  constexpr std::size_t nearly_full_payload = 3840;
  constexpr std::uint64_t first_record = 8192;
  constexpr std::uint64_t second_record = 16384;

  auto append(recorded::ProducerLog& writer, std::span<const std::byte> payload)
  {
    const auto id = require_value(writer.next_publication_id());
    return require_value(writer.append(support::producer_append_request(id, payload)));
  }

  TEST(ProducerLogSegmentation, RotationPreservesReferencesBorrowedPayloadsAndEarlierCuts)
  {
    support::ProducerLogDirectory directory;
    const auto paths = support::producer_log_paths(directory.path());
    const auto options = support::segmented_producer_log_options();
    require_value(recorded::ProducerLog::create(paths, options));
    EXPECT_EQ(std::filesystem::file_size(paths._log), recorded::producer_header_bytes);
    const auto firstSegment = recorded::producer_segment_path(paths._log, 0);
    const auto secondSegment = recorded::producer_segment_path(paths._log, 1);
    EXPECT_FALSE(std::filesystem::exists(firstSegment));

    auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));
    auto reader = require_value(recorded::ProducerLogReader::open(paths._log, options));
    auto live = require_value(reader.capture());
    EXPECT_EQ(live.record_count(), 0u);
    std::array<std::byte, nearly_full_payload> large{};
    large.front() = std::byte{0x37};
    large.back() = std::byte{0x55};
    const auto first = append(writer, large);
    EXPECT_EQ(first._reference._offset, first_record);
    ASSERT_EQ(std::filesystem::file_size(firstSegment), options._header._segmentBytes);
    EXPECT_FALSE(std::filesystem::exists(secondSegment));

    const auto borrowed = require_value(reader.poll_next(live));
    ASSERT_TRUE(borrowed);
    const auto* const address = borrowed->_payload.data();
    auto frozen = require_value(reader.capture());
    const auto second = append(writer, short_payload);
    EXPECT_EQ(second._reference._offset, second_record);
    EXPECT_EQ(second._queueSequence, 2u);
    EXPECT_EQ(std::filesystem::file_size(secondSegment), options._header._segmentBytes);
    EXPECT_EQ(require_value(writer.capacity())._usedBytes, second._reference._end - recorded::producer_header_bytes);
    EXPECT_TRUE(std::ranges::equal(borrowed->_payload, large));
    EXPECT_EQ(require_value(reader.view(first._reference))._payload.data(), address);

    ASSERT_TRUE(require_value(reader.next(frozen)));
    EXPECT_FALSE(require_value(reader.next(frozen)));
    const auto delivered = require_value(reader.poll_route(live, require_value(reader.committed_end()), QueueId{4}));
    ASSERT_TRUE(delivered);
    EXPECT_EQ(delivered->_reference, second._reference);
    EXPECT_EQ(delivered->_queueSequence, 2u);
    EXPECT_TRUE(std::ranges::equal(require_value(reader.view(second._reference))._payload, short_payload));

    writer = {};
    auto replacement = require_value(recorded::ProducerLog::open_writer(paths, options));
    EXPECT_TRUE(std::ranges::equal(require_value(replacement.view(first._reference))._payload, large));
    EXPECT_EQ(require_value(replacement.record_count()), 2u);
    EXPECT_EQ(append(replacement, short_payload)._queueSequence, 3u);
  }

  TEST(ProducerLogSegmentation, RetryInANewExtentResolvesItsOriginalPayload)
  {
    support::ProducerLogDirectory directory;
    const auto paths = support::producer_log_paths(directory.path());
    auto options = support::segmented_producer_log_options();
    constexpr PublishingQueueSetId publisher{9};
    constexpr std::array destinations{QueueId{4}, QueueId{5}};
    support::enable_producer_publishing(options, publisher, destinations, 9, AcceptancePolicy::Partial);
    options._header._requiredFeatures |= recorded::publishing_retry_log_feature;
    require_value(recorded::ProducerLog::create(paths, options));
    auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));

    std::array<std::byte, 3800> bytes{};
    bytes.back() = std::byte{0x42};
    auto firstRequest = support::producer_publishing_append_request(
        require_value(writer.next_publication_id()), bytes, publisher, destinations);
    constexpr std::array<std::uint64_t, 2> originalEligibility{1, 0};
    firstRequest._eligibleSequences = originalEligibility;
    const auto first = require_value(writer.append(firstRequest));
    auto reader = require_value(recorded::ProducerLogReader::open(paths._log, options));
    auto cursor = require_value(reader.capture());
    ASSERT_TRUE(require_value(reader.next(cursor)));

    const auto original = require_value(writer.view(first._reference));
    constexpr std::array<std::uint64_t, 2> retryEligibility{0, 1};
    const auto retry = require_value(writer.append_retry(original, retryEligibility, UtcTimestamp{}));
    EXPECT_EQ(retry._reference._offset, second_record);
    const auto delivered = require_value(reader.poll_next(cursor));
    ASSERT_TRUE(delivered);
    EXPECT_EQ(delivered->_originalOffset, first._reference._offset);
    EXPECT_EQ(delivered->_header._publication, original._header._publication);
    EXPECT_TRUE(std::ranges::equal(delivered->_payload, bytes));
    EXPECT_EQ(require_value(reader.queue_sequence(QueueId{5})), 1u);
  }

  TEST(ProducerLogSegmentation, RestartSeparatesPreparedAndCommittedRotations)
  {
    for (const std::string_view mode : {"segment-before-publish", "segment-reservation-failure",
                                       "segment-before-tail", "segment-after-tail"})
    {
      SCOPED_TRACE(mode);
      support::ProducerLogDirectory directory;
      const auto paths = support::producer_log_paths(directory.path());
      const auto options = support::segmented_producer_log_options();
      require_value(recorded::ProducerLog::create(paths, options));
      recorded::ProducerAppendResult original;
      {
        auto seed = require_value(recorded::ProducerLog::open_writer(paths, options));
        const std::array<std::byte, nearly_full_payload> bytes{};
        original = append(seed, bytes);
      }

      const auto secondSegment = recorded::producer_segment_path(paths._log, 1);
      auto pending = secondSegment;
      pending += ".pending";
      support::NativeProcess worker({ANGARIA_PRODUCER_LOG_WORKER, directory.path().string(), std::string{mode}});
      worker.expect('O');
      const TaskClaim abandoned{options._header._session, options._header._producer, worker.receive<std::uint64_t>()};
      const bool rejected = mode == "segment-reservation-failure";
      const bool committed = mode == "segment-after-tail";
      worker.expect(rejected ? 'F' : 'R');

      auto reader = require_value(recorded::ProducerLogReader::open(paths._log, options));
      auto cut = require_value(reader.capture());
      EXPECT_EQ(cut.record_count(), committed ? 2u : 1u);
      if (!committed)
      {
        EXPECT_EQ(cut.committed_end(), original._reference._end);
      }
      EXPECT_EQ(std::filesystem::exists(secondSegment), mode == "segment-before-tail" || committed);
      EXPECT_EQ(std::filesystem::exists(pending), mode == "segment-before-publish");
      if (!rejected)
      {
        worker.terminate();
      }
      else
      {
        worker.wait_success();
      }

      auto replacement = require_value(recorded::ProducerLog::open_writer(paths, options));
      const auto result = require_value(replacement.lookup(PublicationId{abandoned, 1}));
      EXPECT_EQ(result.has_value(), committed);
      if (committed)
      {
        ASSERT_TRUE(result);
        EXPECT_EQ(result->_offset, second_record);
        EXPECT_EQ(append(replacement, short_payload)._queueSequence, 3u);
      }
      else
      {
        const auto accepted = append(replacement, short_payload);
        EXPECT_EQ(accepted._reference._offset, second_record);
        EXPECT_EQ(accepted._recordOrdinal, 2u);
        EXPECT_EQ(accepted._queueSequence, 2u);
      }
      EXPECT_FALSE(std::filesystem::exists(pending));
      EXPECT_TRUE(std::filesystem::exists(secondSegment));
      EXPECT_EQ(require_value(reader.capture()).record_count(), committed ? 3u : 2u);
    }
  }

  TEST(ProducerLogSegmentation, SingleRecordsRespectTheQuantumAndTheShortFinalExtent)
  {
    support::ProducerLogDirectory directory;
    const auto paths = support::producer_log_paths(directory.path());
    constexpr std::uint64_t limit = 4096 + 8192 + 4096 + recorded::minimum_publication_bytes;
    const auto options = support::segmented_producer_log_options(limit);
    require_value(recorded::ProducerLog::create(paths, options));
    auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));

    const auto firstId = require_value(writer.next_publication_id());
    const std::array<std::byte, 4096> oversized{};
    const auto request = support::producer_append_request(firstId, oversized);
    expect_error(writer.check_direct_capacity(request), ErrorCode::LogFull);
    expect_error(writer.append(request), ErrorCode::LogFull);
    EXPECT_FALSE(std::filesystem::exists(recorded::producer_segment_path(paths._log, 0)));
    EXPECT_EQ(require_value(writer.record_count()), 0u);

    const std::array<std::byte, 3936> full{};
    const auto accepted = require_value(writer.append(support::producer_append_request(firstId, full)));
    EXPECT_EQ(accepted._reference._end, 12288u);
    const auto second = append(writer, short_payload);
    EXPECT_EQ(second._reference._end, limit);
    EXPECT_EQ(std::filesystem::file_size(recorded::producer_segment_path(paths._log, 1)),
              recorded::producer_segment_header_bytes + recorded::minimum_publication_bytes);
    const auto rejectedId = require_value(writer.next_publication_id());
    expect_error(writer.append(support::producer_append_request(rejectedId, short_payload)), ErrorCode::LogFull);
    EXPECT_FALSE(require_value(writer.lookup(rejectedId)));
    EXPECT_TRUE(require_value(writer.append(support::producer_append_request(firstId, full)))._duplicate);
    auto reader = require_value(recorded::ProducerLogReader::open(paths._log, options));
    EXPECT_EQ(require_value(reader.capture()).committed_end(), limit);
  }

  TEST(ProducerLogSegmentation, ACommittedMissingExtentFailsClosed)
  {
    support::ProducerLogDirectory directory;
    const auto paths = support::producer_log_paths(directory.path());
    const auto options = support::segmented_producer_log_options();
    require_value(recorded::ProducerLog::create(paths, options));
    {
      auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));
      const std::array<std::byte, nearly_full_payload> large{};
      (void)append(writer, large);
      (void)append(writer, short_payload);
    }
    const auto segment = recorded::producer_segment_path(paths._log, 1);
    const auto moved = directory.path() / "test-hidden-extent";
    std::filesystem::rename(segment, moved);
    ASSERT_TRUE(std::holds_alternative<Error>(recorded::ProducerLogReader::open(paths._log, options)));
    ASSERT_TRUE(std::holds_alternative<Error>(recorded::ProducerLog::open_writer(paths, options)));
    EXPECT_FALSE(std::filesystem::exists(segment));
    std::filesystem::rename(moved, segment);
    auto restored = require_value(recorded::ProducerLogReader::open(paths._log, options));
    EXPECT_EQ(require_value(restored.capture()).record_count(), 2u);
  }
}
