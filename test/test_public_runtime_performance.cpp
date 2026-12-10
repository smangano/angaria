// Current public API cost and deterministic hot-work guards. These same-process
// cycles explain wrapper cost; independent-process public/nanomsg qualification
// supplies application delivery latency and completed-throughput results.
#include "allocation_capture.h"
#include "performance_diagnostics.h"
#include "performance_samples.h"
#include "public_runtime_fixture.h"
#include "public_multi_source_fixture.h"

#if defined(ANGARIA_TEST_WRAP_GETPID)
#include "getpid_capture.h"
#endif

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <optional>
#include <variant>

#include <unistd.h>

namespace
{
  using namespace angaria;
  namespace support = angaria::test_support;
  namespace diagnostics = angaria::detail::diagnostics;
  using support::require_value;
  constexpr std::size_t cycles = 256;
  constexpr std::size_t repetitions = 5;

  struct CycleReport
  {
    bool _valid{true};
    std::uint64_t _completed{};
    std::uint64_t _checksum{};
  };

  CycleReport roundtrips(Task& producer, QueueWriter& writer, SourceQueueSet& source,
                          MessageView outgoing, bool acknowledged, std::size_t count)
  {
    CycleReport result;
    std::array<DestinationOutcome, 1> destinations;
    const auto queue = writer.id();
    for (std::size_t index = 0; index < count; ++index)
    {
      const auto issuance = producer.next_publication_id();
      const auto* publication = std::get_if<PublicationId>(&issuance);
      if (!publication)
      {
        result._valid = false;
        break;
      }
      const auto sent = writer.send(*publication, outgoing, destinations);
      const auto known = producer.publication_status(*publication, destinations);
      if (sent._status != PublicationStatus::Accepted || sent._error != ErrorCode::None ||
          known._status != PublicationStatus::Accepted || known._error != ErrorCode::None ||
          known._destinations.size() != 1 || known._destinations.front()._queue != queue)
      {
        result._valid = false;
        break;
      }
      const auto received = source.receive();
      const auto* delivery = std::get_if<Delivery>(&received);
      const auto* message = std::get_if<MessageView>(&received);
      if (acknowledged ? delivery == nullptr : message == nullptr)
      {
        result._valid = false;
        break;
      }
      const auto& view = acknowledged ? delivery->_message : *message;
      if (view._header._publication != *publication || view._header._schema != outgoing._header._schema ||
          view._header._flags != outgoing._header._flags || view._payload.size() != outgoing._payload.size() ||
          !std::equal(view._payload.begin(), view._payload.end(), outgoing._payload.begin()))
      {
        result._valid = false;
        break;
      }
      if (acknowledged && std::holds_alternative<Error>(source.acknowledge(delivery->_token)))
      {
        result._valid = false;
        break;
      }
      ++result._completed;
      result._checksum += publication->_sequence;
    }
    return result;
  }

#if defined(ANGARIA_TEST_WRAP_GETPID)
  TEST(PublicRuntimePerformance, GetpidInterceptionObservesActualCalls)
  {
    // A zero count is useful only when the interception itself is qualified.
    // Both calls still reach libc and must return the real process identity.
    support::GetpidCapture capture;
    const auto first = ::getpid();
    const auto second = ::getpid();
    const auto observed = capture.stop();
    EXPECT_GT(first, 0);
    EXPECT_EQ(first, second);
    EXPECT_EQ(observed, 2u);
  }

