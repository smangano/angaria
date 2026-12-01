// Consumer-owned Source storage qualification. These are private codec/commit
// fixtures, not public Task usage: hand-authored bytes independently pin the
// format, while staged interruption checks exercise partial installation.
#include "recorded_progress.h"
#include "producer_log_fixture.h"
#include "performance_diagnostics.h"
#include "result_assertions.h"
#include "source_random.h"
#include "wire_fixture.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace mapped = angaria::detail::mapped;
  namespace diagnostics = angaria::detail::diagnostics;
  namespace support = angaria::test_support;
  using support::expect_error;
  using support::require_value;
  using support::put_integer;

  class RecordedProgressTest : public testing::Test
  {
  protected:
    void SetUp() override
    {
      auto connection = require_value(mapped::NativeFile::create_exclusive(_directory.path() / "connection", 4096));
      require_value(connection.reserve(4096));
      auto producer = require_value(mapped::NativeFile::create_exclusive(_directory.path() / "producer", 4096));
      require_value(producer.reserve(4096));
      _options._path = _directory.path() / "progress";
      _options._session = {0x0102030405060708, 0x1112131415161718};
      _options._consumer = TaskId{6};
      _options._source = SourceQueueSetId{2};
      _options._topologyRevision = 11;
      _options._liveAbiProfile = require_value(mapped::qualify_native_profile())._liveAbiProfile;
      _options._bindings.push_back({QueueId{4}, TaskId{3}, 9, require_value(connection.identity()),
          require_value(producer.identity()), 8, 1});
      require_value(recorded::ProgressStore::create(_options));
    }

    void add_input(std::uint8_t priority = 1)
    {
      std::filesystem::remove(_options._path);
      auto connection = require_value(mapped::NativeFile::create_exclusive(_directory.path() / "connection-2", 4096));
      require_value(connection.reserve(4096));
      auto binding = _options._bindings.front();
      binding._queue = QueueId{5};
      binding._connectionIdentity = require_value(connection.identity());
      binding._priority = priority;
      _options._bindings.push_back(binding);
      require_value(recorded::ProgressStore::create(_options));
    }

    void recreate()
    {
      std::filesystem::remove(_options._path);
      require_value(recorded::ProgressStore::create(_options));
    }

    std::vector<std::byte> stored_bytes() const
    {
      auto file = require_value(mapped::NativeFile::open_existing(_options._path, mapped::FileAccess::ReadOnly));
      std::vector<std::byte> bytes(static_cast<std::size_t>(require_value(file.size())));
      require_value(file.read_exact(0, bytes));
      return bytes;
    }

    void write_bytes(std::span<const std::byte> bytes)
    {
      auto file = require_value(mapped::NativeFile::open_existing(_options._path, mapped::FileAccess::ReadWrite));
      require_value(file.write_exact(0, bytes));
    }

    static recorded::ProgressImage next_image(recorded::ProgressStore& store)
    {
      const auto current = require_value(store.snapshot());
      recorded::ProgressImage image;
      image._generation = current._generation + 1;
      image._source = current._source;
      return image;
    }

    void attach(recorded::ProgressStore& store, std::uint64_t actor = 7) const
    {
      auto image = next_image(store);
      if (image._source._actorIncarnation == 0 && _options._selection == SelectionPolicy::Fair && _options._acknowledged)
      {
        image._source._fairRound = 1;
      }
      if (image._source._actorIncarnation == 0 && _options._selection == SelectionPolicy::WeightedRandom && _options._acknowledged)
      {
        image._source._randomState = _options._effectiveSeed;
      }
      image._source._actorIncarnation = actor;
      image._source._issuance = 0;
      require_value(store.commit(image));
    }

    recorded::ProgressImage issue_image(recorded::ProgressStore& store, std::size_t input = 0,
                                         UtcTimestamp time = UtcTimestamp{}) const
    {
      auto image = next_image(store);
      image._inputIndex = input;
      image._input = require_value(store.input(input));
      auto& source = image._source;
      ++source._issuance;
      source._pinInput = input;
      source._pinSequence = image._input._acknowledged + 1;
      source._pinIssuance = source._issuance;
      source._dequeuedAt = time;
      image._input._credit = source._pinSequence;
      image._input._protectedSequence = source._pinSequence;
      if (image._input._protectedReference == 0)
      {
        image._input._protectedReference = 4096 + input * 128;
      }
      if (_options._selection == SelectionPolicy::RoundRobin)
      {
        source._roundRobinCursor = input;
      }
      else if (_options._selection == SelectionPolicy::Strict || _options._selection == SelectionPolicy::Fair)
      {
        const auto layout = require_value(recorded::progress_layout(_options));
        const auto found = std::find(layout._groupPriorities.begin(), layout._groupPriorities.end(),
                                     _options._bindings[input]._priority);
        image._groupIndex = static_cast<std::uint64_t>(found - layout._groupPriorities.begin());
        image._group = {input};
      }
      image._receiptSequence = source._pinSequence;
      image._receipt = {recorded::ProgressReceiptState::Issued, source._actorIncarnation, source._issuance, time, std::nullopt};
      return image;
    }

    static recorded::ProgressImage resolve_image(recorded::ProgressStore& store, bool acknowledge)
    {
      auto image = next_image(store);
      image._inputIndex = image._source._pinInput;
      image._input = require_value(store.input(image._inputIndex));
      image._receiptSequence = image._source._pinSequence;
      image._receipt = require_value(store.receipt(image._inputIndex, image._receiptSequence));
      image._receipt._state = acknowledge ? recorded::ProgressReceiptState::Acknowledged : recorded::ProgressReceiptState::Pending;
      if (acknowledge)
      {
        image._input._acknowledged = image._receiptSequence;
        image._input._resolved = image._receiptSequence;
        image._input._protectedSequence = 0;
        image._input._protectedReference = 0;
        image._input._lastAcknowledgedAt = UtcTimestamp{std::chrono::nanoseconds{-9}};
        image._receipt._acknowledgedAt = image._input._lastAcknowledgedAt;
      }
      image._source._pinInput = recorded::progress_no_index;
      image._source._pinSequence = 0;
      image._source._pinIssuance = 0;
      image._source._dequeuedAt.reset();
      return image;
    }

    support::ProducerLogDirectory _directory;
    recorded::ProgressOptions _options;
  };

  class ErrorAtProgress final : public recorded::ProgressObserver
  {
  public:
    OperationResult checkpoint(recorded::ProgressCheckpoint point) override
    {
      if (_point && *_point == point)
      {
        _point.reset();
        return Error{ErrorCode::IoError, "Injected Source progress boundary error", "test"};
      }
      return std::monostate{};
    }

    std::optional<recorded::ProgressCheckpoint> _point;
  };

  recorded::ProgressUpdate resolve_with_receipt_cost(recorded::ProgressStore& store,
      DeliveryToken token, bool acknowledge)
  {
    diagnostics::Sample work;
    recorded::ProgressUpdate update;
    {
      diagnostics::Capture capture(work, diagnostics::Collection::Counts);
      update = acknowledge ? store.acknowledge(token, UtcTimestamp{}) : store.release(token);
    }
    if constexpr (diagnostics::instrumentation_enabled)
    {
      EXPECT_TRUE(work._valid);
      EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::ProgressReceiptComparisons)], 1u);
      EXPECT_EQ(work._counters[static_cast<std::size_t>(diagnostics::Counter::ProgressReceiptDecodes)], 0u);
    }
    return update;
  }

  DeliveryToken progress_token(const recorded::ProgressOptions& options, const recorded::ProgressImage& image)
  {
    return {{options._session, options._consumer, image._source._actorIncarnation}, options._source,
        options._bindings[image._inputIndex]._queue, image._receiptSequence, image._receipt._issuance};
  }
}

