// Compare explicit reclamation against the same disk-limited Queue with full
// history. Both lanes follow the same Source close/reopen schedule and validate
// every delivery. Timings are observations. Only correctness and retained file
// bounds affect pass/fail.
#include "angaria/log.h"
#include "performance_samples.h"
#include "producer_log_fixture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

#include <sys/stat.h>

namespace
{
  using namespace angaria;
  namespace fs = std::filesystem;
  namespace support = angaria::test_support;
  using support::require_value;
  using Clock = std::chrono::steady_clock;

  constexpr std::size_t repetitions = 3;
  constexpr std::size_t batches = 12;
  constexpr std::size_t messages_per_batch = 512;
  constexpr std::size_t messages = batches * messages_per_batch;
  constexpr std::size_t payload_bytes = 1024;
  constexpr std::uint64_t extent_bytes = 32 * 1024;

  struct CycleSample
  {
    std::uint64_t _transportNs{};
    std::uint64_t _reclaimNs{};
    std::uint64_t _reopenNs{};
    std::uint64_t _catchupNs{};
    std::uint64_t _catchupRecords{};
    std::uint64_t _retainedFirst{};
    std::uint64_t _beforeBytes{};
    std::uint64_t _afterBytes{};
    std::uint64_t _removedBytes{};
  };

  struct Attempt
  {
    std::array<CycleSample, batches> _cycles;
    std::array<std::uint64_t, messages> _deliveryNs;
    std::uint64_t _elapsedNs{};
    std::uint64_t _transportNs{};
    std::uint64_t _directoryAllocatedBytes{};
  };

  std::uint64_t elapsed_ns(Clock::time_point start, Clock::time_point end = Clock::now())
  {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
  }

  std::uint64_t storage_bytes(Task& producer)
  {
    const auto usage = require_value(producer.producer_capacity());
    if (!usage._allocatedBytes)
    {
      throw std::runtime_error("Disk-limited producer did not report its allocated storage");
    }
    return *usage._allocatedBytes;
  }

  std::uint64_t allocated_blocks(const fs::path& directory, TaskId producer)
  {
    const auto name = "producer-" + std::to_string(static_cast<std::uint16_t>(producer)) + ".messages.ang";
    std::uint64_t bytes{};
    for (const auto& entry : fs::directory_iterator(directory))
    {
      const auto file = entry.path().filename().string();
      if (file == name || file.starts_with(name + ".segment-") || file.starts_with(name + ".index-"))
      {
        struct stat info{};
        if (::stat(entry.path().c_str(), &info) != 0 || info.st_blocks < 0)
        {
          throw std::runtime_error("Cannot read allocated producer filesystem blocks");
        }
        bytes += static_cast<std::uint64_t>(info.st_blocks) * 512;
      }
    }
    return bytes;
  }

  void verify_frame(const ReceiveResult& incoming, std::uint64_t sequence, PublicationId publication,
                    const std::array<std::byte, payload_bytes>& expected)
  {
    if (const auto* error = std::get_if<Error>(&incoming))
    {
      throw std::runtime_error(error->_path + ": " + error->_message);
    }
    const auto* message = std::get_if<MessageView>(&incoming);
    if (!message || message->_header._publication != publication || message->_header._queueSequence != sequence ||
        !std::ranges::equal(message->_payload, expected))
    {
      throw std::runtime_error("Recorded delivery changed publication, Queue sequence or payload");
    }
  }