  TEST(PublicRuntimePerformance, LinuxHotMessagingAvoidsGetpidCallsInBothModes)
  {
    for (const bool acknowledged : {false, true})
    {
      SCOPED_TRACE(acknowledged ? "required" : "none");
      support::PublicRuntimeConfiguration configuration;
      configuration._mode = acknowledged ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
      configuration._publications = 4096;
      support::PublicRuntimeFixture fixture(configuration);
      auto& producer = fixture.created()._creator;
      auto writer = require_value(producer.open_writer(fixture.queues().front()));
      auto consumer = require_value(fixture.created()._session.attach_task(fixture.consumer_ids().front()));
      auto source = require_value(consumer.open_source_set(fixture.sources().front()));
      const auto payload = fixture.payload(127);
      const auto outgoing = fixture.message(payload);
      const auto warm = roundtrips(producer, writer, source, outgoing, acknowledged, 32);
      ASSERT_TRUE(warm._valid);
      ASSERT_EQ(warm._completed, 32u);
      CycleReport result;
      std::size_t empty{};
      std::uint64_t calls{};
      bool progressValid{};
      {
        // Setup, teardown and GoogleTest reporting are outside this scope.
        // Actual symbol interception covers ID/send/status/receive/ACK calls,
        // including empty polling that optional file counters do not see.
        support::GetpidCapture capture;
        result = roundtrips(producer, writer, source, outgoing, acknowledged, cycles);
        // Also cover owning convenience reports, repeated pins, release and
        // acknowledgment watermark queries, outside ordinary timing samples.
        const auto extra = require_value(producer.next_publication_id());
        const auto accepted = require_value(writer.send(extra, outgoing));
        const auto status = require_value(producer.publication_status(extra));
        const auto received = source.receive();
        progressValid = accepted._status == AcceptanceStatus::Accepted && status._status == AcceptanceStatus::Accepted &&
            accepted._publication == extra && status._publication == extra &&
            status._topologyRevision == accepted._topologyRevision &&
            accepted._destinations.size() == 1 && status._destinations.size() == 1 &&
            accepted._destinations[0]._queueSequence == status._destinations[0]._queueSequence;
        if (acknowledged)
        {
          const auto delivery = std::get<Delivery>(received);
          progressValid = progressValid && std::get<Delivery>(source.receive())._token == delivery._token;
          const auto before = require_value(writer.acknowledged_sequence());
          require_value(source.release(delivery._token));
          const auto redelivery = std::get<Delivery>(source.receive());
          progressValid = progressValid && redelivery._token != delivery._token &&
              require_value(writer.acknowledged_sequence()) == before;
          require_value(source.acknowledge(redelivery._token));
          progressValid = progressValid && require_value(writer.acknowledged_sequence()) == before + 1;
        }
        else
        {
          const auto unsupported = writer.acknowledged_sequence();
          const auto* error = std::get_if<Error>(&unsupported);
          progressValid = progressValid && std::holds_alternative<MessageView>(received) && error &&
              error->_code == ErrorCode::UnsupportedPolicy;
        }
        for (std::size_t index = 0; index != 10000; ++index)
        {
          empty += std::holds_alternative<ReceiveTimeout>(source.receive()) ? 1 : 0;
        }
        calls = capture.stop();
      }
      ASSERT_TRUE(result._valid);
      EXPECT_EQ(result._completed, cycles);
      EXPECT_TRUE(progressValid);
      EXPECT_EQ(empty, 10000u);
      EXPECT_EQ(calls, 0u);
    }
  }
#endif

