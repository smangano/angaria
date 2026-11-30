// Private progress qualification. These fixtures provide real native inodes
// but no producer transport. Public delivery and process-death suites exercise
// the same loss protocol through actual recorded messages.
#include "recorded_progress.h"
#include "producer_log_fixture.h"
#include "result_assertions.h"
#include "wire_fixture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace mapped = angaria::detail::mapped;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;
  using support::put_integer;

  class LossFailureAt final : public recorded::ProgressObserver
  {
  public:
    OperationResult checkpoint(recorded::ProgressCheckpoint point) override
    {
      if (_point == point)
      {
        _point.reset();
        return Error{ErrorCode::IoError, "Injected loss progress boundary", "test"};
      }
      return std::monostate{};
    }

    std::optional<recorded::ProgressCheckpoint> _point;
  };

  class LossProgressFixture
  {
  public:
    explicit LossProgressFixture(bool acknowledged = true, bool secondLoss = false)
    {
      _options._path = _directory.path() / "progress";
      _options._session = {1, 2};
      _options._consumer = TaskId{6};
      _options._source = SourceQueueSetId{2};
      _options._selection = SelectionPolicy::RoundRobin;
      _options._acknowledged = acknowledged;
      _options._liveAbiProfile = require_value(mapped::qualify_native_profile())._liveAbiProfile;
      for (std::uint16_t index = 0; index < 2; ++index)
      {
        const auto suffix = std::to_string(index);
        auto connection = require_value(mapped::NativeFile::create_exclusive(_directory.path() / ("connection" + suffix), 4096));
        auto producer = require_value(mapped::NativeFile::create_exclusive(_directory.path() / ("producer" + suffix), 4096));
        require_value(connection.reserve(4096));
        require_value(producer.reserve(4096));
        _options._bindings.push_back({QueueId{static_cast<std::uint16_t>(4 + index)},
            TaskId{static_cast<std::uint16_t>(3 + index)}, 1, require_value(connection.identity()),
            require_value(producer.identity()), 16, 1,
            index == 0 || secondLoss ? DeliveryPolicy::AllowLoss : DeliveryPolicy::RecoverFromLog});
      }
      require_value(recorded::ProgressStore::create(_options));
    }

    recorded::ProgressStore open(recorded::ProgressObserver* observer = nullptr) const
    {
      return require_value(recorded::ProgressStore::open(_options, observer));
    }

    TaskClaim actor(recorded::ProgressStore& store) const
    {
      return {_options._session, _options._consumer, require_value(store.snapshot())._source._actorIncarnation};
    }

    void attach(recorded::ProgressStore& store, std::uint64_t incarnation = 7) const
    {
      const auto current = require_value(store.snapshot());
      recorded::ProgressImage image;
      image._generation = current._generation + 1;
      image._source = current._source;
      image._source._actorIncarnation = incarnation;
      image._source._issuance = 0;
      require_value(store.commit(image));
    }

    DeliveryToken issue(recorded::ProgressStore& store, std::size_t input, std::uint64_t sequence,
                        std::uint64_t reference = 8192) const
    {
      const auto update = store.issue(actor(store), input, sequence, reference, UtcTimestamp{});
      require_value(update._outcome);
      const auto& source = update._image->_source;
      return {actor(store), _options._source, _options._bindings[input]._queue, sequence, source._pinIssuance};
    }

    std::vector<std::byte> bytes() const
    {
      auto file = require_value(mapped::NativeFile::open_existing(_options._path, mapped::FileAccess::ReadOnly));
      std::vector<std::byte> result(static_cast<std::size_t>(require_value(file.size())));
      require_value(file.read_exact(0, result));
      return result;
    }

    void write(std::span<const std::byte> bytes) const
    {
      auto file = require_value(mapped::NativeFile::open_existing(_options._path, mapped::FileAccess::ReadWrite));
      require_value(file.write_exact(0, bytes));
    }

    void move_generation(std::uint64_t generation) const
    {
      // Private exhaustion fixture: keep a valid idle selected image while
      // placing its nonwrapping generation near the terminal bound.
      auto data = bytes();
      const auto layout = require_value(recorded::progress_layout(_options));
      std::array<std::byte, recorded::progress_image_bytes> image;
      std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(layout._imagesOffset + recorded::progress_image_bytes),
          image.size(), image.begin());
      put_integer(image, 0, generation);
      std::copy(image.begin(), image.end(), data.begin() + static_cast<std::ptrdiff_t>(
          layout._imagesOffset + (generation & 1) * recorded::progress_image_bytes));
      put_integer(data, recorded::progress_selector_offset, generation);
      put_integer(data, recorded::progress_applied_offset, generation);
      write(data);
    }

    support::ProducerLogDirectory _directory;
    recorded::ProgressOptions _options;
  };

  TEST(RecordedLossProgress, GapImageAndLedgerHaveIndependentBytesAndDoNotSpendSelection)
  {
    LossProgressFixture fixture;
    auto store = fixture.open();
    fixture.attach(store);
    const auto before = require_value(store.snapshot());
    const auto update = store.commit_gap(fixture.actor(store), 0, 1, 3, 8192);
    require_value(update._outcome);
    const auto snapshot = require_value(store.snapshot());
    EXPECT_EQ(snapshot._source._roundRobinCursor, before._source._roundRobinCursor);
    EXPECT_EQ(snapshot._source._issuance, 0u);
    EXPECT_EQ(snapshot._source._pendingGapInput, 0u);
    EXPECT_EQ(snapshot._source._pendingGapEntry, 1u);
    EXPECT_EQ(snapshot._source._reservedGenerations, 2u);
    const auto input = require_value(store.input(0));
    EXPECT_EQ(input._acknowledged, 0u);
    EXPECT_EQ(input._resolved, 3u);
    EXPECT_EQ(input._credit, 3u);
    EXPECT_EQ(input._restartFloor, 4u);
    EXPECT_TRUE(input._anchorPending);
    EXPECT_EQ(require_value(store.input(1)), recorded::ProgressInputState{});
    std::array<std::byte, 64> expected{};
    put_integer(expected, 0, 1);
    put_integer(expected, 8, 3);
    put_integer(expected, 16, 4);
    put_integer(expected, 24, 8192);
    const auto layout = require_value(recorded::progress_layout(fixture._options));
    const auto bytes = fixture.bytes();
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), bytes.begin() + static_cast<std::ptrdiff_t>(layout._gapOffsets[0])));
    EXPECT_TRUE(std::equal(expected.begin(), expected.end(), bytes.begin() + static_cast<std::ptrdiff_t>(layout._imagesOffset + 400)));
    EXPECT_EQ(bytes[layout._imagesOffset + 56], std::byte{1});
    EXPECT_EQ(require_value(store.gap(0, 1)), (recorded::ProgressGap{1, 3, 4, 8192}));
  }

  TEST(RecordedLossProgress, ExactLaterReceiptsNeverCertifyAcrossALostPrefix)
  {
    LossProgressFixture fixture;
    auto store = fixture.open();
    fixture.attach(store);
    const auto first = fixture.issue(store, 0, 1);
    const auto beforeLossTime = UtcTimestamp{std::chrono::nanoseconds{-9}};
    require_value(store.acknowledge(first, beforeLossTime)._outcome);
    require_value(store.commit_gap(fixture.actor(store), 0, 2, 5, 12288)._outcome);
    for (std::uint64_t sequence = 2; sequence <= 5; ++sequence)
    {
      EXPECT_EQ(require_value(store.receipt(0, sequence))._state, recorded::ProgressReceiptState::Lost);
    }
    const auto anchor = fixture.issue(store, 0, 6, 12288);
    EXPECT_EQ(require_value(store.snapshot())._source._pendingGapInput, recorded::progress_no_index);
    EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, 1u);
    require_value(store.release(anchor)._outcome);
    expect_error(store.acknowledge(anchor, UtcTimestamp{})._outcome, ErrorCode::StaleDelivery);
    const auto reissued = fixture.issue(store, 0, 6, 12288);
    const auto afterLossTime = UtcTimestamp{std::chrono::nanoseconds{17}};
    require_value(store.acknowledge(reissued, afterLossTime)._outcome);
    EXPECT_EQ(require_value(store.input(0))._acknowledged, 1u);
    EXPECT_EQ(require_value(store.input(0))._lastAcknowledgedAt, beforeLossTime);
    EXPECT_EQ(require_value(store.input(0))._resolved, 6u);
    EXPECT_EQ(require_value(store.receipt(0, 6))._state, recorded::ProgressReceiptState::Acknowledged);
    EXPECT_EQ(require_value(store.receipt(0, 6))._acknowledgedAt, afterLossTime);
    EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, 0u);
    store = recorded::ProgressStore{};
    store = fixture.open();
    EXPECT_EQ(require_value(store.receipt(0, 3))._state, recorded::ProgressReceiptState::Lost);
    EXPECT_EQ(require_value(store.receipt(0, 6))._acknowledgedAt, afterLossTime);
  }

  TEST(RecordedLossProgress, NoneSettlementCanConsumeAnotherInputsNotificationWithoutItsAnchor)
  {
    LossProgressFixture fixture(false);
    auto store = fixture.open();
    fixture.attach(store);
    require_value(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome);
    EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, 2u);
    const auto clearing = store.settle_none(fixture.actor(store), 1, 1);
    require_value(clearing._outcome);
    EXPECT_EQ(clearing._image->_inputIndex, recorded::progress_no_index);
    EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, 1u);
    EXPECT_TRUE(require_value(store.input(0))._anchorPending);
    EXPECT_EQ(require_value(store.input(0))._restartFloor, 4u);
    store = recorded::ProgressStore{};
    store = fixture.open();
    EXPECT_EQ(require_value(store.snapshot())._source._pendingGapInput, recorded::progress_no_index);
    EXPECT_TRUE(require_value(store.input(0))._anchorPending);
    require_value(store.settle_none(fixture.actor(store), 0, 4)._outcome);
    EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, 0u);
    EXPECT_FALSE(require_value(store.input(0))._anchorPending);
    EXPECT_EQ(require_value(store.input(0))._restartFloor, 4u);
    expect_error(store.settle_none(fixture.actor(store), 0, 5)._outcome, ErrorCode::InvalidArgument);
  }

  TEST(RecordedLossProgress, AReplacedNotificationKeepsEveryInputsAnchorReserved)
  {
    for (const bool acknowledged : {false, true})
    {
      LossProgressFixture fixture(acknowledged, true);
      auto store = fixture.open();
      fixture.attach(store);
      require_value(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome);
      require_value(store.commit_gap(fixture.actor(store), 1, 1, 2, 16384)._outcome);
      EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, acknowledged ? 4u : 3u);
      fixture.attach(store, 8);
      for (const std::size_t input : {0u, 1u})
      {
        EXPECT_TRUE(require_value(store.input(input))._anchorPending);
      }
      EXPECT_EQ(require_value(store.snapshot())._source._pendingGapInput, 1u);
      store = recorded::ProgressStore{};
      store = fixture.open();
      EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, acknowledged ? 4u : 3u);
    }
  }

  TEST(RecordedLossProgress, ReservedFollowupSurvivesExhaustionAndCannotBeSpentByAnotherInput)
  {
    const auto maximum = std::numeric_limits<std::uint64_t>::max();
    for (const bool acknowledged : {false, true})
    {
      LossProgressFixture fixture(acknowledged);
      {
        auto store = fixture.open();
        fixture.attach(store);
      }
      fixture.move_generation(maximum - 3);
      auto store = fixture.open();
      require_value(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome);
      if (acknowledged)
      {
        // The other Queue cannot spend the anchor's issuance/resolution debt.
        expect_error(store.issue(fixture.actor(store), 1, 1, 16384, UtcTimestamp{})._outcome,
            ErrorCode::CapacityExceeded);
        const auto anchor = fixture.issue(store, 0, 4);
        require_value(store.acknowledge(anchor, UtcTimestamp{})._outcome);
      }
      else
      {
        require_value(store.settle_none(fixture.actor(store), 1, 1)._outcome);
        require_value(store.settle_none(fixture.actor(store), 0, 4)._outcome);
      }
      EXPECT_EQ(require_value(store.snapshot())._generation, maximum);
      EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, 0u);
    }
  }

  TEST(RecordedLossProgress, AGapRejectsBeforeMutationWhenItsFollowupCannotBeReserved)
  {
    for (const bool acknowledged : {false, true})
    {
      LossProgressFixture fixture(acknowledged);
      {
        auto store = fixture.open();
        fixture.attach(store);
      }
      fixture.move_generation(std::numeric_limits<std::uint64_t>::max() - 2);
      auto store = fixture.open();
      const auto before = fixture.bytes();
      expect_error(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome, ErrorCode::CapacityExceeded);
      EXPECT_EQ(fixture.bytes(), before);
    }
  }

  struct LossBoundary
  {
    recorded::ProgressCheckpoint _point;
    bool _committed;
  };

  constexpr std::array loss_boundaries{
      LossBoundary{recorded::ProgressCheckpoint::PartialImage, false},
      LossBoundary{recorded::ProgressCheckpoint::ImageWritten, false},
      LossBoundary{recorded::ProgressCheckpoint::BeforeSelector, false},
      LossBoundary{recorded::ProgressCheckpoint::SelectorPublished, true},
      LossBoundary{recorded::ProgressCheckpoint::ReceiptInstalled, true},
      LossBoundary{recorded::ProgressCheckpoint::PartialGap, true},
      LossBoundary{recorded::ProgressCheckpoint::GapInstalled, true},
      LossBoundary{recorded::ProgressCheckpoint::PartialInput, true},
      LossBoundary{recorded::ProgressCheckpoint::InputInstalled, true},
      LossBoundary{recorded::ProgressCheckpoint::GroupInstalled, true},
      LossBoundary{recorded::ProgressCheckpoint::PartialSource, true},
      LossBoundary{recorded::ProgressCheckpoint::SourceInstalled, true},
      LossBoundary{recorded::ProgressCheckpoint::BeforeApplied, true},
      LossBoundary{recorded::ProgressCheckpoint::AppliedPublished, true}};

  TEST(RecordedLossProgress, EveryGapBoundarySettlesOnlyTheSelectedRangeAndAnchor)
  {
    for (const bool acknowledged : {false, true})
    {
      for (const auto boundary : loss_boundaries)
      {
        SCOPED_TRACE(static_cast<int>(boundary._point));
        SCOPED_TRACE(acknowledged);
        LossProgressFixture fixture(acknowledged);
        LossFailureAt observer;
        auto store = fixture.open(&observer);
        fixture.attach(store);
        const auto generation = require_value(store.snapshot())._generation;
        observer._point = boundary._point;
        expect_error(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome,
            boundary._committed ? ErrorCode::OutcomeUnknown : ErrorCode::IoError);
        // Repeated settlement must neither promote an inactive image nor
        // append a second ledger entry after a committed uncertain result.
        require_value(store.recover());
        require_value(store.recover());
        EXPECT_EQ(require_value(store.snapshot())._generation, generation + (boundary._committed ? 1u : 0u));
        EXPECT_EQ(require_value(store.input(0))._gapCount, boundary._committed ? 1u : 0u);
        EXPECT_EQ(require_value(store.snapshot())._source._reservedGenerations, boundary._committed ? 2u : 0u);
        EXPECT_EQ(require_value(store.input(1)), recorded::ProgressInputState{});
        if (boundary._committed)
        {
          EXPECT_EQ(require_value(store.gap(0, 1)), (recorded::ProgressGap{1, 3, 4, 8192}));
        }
      }
    }
  }

  TEST(RecordedLossProgress, NoneSettlementUncertaintyPreservesTheFloorAndConsumesItsMarkerOnce)
  {
    for (const auto boundary : loss_boundaries)
    {
      if (boundary._point == recorded::ProgressCheckpoint::PartialGap)
      {
        continue;
      }
      LossProgressFixture fixture(false);
      LossFailureAt observer;
      auto store = fixture.open(&observer);
      fixture.attach(store);
      require_value(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome);
      observer._point = boundary._point;
      expect_error(store.settle_none(fixture.actor(store), 0, 4)._outcome,
          boundary._committed ? ErrorCode::OutcomeUnknown : ErrorCode::IoError);
      require_value(store.recover());
      const auto source = require_value(store.snapshot())._source;
      EXPECT_EQ(source._pendingGapInput, boundary._committed ? recorded::progress_no_index : 0u);
      EXPECT_EQ(source._reservedGenerations, boundary._committed ? 0u : 2u);
      EXPECT_EQ(require_value(store.input(0))._restartFloor, 4u);
      EXPECT_EQ(require_value(store.input(0))._anchorPending, !boundary._committed);
    }
  }

  TEST(RecordedLossProgress, GapLedgerCorruptionRejectsBeforeRecoveryCanNormalizeIt)
  {
    LossProgressFixture fixture;
    {
      auto store = fixture.open();
      fixture.attach(store);
      require_value(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome);
      // A later Source-only image means the changed gap is absent from the
      // final operation; recovery must still validate the entire ledger.
      fixture.attach(store, 8);
    }
    const auto layout = require_value(recorded::progress_layout(fixture._options));
    auto changed = fixture.bytes();
    changed[layout._gapOffsets[0] + 32] = std::byte{1};
    fixture.write(changed);
    expect_error(recorded::ProgressStore::open(fixture._options), ErrorCode::IoError);
    EXPECT_EQ(fixture.bytes(), changed);
  }

  TEST(RecordedLossProgress, LostReceiptInspectionRejectsAnIndividualReceiptInsideTheGap)
  {
    LossProgressFixture fixture;
    auto store = fixture.open();
    fixture.attach(store);
    require_value(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome);
    const auto layout = require_value(recorded::progress_layout(fixture._options));
    auto changed = fixture.bytes();
    changed[layout._receiptOffsets[0] + 48] = std::byte{1};
    fixture.write(changed);
    expect_error(store.receipt(0, 1), ErrorCode::IoError);
    EXPECT_EQ(fixture.bytes(), changed);
  }

  TEST(RecordedLossProgress, MalformedSelectedGapCannotInstallAnyWorkingRow)
  {
    LossProgressFixture fixture;
    LossFailureAt observer;
    auto store = fixture.open(&observer);
    fixture.attach(store);
    observer._point = recorded::ProgressCheckpoint::SelectorPublished;
    expect_error(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome, ErrorCode::OutcomeUnknown);
    const auto layout = require_value(recorded::progress_layout(fixture._options));
    auto changed = fixture.bytes();
    // The selected image is authoritative, but its malformed gap must reject
    // before recovery copies even the first ledger/input/Source working byte.
    changed[layout._imagesOffset + 400 + 32] = std::byte{1};
    fixture.write(changed);
    expect_error(store.recover(), ErrorCode::IoError);
    EXPECT_EQ(fixture.bytes(), changed);
    expect_error(store.snapshot(), ErrorCode::IoError);
  }

  TEST(RecordedLossProgress, RecoveryRejectsForgedAnchorFlagsAndReservationDebt)
  {
    LossProgressFixture fixture;
    {
      auto store = fixture.open();
      fixture.attach(store);
      require_value(store.commit_gap(fixture.actor(store), 0, 1, 3, 8192)._outcome);
    }
    const auto layout = require_value(recorded::progress_layout(fixture._options));
    const auto original = fixture.bytes();
    for (const auto offset : {layout._inputsOffset + 96, layout._imagesOffset + 192 + 96,
                             layout._imagesOffset + 64 + 96})
    {
      auto changed = original;
      put_integer(changed, static_cast<std::size_t>(offset), 3);
      fixture.write(changed);
      expect_error(recorded::ProgressStore::open(fixture._options), ErrorCode::IoError);
      EXPECT_EQ(fixture.bytes(), changed);
    }
  }
}
