// These are real process-interruption tests of the private, frozen-catalog
// seam. Public setup/TOML examples live in the public runtime suites. Pipe
// barriers report kill points and tokens; they never transport messages.
#include "recorded_loss_fixture.h"
#include "native_process.h"
#include "result_assertions.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#ifndef ANGARIA_RECORDED_LOSS_WORKER
#error ANGARIA_RECORDED_LOSS_WORKER must name the independent loss worker
#endif

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;

  struct LossStop
  {
    bool _acknowledged;
    bool _shared;
    std::string _operation;
    const char* _point;
    bool _committed;
    std::string _name;
  };

  std::vector<LossStop> loss_stops()
  {
    struct Boundary
    {
      const char* _point;
      const char* _name;
      bool _committed;
    };
    const std::array gapBoundaries{
        Boundary{"partial-image", "PartialImage", false}, Boundary{"image", "ImageWritten", false},
        Boundary{"before-selector", "BeforeSelector", false}, Boundary{"selector", "Selector", true},
        Boundary{"partial-gap", "PartialGap", true}, Boundary{"gap", "GapInstalled", true},
        Boundary{"partial-input", "PartialInput", true}, Boundary{"input", "InputInstalled", true},
        Boundary{"partial-source", "PartialSource", true}, Boundary{"source", "SourceInstalled", true},
        Boundary{"before-applied", "BeforeApplied", true}, Boundary{"applied", "Applied", true}};
    const std::array messageBoundaries{
        Boundary{"before-selector", "BeforeSelector", false}, Boundary{"selector", "Selector", true},
        Boundary{"partial-input", "PartialInput", true}, Boundary{"partial-source", "PartialSource", true},
        Boundary{"applied", "Applied", true}};
    const std::array resolutionBoundaries{
        Boundary{"before-selector", "BeforeSelector", false}, Boundary{"selector", "Selector", true},
        Boundary{"partial-receipt", "PartialReceipt", true}, Boundary{"partial-input", "PartialInput", true},
        Boundary{"partial-source", "PartialSource", true}, Boundary{"applied", "Applied", true}};
    std::vector<LossStop> stops;
    for (const bool acknowledged : {false, true})
    {
      for (const bool shared : {false, true})
      {
        const auto profile = std::string{acknowledged ? "Required" : "None"} + (shared ? "Shared" : "Distinct");
        for (const auto& boundary : gapBoundaries)
        {
          stops.push_back({acknowledged, shared, "gap", boundary._point, boundary._committed,
              profile + "_Gap_" + boundary._name});
        }
        for (const auto& boundary : messageBoundaries)
        {
          stops.push_back({acknowledged, shared, "anchor", boundary._point, boundary._committed,
              profile + "_Anchor_" + boundary._name});
        }
        if (acknowledged)
        {
          for (const auto* operation : {"ack", "release"})
          {
            for (const auto& boundary : resolutionBoundaries)
            {
              stops.push_back({true, shared, operation, boundary._point, boundary._committed,
                  profile + "_" + operation + "_" + boundary._name});
            }
          }
        }
        else
        {
          for (const auto& boundary : messageBoundaries)
          {
            if (std::string{boundary._point} != "partial-input")
            {
              stops.push_back({false, shared, "marker", boundary._point, boundary._committed,
                  profile + "_MarkerOtherInput_" + boundary._name});
            }
          }
        }
      }
    }
    return stops;
  }

  std::vector<std::string> worker(const std::filesystem::path& directory, const LossStop& stop,
      const char* operation = nullptr, const char* point = nullptr)
  {
    return {ANGARIA_RECORDED_LOSS_WORKER, directory.string(), stop._acknowledged ? "required" : "none",
        stop._shared ? "shared" : "distinct", operation ? operation : stop._operation,
        point ? point : stop._point};
  }

  using Publications = std::array<std::vector<PublicationId>, 2>;

  Publications seed_messages(std::vector<recorded::RecordedProducer>& senders,
      const recorded::RecordedSourceOptions& options, bool markerOnly)
  {
    Publications publications;
    for (std::uint64_t sequence = 1; sequence <= 6; ++sequence)
    {
      publications[0].push_back(support::send_recovery_value(senders[0], options._inputs[0], sequence));
    }
    if (!markerOnly)
    {
      for (std::uint64_t sequence = 1; sequence <= 2; ++sequence)
      {
        publications[1].push_back(support::send_recovery_value(senders[1], options._inputs[1], 100 + sequence));
      }
    }
    return publications;
  }

  void expect_gap(const DeliveryGap& gap, QueueId queue, std::uint64_t first = 1, std::uint64_t last = 4)
  {
    EXPECT_EQ(gap._queue, queue);
    EXPECT_EQ(gap._firstSequence, first);
    EXPECT_EQ(gap._lastSequence, last);
  }

  void check_message(recorded::RecordedSource& source, const recorded::RecordedReceive& result,
      const recorded::RecordedSourceOptions& options, const Publications& publications,
      std::array<std::uint64_t, 2>& next)
  {
    ASSERT_FALSE(std::holds_alternative<DeliveryGap>(result));
    const auto* delivery = std::get_if<Delivery>(&result);
    const auto message = delivery ? delivery->_message : std::get<MessageView>(result);
    ASSERT_TRUE(message._header._queue);
    const auto input = *message._header._queue == options._inputs[0]._queue ? 0u : 1u;
    ASSERT_EQ(*message._header._queue, options._inputs[input]._queue);
    const auto sequence = next[input]++;
    ASSERT_LE(sequence, publications[input].size());
    EXPECT_EQ(message._header._queueSequence, sequence);
    EXPECT_EQ(message._header._publication, publications[input][sequence - 1]);
    const auto codec = support::recorded_queue_codec(options._inputs[input]);
    EXPECT_EQ(std::get<std::uint64_t>(require_value(codec.decode(message._payload))[0]), 100 * input + sequence);
    if (delivery)
    {
      require_value(source.acknowledge(delivery->_token, support::recorded_test_time(-61)));
    }
  }

  class RecordedLossDeath : public testing::TestWithParam<LossStop>
  {
  };
}

