// Private benchmark helpers for retry cadence and the exception-type
// boundary used by the adapter's measured-phase handlers.
#include "ipc_comparison_support.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

namespace
{
  namespace ipc = angaria::benchmarks::ipc;
  using angaria::benchmarks::BenchmarkFailure;

  TEST(IpcComparisonRetry, YieldAfterNRearmsAfterEachYield)
  {
    ipc::YieldAfterN yield{3};
    for (int cycle = 0; cycle != 2; ++cycle)
    {
      EXPECT_FALSE(yield());
      EXPECT_FALSE(yield());
      EXPECT_TRUE(yield());
    }
  }

  TEST(IpcComparisonRetry, ZeroAndOneYieldOnEveryCall)
  {
    for (const std::size_t interval : {0u, 1u})
    {
      ipc::YieldAfterN yield{interval};
      EXPECT_TRUE(yield());
      EXPECT_TRUE(yield());
    }
  }

  ipc::Options parse_options(std::initializer_list<const char*> extra, const char* profile = "nanomsg")
  {
    std::vector<std::string> arguments{"ipc_comparison", "--profile", profile, "--role", "producer",
                                       "--directory", "/unused-qualification-fixture"};
    for (const auto* argument : extra)
    {
      arguments.emplace_back(argument);
    }
    std::vector<char*> pointers;
    for (auto& argument : arguments)
    {
      pointers.push_back(argument.data());
    }
    return ipc::parse_options(static_cast<int>(pointers.size()), pointers.data());
  }

  TEST(IpcComparisonQualification, ExtendedStreamsRequireExplicitConcurrentQualification)
  {
    // Larger runs must not silently change the old bounded comparison. Warmup
    // belongs to the same attachment and must leave a nonempty measured slice.
    EXPECT_THROW((void)parse_options({"--messages", "129"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--history", "129"}), BenchmarkFailure);
    const auto options = parse_options({"--qualification", "1", "--messages", "262144",
        "--history", "65536", "--warmup-messages", "8192", "--pacing-spin", "1"});
    EXPECT_TRUE(options._qualification);
    EXPECT_TRUE(options._pacingSpin);
    EXPECT_EQ(options._messages, 262144u);
    EXPECT_EQ(options._history, 65536u);
    EXPECT_EQ(options._warmupMessages, 8192u);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--messages", "262145"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--history", "65537"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--warmup-messages", "16"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--scenario", "backlog"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "true"}), BenchmarkFailure);
  }