TEST_F(RecordedProgressTest, SourceMembershipHeaderAndIssuanceImageMatchIndependentBytes)
{
  auto file = require_value(mapped::NativeFile::open_existing(_options._path, mapped::FileAccess::ReadOnly));
  const auto identity = require_value(file.identity());
  // One Strict input gives the following independently calculated geometry.
  std::vector<std::byte> expected(8192 + 8 * 64);
  constexpr std::array magic{'A', 'N', 'G', 'A', 'P', 'R', 'O', 'G'};
  for (std::size_t index = 0; index != magic.size(); ++index)
  {
    expected[index] = static_cast<std::byte>(magic[index]);
  }
  put_integer(expected, 8, 3, 2);
  put_integer(expected, 12, 4096, 4);
  put_integer(expected, 16, 0x0102030405060708);
  put_integer(expected, 24, 0x1112131415161718);
  put_integer(expected, 32, 6, 2);
  put_integer(expected, 34, 2, 2);
  put_integer(expected, 36, 1, 2);
  put_integer(expected, 38, 1, 2);
  put_integer(expected, 40, 1);
  put_integer(expected, 48, 1);
  put_integer(expected, 56, identity._device);
  put_integer(expected, 64, identity._inode);
  put_integer(expected, 72, expected.size());
  put_integer(expected, 80, 4096);
  put_integer(expected, 88, 4224);
  put_integer(expected, 96, 4352);
  put_integer(expected, 104, 4480);
  put_integer(expected, 112, 4544);
  put_integer(expected, 120, 8192);
  put_integer(expected, 128, _options._liveAbiProfile, 4);
  put_integer(expected, 132, 2, 2);
  put_integer(expected, 134, 8, 2);
  put_integer(expected, 136, 3);
  put_integer(expected, 144, 8);
  put_integer(expected, 160, 11);
  put_integer(expected, 168, expected.size());
  const auto& binding = _options._bindings.front();
  put_integer(expected, 4096, 4, 2);
  put_integer(expected, 4098, 3, 2);
  put_integer(expected, 4100, 1, 1);
  put_integer(expected, 4101, 1, 1); // RecoverFromLog delivery binding.
  put_integer(expected, 4104, 9);
  put_integer(expected, 4112, binding._connectionIdentity._device);
  put_integer(expected, 4120, binding._connectionIdentity._inode);
  put_integer(expected, 4128, binding._producerIdentity._device);
  put_integer(expected, 4136, binding._producerIdentity._inode);
  put_integer(expected, 4144, 8);
  put_integer(expected, 4152, 8192);
  put_integer(expected, 4160, 1);
  EXPECT_EQ(stored_bytes(), expected);

  {
    auto store = require_value(recorded::ProgressStore::open(_options));
    attach(store);
    require_value(store.commit(issue_image(store, 0, UtcTimestamp{std::chrono::nanoseconds{-7}})));
  }
  put_integer(expected, 256, 2);
  put_integer(expected, 512, 2);
  std::array<std::byte, 128> attached{};
  put_integer(attached, 0, 7);
  auto issued = attached;
  put_integer(issued, 8, 1);
  put_integer(issued, 16, 1);
  put_integer(issued, 24, 1);
  put_integer(issued, 32, 1);
  put_integer(issued, 40, 1);
  put_integer(issued, 48, std::bit_cast<std::uint64_t>(std::int64_t{-7}));
  std::array<std::byte, 128> input{};
  put_integer(input, 16, 1);
  put_integer(input, 24, 1);
  put_integer(input, 32, 4096);
  std::array<std::byte, 16> group{};
  put_integer(group, 0, 1);
  std::array<std::byte, 64> receipt{};
  put_integer(receipt, 0, 1);
  put_integer(receipt, 8, 7);
  put_integer(receipt, 16, 1);
  put_integer(receipt, 24, 1);
  put_integer(receipt, 32, std::bit_cast<std::uint64_t>(std::int64_t{-7}));
  std::copy(issued.begin(), issued.end(), expected.begin() + 4224);
  std::copy(input.begin(), input.end(), expected.begin() + 4352);
  std::copy(group.begin(), group.end(), expected.begin() + 4480);
  std::copy(receipt.begin(), receipt.end(), expected.begin() + 8192);
  for (const auto generation : {1u, 2u})
  {
    const auto offset = 4544 + (generation % 2) * 512;
    put_integer(expected, offset, generation);
    put_integer(expected, offset + 8, 0x0102030405060708);
    put_integer(expected, offset + 16, 0x1112131415161718);
    put_integer(expected, offset + 24, 2, 2);
    put_integer(expected, offset + 26, 6, 2);
    put_integer(expected, offset + 28, 1, 2);
    put_integer(expected, offset + 30, 1, 2);
    const auto& source = generation == 1 ? attached : issued;
    std::copy(source.begin(), source.end(), expected.begin() + offset + 64);
    if (generation == 2)
    {
      put_integer(expected, offset + 32, 1);
      put_integer(expected, offset + 40, 1);
      put_integer(expected, offset + 48, 1);
      std::copy(input.begin(), input.end(), expected.begin() + offset + 192);
      std::copy(group.begin(), group.end(), expected.begin() + offset + 320);
      std::copy(receipt.begin(), receipt.end(), expected.begin() + offset + 336);
    }
  }
  EXPECT_EQ(stored_bytes(), expected);
}

TEST_F(RecordedProgressTest, FairReplenishmentEncodesTheNewRoundAndOnlyOneDebit)
{
  _options._selection = SelectionPolicy::Fair;
  _options._bindings[0]._priority = 2;
  add_input(1);
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  EXPECT_EQ(require_value(store.snapshot())._source._fairRound, 1u);
  const TaskClaim actor{_options._session, _options._consumer, 7};
  for (std::size_t index = 0; index != 2; ++index)
  {
    const auto issued = store.issue(actor, index, 1, 4096 + index * 128, UtcTimestamp{});
    require_value(issued._outcome);
    ASSERT_TRUE(issued._image);
    require_value(store.acknowledge(progress_token(_options, *issued._image), UtcTimestamp{})._outcome);
  }

  // Model an idle first input with one remaining turn. A replenish requested
  // by the selector spends a turn from the new round on the sole ready input.
  const auto before = stored_bytes();
  const auto issued = store.issue(actor, 1, 2, 4352, UtcTimestamp{}, true);
  require_value(issued._outcome);
  ASSERT_TRUE(issued._image);
  EXPECT_EQ(require_value(store.snapshot())._source._fairRound, 2u);
  EXPECT_EQ(require_value(store.input(0))._budgetRound, 1u);
  EXPECT_EQ(require_value(store.input(0))._remainingBudget, 1u);
  EXPECT_EQ(require_value(store.input(1))._budgetRound, 2u);
  EXPECT_EQ(require_value(store.input(1))._remainingBudget, 0u);

  // Two member rows, two ranked groups and even generation 6 put the changed
  // fields at these independently calculated format-2 byte offsets.
  constexpr std::size_t source = 4352;
  constexpr std::size_t inputs = 4480;
  constexpr std::size_t groups = 4736;
  constexpr std::size_t image = 4800;
  const auto after = stored_bytes();
  EXPECT_EQ(after[36], std::byte{2}); // Fair policy word.
  EXPECT_EQ(after[37], std::byte{0});
  EXPECT_TRUE(std::equal(before.begin() + inputs, before.begin() + inputs + 128, after.begin() + inputs));
  EXPECT_TRUE(std::equal(before.begin() + groups, before.begin() + groups + 16, after.begin() + groups));
  std::array<std::byte, 8> round{};
  put_integer(round, 0, 2);
  for (const auto offset : {source + 64, inputs + 128 + 40, image + 64 + 64, image + 192 + 40})
  {
    EXPECT_TRUE(std::equal(round.begin(), round.end(), after.begin() + static_cast<std::ptrdiff_t>(offset)));
  }
  EXPECT_EQ(after[image + 28], std::byte{2});
  EXPECT_EQ(after[image + 40], std::byte{2}); // Group index plus one.
  EXPECT_EQ(after[image + 320], std::byte{2}); // Member index plus one.

  require_value(store.release(progress_token(_options, *issued._image))._outcome);
  attach(store, 8);
  EXPECT_EQ(require_value(store.snapshot())._source._fairRound, 2u);
  EXPECT_EQ(require_value(store.input(1))._remainingBudget, 0u);
  EXPECT_EQ(require_value(store.group(1))._lastSelectedInput, 1u);

  // When the idle input returns, its old allowance is discarded. It starts
  // with its configured two turns and spends the first in the current round.
  const TaskClaim successor{_options._session, _options._consumer, 8};
  require_value(store.issue(successor, 0, 2, 4096, UtcTimestamp{})._outcome);
  EXPECT_EQ(require_value(store.input(0))._budgetRound, 2u);
  EXPECT_EQ(require_value(store.input(0))._remainingBudget, 1u);
}