TEST_P(RecordedLossDeath, SelectedLossProgressSurvivesWithoutCertifyingSkippedMessages)
{
  const auto stop = GetParam();
  support::ProducerLogDirectory directory;
  const bool markerOnly = stop._operation == "marker";
  const auto options = support::loss_source_options(directory.path(), stop._acknowledged, stop._shared, markerOnly);
  auto senders = support::create_recovery_senders(options);
  const auto descriptors = support::loss_descriptor_bytes(options._inputs[0]);
  auto publications = seed_messages(senders, options, markerOnly);
  EXPECT_EQ(support::loss_descriptor_bytes(options._inputs[0]), descriptors);
  support::NativeProcess child{worker(directory.path(), stop)};
  child.expect('O');
  const auto incarnation = child.receive<std::uint64_t>();
  std::optional<DeliveryToken> previous;
  if (stop._operation != "gap")
  {
    child.expect('G');
    expect_gap(child.receive<DeliveryGap>(), options._inputs[0]._queue);
    if (stop._operation == "ack" || stop._operation == "release")
    {
      child.expect('D');
      previous = child.receive<DeliveryToken>();
      ASSERT_EQ(previous->_queue, options._inputs[0]._queue);
      ASSERT_EQ(previous->_sequence, 5u);
    }
  }
  child.expect('P');
  const auto generation = child.receive<std::uint64_t>();
  if (markerOnly)
  {
    publications[1].push_back(support::send_recovery_value(senders[1], options._inputs[1], 101));
  }
  child.proceed();
  child.expect('R');
  expect_error(recorded::RecordedSource::open(options), ErrorCode::OwnershipBusy);
  child.terminate();

  const bool gapCommitted = stop._operation != "gap" || stop._committed;
  const bool terminal = stop._operation == "ack" && stop._committed;
  const bool resolution = stop._operation == "ack" || stop._operation == "release";
  const bool pendingNotification = gapCommitted &&
      (stop._operation == "gap" || ((stop._operation == "anchor" || markerOnly) && !stop._committed));
  {
    // Inspect the selected after-state before replacement releases an old pin.
    // This distinguishes a precommit stop from an ACK later cleaned up safely.
    auto progress = require_value(recorded::ProgressStore::open(support::loss_progress_options(options)));
    const auto snapshot = require_value(progress.snapshot());
    const auto input = require_value(progress.input(0));
    EXPECT_EQ(snapshot._generation, generation + (stop._committed ? 1u : 0u));
    EXPECT_EQ(input._gapCount, gapCommitted ? 1u : 0u);
    EXPECT_EQ(input._restartFloor, gapCommitted ? 5u : 0u);
    EXPECT_EQ(input._resolved, terminal ? 5u : gapCommitted ? 4u : 0u);
    EXPECT_EQ(input._acknowledged, 0u);
    EXPECT_EQ(input._firstLoss, gapCommitted ? 1u : 0u);
    EXPECT_EQ(snapshot._source._pendingGapInput, pendingNotification ? 0u : recorded::progress_no_index);
    const bool pin = stop._acknowledged &&
        (resolution ? !stop._committed : stop._operation == "anchor" && stop._committed);
    EXPECT_EQ(snapshot._source._pinSequence, pin ? 5u : 0u);
    if (gapCommitted)
    {
      const auto gap = require_value(progress.gap(0, 1));
      EXPECT_EQ(gap._first, 1u);
      EXPECT_EQ(gap._last, 4u);
      EXPECT_EQ(gap._anchorSequence, 5u);
      if (stop._acknowledged)
      {
        EXPECT_EQ(require_value(progress.receipt(0, 1))._state, recorded::ProgressReceiptState::Lost);
        if (stop._operation == "anchor")
        {
          EXPECT_EQ(require_value(progress.receipt(0, 5))._dequeuedAt,
              stop._committed ? std::optional{support::recorded_test_time(-47)} : std::nullopt);
        }
      }
      if (resolution)
      {
        const auto receipt = require_value(progress.receipt(0, 5));
        EXPECT_EQ(receipt._dequeuedAt, support::recorded_test_time(-23));
        EXPECT_EQ(receipt._acknowledgedAt, terminal ? std::optional{support::recorded_test_time(-17)} : std::nullopt);
        EXPECT_EQ(receipt._state, terminal ? recorded::ProgressReceiptState::Acknowledged :
            stop._committed ? recorded::ProgressReceiptState::Pending : recorded::ProgressReceiptState::Issued);
      }
      if (markerOnly)
      {
        EXPECT_TRUE(input._anchorPending);
        EXPECT_EQ(input._protectedSequence, 5u);
        EXPECT_EQ(snapshot._source._reservedGenerations, stop._committed ? 1u : 2u);
      }
    }
  }
  auto replacement = require_value(recorded::RecordedSource::open(options));
  EXPECT_GT(require_value(replacement.claim())._incarnation, incarnation);
  if (previous)
  {
    expect_error(replacement.acknowledge(*previous), ErrorCode::StaleDelivery);
    expect_error(replacement.release(*previous), ErrorCode::StaleDelivery);
  }
  if (pendingNotification || !gapCommitted)
  {
    expect_gap(std::get<DeliveryGap>(support::loss_result(replacement)), options._inputs[0]._queue);
    // Returning a gap is not settlement. Even a graceful Source reopen must
    // repeat it until a later successful result commits its consumption.
    require_value(replacement.close());
    replacement = require_value(recorded::RecordedSource::open(options));
    expect_gap(std::get<DeliveryGap>(support::loss_result(replacement)), options._inputs[0]._queue);
  }
  std::array<std::uint64_t, 2> next{terminal ? 6u : 5u, 1u};
  const auto remaining = publications[0].size() + publications[1].size() - (next[0] - 1);
  for (std::size_t count = 0; count < remaining; ++count)
  {
    check_message(replacement, support::loss_result(replacement, support::recorded_test_time(-47)),
        options, publications, next);
  }
  EXPECT_FALSE(require_value(replacement.try_receive()));
  EXPECT_EQ(next[0], publications[0].size() + 1);
  EXPECT_EQ(next[1], publications[1].size() + 1);
  EXPECT_EQ(support::loss_descriptor_bytes(options._inputs[0]), descriptors);
  if (stop._acknowledged)
  {
    EXPECT_EQ(require_value(senders[0].acknowledged_sequence()), 0u);
    EXPECT_EQ(require_value(senders[1].acknowledged_sequence()), publications[1].size());
    if (terminal)
    {
      EXPECT_EQ(require_value(replacement.receipt(0, 5))._acknowledgedAt, support::recorded_test_time(-17));
    }
  }
  EXPECT_TRUE(require_value(senders[0].lookup(publications[0].front())));
}