  Attempt run_attempt(bool reclaim)
  {
    support::ProducerLogDirectory temporary;
    SessionOptions options;
    options._name = "Recorded retention measurement";
    options._directory = temporary.path() / "session";
    options._maxLogBytes = 1024 * 1024;
    options._limits = CapacityLimits::empty().tasks(2).queues(1).source_sets(1)
                         .memberships_per_set(1).message_schemas(1);
    TaskDescriptor recorder{"Recorder"};
    recorder._producerLogDiskLimited = true;
    recorder._producerLogSegmentBytes = extent_bytes;
    auto created = require_value(Session::create(options, recorder));
    auto& producer = created._creator;
    auto registry = producer.registry();
    const auto consumerId = require_value(registry.register_task(TaskDescriptor{"Consumer"}));
    SourceQueueSetDescriptor input;
    input._name = "Input";
    input._owner = consumerId;
    input._acknowledgment = AcknowledgmentMode::None;
    const auto inputId = require_value(registry.register_source_set(input));
    QueueDescriptor queue;
    queue._name = "Frames";
    queue._producer = producer.claim()._task;
    queue._sourceSet = inputId;
    queue._ringCapacity = 1;
    const auto queueId = require_value(registry.register_queue(queue));
    MessageDescriptor frame;
    frame._name = "Frame";
    frame._schema = {MessageType{1}, 1};
    frame._payloadProfile = PayloadProfile::BoundedBytes;
    frame._maxPayloadBytes = payload_bytes;
    const auto schema = require_value(registry.register_message(frame));
    require_value(registry.activate_source_set(inputId));
    require_value(registry.activate_queue(queueId));

    auto consumer = require_value(created._session.attach_task(consumerId));
    auto source = require_value(consumer.open_source_set(inputId));
    auto writer = require_value(producer.open_writer(queueId));
    MessageHeader header;
    header._schema = schema;
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = payload_bytes;
    std::array<std::byte, payload_bytes> payload;
    payload.fill(std::byte{0xd1});
    const MessageView outgoing{header, payload};
    std::array<PublicationId, messages> ids;
    std::array<DestinationOutcome, 1> outcomes;
    Attempt attempt{};
    const auto started = Clock::now();
    std::uint64_t first = 1;
    for (std::size_t batch = 0; batch < batches; ++batch)
    {
      auto& cycle = attempt._cycles[batch];
      const std::uint64_t begin = batch * messages_per_batch + 1;
      const std::uint64_t end = begin + messages_per_batch - 1;
      const auto batchStarted = Clock::now();
      for (auto sequence = begin; sequence <= end; ++sequence)
      {
        std::memcpy(payload.data(), &sequence, sizeof(sequence));
        const auto messageStarted = Clock::now();
        const auto id = require_value(producer.next_publication_id());
        ids[sequence - 1] = id;
        const auto sent = writer.send(id, outgoing, outcomes);
        if (sent._status != PublicationStatus::Accepted || sent._error != ErrorCode::None ||
            sent._publication != id || outcomes.front()._queue != queueId ||
            outcomes.front()._queueSequence != sequence)
        {
          throw std::runtime_error("Recorded send failed to accept the matching fresh Queue sequence");
        }
        const auto received = source.receive();
        attempt._deliveryNs[sequence - 1] = elapsed_ns(messageStarted);
        verify_frame(received, sequence, id, payload);
      }
      cycle._transportNs = elapsed_ns(batchStarted);
      attempt._transportNs += cycle._transportNs;
      require_value(source.close());
      cycle._beforeBytes = storage_bytes(producer);
      if (reclaim)
      {
        const auto reclaimStarted = Clock::now();
        const auto result = require_value(writer.reclaim_recorded_prefix(end));
        cycle._reclaimNs = elapsed_ns(reclaimStarted);
        cycle._removedBytes = result._reclaimedBytes;
        first = result._retained._firstQueueSequence;
        EXPECT_TRUE(result._retained._hasExpiredHistory);
        EXPECT_EQ(result._retained._lastQueueSequence, end);
        EXPECT_GT(first, begin);
        EXPECT_GT(cycle._removedBytes, 0u);
      }
      cycle._afterBytes = storage_bytes(producer);
      EXPECT_LE(cycle._afterBytes, cycle._beforeBytes);
      EXPECT_EQ(cycle._afterBytes + cycle._removedBytes, cycle._beforeBytes);
      cycle._retainedFirst = first;
      if (first == 0 || first > end)
      {
        throw std::runtime_error("Reclamation produced an invalid retained Queue range");
      }

      // A replacement None Source starts at the retained floor. Count and
      // verify that catch-up independently so old frames never inflate rate.
      const auto openStarted = Clock::now();
      source = require_value(consumer.open_source_set(inputId));
      cycle._reopenNs = elapsed_ns(openStarted);
      const auto replayStarted = Clock::now();
      for (auto sequence = first; sequence <= end; ++sequence)
      {
        std::memcpy(payload.data(), &sequence, sizeof(sequence));
        verify_frame(source.receive(), sequence, ids[sequence - 1], payload);
        ++cycle._catchupRecords;
      }
      cycle._catchupNs = elapsed_ns(replayStarted);
    }
    attempt._elapsedNs = elapsed_ns(started);
    require_value(source.close());

    const auto retained = require_value(writer.recorded_retained_range());
    EXPECT_EQ(retained._firstQueueSequence, first);
    EXPECT_EQ(retained._firstPublication, ids[first - 1]);
    EXPECT_EQ(retained._lastPublication, ids.back());
    if (reclaim)
    {
      EXPECT_TRUE(support::has_error(producer.publication_status(ids.front()), ErrorCode::HistoryUnavailable));
    }
    EXPECT_EQ(require_value(producer.publication_status(ids[first - 1]))._status, AcceptanceStatus::Accepted);

    // Check real allocated filesystem blocks after releasing all Source views
    // and compare with the producer's reported file reservation separately.
    attempt._directoryAllocatedBytes = allocated_blocks(options._directory, producer.claim()._task);
    auto archive = require_value(LogArchive::capture_live(created._session));
    EXPECT_EQ(archive.publication_count(), messages - first + 1);
    auto cursor = require_value(archive.publications());
    const auto oldest = require_value(cursor.read_next());
    EXPECT_TRUE(oldest && oldest->_message._header._publication == ids[first - 1]);
    return attempt;
  }