TEST_F(RecordedProgressTest, FairRejectsMalformedRoundAndBudgetBeforeRecoveryWrites)
{
  _options._selection = SelectionPolicy::Fair;
  add_input(3);
  ErrorAtProgress observer;
  {
    auto store = require_value(recorded::ProgressStore::open(_options, &observer));
    attach(store);
    const TaskClaim actor{_options._session, _options._consumer, 7};
    observer._point = recorded::ProgressCheckpoint::PartialInput;
    expect_error(store.issue(actor, 1, 1, 4096, UtcTimestamp{})._outcome, ErrorCode::OutcomeUnknown);
  }
  const auto original = stored_bytes();
  // The selected image is generation 2. Try a missing Source round, a future
  // input round, a row without its mandatory debit and an unrelated bad row.
  constexpr std::size_t image = 4800;
  constexpr std::size_t inputs = 4480;
  const std::array<std::pair<std::size_t, std::uint64_t>, 4> invalidFields{{
      {image + 64 + 64, 0}, {image + 192 + 40, 2}, {image + 192 + 48, 3}, {inputs + 40, 2}}};
  for (const auto& [offset, word] : invalidFields)
  {
    SCOPED_TRACE(offset);
    auto changed = original;
    put_integer(changed, offset, word);
    write_bytes(changed);
    expect_error(recorded::ProgressStore::open(_options), ErrorCode::IoError);
    EXPECT_EQ(stored_bytes(), changed);
  }
  write_bytes(original);
  auto store = require_value(recorded::ProgressStore::open(_options));
  EXPECT_EQ(require_value(store.snapshot())._source._pinInput, 1u);
  EXPECT_EQ(require_value(store.input(1))._remainingBudget, 2u);
}

TEST_F(RecordedProgressTest, FairRoundExhaustionCannotSpendOrMutateProgress)
{
  _options._selection = SelectionPolicy::Fair;
  recreate();
  const TaskClaim actor{_options._session, _options._consumer, 7};
  {
    auto store = require_value(recorded::ProgressStore::open(_options));
    attach(store);
    const auto before = stored_bytes();
    expect_error(store.issue(actor, 0, 1, 4096, UtcTimestamp{}, true)._outcome, ErrorCode::InvalidArgument);
    EXPECT_EQ(stored_bytes(), before);
    const auto issued = store.issue(actor, 0, 1, 4096, UtcTimestamp{});
    require_value(issued._outcome);
    ASSERT_TRUE(issued._image);
    require_value(store.release(progress_token(_options, *issued._image))._outcome);
    expect_error(store.issue(actor, 0, 1, 4096, UtcTimestamp{})._outcome, ErrorCode::InvalidArgument);
  }

  // Inject an exhausted round into the current source/input rows and the
  // selected release image. The only ready input has no remaining allowance.
  const auto maximum = std::numeric_limits<std::uint64_t>::max();
  auto before = stored_bytes();
  put_integer(before, 4224 + 64, maximum);
  put_integer(before, 4352 + 40, maximum);
  put_integer(before, 4544 + 512 + 64 + 64, maximum);
  put_integer(before, 4544 + 512 + 192 + 40, maximum);
  write_bytes(before);
  auto store = require_value(recorded::ProgressStore::open(_options));
  const auto exhausted = store.issue(actor, 0, 1, 4096, UtcTimestamp{}, true);
  expect_error(exhausted._outcome, ErrorCode::CapacityExceeded);
  EXPECT_FALSE(exhausted._image);
  EXPECT_EQ(stored_bytes(), before);
}

TEST_F(RecordedProgressTest, PerInputReleaseAndAcknowledgmentPreserveExplicitTimePresence)
{
  add_input(3);
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  const UtcTimestamp firstTime{std::chrono::nanoseconds{-7}};
  require_value(store.commit(issue_image(store, 0, firstTime)));
  require_value(store.commit(resolve_image(store, false)));
  const auto pending = require_value(store.receipt(0, 1));
  EXPECT_EQ(pending._dequeuedAt, firstTime);
  EXPECT_EQ(pending._issuance, 1u);
  EXPECT_EQ(require_value(store.input(0))._credit, 1u);
  EXPECT_EQ(require_value(store.input(0))._protectedSequence, 1u);
  EXPECT_EQ(require_value(store.input(1)), recorded::ProgressInputState{});

  // Another input can own the sole pin without losing the released first head.
  require_value(store.commit(issue_image(store, 1)));
  EXPECT_EQ(require_value(store.snapshot())._source._pinInput, 1u);
  require_value(store.commit(resolve_image(store, true)));
  EXPECT_EQ(require_value(store.input(1))._acknowledged, 1u);
  EXPECT_EQ(require_value(store.input(0))._acknowledged, 0u);
  EXPECT_EQ(require_value(store.input(0))._protectedSequence, 1u);
  require_value(store.commit(issue_image(store, 0)));
  require_value(store.commit(resolve_image(store, true)));
  const auto terminal = require_value(store.receipt(0, 1));
  EXPECT_EQ(terminal._issuance, 3u);
  EXPECT_EQ(terminal._dequeuedAt, UtcTimestamp{});
  EXPECT_EQ(terminal._acknowledgedAt, UtcTimestamp{std::chrono::nanoseconds{-9}});
  EXPECT_EQ(require_value(store.input(0))._lastAcknowledgedAt, terminal._acknowledgedAt);
  expect_error(store.receipt(0, 0), ErrorCode::InvalidArgument);
  expect_error(store.receipt(0, 9), ErrorCode::InvalidArgument);
  expect_error(store.receipt(2, 1), ErrorCode::InvalidArgument);
}

TEST_F(RecordedProgressTest, CanonicalImageRowsInstallAcrossReleaseAcknowledgmentAndReplacement)
{
  add_input(3);
  const auto layout = require_value(recorded::progress_layout(_options));
  ErrorAtProgress observer;
  auto store = require_value(recorded::ProgressStore::open(_options, &observer));
  const auto check_rows = [&](const recorded::ProgressImage& image)
  {
    SCOPED_TRACE(image._generation);
    const auto bytes = stored_bytes();
    const auto selected = static_cast<std::size_t>(layout._imagesOffset + (image._generation & 1) * 512);
    const auto same_row = [&](std::size_t working, std::size_t encoded, std::size_t length)
    {
      EXPECT_TRUE(std::equal(bytes.begin() + static_cast<std::ptrdiff_t>(working),
                            bytes.begin() + static_cast<std::ptrdiff_t>(working + length),
                            bytes.begin() + static_cast<std::ptrdiff_t>(selected + encoded)));
    };
    const auto zero_range = [&](std::size_t offset, std::size_t length)
    {
      EXPECT_TRUE(std::all_of(bytes.begin() + static_cast<std::ptrdiff_t>(selected + offset),
                             bytes.begin() + static_cast<std::ptrdiff_t>(selected + offset + length),
                             [](auto byte)
                             {
                               return byte == std::byte{};
                             }));
    };
    // The row ranges are independent wire offsets, not production encoders.
    // Compare complete rows so reserved bytes cannot retain a prior operation.
    same_row(static_cast<std::size_t>(layout._sourceOffset), 64, 128);
    if (image._inputIndex != recorded::progress_no_index)
    {
      same_row(static_cast<std::size_t>(layout._inputsOffset + image._inputIndex * 128), 192, 128);
    }
    else
    {
      zero_range(192, 128);
    }
    if (image._groupIndex != recorded::progress_no_index)
    {
      same_row(static_cast<std::size_t>(layout._groupsOffset + image._groupIndex * 16), 320, 16);
    }
    else
    {
      zero_range(320, 16);
    }
    if (image._receiptSequence != 0)
    {
      same_row(static_cast<std::size_t>(layout._receiptOffsets[image._inputIndex] +
          (image._receiptSequence - 1) * 64), 336, 64);
    }
    else
    {
      zero_range(336, 64);
    }
    zero_range(56, 8);
    zero_range(400, 112);
  };
  const auto commit_and_check = [&](const recorded::ProgressImage& image)
  {
    require_value(store.commit(image));
    check_rows(image);
  };
  auto attachment = next_image(store);
  attachment._source._actorIncarnation = 7;
  commit_and_check(attachment);
  commit_and_check(issue_image(store, 1));
  commit_and_check(resolve_image(store, false));
  commit_and_check(issue_image(store, 0));
  commit_and_check(resolve_image(store, true));

  // This source-only operation reuses a slot that previously held all four
  // rows. Omitting a row must encode zeros, not retain those earlier bytes.
  auto replacement = next_image(store);
  replacement._source._actorIncarnation = 8;
  replacement._source._issuance = 0;
  commit_and_check(replacement);
  commit_and_check(issue_image(store, 1));

  // Recovery installs the selected image bytes after a torn working input.
  // The operation image itself must remain unchanged throughout settlement.
  const auto acknowledged = resolve_image(store, true);
  observer._point = recorded::ProgressCheckpoint::PartialInput;
  expect_error(store.commit(acknowledged), ErrorCode::OutcomeUnknown);
  const auto before = stored_bytes();
  require_value(store.recover());
  check_rows(acknowledged);
  const auto after = stored_bytes();
  const auto selected = static_cast<std::size_t>(layout._imagesOffset + (acknowledged._generation & 1) * 512);
  EXPECT_TRUE(std::equal(before.begin() + static_cast<std::ptrdiff_t>(selected),
                        before.begin() + static_cast<std::ptrdiff_t>(selected + 512),
                        after.begin() + static_cast<std::ptrdiff_t>(selected)));
}