  TEST(PublicRuntimePerformance, BufferedMessagingKeepsGateFileAndAllocationWorkOutOfBothHotPaths)
  {
    for (const bool acknowledged : {false, true})
    {
      for (const std::size_t history : {0, 128})
      {
        support::PublicRuntimeConfiguration configuration;
        configuration._mode = acknowledged ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
        configuration._publications = 4096;
        support::PublicRuntimeFixture fixture(configuration);
        auto& producer = fixture.created()._creator;
        auto writer = require_value(producer.open_writer(fixture.queues().front()));
        auto consumer = require_value(fixture.created()._session.attach_task(fixture.consumer_ids().front()));
        auto source = require_value(consumer.open_source_set(fixture.sources().front()));
        const auto payload = fixture.payload(123);
        const auto outgoing = fixture.message(payload);
        const auto warm = roundtrips(producer, writer, source, outgoing, acknowledged, history + 32);
        ASSERT_TRUE(warm._valid);
        ASSERT_EQ(warm._completed, history + 32);
        std::array<std::uint64_t, repetitions> elapsed{};
        for (std::size_t repetition = 0; repetition < repetitions; ++repetition)
        {
          diagnostics::Sample work;
          CycleReport result;
          std::uint64_t allocations{};
          const auto start = std::chrono::steady_clock::now();
          {
            support::AllocationCapture allocationCapture;
            diagnostics::Capture capture(work, diagnostics::Collection::Counts);
            result = roundtrips(producer, writer, source, outgoing, acknowledged, cycles);
            allocations = allocationCapture.stop();
          }
          elapsed[repetition] = static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
              std::chrono::steady_clock::now() - start).count());
          ASSERT_TRUE(result._valid);
          ASSERT_EQ(result._completed, cycles);
          ASSERT_GT(result._checksum, 0u);
          EXPECT_EQ(allocations, 0u);
          for (const auto counter : {diagnostics::Counter::GateAttempts, diagnostics::Counter::GateAcquisitions,
              diagnostics::Counter::PrefixScans, diagnostics::Counter::TopologyBuilds,
              diagnostics::Counter::NativeReadCalls, diagnostics::Counter::NativeMapCalls,
              diagnostics::Counter::NativeUnmapCalls, diagnostics::Counter::FileStatCalls,
              diagnostics::Counter::FileGrowCalls})
          {
            EXPECT_EQ(work._counters[static_cast<std::size_t>(counter)], 0u);
          }
        }
        std::sort(elapsed.begin(), elapsed.end());
        const auto median = elapsed[repetitions / 2];
        std::cout << "PUBLIC_RUNTIME_PERFORMANCE {\"mode\":\"" << (acknowledged ? "required" : "none")
                  << "\",\"prior_history\":" << history << ",\"warmup_cycles\":" << history + 32
                  << ",\"cycles_per_run\":" << cycles << ",\"runs\":" << repetitions
                  << ",\"median_cycle_ns\":" << static_cast<double>(median) / cycles
                  << ",\"min_cycle_ns\":" << static_cast<double>(elapsed.front()) / cycles
                  << ",\"max_cycle_ns\":" << static_cast<double>(elapsed.back()) / cycles
                  << ",\"completed_cycles_per_second\":" << cycles * 1e9 / static_cast<double>(median)
                  << ",\"scope\":\"same-process ID/send/status/receive/selectedACK; not IPC latency\"}\n";
      }
    }
  }

  TEST(PublicRuntimePerformance, WarmProducerCapacityDoesConstantWorkWithoutHeapFilesOrGate)
  {
    constexpr std::size_t queries = 8192;
    for (const std::size_t history : {0, 512})
    {
      support::PublicRuntimeFixture fixture({._ringCapacity = 512, ._publications = 4096});
      auto& producer = fixture.created()._creator;
      auto writer = require_value(producer.open_writer(fixture.queues().front()));
      const auto payload = fixture.payload(45);
      std::array<DestinationOutcome, 1> outcomes;
      for (std::size_t index = 0; index < history; ++index)
      {
        const auto id = require_value(producer.next_publication_id());
        ASSERT_EQ(writer.send(id, fixture.message(payload), outcomes)._status, PublicationStatus::Accepted);
      }

      const auto count_snapshots = [&]
      {
        std::size_t completed{};
        for (std::size_t index = 0; index < queries; ++index)
        {
          const auto result = producer.producer_capacity();
          const auto* capacity = std::get_if<ProducerCapacity>(&result);
          completed += capacity && capacity->_usedRecords == history && capacity->_usedBytes == history * 192;
        }
        return completed;
      };

      // Report warm successful queries separately from the diagnostics pass.
      std::array<double, repetitions> elapsed{};
      for (auto& nsPerQuery : elapsed)
      {
        const auto start = std::chrono::steady_clock::now();
        const auto completed = count_snapshots();
        const auto stop = std::chrono::steady_clock::now();
        ASSERT_EQ(completed, queries);
        nsPerQuery = std::chrono::duration<double, std::nano>(stop - start).count() / queries;
      }

      diagnostics::Sample work;
      std::size_t completed{};
      std::uint64_t allocations{};
      {
        support::AllocationCapture allocationCapture;
        diagnostics::Capture capture(work, diagnostics::Collection::Counts);
        completed = count_snapshots();
        allocations = allocationCapture.stop();
      }
      EXPECT_EQ(completed, queries);
      EXPECT_EQ(allocations, 0u);
      EXPECT_TRUE(work._valid);
      EXPECT_FALSE(work._overflow);
      for (const auto counter : {diagnostics::Counter::GateAttempts, diagnostics::Counter::GateAcquisitions,
          diagnostics::Counter::PrefixScans, diagnostics::Counter::TopologyBuilds,
          diagnostics::Counter::NativeReadCalls, diagnostics::Counter::NativeMapCalls,
          diagnostics::Counter::NativeUnmapCalls, diagnostics::Counter::FileStatCalls,
          diagnostics::Counter::FileGrowCalls, diagnostics::Counter::ProducerRecordDecodes})
      {
        EXPECT_EQ(work._counters[static_cast<std::size_t>(counter)], 0u)
            << diagnostics::counter_names[static_cast<std::size_t>(counter)];
      }
#if defined(ANGARIA_ENABLE_DIAGNOSTICS) && ANGARIA_ENABLE_DIAGNOSTICS
      EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::ProducerTailAcquisitions)], queries);