  std::uint64_t delivery_p99(const Attempt& attempt)
  {
    auto ordered = attempt._deliveryNs;
    constexpr auto percentile = (messages * 99 + 99) / 100 - 1;
    std::ranges::nth_element(ordered, ordered.begin() + percentile);
    return ordered[percentile];
  }

  std::uint64_t high_water(const Attempt& attempt)
  {
    return std::ranges::max_element(attempt._cycles, {}, &CycleSample::_beforeBytes)->_beforeBytes;
  }

  void write_attempt(std::string_view lane, std::size_t repetition, const Attempt& attempt)
  {
    std::cout << "RETENTION_ATTEMPT {\"lane\":\"" << lane << "\",\"rep\":" << repetition
              << ",\"completed_messages\":" << messages << ",\"elapsed_ns\":" << attempt._elapsedNs
              << ",\"transport_ns\":" << attempt._transportNs << ",\"filesystem_allocated_bytes\":"
              << attempt._directoryAllocatedBytes << ",\"delivery_ns\":";
    support::write_samples(attempt._deliveryNs);
    std::cout << ",\"cycles\":[";
    for (std::size_t index = 0; index < attempt._cycles.size(); ++index)
    {
      const auto& cycle = attempt._cycles[index];
      std::cout << (index == 0 ? "" : ",") << "{\"transport_ns\":" << cycle._transportNs
                << ",\"reclaim_ns\":" << cycle._reclaimNs << ",\"reopen_ns\":" << cycle._reopenNs
                << ",\"catchup_ns\":" << cycle._catchupNs << ",\"catchup_records\":" << cycle._catchupRecords
                << ",\"retained_first\":" << cycle._retainedFirst << ",\"allocated_before_bytes\":" << cycle._beforeBytes
                << ",\"allocated_after_bytes\":" << cycle._afterBytes << ",\"removed_bytes\":" << cycle._removedBytes << '}';
    }
    std::cout << "]}\n";
  }

  void write_summary(std::string_view lane, const std::array<Attempt, repetitions>& attempts)
  {
    std::array<double, repetitions> completeRates{}, transportRates{}, deliveryP99Us{}, maxReclaimUs{}, maxReopenUs{},
        highWaterBytes{}, finalBytes{}, allocatedBlocksBytes{};
    for (std::size_t index = 0; index < attempts.size(); ++index)
    {
      const auto& attempt = attempts[index];
      completeRates[index] = messages * 1e9 / static_cast<double>(attempt._elapsedNs);
      transportRates[index] = messages * 1e9 / static_cast<double>(attempt._transportNs);
      deliveryP99Us[index] = static_cast<double>(delivery_p99(attempt)) / 1000;
      maxReclaimUs[index] = static_cast<double>(
          std::ranges::max_element(attempt._cycles, {}, &CycleSample::_reclaimNs)->_reclaimNs) / 1000;
      maxReopenUs[index] = static_cast<double>(
          std::ranges::max_element(attempt._cycles, {}, &CycleSample::_reopenNs)->_reopenNs) / 1000;
      highWaterBytes[index] = static_cast<double>(high_water(attempt));
      finalBytes[index] = static_cast<double>(attempt._cycles.back()._afterBytes);
      allocatedBlocksBytes[index] = static_cast<double>(attempt._directoryAllocatedBytes);
    }
    std::cout << "RETENTION_SUMMARY {\"lane\":\"" << lane << "\",\"completed_messages_per_second\":"
              << support::median(completeRates) << ",\"transport_messages_per_second\":" << support::median(transportRates)
              << ",\"delivery_p99_us\":" << support::median(deliveryP99Us) << ",\"reclaim_max_us\":"
              << support::median(maxReclaimUs) << ",\"source_open_max_us\":" << support::median(maxReopenUs)
              << ",\"producer_high_water_bytes\":" << support::median(highWaterBytes) << ",\"producer_final_bytes\":"
              << support::median(finalBytes) << ",\"filesystem_allocated_bytes\":" << support::median(allocatedBlocksBytes)
              << "}\n";
  }

  TEST(RecordedRetentionPerformance, PeriodicReclaimBoundsDiskWhilePreservingVerifiedDelivery)
  {
    std::array<Attempt, repetitions> baseline, reclamation;
    std::cout << std::fixed << std::setprecision(3);
    for (std::size_t repetition = 0; repetition < repetitions; ++repetition)
    {
      const auto run = [&](bool reclaim)
      {
        auto& result = reclaim ? reclamation[repetition] : baseline[repetition];
        result = run_attempt(reclaim);
        write_attempt(reclaim ? "reclaim" : "baseline", repetition + 1, result);
      };
      run(repetition % 2 == 1);
      run(repetition % 2 == 0);
      EXPECT_LT(high_water(reclamation[repetition]), baseline[repetition]._cycles.back()._afterBytes / 4);
      EXPECT_LT(reclamation[repetition]._directoryAllocatedBytes, baseline[repetition]._directoryAllocatedBytes / 4);
    }
    write_summary("baseline", baseline);
    write_summary("reclaim", reclamation);
  }
}