TEST_F(RecordedProgressTest, BoundedUpdatesMatchFullyValidatedImagesForAllAdmittedPolicies)
{
  add_input(3);
  enum class Operation
  {
    Issue,
    Acknowledge,
    Release
  };
  for (const auto selection : {SelectionPolicy::Strict, SelectionPolicy::RoundRobin, SelectionPolicy::Fair})
  {
    SCOPED_TRACE(static_cast<unsigned>(selection));
    _options._selection = selection;
    const auto exercise = [&](bool bounded)
    {
      recreate();
      auto store = require_value(recorded::ProgressStore::open(_options));
      attach(store);
      std::vector<std::vector<std::byte>> observations;
      const auto apply = [&](const recorded::ProgressImage& expected, Operation operation)
      {
        if (bounded)
        {
          const TaskClaim actor{_options._session, _options._consumer, expected._source._actorIncarnation};
          const DeliveryToken token{actor, _options._source, _options._bindings[expected._inputIndex]._queue,
              expected._receiptSequence, expected._receipt._issuance};
          const auto update = [&]
          {
            if (operation == Operation::Issue)
            {
              return store.issue(actor, expected._inputIndex, expected._receiptSequence,
                  expected._input._protectedReference, *expected._source._dequeuedAt);
            }
            return operation == Operation::Acknowledge ? store.acknowledge(token, *expected._receipt._acknowledgedAt)
                                                        : store.release(token);
          }();
          require_value(update._outcome);
          EXPECT_TRUE(update._image);
          if (update._image)
          {
            EXPECT_EQ(update._image->_generation, expected._generation);
            EXPECT_EQ(update._image->_source, expected._source);
            EXPECT_EQ(update._image->_inputIndex, expected._inputIndex);
            EXPECT_EQ(update._image->_input, expected._input);
            EXPECT_EQ(update._image->_groupIndex, expected._groupIndex);
            EXPECT_EQ(update._image->_group, expected._group);
            EXPECT_EQ(update._image->_receiptSequence, expected._receiptSequence);
            EXPECT_EQ(update._image->_receipt, expected._receipt);
          }
        }
        else
        {
          require_value(store.commit(expected));
        }
        auto bytes = stored_bytes();
        const auto layout = require_value(recorded::progress_layout(_options));
        // Recreated files have a new inode in the header. Every working row,
        // canonical operation image and receipt after the header must match.
        bytes.erase(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(layout._sourceOffset));
        observations.push_back(std::move(bytes));
      };
      const auto make_issue = [&](std::size_t index, std::uint64_t remaining, UtcTimestamp time)
      {
        auto image = issue_image(store, index, time);
        if (selection == SelectionPolicy::Fair)
        {
          image._input._budgetRound = 1;
          image._input._remainingBudget = remaining;
        }
        return image;
      };
      apply(make_issue(1, 2, UtcTimestamp{std::chrono::nanoseconds{-7}}), Operation::Issue);
      apply(resolve_image(store, false), Operation::Release);
      apply(make_issue(0, 0, UtcTimestamp{}), Operation::Issue);
      apply(resolve_image(store, true), Operation::Acknowledge);
      apply(make_issue(1, 1, UtcTimestamp{std::chrono::nanoseconds{13}}), Operation::Issue);
      apply(resolve_image(store, true), Operation::Acknowledge);
      return observations;
    };
    const auto generic = exercise(false);
    EXPECT_EQ(exercise(true), generic);
  }
}

TEST_F(RecordedProgressTest, BoundedArgumentsAndStaleTokensCannotPrepareOrMutateProgress)
{
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  const TaskClaim actor{_options._session, _options._consumer, 7};
  const auto rejected = [&](const recorded::ProgressUpdate& update, ErrorCode code, const std::vector<std::byte>& before)
  {
    expect_error(update._outcome, code);
    EXPECT_FALSE(update._image);
    EXPECT_EQ(stored_bytes(), before);
  };
  auto before = stored_bytes();
  auto wrong = actor;
  ++wrong._incarnation;
  rejected(store.issue(wrong, 0, 1, 4096, UtcTimestamp{}), ErrorCode::WrongOwner, before);
  wrong = actor;
  ++wrong._session._low;
  rejected(store.issue(wrong, 0, 1, 4096, UtcTimestamp{}), ErrorCode::WrongOwner, before);
  wrong = actor;
  wrong._task = TaskId{99};
  rejected(store.issue(wrong, 0, 1, 4096, UtcTimestamp{}), ErrorCode::WrongOwner, before);
  rejected(store.issue(actor, 1, 1, 4096, UtcTimestamp{}), ErrorCode::InvalidArgument, before);
  rejected(store.issue(actor, 0, 0, 4096, UtcTimestamp{}), ErrorCode::InvalidArgument, before);
  rejected(store.issue(actor, 0, 2, 4096, UtcTimestamp{}), ErrorCode::InvalidArgument, before);
  rejected(store.issue(actor, 0, 1, 0, UtcTimestamp{}), ErrorCode::InvalidArgument, before);

  const auto issued = store.issue(actor, 0, 1, 4096, UtcTimestamp{});
  require_value(issued._outcome);
  ASSERT_TRUE(issued._image);
  const DeliveryToken token{actor, _options._source, _options._bindings[0]._queue, 1, issued._image->_source._pinIssuance};
  before = stored_bytes();
  rejected(store.issue(actor, 0, 1, 4096, UtcTimestamp{}), ErrorCode::InvalidState, before);
  for (std::size_t field = 0; field != 7; ++field)
  {
    auto stale = token;
    switch (field)
    {
      case 0: ++stale._consumer._session._low; break;
      case 1: stale._consumer._task = TaskId{99}; break;
      case 2: ++stale._consumer._incarnation; break;
      case 3: stale._sourceSet = SourceQueueSetId{99}; break;
      case 4: stale._queue = QueueId{99}; break;
      case 5: ++stale._sequence; break;
      case 6: ++stale._issuance; break;
    }
    rejected(store.acknowledge(stale, UtcTimestamp{}), ErrorCode::StaleDelivery, before);
    rejected(store.release(stale), ErrorCode::StaleDelivery, before);
  }
  require_value(store.release(token)._outcome);
  before = stored_bytes();
  rejected(store.issue(actor, 0, 1, 8192, UtcTimestamp{}), ErrorCode::IoError, before);
  const auto reissued = store.issue(actor, 0, 1, 4096, UtcTimestamp{});
  require_value(reissued._outcome);
  ASSERT_TRUE(reissued._image);
  EXPECT_EQ(reissued._image->_source._pinIssuance, 2u);
}

