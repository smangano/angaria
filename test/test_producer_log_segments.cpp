// Private record fixtures exercise actual independent producer files and tail
// publication. Public TOML admission is covered in the configuration tests.
#include "angaria/log.h"
#include "native_process.h"
#include "performance_diagnostics.h"
#include "producer_log_fixture.h"
#include "producer_log_segments.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <span>
#include <string>
#include <string_view>
#include <variant>

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace diagnostics = angaria::detail::diagnostics;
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

  TEST(DiskLimitedProducerLog, ExactHistoryAndBorrowSurviveMappingTurnoverAndReopen)
  {
    support::ProducerLogDirectory directory;
    const auto paths = support::producer_log_paths(directory.path());
    const auto options = support::disk_limited_producer_log_options();
    require_value(recorded::ProducerLog::create(paths, options));
    auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));
    auto reader = require_value(recorded::ProducerLogReader::open(paths._log, options));
    auto cursor = require_value(reader.capture());

    const auto oldest = require_value(writer.next_publication_id());
    std::array<std::byte, nearly_full_payload> payload{};
    payload.front() = std::byte{0x41};
    const auto first = require_value(writer.append(support::producer_append_request(oldest, payload)));
    const auto borrowed = require_value(reader.poll_next(cursor));
    ASSERT_TRUE(borrowed);
    auto frozen = require_value(reader.capture());

    // Cross both payload extents and the second and third index extents.
    // Holding one earlier private view must pin just its own mapped extent.
    diagnostics::Sample mappings;
    constexpr std::size_t total = 224;
    {
      diagnostics::Capture capture(mappings, diagnostics::Collection::Counts);
      for (std::size_t ordinal = 2; ordinal <= total; ++ordinal)
      {
        payload.front() = static_cast<std::byte>(ordinal);
        const auto sent = append(writer, payload);
        const auto read = require_value(reader.poll_next(cursor));
        ASSERT_TRUE(read);
        EXPECT_EQ(read->_recordOrdinal, ordinal);
        EXPECT_EQ(read->_reference, sent._reference);
        EXPECT_TRUE(std::ranges::equal(read->_payload, payload));
      }
    }
    if constexpr (diagnostics::instrumentation_enabled)
    {
      const auto maps = mappings._counters[static_cast<std::size_t>(diagnostics::Counter::NativeMapCalls)];
      const auto unmaps = mappings._counters[static_cast<std::size_t>(diagnostics::Counter::NativeUnmapCalls)];
      ASSERT_TRUE(mappings._valid);
      EXPECT_GT(maps, total);
      EXPECT_LE(maps, unmaps + 8);
    }
    ASSERT_TRUE(require_value(reader.next(frozen)));
    EXPECT_FALSE(require_value(reader.next(frozen)));
    EXPECT_EQ(borrowed->_payload.front(), std::byte{0x41});
    EXPECT_EQ(require_value(reader.view(first._reference))._header._publication, oldest);

    const auto usage = require_value(writer.capacity());
    EXPECT_TRUE(usage._diskLimited);
    EXPECT_EQ(usage._usedRecords, total);
    EXPECT_EQ(usage._reservedRecords, 0u);
    ASSERT_TRUE(usage._allocatedBytes);
    EXPECT_GE(*usage._allocatedBytes, usage._usedBytes);
    writer = {};
    auto replacement = require_value(recorded::ProducerLog::open_writer(paths, options));
    EXPECT_EQ(require_value(replacement.lookup(oldest)), first._reference);
    EXPECT_EQ(require_value(replacement.record_count()), total);
    payload.front() = std::byte{0x41};
    EXPECT_TRUE(require_value(replacement.append(support::producer_append_request(oldest, payload)))._duplicate);
    payload.front() = std::byte{0xfe};
    expect_error(replacement.append(support::producer_append_request(oldest, payload)), ErrorCode::Conflict);
    EXPECT_EQ(append(replacement, payload)._queueSequence, total + 1);
  }

  TEST(DiskLimitedProducerLog, TailPublishesTheRecordAndIndexTogetherAcrossProcessDeath)
  {
    for (const std::string_view mode : {"disk-before-tail", "disk-after-tail"})
    {
      SCOPED_TRACE(mode);
      support::ProducerLogDirectory directory;
      const auto paths = support::producer_log_paths(directory.path());
      const auto options = support::disk_limited_producer_log_options();
      require_value(recorded::ProducerLog::create(paths, options));
      {
        auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));
        const std::array<std::byte, nearly_full_payload> large{};
        (void)append(writer, large);
      }
      support::NativeProcess worker({ANGARIA_PRODUCER_LOG_WORKER, directory.path().string(), std::string{mode}});
      worker.expect('O');
      const TaskClaim stopped{options._header._session, options._header._producer, worker.receive<std::uint64_t>()};
      worker.expect('R');
      const bool committed = mode == "disk-after-tail";
      auto reader = require_value(recorded::ProducerLogReader::open(paths._log, options));
      EXPECT_EQ(require_value(reader.capture()).record_count(), committed ? 2u : 1u);
      worker.terminate();

      auto replacement = require_value(recorded::ProducerLog::open_writer(paths, options));
      EXPECT_EQ(require_value(replacement.lookup({stopped, 1})).has_value(), committed);
      EXPECT_EQ(append(replacement, short_payload)._queueSequence, committed ? 3u : 2u);
      EXPECT_EQ(require_value(reader.capture()).record_count(), committed ? 3u : 2u);
    }
  }

  TEST(RecordedRetention, WholeExtentCleanupKeepsAbsoluteOrdinalsAndBoundsReplayByRetainedHistory)
  {
    support::ProducerLogDirectory directory;
    const auto paths = support::producer_log_paths(directory.path());
    const auto options = support::retained_producer_log_options();
    require_value(recorded::ProducerLog::create(paths, options));
    auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));
    EXPECT_FALSE(require_value(writer.retained_range())._firstPublication);
    constexpr std::size_t count = 224;
    constexpr std::size_t through = 204;
    std::array<PublicationId, count> publications;
    const std::array<std::byte, nearly_full_payload> payload{};
    for (std::size_t i = 0; i != count; ++i)
    {
      publications[i] = require_value(writer.next_publication_id());
      const auto result = require_value(writer.append(support::producer_append_request(publications[i], payload)));
      EXPECT_EQ(result._queueSequence, i + 1);
    }
    expect_error(writer.reclaim_recorded_prefix(through, through - 1), ErrorCode::InvalidArgument);

    // An independently exec'd reader protects its cut. The producer remains
    // usable, and the kernel releases the guard when that reader is killed.
    support::NativeProcess process({ANGARIA_PRODUCER_LOG_WORKER, directory.path().string(), "retention-reader"});
    process.expect('P');
    EXPECT_EQ(process.receive<std::uint64_t>(), count);
    expect_error(writer.reclaim_recorded_prefix(through, through), ErrorCode::OwnershipBusy);
    EXPECT_EQ(require_value(writer.retained_range())._firstQueueSequence, 1u);
    process.terminate();

    const auto before = require_value(writer.capacity());
    const auto result = require_value(writer.reclaim_recorded_prefix(through, through));
    EXPECT_EQ(result._retained._firstPublication, publications[through]);
    EXPECT_EQ(result._retained._lastPublication, publications.back());
    EXPECT_EQ(result._retained._firstQueueSequence, through + 1);
    EXPECT_EQ(result._retained._lastQueueSequence, count);
    EXPECT_TRUE(result._retained._hasExpiredHistory);
    const auto after = require_value(writer.capacity());
    ASSERT_TRUE(before._allocatedBytes);
    ASSERT_TRUE(after._allocatedBytes);
    EXPECT_EQ(*before._allocatedBytes - *after._allocatedBytes, result._reclaimedBytes);
    EXPECT_EQ(result._reclaimedBytes, (through + 2) * options._header._segmentBytes);
    EXPECT_EQ(after._usedRecords, count - through);
    expect_error(writer.lookup(publications.front()), ErrorCode::HistoryUnavailable);
    expect_error(writer.append(support::producer_append_request(publications.front(), payload)), ErrorCode::HistoryUnavailable);
    EXPECT_TRUE(require_value(writer.lookup(publications.back())));

    writer = {};
    auto replacement = require_value(recorded::ProducerLog::open_writer(paths, options));
    EXPECT_EQ(require_value(replacement.record_count()), count - through);
    EXPECT_EQ(require_value(replacement.queue_sequence(QueueId{4})), count);
    const recorded::ProducerScanBounds bounds{200 * 1024, count - through};
    auto reader = require_value(recorded::ProducerLogReader::open(paths._log, options, true, bounds));
    auto replay = require_value(reader.capture());
    EXPECT_EQ(replay.first_ordinal(), through + 1);
    EXPECT_EQ(replay.record_count(), count - through);
    for (auto i = through; i != count; ++i)
    {
      const auto record = require_value(reader.next(replay));
      ASSERT_TRUE(record);
      EXPECT_EQ(record->_header._publication, publications[i]);
      EXPECT_EQ(record->_recordOrdinal, i + 1);
    }
    EXPECT_FALSE(require_value(reader.next(replay)));
    EXPECT_EQ(append(replacement, payload)._queueSequence, count + 1);
  }

  TEST(RecordedRetention, ReplacementResumesEachInterruptedReclaimWithoutChangingAcceptance)
  {
    for (const std::string_view mode : {"retention-before-publish", "retention-after-publish", "retention-after-unlink"})
    {
      SCOPED_TRACE(mode);
      support::ProducerLogDirectory directory;
      const auto paths = support::producer_log_paths(directory.path());
      const auto options = support::retained_producer_log_options();
      require_value(recorded::ProducerLog::create(paths, options));
      PublicationId oldest;
      std::uint64_t committed{};
      {
        auto writer = require_value(recorded::ProducerLog::open_writer(paths, options));
        const std::array<std::byte, nearly_full_payload> payload{};
        oldest = require_value(writer.next_publication_id());
        (void)require_value(writer.append(support::producer_append_request(oldest, payload)));
        for (int i = 0; i != 3; ++i)
        {
          (void)append(writer, payload);
        }
        committed = require_value(writer.committed_end());
      }
      support::NativeProcess worker({ANGARIA_PRODUCER_LOG_WORKER, directory.path().string(), std::string{mode}});
      worker.expect('O');
      (void)worker.receive<std::uint64_t>();
      worker.expect('R');
      expect_error(recorded::ProducerLogReader::open(paths._log, options), ErrorCode::OwnershipBusy);
      worker.terminate();

      const bool published = mode != "retention-before-publish";
      const bool unlinked = mode == "retention-after-unlink";
      auto replacement = require_value(recorded::ProducerLog::open_writer(paths, options));
      auto range = require_value(replacement.retained_range());
      EXPECT_EQ(range._firstQueueSequence, published ? 4u : 1u);
      EXPECT_EQ(range._lastQueueSequence, 4u);
      EXPECT_EQ(require_value(replacement.committed_end()), committed);
      if (published)
      {
        expect_error(replacement.lookup(oldest), ErrorCode::HistoryUnavailable);
      }
      else
      {
        EXPECT_TRUE(require_value(replacement.lookup(oldest)));
      }
      const auto remaining = require_value(replacement.capacity())._allocatedBytes;
      ASSERT_TRUE(remaining);
      EXPECT_EQ(*remaining, recorded::producer_header_bytes + (unlinked ? 4u : 5u) * options._header._segmentBytes);
      const auto reclaimed = require_value(replacement.reclaim_recorded_prefix(3, 3));
      EXPECT_EQ(reclaimed._retained._firstQueueSequence, 4u);
      EXPECT_EQ(reclaimed._reclaimedBytes, (unlinked ? 2u : 3u) * options._header._segmentBytes);
      EXPECT_EQ(require_value(replacement.reclaim_recorded_prefix(3, 3))._reclaimedBytes, 0u);
      EXPECT_EQ(append(replacement, short_payload)._queueSequence, 5u);
    }
  }

  TEST(DiskLimitedProducerLog, CapacityLimitedVolumePreservesPublicReceiveReplayAndRetry)
  {
    const auto* optIn = std::getenv("ANGARIA_ISOLATED_DISK_TEST");
    if (!optIn || std::string_view{optIn} != "1")
    {
      GTEST_SKIP() << "Set TMPDIR to a disposable small filesystem and opt in to real exhaustion";
    }

    namespace fs = std::filesystem;
    const auto volume = fs::space(fs::temp_directory_path());
    ASSERT_LE(volume.capacity, 96u * 1024 * 1024) << "Test requires an isolated volume no larger than 96 MiB";
    ASSERT_GE(volume.available, 4u * 1024 * 1024);
    support::ProducerLogDirectory directory;
    constexpr std::uint64_t extentBytes = 256 * 1024;
    constexpr std::size_t frameBytes = 60'000;

    // Keep a real allocation that can later be removed to make space for the
    // exact rejected ID. No host volume or other process supplies the pressure.
    const auto pressurePath = directory.path() / "test-reserve";
    auto pressure = require_value(angaria::detail::mapped::NativeFile::create_exclusive(pressurePath));
    require_value(pressure.reserve(1024 * 1024));

    SessionOptions options;
    options._name = "Disk volume qualification";
    options._directory = directory.path() / "session";
    options._maxLogBytes = 1024 * 1024;
    options._limits = CapacityLimits::empty().tasks(2).queues(1).source_sets(1)
                         .memberships_per_set(1).message_schemas(1);
    TaskDescriptor producerDescriptor{"Producer"};
    producerDescriptor._producerLogDiskLimited = true;
    producerDescriptor._producerLogSegmentBytes = extentBytes;
    auto created = require_value(Session::create(options, producerDescriptor));
    auto registry = created._creator.registry();
    const auto consumerId = require_value(registry.register_task(TaskDescriptor{"Consumer"}));
    SourceQueueSetDescriptor input;
    input._name = "Input";
    input._owner = consumerId;
    input._acknowledgment = AcknowledgmentMode::None;
    const auto inputId = require_value(registry.register_source_set(input));
    QueueDescriptor queue;
    queue._name = "Frames";
    queue._producer = created._creator.claim()._task;
    queue._sourceSet = inputId;
    queue._ringCapacity = 2;
    const auto queueId = require_value(registry.register_queue(queue));
    MessageDescriptor frame;
    frame._name = "Frame";
    frame._schema = {MessageType{1}, 1};
    frame._payloadProfile = PayloadProfile::BoundedBytes;
    frame._maxPayloadBytes = frameBytes;
    const auto schema = require_value(registry.register_message(frame));
    require_value(registry.activate_source_set(inputId));
    require_value(registry.activate_queue(queueId));

    auto consumer = require_value(created._session.attach_task(consumerId));
    auto receiver = require_value(consumer.open_source_set(inputId));
    auto writer = require_value(created._creator.open_writer(queueId));
    MessageHeader header;
    header._schema = schema;
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = frameBytes;
    std::array<std::byte, frameBytes> payload{};
    const MessageView outgoing{header, payload};
    const auto check_receive = [&](std::uint64_t sequence)
    {
      const auto result = receiver.receive();
      const auto* received = std::get_if<MessageView>(&result);
      ASSERT_NE(received, nullptr) << sequence;
      EXPECT_EQ(received->_header._queueSequence, sequence);
      EXPECT_EQ(received->_payload.front(), static_cast<std::byte>(sequence & 255));
    };
    PublicationId oldest;
    PublicationId rejected;
    std::uint64_t accepted{};
    for (std::uint64_t sequence = 1; sequence <= volume.capacity / frameBytes + 8; ++sequence)
    {
      payload.front() = static_cast<std::byte>(sequence & 255);
      const auto issued = require_value(created._creator.next_publication_id());
      if (sequence == 1)
      {
        oldest = issued;
      }
      const auto result = writer.send(issued, outgoing);
      if (const auto* error = std::get_if<Error>(&result))
      {
        ASSERT_EQ(error->_code, ErrorCode::LogFull) << error->_path << ": " << error->_message;
        rejected = issued;
        break;
      }
      ASSERT_EQ(std::get<PublicationOutcome>(result)._status, AcceptanceStatus::Accepted);
      ++accepted;
      if (accepted > 1)
      {
        // Keep one committed frame in the Queue so exhaustion must leave a
        // live credit return available on the full volume.
        check_receive(accepted - 1);
      }
    }
    ASSERT_GT(accepted, 4u);
    ASSERT_NE(rejected._sequence, 0u);
    EXPECT_EQ(require_value(created._creator.producer_capacity())._usedRecords, accepted);
    EXPECT_EQ(require_value(created._creator.publication_status(rejected))._status, AcceptanceStatus::Rejected);
    check_receive(accepted);

    auto archive = require_value(LogArchive::capture_live(created._session));
    EXPECT_EQ(archive.publication_count(), accepted);
    auto replay = require_value(archive.publications());
    const auto first = require_value(replay.read_next());
    ASSERT_TRUE(first);
    EXPECT_EQ(first->_message._header._publication, oldest);
    EXPECT_EQ(first->_message._payload.front(), std::byte{1});

    pressure = {};
    ASSERT_TRUE(fs::remove(pressurePath));
    ASSERT_EQ(require_value(writer.send(rejected, outgoing))._status, AcceptanceStatus::Accepted);
    check_receive(accepted + 1);
    EXPECT_EQ(require_value(created._creator.producer_capacity())._usedRecords, accepted + 1);
    EXPECT_EQ(archive.publication_count(), accepted);
    std::cout << "Known-unaccepted send at real volume exhaustion after " << accepted
              << " frames. Existing credit and replay worked, and the exact ID succeeded after freeing space.\n";
  }
}