  TEST(IpcComparisonQualification, PublicProfilesAreExplicitAndSupersededEnginesAreRejected)
  {
    // Current public admission has distinct evidence labels. Historical runs
    // retain their source commit; aliases must not silently select a new engine.
    for (const auto* profile : {"public-recorded", "public-acknowledged",
                                "public-send-recorded", "public-send-acknowledged"})
    {
      const auto options = parse_options({"--qualification", "1"}, profile);
      EXPECT_TRUE(ipc::is_public(options._profile));
      EXPECT_FALSE(ipc::is_recorded(options._profile));
      EXPECT_EQ(ipc::profile_name(options._profile), profile);
      EXPECT_THROW((void)parse_options({}, profile), BenchmarkFailure);
    }
    EXPECT_THROW((void)parse_options({"--qualification", "1"}, "angaria"), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1"}, "recorded-spsc"), BenchmarkFailure);
  }

  TEST(IpcComparisonQualification, OrdinaryAcceptedSendAvoidsStatusWhileHistoricalWorkloadKeepsIt)
  {
    // This is the actual benchmark adapter's guarded callback boundary, using
    // a known successful API report. The new workload must not call status;
    // the historical workload must still include exactly that extra lookup.
    angaria::PublicationReport accepted;
    accepted._status = angaria::PublicationStatus::Accepted;
    accepted._error = angaria::ErrorCode::None;
    for (const auto* name : {"public-recorded", "public-acknowledged",
                             "public-send-recorded", "public-send-acknowledged"})
    {
      const auto profile = parse_options({"--qualification", "1"}, name)._profile;
      unsigned lookups{};
      const auto result = ipc::settle_public_send(profile, accepted,
          [&]
          {
            ++lookups;
            return accepted;
          });
      EXPECT_EQ(lookups, ipc::is_public_send(profile) ? 0u : 1u);
      EXPECT_EQ(result._lookedUp, !ipc::is_public_send(profile));
      EXPECT_FALSE(result._uncertain);
      EXPECT_EQ(result._report._status, angaria::PublicationStatus::Accepted);
      EXPECT_EQ(ipc::is_acknowledged(profile), std::string_view{name}.ends_with("acknowledged"));
    }
  }

  TEST(IpcComparisonQualification, OrdinaryUncertainSendResolvesTheSameReportBeforeCompletion)
  {
    // A simulated uncertain send uses the same retained publication identity
    // in the status callback. A resolved error/absence remains an error; it
    // cannot be treated as acceptance or create a replacement ID.
    angaria::PublicationId publication;
    publication._sequence = 17;
    publication._producer._incarnation = 3;
    std::array<angaria::DestinationOutcome, 1> destinations;
    destinations[0]._queue = angaria::QueueId{1};
    destinations[0]._status = angaria::DestinationStatus::Accepted;
    destinations[0]._reason = angaria::ErrorCode::None;
    destinations[0]._queueSequence = 9;
    angaria::PublicationReport accepted{publication, angaria::PublicationStatus::Accepted,
        4, destinations, 1, angaria::ErrorCode::None};
    for (const auto* name : {"public-send-recorded", "public-send-acknowledged"})
    {
      const auto profile = parse_options({"--qualification", "1"}, name)._profile;
      for (const auto code : {angaria::ErrorCode::OutcomeUnknown, angaria::ErrorCode::IoError})
      {
        const angaria::PublicationReport uncertain{publication, angaria::PublicationStatus::OutcomeUnknown,
            0, {}, 0, code};
        unsigned lookups{};
        const auto resolved = ipc::settle_public_send(profile, uncertain,
            [&]
            {
              ++lookups;
              EXPECT_EQ(uncertain._publication, publication);
              return accepted;
            });
        EXPECT_EQ(lookups, 1u);
        EXPECT_TRUE(resolved._lookedUp);
        EXPECT_TRUE(resolved._uncertain);
        EXPECT_NO_THROW(angaria::benchmarks::check_report(resolved._report, publication, angaria::QueueId{1}));
        EXPECT_EQ(resolved._report._destinations.front()._queueSequence, 9u);

        const auto absent = ipc::settle_public_send(profile, uncertain,
            [&]
            {
              return angaria::PublicationReport{publication, angaria::PublicationStatus::Rejected,
                  4, {}, 0, angaria::ErrorCode::None};
            });
        EXPECT_THROW(angaria::benchmarks::check_report(absent._report, publication, angaria::QueueId{1}),
                     BenchmarkFailure);
        EXPECT_THROW((void)ipc::settle_public_send(profile, uncertain,
            []() -> angaria::PublicationReport
            {
              throw BenchmarkFailure{angaria::Error{angaria::ErrorCode::IoError, "failed status", "fixture"}};
            }), BenchmarkFailure);
      }
    }
  }

  TEST(IpcComparisonQualification, CreditRejectionAndInvalidBuffersNeverTriggerStatusResolution)
  {
    // QueueFull is known backpressure, and an undersized output buffer is a
    // caller failure. Neither justifies adding a lookup to a normal send or
    // masking that failure with another accepted publication's status.
    for (const auto* name : {"public-recorded", "public-acknowledged",
                             "public-send-recorded", "public-send-acknowledged"})
    {
      const auto profile = parse_options({"--qualification", "1"}, name)._profile;
      for (const auto code : {angaria::ErrorCode::QueueFull, angaria::ErrorCode::OutputBufferTooSmall})
      {
        const angaria::PublicationReport sent{{}, code == angaria::ErrorCode::QueueFull ?
            angaria::PublicationStatus::Rejected : angaria::PublicationStatus::OutcomeUnknown,
            0, {}, 1, code};
        unsigned lookups{};
        const auto result = ipc::settle_public_send(profile, sent,
            [&]
            {
              ++lookups;
              return sent;
            });
        EXPECT_EQ(lookups, 0u);
        EXPECT_FALSE(result._lookedUp);
        EXPECT_FALSE(result._uncertain);
        EXPECT_EQ(result._report._error, code);
      }
    }
  }

  TEST(IpcComparisonQualification, ConsumerWorkAndPauseHaveExplicitMeasuredBounds)
  {
    const auto options = parse_options({"--qualification", "1", "--warmup-messages", "4",
        "--processing-delay-ns", "1000", "--pause-at", "3", "--pause-ns", "20000000"});
    EXPECT_EQ(options._processingDelayNs, 1000u);
    EXPECT_EQ(options._pauseAt, 3u);
    EXPECT_EQ(options._pauseNs, 20000000u);
    EXPECT_THROW((void)parse_options({"--warmup-messages", "1"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--pacing-spin", "1"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--pause-at", "3"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--pause-ns", "1"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--warmup-messages", "4",
        "--pause-at", "12", "--pause-ns", "1"}), BenchmarkFailure);
    EXPECT_THROW((void)parse_options({"--qualification", "1", "--budget-ms", "1",
        "--processing-delay-ns", "1000000"}), BenchmarkFailure);
  }

  TEST(IpcComparisonQualification, ResourceWindowsSubtractEveryCounterAndRejectRegression)
  {
    // Independent snapshots demonstrate that warmup counters disappear from
    // both CPU categories and faults, rather than only from a combined total.
    const ipc::ProcessResources start{100, 200, 3, 4};
    const auto delta = ipc::resource_difference({500, 900, 8, 6}, start);
    EXPECT_EQ(delta._userNs, 400u);
    EXPECT_EQ(delta._systemNs, 700u);
    EXPECT_EQ(delta._minorFaults, 5u);
    EXPECT_EQ(delta._majorFaults, 2u);
    EXPECT_THROW((void)ipc::resource_difference({99, 900, 8, 6}, start), BenchmarkFailure);
    EXPECT_THROW((void)ipc::resource_difference({500, 199, 8, 6}, start), BenchmarkFailure);
    EXPECT_THROW((void)ipc::resource_difference({500, 900, 2, 6}, start), BenchmarkFailure);
    EXPECT_THROW((void)ipc::resource_difference({500, 900, 8, 3}, start), BenchmarkFailure);
  }

  TEST(IpcComparisonDeadlines, ExpirationGuardsHaveTheirOwnExceptionType)
  {
    // The sampled monotonic instant is already reached. No elapsed-time
    // threshold or sleep is needed to establish the expired deadline.
    const auto expired = ipc::monotonic_ns();
    ASSERT_GT(expired, 0u);
    EXPECT_THROW(ipc::check_deadline(expired), ipc::DeadlineExceeded);
    EXPECT_THROW((void)ipc::remaining_ms(expired), ipc::DeadlineExceeded);
    // The target is valid (strictly before its deadline), but the deadline has
    // elapsed by the time this wait checks the clock.
    EXPECT_THROW((void)ipc::wait_until(0, expired), ipc::DeadlineExceeded);
    EXPECT_THROW((void)ipc::spin_until(0, expired), ipc::DeadlineExceeded);
  }

  TEST(IpcComparisonDeadlines, InvalidScheduleAfterExpirationRetainsItsFailureCause)
  {
    ASSERT_THROW(ipc::check_deadline(0), ipc::DeadlineExceeded);
    // A malformed target is not a normal work-budget stop, even though that
    // target/deadline is also in the past.
    EXPECT_THROW((void)ipc::wait_until(0, 0), BenchmarkFailure);
    EXPECT_THROW((void)ipc::spin_until(0, 0), BenchmarkFailure);
  }

  TEST(IpcComparisonDeadlines, InvalidClockRangeAfterExpirationRetainsItsFailureCause)
  {
    ASSERT_THROW(ipc::check_deadline(0), ipc::DeadlineExceeded);
    timespec invalid{};
    invalid.tv_nsec = 1'000'000'000L;
    EXPECT_THROW((void)ipc::timespec_ns(invalid), BenchmarkFailure);
    EXPECT_THROW((void)ipc::deadline_ns(std::numeric_limits<std::uint64_t>::max(), 1),
                 BenchmarkFailure);
  }

  TEST(IpcComparisonDeadlines, CorruptPayloadAfterExpirationRetainsItsFailureCause)
  {
    // Independent valid wire bytes: version/producer=1, flags=0, sequence=1,
    // scheduled=32, logical-start=48, followed by the specified body pattern.
    std::array<std::byte, 64> payload{};
    payload[0] = std::byte{1};
    payload[2] = std::byte{1};
    payload[8] = std::byte{1};
    payload[16] = std::byte{32};
    payload[24] = std::byte{48};
    for (std::size_t index = 32; index < payload.size(); ++index)
    {
      payload[index] = static_cast<std::byte>(1 + index);
    }
    ASSERT_NO_THROW((void)ipc::validate_payload(payload, 1));
    ASSERT_THROW(ipc::check_deadline(0), ipc::DeadlineExceeded);
    payload[42] ^= std::byte{1};
    EXPECT_THROW((void)ipc::validate_payload(payload, 1), BenchmarkFailure);
  }

  TEST(IpcComparisonDeadlines, PublicationErrorAfterExpirationRetainsItsFailureCause)
  {
    ASSERT_THROW(ipc::check_deadline(0), ipc::DeadlineExceeded);
    // Exercise the adapter's real PublicationReport error handling. A late
    // native I/O failure must not acquire the deadline-exhaustion type.
    angaria::PublicationReport failed;
    failed._error = angaria::ErrorCode::IoError;
    EXPECT_THROW(angaria::benchmarks::check_report(failed, {}, {}), BenchmarkFailure);
  }
}