TEST_F(RecordedProgressTest, BoundedResolutionValidatesTheLiveMappedReceiptBeforeAnyWrite)
{
  for (const bool acknowledge : {false, true})
  {
    for (std::size_t corruptedOffset = 0; corruptedOffset != 64; ++corruptedOffset)
    {
      SCOPED_TRACE(acknowledge);
      SCOPED_TRACE(corruptedOffset);
      recreate();
      auto store = require_value(recorded::ProgressStore::open(_options));
      attach(store);
      const TaskClaim actor{_options._session, _options._consumer, 7};
      const auto issued = store.issue(actor, 0, 1, 4096, UtcTimestamp{});
      require_value(issued._outcome);
      const DeliveryToken token{actor, _options._source, _options._bindings[0]._queue, 1, 1};
      // Private serialized corruption covers every state, identity, time and
      // reserved byte. No changed byte may be normalized by ACK or release.
      const auto valid = stored_bytes();
      auto corrupt = valid;
      const auto layout = require_value(recorded::progress_layout(_options));
      corrupt[static_cast<std::size_t>(layout._receiptOffsets[0]) + corruptedOffset] ^= std::byte{1};
      write_bytes(corrupt);
      const auto failed = acknowledge ? store.acknowledge(token, UtcTimestamp{}) : store.release(token);
      expect_error(failed._outcome, ErrorCode::IoError);
      EXPECT_FALSE(failed._image);
      EXPECT_EQ(stored_bytes(), corrupt);
      write_bytes(valid);
      const auto resolved = resolve_with_receipt_cost(store, token, acknowledge);
      require_value(resolved._outcome);
      ASSERT_TRUE(resolved._image);
      EXPECT_EQ(resolved._image->_receipt._state, acknowledge ? recorded::ProgressReceiptState::Acknowledged
                                                             : recorded::ProgressReceiptState::Pending);
    }
  }
}

TEST_F(RecordedProgressTest, ReceiptCacheTracksGenericUpdatesSameSlotReissueReplacementAndReopen)
{
  add_input(3);
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  auto issued = issue_image(store, 1, UtcTimestamp{std::chrono::nanoseconds{-7}});
  require_value(store.commit(issued));
  const auto oldToken = progress_token(_options, issued);
  require_value(resolve_with_receipt_cost(store, oldToken, false)._outcome);

  // Reuse the same receipt slot with a new issuance/time through the generic
  // fixture path. The old token cannot authorize the refreshed cached bytes.
  issued = issue_image(store, 1, UtcTimestamp{});
  require_value(store.commit(issued));
  const auto currentToken = progress_token(_options, issued);
  const auto beforeStale = stored_bytes();
  expect_error(store.acknowledge(oldToken, UtcTimestamp{})._outcome, ErrorCode::StaleDelivery);
  expect_error(store.release(oldToken)._outcome, ErrorCode::StaleDelivery);
  EXPECT_EQ(stored_bytes(), beforeStale);

  // Generic replacement releases the predecessor pin. It must not leave the
  // old actor's cache usable for the new actor or another selected input.
  auto replacement = resolve_image(store, false);
  replacement._source._actorIncarnation = 8;
  replacement._source._issuance = 0;
  require_value(store.commit(replacement));
  const TaskClaim actor{_options._session, _options._consumer, 8};
  const auto other = store.issue(actor, 0, 1, 4096, UtcTimestamp{std::chrono::nanoseconds{13}});
  require_value(other._outcome);
  ASSERT_TRUE(other._image);
  require_value(resolve_with_receipt_cost(store, progress_token(_options, *other._image), true)._outcome);
  const auto reissued = store.issue(actor, 1, 1, issued._input._protectedReference, UtcTimestamp{});
  require_value(reissued._outcome);
  ASSERT_TRUE(reissued._image);
  const auto token = progress_token(_options, *reissued._image);
  expect_error(store.release(currentToken)._outcome, ErrorCode::StaleDelivery);
  store = {};

  diagnostics::Sample cold;
  {
    diagnostics::Capture capture(cold, diagnostics::Collection::Counts);
    store = require_value(recorded::ProgressStore::open(_options));
  }
  if constexpr (diagnostics::instrumentation_enabled)
  {
    // Cold attachment still fully decodes accepted progress before warming a
    // cache. This positive control distinguishes removed work from dead hooks.
    EXPECT_TRUE(cold._valid);
    EXPECT_GT(cold._counters[static_cast<std::size_t>(diagnostics::Counter::ProgressReceiptDecodes)], 0u);
  }
  diagnostics::Sample inspection;
  recorded::ProgressReceipt receipt;
  {
    diagnostics::Capture capture(inspection, diagnostics::Collection::Counts);
    receipt = require_value(store.receipt(1, 1));
  }
  EXPECT_EQ(receipt._consumerIncarnation, 8u);
  EXPECT_EQ(receipt._issuance, token._issuance);
  EXPECT_EQ(receipt._dequeuedAt, UtcTimestamp{});
  if constexpr (diagnostics::instrumentation_enabled)
  {
    EXPECT_TRUE(inspection._valid);
    EXPECT_EQ(inspection._counters[static_cast<std::size_t>(diagnostics::Counter::ProgressReceiptDecodes)], 1u);
    EXPECT_EQ(inspection._counters[static_cast<std::size_t>(diagnostics::Counter::ProgressReceiptComparisons)], 0u);
  }
  require_value(resolve_with_receipt_cost(store, token, true)._outcome);
  EXPECT_EQ(require_value(store.input(1))._acknowledged, 1u);
}

TEST_F(RecordedProgressTest, KnownPrecommitResolutionFailuresRetainTheCurrentReceiptCache)
{
  for (const bool acknowledge : {false, true})
  {
    for (const auto point : {recorded::ProgressCheckpoint::PartialImage, recorded::ProgressCheckpoint::BeforeSelector})
    {
      SCOPED_TRACE(acknowledge);
      SCOPED_TRACE(static_cast<unsigned>(point));
      recreate();
      ErrorAtProgress observer;
      auto store = require_value(recorded::ProgressStore::open(_options, &observer));
      attach(store);
      const TaskClaim actor{_options._session, _options._consumer, 7};
      const auto issued = store.issue(actor, 0, 1, 4096, UtcTimestamp{});
      require_value(issued._outcome);
      ASSERT_TRUE(issued._image);
      const auto token = progress_token(_options, *issued._image);
      observer._point = point;
      const auto failed = acknowledge ? store.acknowledge(token, UtcTimestamp{}) : store.release(token);
      expect_error(failed._outcome, ErrorCode::IoError);
      ASSERT_TRUE(failed._image);
      EXPECT_EQ(require_value(store.snapshot())._source._pinSequence, 1u);
      // No recover() call: a rejected inactive image cannot invalidate the
      // still-current pin's validated canonical receipt.
      require_value(resolve_with_receipt_cost(store, token, acknowledge)._outcome);
    }
  }
}