INSTANTIATE_TEST_SUITE_P(RealLossStops, RecordedLossDeath, testing::ValuesIn(loss_stops()),
    [](const testing::TestParamInfo<LossStop>& value)
    {
      return value.param._name;
    });

TEST(RecordedLossRecovery, RepeatedKilledRepairPreservesTheGapAndAnchorAgainstNewerArrivals)
{
  for (const bool acknowledged : {false, true})
  {
    for (const bool shared : {false, true})
    {
      SCOPED_TRACE(acknowledged ? "required" : "none");
      SCOPED_TRACE(shared ? "shared" : "distinct");
      support::ProducerLogDirectory directory;
      const auto options = support::loss_source_options(directory.path(), acknowledged, shared);
      auto senders = support::create_recovery_senders(options);
      const auto descriptors = support::loss_descriptor_bytes(options._inputs[0]);
      auto publications = seed_messages(senders, options, false);
      const LossStop stop{acknowledged, shared, "gap", "selector", true, {}};
      support::NativeProcess child{worker(directory.path(), stop)};
      child.expect('O');
      (void)child.receive<std::uint64_t>();
      child.expect('P');
      (void)child.receive<std::uint64_t>();
      child.proceed();
      child.expect('R');
      child.terminate();
      for (const auto* point : {"partial-gap", "partial-input", "partial-source", "applied"})
      {
        support::NativeProcess repairing{worker(directory.path(), stop, "recover", point)};
        repairing.expect('R');
        repairing.terminate();
      }
      for (std::uint64_t sequence = 7; sequence <= 9; ++sequence)
      {
        publications[0].push_back(support::send_recovery_value(senders[0], options._inputs[0], sequence));
      }
      auto replacement = require_value(recorded::RecordedSource::open(options));
      expect_gap(std::get<DeliveryGap>(support::loss_result(replacement)), options._inputs[0]._queue);
      std::array<std::uint64_t, 2> next{5, 1};
      unsigned laterGaps{};
      unsigned messages{};
      for (unsigned result = 0; result < 6; ++result)
      {
        const auto received = support::loss_result(replacement);
        if (const auto* gap = std::get_if<DeliveryGap>(&received))
        {
          expect_gap(*gap, options._inputs[0]._queue, 6, 7);
          EXPECT_EQ(next[0], 6u); // The old committed anchor 5 was delivered first.
          next[0] = 8;
          ++laterGaps;
        }
        else
        {
          check_message(replacement, received, options, publications, next);
          ++messages;
        }
      }
      EXPECT_EQ(laterGaps, 1u);
      EXPECT_EQ(messages, 5u);
      EXPECT_EQ(next[0], 10u);
      EXPECT_EQ(next[1], 3u);
      EXPECT_FALSE(require_value(replacement.try_receive()));
      EXPECT_EQ(require_value(replacement.input_progress(0))._restartFloor, 8u);
      EXPECT_EQ(support::loss_descriptor_bytes(options._inputs[0]), descriptors);
      if (acknowledged)
      {
        EXPECT_EQ(require_value(senders[0].acknowledged_sequence()), 0u);
        EXPECT_EQ(require_value(senders[1].acknowledged_sequence()), 2u);
      }
    }
  }
}