#endif
      std::cout << "PRODUCER_CAPACITY_PERFORMANCE {\"history_records\":" << history
                << ",\"queries_per_sample\":" << queries
                << ",\"median_ns_per_query\":" << support::median(elapsed) << ",\"samples_ns_per_query\":";
      support::write_samples(elapsed);
      std::cout << "}\n";
    }
  }

  TEST(PublicRuntimePerformance, RepeatedEmptyPublicReceiveDoesNoHeapFileOrAdministrativeWork)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      support::PublicRuntimeFixture fixture({._mode = mode});
      auto consumer = require_value(fixture.created()._session.attach_task(fixture.consumer_ids().front()));
      auto source = require_value(consumer.open_source_set(fixture.sources().front()));
      ASSERT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
      diagnostics::Sample work;
      std::size_t completed{};
      std::uint64_t allocations{};
      {
        support::AllocationCapture allocationCapture;
        diagnostics::Capture capture(work, diagnostics::Collection::Counts);
        for (std::size_t index = 0; index < 10000; ++index)
        {
          completed += std::holds_alternative<ReceiveTimeout>(source.receive()) ? 1 : 0;
        }
        allocations = allocationCapture.stop();
      }
      EXPECT_EQ(completed, 10000u);
      EXPECT_EQ(allocations, 0u);
      for (const auto counter : {diagnostics::Counter::GateAttempts, diagnostics::Counter::PrefixScans,
          diagnostics::Counter::NativeReadCalls, diagnostics::Counter::NativeMapCalls,
          diagnostics::Counter::FileStatCalls, diagnostics::Counter::FileGrowCalls})
      {
        EXPECT_EQ(work._counters[static_cast<std::size_t>(counter)], 0u);
      }
    }
  }

  TEST(PublicRuntimePerformance, IdleHigherPriorityInputsReuseOnlyAnUnchangedCut)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      support::MultiSourceConfiguration configuration;
      configuration._selection = SelectionPolicy::Strict;
      configuration._acknowledgment = mode;
      configuration._priorities = {3, 2, 1};
      support::PublicMultiSourceFixture fixture(configuration);
      auto source = fixture.open_source();
      ASSERT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));

      // The hot input may run only after both higher-priority producers have
      // been found empty. Once either advances, its message preempts the hot input.
      const auto receive = [&](std::size_t input, std::uint64_t sequence)
      {
        const auto received = source.receive();
        const auto message = support::public_message(received);
        EXPECT_EQ(message._header._queue, fixture.queues()[input]);
        EXPECT_EQ(message._header._queueSequence, sequence);
        if (const auto* delivery = std::get_if<Delivery>(&received))
        {
          require_value(source.acknowledge(delivery->_token));
        }
      };
      for (std::uint64_t sequence = 1; sequence <= 8; ++sequence)
      {
        fixture.send_value(2, static_cast<std::int64_t>(sequence));
        diagnostics::Sample work;
        {
          diagnostics::Capture capture(work, diagnostics::Collection::Counts);
          receive(2, sequence);
        }
        if (diagnostics::instrumentation_enabled)
        {
          EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::ProducerTailAcquisitions)], 3u);
          EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::SourceInputPolls)], 1u);
        }
      }
      fixture.send_value(2, 9);
      fixture.send_value(1, 10);
      receive(1, 1);
      receive(2, 9);
    }
  }

  void check_multi_input_hot_work(bool reopen)
  {
    for (const auto policy : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin, SelectionPolicy::Fair,
        SelectionPolicy::WeightedRandom})
    {
      const bool random = policy == SelectionPolicy::WeightedRandom;
      for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
      {
        for (const bool shared : {false, true})
        {
          for (const std::size_t count : {1u, 2u, 4u, 8u})
          {
            support::MultiSourceConfiguration configuration;
            configuration._selection = policy;
            configuration._acknowledgment = mode;
            configuration._sharedProducer = shared;
            // Each batch has one message per input. Equal priorities fix
            // the order for the other policies. WeightedRandom consumes a
            // permutation of the same batch, using a fixed effective seed.
            configuration._priorities.assign(count, 1);
            if (random)
            {
              configuration._randomSeed = 0;
            }
            support::PublicMultiSourceFixture fixture(configuration);
            for (std::size_t input = 0; input < count; ++input)
            {
              (void)fixture.writer(input);
            }
            auto source = fixture.open_source();
            const auto bytes = fixture.payload(321);
            const auto outgoing = fixture.message(bytes);
            const auto cycle = [&](std::size_t rounds)
            {
              std::array<DestinationOutcome, 1> destination;
              bool valid = true;
              for (std::size_t round = 0; round < rounds; ++round)
              {
                std::array<bool, 8> delivered{};
                for (std::size_t input = 0; input < count; ++input)
                {
                  const auto id = fixture.producer(input).next_publication_id();
                  const auto* publication = std::get_if<PublicationId>(&id);
                  if (!publication)
                  {
                    return false;
                  }
                  const auto sent = fixture.writer(input).send(*publication, outgoing, destination);
                  valid = valid && sent._status == PublicationStatus::Accepted && sent._error == ErrorCode::None;
                }
                for (std::size_t input = 0; input < count; ++input)
                {
                  auto result = source.receive();
                  // A shared log may legitimately need several bounded
                  // routing slices; that work is part of measured selection.
                  for (std::size_t probe = 0; probe < 256 && std::holds_alternative<ReceiveTimeout>(result); ++probe)
                  {
                    result = source.receive();
                  }
                  const auto* delivery = std::get_if<Delivery>(&result);
                  const auto* message = std::get_if<MessageView>(&result);
                  if (mode == AcknowledgmentMode::Required ? delivery == nullptr : message == nullptr)
                  {
                    return false;
                  }
                  const auto& view = delivery ? delivery->_message : *message;
                  if (random)
                  {
                    const auto found = std::find(fixture.queues().begin(), fixture.queues().end(),
                        view._header._queue.value_or(QueueId::Invalid));
                    if (found == fixture.queues().end())
                    {
                      return false;
                    }
                    const auto index = static_cast<std::size_t>(found - fixture.queues().begin());
                    valid = valid && !delivered[index];
                    delivered[index] = true;
                  }
                  else
                  {
                    valid = valid && view._header._queue == fixture.queues()[input];
                  }
                  valid = valid && view._payload.size() == bytes.size();
                  if (delivery)
                  {
                    valid = valid && std::holds_alternative<std::monostate>(source.acknowledge(delivery->_token));
                  }
                }
              }
              return valid;
            };
            ASSERT_TRUE(cycle(4));
            std::int64_t reopenNs{};
            std::int64_t catchUpNs{};
            if (reopen)
            {
              // Cold Source reconstruction is intentionally outside the hot
              // capture. Required resumes its certified prefixes; None replays
              // retained history, so catch-up is a separate measurement too.
              require_value(source.close());
              const auto reopenStart = std::chrono::steady_clock::now();
              diagnostics::Sample reopening;
              {
                diagnostics::Capture capture(reopening, diagnostics::Collection::Counts);
                source = fixture.open_source();
              }
              if (mode == AcknowledgmentMode::None && diagnostics::instrumentation_enabled)
              {
                EXPECT_GE(reopening._counters[static_cast<std::size_t>(diagnostics::Counter::ConsumerCreditRefreshes)], count);
              }
              const auto opened = std::chrono::steady_clock::now();
              reopenNs = std::chrono::duration_cast<std::chrono::nanoseconds>(opened - reopenStart).count();
              if (mode == AcknowledgmentMode::None)
              {
                std::array<std::uint64_t, 8> replayed{};
                for (std::size_t round = 0; round < 4; ++round)
                {
                  for (std::size_t input = 0; input < count; ++input)
                  {
                    const auto replay = source.receive(std::chrono::seconds{1});
                    const auto* message = std::get_if<MessageView>(&replay);
                    ASSERT_NE(message, nullptr);
                    if (random)
                    {
                      const auto found = std::find(fixture.queues().begin(), fixture.queues().end(),
                          message->_header._queue.value_or(QueueId::Invalid));
                      ASSERT_NE(found, fixture.queues().end());
                      const auto index = static_cast<std::size_t>(found - fixture.queues().begin());
                      EXPECT_EQ(message->_header._queueSequence, ++replayed[index]);
                    }
                    else
                    {
                      EXPECT_EQ(message->_header._queue, fixture.queues()[input]);
                      EXPECT_EQ(message->_header._queueSequence, round + 1);
                    }
                  }
                }
                if (random)
                {
                  for (std::size_t input = 0; input < count; ++input)
                  {
                    EXPECT_EQ(replayed[input], 4u);
                  }
                }
              }
              ASSERT_TRUE(std::holds_alternative<ReceiveTimeout>(source.receive()));
              catchUpNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                  std::chrono::steady_clock::now() - opened).count();
              // Both cases now have the same accepted/consumed workload as
              // the no-reopen control before the measured live cycles begin.
            }
            diagnostics::Sample work;
            std::uint64_t allocations{};
            bool valid{};
#if defined(ANGARIA_TEST_WRAP_GETPID)
            std::uint64_t pidCalls{};
#endif
            const auto start = std::chrono::steady_clock::now();
            {
              support::AllocationCapture allocationCapture;
              diagnostics::Capture capture(work, diagnostics::Collection::Counts);
#if defined(ANGARIA_TEST_WRAP_GETPID)
              support::GetpidCapture pidCapture;
#endif
              valid = cycle(32);
#if defined(ANGARIA_TEST_WRAP_GETPID)
              pidCalls = pidCapture.stop();
#endif
              allocations = allocationCapture.stop();
            }
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                std::chrono::steady_clock::now() - start).count();
            ASSERT_TRUE(valid);
            EXPECT_EQ(allocations, 0u);
            EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::ConsumerCreditRefreshes)], 0u);