TEST_F(RecordedProgressTest, RecoveryRefreshesReceiptCacheAfterSelectedIssueAndResolutionFailures)
{
  enum class Operation
  {
    Issue,
    Acknowledge,
    Release
  };
  for (const auto operation : {Operation::Issue, Operation::Acknowledge, Operation::Release})
  {
    for (const auto point : {recorded::ProgressCheckpoint::SelectorPublished,
         recorded::ProgressCheckpoint::PartialReceipt, recorded::ProgressCheckpoint::BeforeApplied,
         recorded::ProgressCheckpoint::AppliedPublished})
    {
      SCOPED_TRACE(static_cast<unsigned>(operation));
      SCOPED_TRACE(static_cast<unsigned>(point));
      recreate();
      ErrorAtProgress observer;
      auto store = require_value(recorded::ProgressStore::open(_options, &observer));
      attach(store);
      const TaskClaim actor{_options._session, _options._consumer, 7};
      DeliveryToken token{actor, _options._source, _options._bindings[0]._queue, 1, 1};
      if (operation != Operation::Issue)
      {
        require_value(store.issue(actor, 0, 1, 4096, UtcTimestamp{})._outcome);
      }
      observer._point = point;
      const auto failed = [&]
      {
        if (operation == Operation::Issue)
        {
          return store.issue(actor, 0, 1, 4096, UtcTimestamp{});
        }
        return operation == Operation::Acknowledge ? store.acknowledge(token, UtcTimestamp{}) : store.release(token);
      }();
      expect_error(failed._outcome, ErrorCode::OutcomeUnknown);
      ASSERT_TRUE(failed._image);
      expect_error(store.acknowledge(token, UtcTimestamp{})._outcome, ErrorCode::IoError);

      diagnostics::Sample recovery;
      {
        diagnostics::Capture capture(recovery, diagnostics::Collection::Counts);
        require_value(store.recover());
      }
      if constexpr (diagnostics::instrumentation_enabled)
      {
        EXPECT_TRUE(recovery._valid);
        EXPECT_GT(recovery._counters[static_cast<std::size_t>(diagnostics::Counter::ProgressReceiptDecodes)], 0u);
      }
      if (operation == Operation::Issue)
      {
        require_value(resolve_with_receipt_cost(store, token, true)._outcome);
      }
      else
      {
        // A selected resolution leaves no pin cache. The next issue either
        // advances to sequence2 or reuses the released protected sequence1.
        const auto sequence = operation == Operation::Acknowledge ? 2u : 1u;
        const auto reference = operation == Operation::Acknowledge ? 8192u : 4096u;
        const auto next = store.issue(actor, 0, sequence, reference, UtcTimestamp{std::chrono::nanoseconds{13}});
        require_value(next._outcome);
        ASSERT_TRUE(next._image);
        require_value(resolve_with_receipt_cost(store, progress_token(_options, *next._image), true)._outcome);
      }
    }
  }
}

TEST_F(RecordedProgressTest, EveryNewWorkingRowBoundarySettlesTheSelectedAbsoluteImage)
{
  add_input(3);
  for (const auto point : {recorded::ProgressCheckpoint::PartialImage, recorded::ProgressCheckpoint::ImageWritten,
       recorded::ProgressCheckpoint::BeforeSelector, recorded::ProgressCheckpoint::SelectorPublished,
       recorded::ProgressCheckpoint::PartialReceipt, recorded::ProgressCheckpoint::ReceiptInstalled,
       recorded::ProgressCheckpoint::PartialInput, recorded::ProgressCheckpoint::InputInstalled,
       recorded::ProgressCheckpoint::PartialGroup, recorded::ProgressCheckpoint::GroupInstalled,
       recorded::ProgressCheckpoint::PartialSource, recorded::ProgressCheckpoint::SourceInstalled,
       recorded::ProgressCheckpoint::BeforeApplied, recorded::ProgressCheckpoint::AppliedPublished})
  {
    recreate();
    ErrorAtProgress observer;
    auto store = require_value(recorded::ProgressStore::open(_options, &observer));
    attach(store);
    observer._point = point;
    const auto attempted = issue_image(store, 1);
    const bool selected = point != recorded::ProgressCheckpoint::PartialImage &&
                          point != recorded::ProgressCheckpoint::ImageWritten &&
                          point != recorded::ProgressCheckpoint::BeforeSelector;
    expect_error(store.commit(attempted), selected ? ErrorCode::OutcomeUnknown : ErrorCode::IoError);
    if (selected)
    {
      expect_error(store.input(1), ErrorCode::IoError);
    }
    require_value(store.recover());
    const auto snapshot = require_value(store.snapshot());
    EXPECT_EQ(snapshot._generation, selected ? 2u : 1u);
    EXPECT_EQ(snapshot._source._pinInput, selected ? 1u : recorded::progress_no_index);
    EXPECT_EQ(require_value(store.input(0)), recorded::ProgressInputState{});
    EXPECT_EQ(require_value(store.input(1))._credit, selected ? 1u : 0u);
    if (!selected)
    {
      require_value(store.commit(attempted));
    }
    store = {};
    auto reopened = require_value(recorded::ProgressStore::open(_options));
    EXPECT_EQ(require_value(reopened.snapshot())._source._pinInput, 1u);
    EXPECT_EQ(require_value(reopened.receipt(1, 1))._dequeuedAt, UtcTimestamp{});
    EXPECT_EQ(require_value(reopened.group(0))._lastSelectedInput, 1u);
    require_value(reopened.recover());
    EXPECT_EQ(require_value(reopened.snapshot())._generation, 2u);
  }
}

TEST_F(RecordedProgressTest, RoundRobinCursorIsSourceWideAndSurvivesReplacementWithoutGroupRows)
{
  add_input(255);
  _options._selection = SelectionPolicy::RoundRobin;
  recreate();
  EXPECT_TRUE(require_value(recorded::progress_layout(_options))._groupPriorities.empty());
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  EXPECT_EQ(require_value(store.group_count()), 0u);
  require_value(store.commit(issue_image(store, 1)));
  auto replacement = resolve_image(store, false);
  replacement._source._actorIncarnation = 8;
  replacement._source._issuance = 0;
  require_value(store.commit(replacement));
  EXPECT_EQ(require_value(store.snapshot())._source._roundRobinCursor, 1u);
  EXPECT_EQ(require_value(store.input(1))._protectedSequence, 1u);
  EXPECT_EQ(require_value(store.receipt(1, 1))._state, recorded::ProgressReceiptState::Pending);
  require_value(store.commit(issue_image(store, 0)));
  EXPECT_EQ(require_value(store.snapshot())._source._roundRobinCursor, 0u);
}

TEST(SourceRandomTest, SplitMixGoldenWordsAndRejectedDrawAdvanceTheProposal)
{
  std::uint64_t state{};
  for (const auto expected : {0xe220a8397b1dcdafULL, 0x6e789e6aa1b965f4ULL,
                             0x06c45d188009454fULL, 0xf88bb8a8724c81ecULL})
  {
    EXPECT_EQ(angaria::detail::splitmix64_next(state), expected);
  }

  // This seed's first increment wraps to zero and returns zero. With total
  // weight 3 the threshold is 1, so the next draw chooses bucket 1.
  state = 0x61c8864680b583ebULL;
  EXPECT_EQ(angaria::detail::weighted_random_bucket(state, 3), 1u);
  EXPECT_EQ(state, 0x9e3779b97f4a7c15ULL);
}