TEST(RecordedLossRecovery, OldSourceAndConnectionFormatsRejectBeforeAnyProgressWrite)
{
  for (const bool sourceFormat : {false, true})
  {
    SCOPED_TRACE(sourceFormat ? "Source progress 2" : "connection 4");
    support::ProducerLogDirectory directory;
    const auto options = support::loss_source_options(directory.path(), true, false);
    auto senders = support::create_recovery_senders(options);
    (void)senders;
    const std::array paths{options._progressPath, options._inputs[0]._connectionPath,
        options._inputs[1]._connectionPath};
    {
      // Deliberately mark a current resource as a previous development format.
      // The profile must reject before releasing/repairing any progress state.
      auto file = require_value(angaria::detail::mapped::NativeFile::open_existing(
          sourceFormat ? paths[0] : paths[1], angaria::detail::mapped::FileAccess::ReadWrite));
      const std::array<std::byte, 2> version{sourceFormat ? std::byte{2} : std::byte{4}, std::byte{0}};
      require_value(file.write_exact(8, version));
    }
    const auto observe = [&]()
    {
      std::array<std::vector<std::byte>, 3> images;
      for (std::size_t index = 0; index < paths.size(); ++index)
      {
        auto file = require_value(angaria::detail::mapped::NativeFile::open_existing(
            paths[index], angaria::detail::mapped::FileAccess::ReadOnly));
        images[index].resize(static_cast<std::size_t>(require_value(file.size())));
        require_value(file.read_exact(0, images[index]));
      }
      return images;
    };
    const auto before = observe();
    expect_error(recorded::RecordedSource::open(options), ErrorCode::UnsupportedPolicy);
    EXPECT_EQ(observe(), before);
  }
}