#if defined(ANGARIA_TEST_WRAP_GETPID)
            EXPECT_EQ(pidCalls, 0u);
#endif
            for (const auto counter : {diagnostics::Counter::GateAttempts, diagnostics::Counter::GateAcquisitions,
                diagnostics::Counter::PrefixScans, diagnostics::Counter::TopologyBuilds,
                diagnostics::Counter::NativeReadCalls, diagnostics::Counter::NativeMapCalls,
                diagnostics::Counter::NativeUnmapCalls, diagnostics::Counter::FileStatCalls,
                diagnostics::Counter::FileGrowCalls})
            {
              EXPECT_EQ(work._counters[static_cast<std::size_t>(counter)], 0u);
            }
            std::cout << "MULTI_SOURCE_PERFORMANCE {\"inputs\":" << count
                      << ",\"policy\":\"" << (policy == SelectionPolicy::Strict ? "strict" :
                          policy == SelectionPolicy::RoundRobin ? "round_robin" :
                          policy == SelectionPolicy::Fair ? "fair" : "weighted_random")
                      << "\",\"acknowledgment\":\"" << (mode == AcknowledgmentMode::Required ? "required" : "none")
                      << "\",\"shared_producer\":" << (shared ? "true" : "false")
                      << ",\"resumed_after_reopen\":" << (reopen ? "true" : "false")
                      << ",\"source_reopen_ns\":" << reopenNs
                      << ",\"catch_up_ns\":" << catchUpNs
                      << ",\"completed\":" << 32 * count
                      << ",\"nanoseconds_per_publication\":" << static_cast<double>(elapsed) / (32 * count)
                      << ",\"scope\":\"same-process guard, not IPC latency; no timing threshold\"}\n";
          }
        }
      }
    }
  }

  TEST(PublicRuntimePerformance, MultiInputSelectionKeepsAllocationNativeAndGateWorkOutOfHotPath)
  {
    check_multi_input_hot_work(false);
  }

  TEST(PublicRuntimePerformance, ResumedMultiInputMessagingKeepsColdRecoveryWorkOutOfTheHotPath)
  {
    check_multi_input_hot_work(true);
  }

  TEST(PublicRuntimePerformance, LossDiscoveryAndAnchorPositioningShareOneBoundedProbeWithoutHotResourceWork)
  {
    for (const auto mode : {AcknowledgmentMode::Required, AcknowledgmentMode::None})
    {
      for (const std::size_t count : {1u, 2u})
      {
        support::MultiSourceConfiguration configuration;
        configuration._acknowledgment = mode;
        configuration._sharedProducer = true;
        configuration._priorities.assign(count, 1);
        configuration._deliveries.assign(count, DeliveryPolicy::AllowLoss);
        configuration._ringCapacity = 2;
        support::PublicMultiSourceFixture fixture(configuration);
        for (std::size_t input = 0; input < count; ++input)
        {
          for (std::int64_t value = 1; value <= 100; ++value)
          {
            fixture.send_value(input, value);
          }
        }
        auto source = fixture.open_source();
        std::uint64_t delivered{};
        std::uint64_t skipped{};
        bool empty{};
        for (std::size_t probe = 0; probe < 256; ++probe)
        {
          diagnostics::Sample work;
          std::uint64_t allocations{};
          std::optional<ReceiveResult> result;
          {
            support::AllocationCapture allocationCapture;
            diagnostics::Capture capture(work, diagnostics::Collection::Counts);
            result = source.receive();
            if (const auto* delivery = std::get_if<Delivery>(&*result))
            {
              require_value(source.acknowledge(delivery->_token));
            }
            allocations = allocationCapture.stop();
          }
          ASSERT_FALSE(std::holds_alternative<Error>(*result));
          EXPECT_EQ(allocations, 0u);
          const auto records = work._counters[static_cast<std::size_t>(diagnostics::Counter::ProducerRecordDecodes)];
          EXPECT_LE(records, 32u);
          const auto routes = work._counters[static_cast<std::size_t>(diagnostics::Counter::ProducerRouteProbes)];
          EXPECT_LE(routes, 32u);
          if (probe == 0 && diagnostics::instrumentation_enabled)
          {
            // The cold backlog cannot become "empty" or a gap until the
            // finite-cut freshness pass has examined the rest of its input.
            EXPECT_EQ(routes, 32u);
            EXPECT_EQ(records, 0u); // Already validated at Source open; routing does not decode again.
            EXPECT_TRUE(std::holds_alternative<ReceiveTimeout>(*result));
          }
          for (const auto counter : {diagnostics::Counter::GateAttempts, diagnostics::Counter::PrefixScans,
              diagnostics::Counter::TopologyBuilds, diagnostics::Counter::NativeReadCalls,
              diagnostics::Counter::NativeMapCalls, diagnostics::Counter::NativeUnmapCalls,
              diagnostics::Counter::FileStatCalls, diagnostics::Counter::FileGrowCalls})
          {
            EXPECT_EQ(work._counters[static_cast<std::size_t>(counter)], 0u);
          }
          if (const auto* gap = std::get_if<DeliveryGap>(&*result))
          {
            EXPECT_EQ(gap->_firstSequence, 1u);
            EXPECT_EQ(gap->_lastSequence, 98u);
            skipped += gap->_lastSequence - gap->_firstSequence + 1;
          }
          else if (!std::holds_alternative<ReceiveTimeout>(*result))
          {
            ++delivered;
          }
          else if (delivered == 2 * count)
          {
            empty = true;
            break;
          }
        }
        EXPECT_TRUE(empty);
        EXPECT_EQ(delivered, 2 * count);
        EXPECT_EQ(skipped + delivered, 100 * count);
      }
    }
  }

}