TEST_F(RecordedProgressTest, WeightedRandomIssuanceStoresZeroAsAnExplicitAfterState)
{
  _options._selection = SelectionPolicy::WeightedRandom;
  _options._effectiveSeed = 0x61c8864680b583ebULL;
  add_input(1);
  const auto layout = require_value(recorded::progress_layout(_options));
  EXPECT_TRUE(layout._groupPriorities.empty());
  const auto unbound = stored_bytes();
  EXPECT_EQ(unbound[36], std::byte{3});
  EXPECT_EQ(unbound[37], std::byte{0});
  std::array<std::byte, 8> seed{};
  put_integer(seed, 0, 0x61c8864680b583ebULL);
  EXPECT_TRUE(std::equal(seed.begin(), seed.end(), unbound.begin() + 152));
  auto wrongSeed = _options;
  ++wrongSeed._effectiveSeed;
  expect_error(recorded::ProgressStore::open(wrongSeed), ErrorCode::ConfigurationMismatch);
  EXPECT_EQ(stored_bytes(), unbound);

  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  EXPECT_EQ(require_value(store.snapshot())._source._randomState, 0x61c8864680b583ebULL);
  EXPECT_EQ(require_value(store.group_count()), 0u);
  const TaskClaim actor{_options._session, _options._consumer, 7};
  // Two ready inputs of weight 1 accept an output of zero without rejection.
  // An engaged zero after-state must replace the prior nonzero seed.
  const auto issued = store.issue(actor, 0, 1, 4096, UtcTimestamp{}, false, std::uint64_t{0});
  require_value(issued._outcome);
  ASSERT_TRUE(issued._image);
  EXPECT_EQ(require_value(store.snapshot())._source._randomState, 0u);
  EXPECT_EQ(require_value(store.snapshot())._source._roundRobinCursor, recorded::progress_no_index);
  EXPECT_EQ(issued._image->_groupIndex, recorded::progress_no_index);
  const auto bytes = stored_bytes();
  constexpr std::size_t source = 4352;
  constexpr std::size_t image = 4736; // No group rows for this two-input generation-2 image.
  EXPECT_EQ(bytes[image + 28], std::byte{3});
  const std::array<std::byte, 8> zero{};
  for (const auto offset : {source + 72, image + 64 + 72, image + 40, image + 320})
  {
    EXPECT_TRUE(std::equal(zero.begin(), zero.end(), bytes.begin() + static_cast<std::ptrdiff_t>(offset)));
  }

  auto invalidResolution = resolve_image(store, false);
  invalidResolution._source._randomState = _options._effectiveSeed;
  expect_error(store.commit(invalidResolution), ErrorCode::InvalidArgument);
  EXPECT_EQ(stored_bytes(), bytes);
  require_value(store.release(progress_token(_options, *issued._image))._outcome);
  attach(store, 8);
  EXPECT_EQ(require_value(store.snapshot())._source._randomState, 0u);
  EXPECT_EQ(require_value(store.input(0))._protectedSequence, 1u);
}

TEST_F(RecordedProgressTest, WeightedRandomRecoverUsesOnlyTheSelectedDrawState)
{
  _options._selection = SelectionPolicy::WeightedRandom;
  add_input(1);
  const TaskClaim actor{_options._session, _options._consumer, 7};
  for (const auto checkpoint : {recorded::ProgressCheckpoint::BeforeSelector,
                                recorded::ProgressCheckpoint::PartialSource})
  {
    SCOPED_TRACE(static_cast<unsigned>(checkpoint));
    recreate();
    ErrorAtProgress observer;
    const bool committed = checkpoint == recorded::ProgressCheckpoint::PartialSource;
    {
      auto store = require_value(recorded::ProgressStore::open(_options, &observer));
      attach(store);
      // Seed-zero first output is odd, selecting the second equal-weight
      // input. The before-selector error may leave a complete inactive image.
      observer._point = checkpoint;
      const auto issued = store.issue(actor, 1, 1, 4096, UtcTimestamp{}, false, 0x9e3779b97f4a7c15ULL);
      expect_error(issued._outcome, committed ? ErrorCode::OutcomeUnknown : ErrorCode::IoError);
    }
    auto reopened = require_value(recorded::ProgressStore::open(_options));
    const auto selected = require_value(reopened.snapshot());
    EXPECT_EQ(selected._generation, committed ? 2u : 1u);
    EXPECT_EQ(selected._source._randomState, committed ? 0x9e3779b97f4a7c15ULL : 0);
    EXPECT_EQ(selected._source._pinSequence, committed ? 1u : 0u);
    if (committed)
    {
      const DeliveryToken token{actor, _options._source, QueueId{5}, 1, 1};
      require_value(reopened.acknowledge(token, UtcTimestamp{})._outcome);
      EXPECT_EQ(require_value(reopened.snapshot())._source._randomState, 0x9e3779b97f4a7c15ULL);
    }
  }
}

TEST_F(RecordedProgressTest, WeightedRandomRejectsMalformedFirstSeedBeforeRecoveryWrites)
{
  _options._selection = SelectionPolicy::WeightedRandom;
  _options._effectiveSeed = std::numeric_limits<std::uint64_t>::max();
  add_input(1);
  ErrorAtProgress observer;
  {
    auto store = require_value(recorded::ProgressStore::open(_options, &observer));
    auto first = next_image(store);
    first._source._actorIncarnation = 7;
    first._source._randomState = _options._effectiveSeed;
    observer._point = recorded::ProgressCheckpoint::PartialSource;
    expect_error(store.commit(first), ErrorCode::OutcomeUnknown);
  }
  const auto original = stored_bytes();
  auto bad = original;
  // Generation 1 selects the second image slot. The selected initial state
  // with a different seed fails closed before installing anything else.
  put_integer(bad, 4736 + 512 + 64 + 72, 0);
  write_bytes(bad);
  expect_error(recorded::ProgressStore::open(_options), ErrorCode::IoError);
  EXPECT_EQ(stored_bytes(), bad);
  write_bytes(original);
  auto recovered = require_value(recorded::ProgressStore::open(_options));
  EXPECT_EQ(require_value(recovered.snapshot())._source._randomState, _options._effectiveSeed);
}

TEST_F(RecordedProgressTest, WeightedRandomSingleInputPreservesItsEffectiveSeed)
{
  _options._selection = SelectionPolicy::WeightedRandom;
  _options._effectiveSeed = 42;
  recreate();
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  const TaskClaim actor{_options._session, _options._consumer, 7};
  const auto before = stored_bytes();
  expect_error(store.issue(actor, 0, 1, 4096, UtcTimestamp{}, false, std::uint64_t{0})._outcome,
               ErrorCode::InvalidArgument);
  EXPECT_EQ(stored_bytes(), before);
  const auto issued = store.issue(actor, 0, 1, 4096, UtcTimestamp{});
  require_value(issued._outcome);
  ASSERT_TRUE(issued._image);
  EXPECT_EQ(require_value(store.snapshot())._source._randomState, 42u);
  require_value(store.release(progress_token(_options, *issued._image))._outcome);
  attach(store, 8);
  EXPECT_EQ(require_value(store.snapshot())._source._randomState, 42u);
}

TEST_F(RecordedProgressTest, NoneReservesOnlyControlAndNeverCommitsSchedulerOrDeliveryRows)
{
  add_input(3);
  _options._acknowledged = false;
  _options._selection = SelectionPolicy::RoundRobin;
  recreate();
  const auto layout = require_value(recorded::progress_layout(_options));
  EXPECT_EQ(layout._fileBytes, layout._receiptsOffset);
  EXPECT_EQ(layout._receiptOffsets, (std::vector<std::uint64_t>{0, 0}));
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  expect_error(store.receipt(0, 1), ErrorCode::UnsupportedPolicy);
  auto invalid = next_image(store);
  invalid._source._actorIncarnation = 8;
  invalid._source._roundRobinCursor = 1;
  expect_error(store.commit(invalid), ErrorCode::InvalidArgument);
  EXPECT_EQ(require_value(store.snapshot())._generation, 1u);

  store = recorded::ProgressStore{};
  _options._selection = SelectionPolicy::Fair;
  recreate();
  store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  EXPECT_EQ(require_value(store.snapshot())._source._fairRound, 0u);
  invalid = next_image(store);
  invalid._source._actorIncarnation = 8;
  invalid._source._fairRound = 1;
  expect_error(store.commit(invalid), ErrorCode::InvalidArgument);
  EXPECT_EQ(require_value(store.snapshot())._generation, 1u);

  store = recorded::ProgressStore{};
  _options._selection = SelectionPolicy::WeightedRandom;
  _options._effectiveSeed = 42;
  recreate();
  store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  EXPECT_EQ(require_value(store.snapshot())._source._randomState, 0u);
  invalid = next_image(store);
  invalid._source._actorIncarnation = 8;
  invalid._source._randomState = 42;
  expect_error(store.commit(invalid), ErrorCode::InvalidArgument);
  EXPECT_EQ(require_value(store.snapshot())._generation, 1u);
}

TEST_F(RecordedProgressTest, GeometryCanBePreflightedWithoutFilesAndRejectsAggregateOverflow)
{
  auto preflight = _options;
  preflight._bindings[0]._connectionIdentity = {};
  preflight._bindings[0]._producerIdentity = {};
  EXPECT_EQ(require_value(recorded::progress_layout(preflight))._fileBytes,
            require_value(recorded::progress_layout(_options))._fileBytes);
  expect_error(recorded::ProgressStore::open(preflight), ErrorCode::InvalidArgument);
  preflight._bindings[0]._publicationCapacity = mapped::max_log_bytes;
  expect_error(recorded::progress_layout(preflight), ErrorCode::CapacityExceeded);
  preflight = _options;
  preflight._bindings.push_back(preflight._bindings.front());
  expect_error(recorded::progress_layout(preflight), ErrorCode::InvalidArgument);
  preflight = _options;
  preflight._effectiveSeed = 1;
  expect_error(recorded::progress_layout(preflight), ErrorCode::InvalidArgument);
  preflight = _options;
  preflight._selection = SelectionPolicy::Fair;
  preflight._bindings[0]._priority = 0;
  expect_error(recorded::progress_layout(preflight), ErrorCode::InvalidArgument);
  preflight._selection = SelectionPolicy::WeightedRandom;
  expect_error(recorded::progress_layout(preflight), ErrorCode::InvalidArgument);
}

TEST_F(RecordedProgressTest, UnsupportedOrMismatchedMembershipRejectsWithoutWrites)
{
  const auto before = stored_bytes();
  auto mismatch = _options;
  ++mismatch._bindings[0]._connectionGeneration;
  expect_error(recorded::ProgressStore::open(mismatch), ErrorCode::ConfigurationMismatch);
  EXPECT_EQ(stored_bytes(), before);
  for (const auto major : {1u, 2u})
  {
    auto changed = before;
    put_integer(changed, 8, major, 2); // Both superseded readers are gone.
    write_bytes(changed);
    expect_error(recorded::ProgressStore::open(_options), ErrorCode::UnsupportedPolicy);
    EXPECT_EQ(stored_bytes(), changed);
  }
}

TEST_F(RecordedProgressTest, UnusedImageAndNoLossRowsCannotInventGapState)
{
  const auto layout = require_value(recorded::progress_layout(_options));
  {
    auto store = require_value(recorded::ProgressStore::open(_options));
    attach(store);
  }
  const auto original = stored_bytes();
  auto changed = original;
  changed[static_cast<std::size_t>(layout._imagesOffset + 512 + 400)] = std::byte{1};
  write_bytes(changed);
  expect_error(recorded::ProgressStore::open(_options), ErrorCode::IoError);
  changed = original;
  changed[static_cast<std::size_t>(layout._inputsOffset + 88)] = std::byte{1};
  write_bytes(changed);
  expect_error(recorded::ProgressStore::open(_options), ErrorCode::IoError);
}

TEST_F(RecordedProgressTest, ActualSourceClaimRejectsCopiedLinkedAndWrongPreclaimedInodes)
{
  const auto before = stored_bytes();
  auto wrong = require_value(mapped::NativeClaim::acquire_existing(_directory.path() / "producer"));
  expect_error(recorded::ProgressStore::open_claimed(_options, std::move(wrong)), ErrorCode::ConfigurationMismatch);
  EXPECT_EQ(stored_bytes(), before);
  auto owner = require_value(recorded::ProgressStore::open(_options));
  expect_error(recorded::ProgressStore::open(_options), ErrorCode::OwnershipBusy);
  auto copied = _options;
  copied._path = _directory.path() / "copied-progress";
  std::filesystem::copy_file(_options._path, copied._path);
  expect_error(recorded::ProgressStore::open(copied), ErrorCode::ConfigurationMismatch);
  auto linked = _options;
  linked._path = _directory.path() / "linked-progress";
  std::filesystem::create_hard_link(_options._path, linked._path);
  expect_error(recorded::ProgressStore::open(linked), ErrorCode::IoError);
}

TEST_F(RecordedProgressTest, InvalidTransitionsCannotRotateOrResolveAnotherInput)
{
  add_input(3);
  auto store = require_value(recorded::ProgressStore::open(_options));
  attach(store);
  auto invalid = issue_image(store);
  invalid._generation = 9;
  expect_error(store.commit(invalid), ErrorCode::InvalidArgument);
  invalid = issue_image(store);
  invalid._groupIndex = 0; // Input zero belongs to lower-priority group one.
  expect_error(store.commit(invalid), ErrorCode::InvalidArgument);
  invalid = issue_image(store);
  invalid._input._credit = 2;
  expect_error(store.commit(invalid), ErrorCode::InvalidArgument);
  EXPECT_EQ(require_value(store.snapshot())._generation, 1u);
  require_value(store.commit(issue_image(store)));
  invalid = resolve_image(store, true);
  invalid._inputIndex = 1;
  expect_error(store.commit(invalid), ErrorCode::InvalidArgument);
  EXPECT_EQ(require_value(store.input(1))._acknowledged, 0u);
  require_value(store.commit(resolve_image(store, true)));
}

TEST_F(RecordedProgressTest, UnchangedRowsOutsideSelectedImageAreValidatedBeforeRecoveryWrites)
{
  add_input(3);
  const auto layout = require_value(recorded::progress_layout(_options));
  ErrorAtProgress observer;
  {
    auto store = require_value(recorded::ProgressStore::open(_options, &observer));
    attach(store);
    observer._point = recorded::ProgressCheckpoint::PartialInput;
    expect_error(store.commit(issue_image(store, 1)), ErrorCode::OutcomeUnknown);
  }
  auto changed = stored_bytes();
  // The selected image repairs input one, not arbitrary corruption in input zero.
  changed[static_cast<std::size_t>(layout._inputsOffset + 127)] = std::byte{1};
  write_bytes(changed);
  expect_error(recorded::ProgressStore::open(_options), ErrorCode::IoError);
  EXPECT_EQ(stored_bytes(), changed);
}

TEST_F(RecordedProgressTest, StaleTaskCannotSettleANewerSelectedSourceOperation)
{
  ErrorAtProgress observer;
  {
    auto store = require_value(recorded::ProgressStore::open(_options, &observer));
    attach(store);
    auto replacement = next_image(store);
    replacement._source._actorIncarnation = 8;
    observer._point = recorded::ProgressCheckpoint::SelectorPublished;
    expect_error(store.commit(replacement), ErrorCode::OutcomeUnknown);
  }
  const auto before = stored_bytes();
  auto staleClaim = require_value(mapped::NativeClaim::acquire_existing(_options._path));
  expect_error(recorded::ProgressStore::open_claimed(_options, std::move(staleClaim), nullptr, true,
      TaskClaim{_options._session, _options._consumer, 7}), ErrorCode::WrongOwner);
  EXPECT_EQ(stored_bytes(), before);

  // A matching current Task can finish that same committed absolute image.
  auto matchingClaim = require_value(mapped::NativeClaim::acquire_existing(_options._path));
  auto store = require_value(recorded::ProgressStore::open_claimed(_options, std::move(matchingClaim), nullptr, true,
      TaskClaim{_options._session, _options._consumer, 8}));
  EXPECT_EQ(require_value(store.snapshot())._source._actorIncarnation, 8u);
  EXPECT_EQ(require_value(store.snapshot())._generation, 2u);
}

TEST_F(RecordedProgressTest, LastFreshIssuanceCannotConsumeItsReservedTerminalGeneration)
{
  const auto maximum = std::numeric_limits<std::uint64_t>::max();
  const auto layout = require_value(recorded::progress_layout(_options));
  {
    auto store = require_value(recorded::ProgressStore::open(_options));
    attach(store);
  }
  auto changed = stored_bytes();
  std::array<std::byte, 512> image{};
  std::copy_n(changed.begin() + static_cast<std::ptrdiff_t>(layout._imagesOffset + 512), image.size(), image.begin());
  put_integer(image, 0, maximum - 1);
  std::copy(image.begin(), image.end(), changed.begin() + static_cast<std::ptrdiff_t>(layout._imagesOffset));
  put_integer(changed, 256, maximum - 1);
  put_integer(changed, 512, maximum - 1);
  write_bytes(changed);
  auto store = require_value(recorded::ProgressStore::open(_options));
  expect_error(store.commit(issue_image(store)), ErrorCode::CapacityExceeded);
  EXPECT_EQ(require_value(store.snapshot())._generation, maximum - 1);
}
