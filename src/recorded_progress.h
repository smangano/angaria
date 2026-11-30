#pragma once

// One consumer-owned Source coordinates its input rows and processing pin.
// Accepted message bytes remain in producer logs; these mappings are progress.
#include "angaria/identities.h"
#include "angaria/results.h"
#include "angaria/descriptors.h"
#include "native_file.h"
#include "native_claim.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace angaria::detail::recorded
{
  inline constexpr std::size_t progress_header_bytes = 256;
  inline constexpr std::size_t progress_control_bytes = 4096;
  inline constexpr std::size_t progress_selector_offset = 256;
  inline constexpr std::size_t progress_applied_offset = 512;
  inline constexpr std::size_t progress_binding_bytes = 128;
  inline constexpr std::size_t progress_state_bytes = 128;
  inline constexpr std::size_t progress_input_bytes = 128;
  inline constexpr std::size_t progress_group_bytes = 16;
  inline constexpr std::size_t progress_image_bytes = 512;
  inline constexpr std::size_t progress_receipt_bytes = 64;
  inline constexpr std::size_t progress_gap_bytes = 64;
  inline constexpr std::uint64_t progress_no_index = std::numeric_limits<std::uint64_t>::max();

  struct ProgressBinding
  {
    QueueId _queue{};
    TaskId _producer{};
    std::uint64_t _connectionGeneration{};
    mapped::FileIdentity _connectionIdentity{};
    mapped::FileIdentity _producerIdentity{};
    std::uint64_t _publicationCapacity{};
    std::uint8_t _priority{1};
    DeliveryPolicy _delivery{DeliveryPolicy::RecoverFromLog};

    bool operator==(const ProgressBinding&) const = default;
  };

  struct ProgressOptions
  {
    std::filesystem::path _path;
    SessionId _session{};
    TaskId _consumer{};
    SourceQueueSetId _source{};
    std::uint32_t _liveAbiProfile{};
    SelectionPolicy _selection{SelectionPolicy::Strict};
    bool _acknowledged{true};
    std::uint64_t _effectiveSeed{};
    std::uint64_t _topologyRevision{};
    std::vector<ProgressBinding> _bindings;
  };

  struct ProgressLayout
  {
    std::uint64_t _membershipOffset{progress_control_bytes};
    std::uint64_t _sourceOffset{};
    std::uint64_t _inputsOffset{};
    std::uint64_t _groupsOffset{};
    std::uint64_t _imagesOffset{};
    std::uint64_t _receiptsOffset{};
    std::uint64_t _fileBytes{};
    std::vector<std::uint8_t> _groupPriorities;
    std::vector<std::uint64_t> _receiptOffsets;
    std::uint64_t _gapsOffset{};
    std::vector<std::uint64_t> _gapOffsets;
  };

  // Checked offline geometry. Callers can preflight reservations and write
  // independent wire fixtures without duplicating sizing or assuming N==1.
  Result<ProgressLayout> progress_layout(const ProgressOptions& options);

  enum class ProgressReceiptState : std::uint64_t
  {
    Pending,
    Issued,
    Acknowledged,
    Lost
  };

  struct ProgressState
  {
    std::uint64_t _actorIncarnation{};
    std::uint64_t _issuance{};
    std::uint64_t _pinInput{progress_no_index};
    std::uint64_t _pinSequence{};
    std::uint64_t _pinIssuance{};
    std::optional<UtcTimestamp> _dequeuedAt;
    std::uint64_t _roundRobinCursor{progress_no_index};
    std::uint64_t _fairRound{};
    // Authoritative only after attaching a required-mode WeightedRandom Source.
    std::uint64_t _randomState{};
    // A pending notification is independent of the protected input anchor.
    std::uint64_t _pendingGapInput{progress_no_index};
    std::uint64_t _pendingGapEntry{};
    std::uint64_t _reservedGenerations{};

    bool operator==(const ProgressState&) const = default;
  };

  struct ProgressInputState
  {
    std::uint64_t _acknowledged{};
    std::uint64_t _resolved{};
    std::uint64_t _credit{};
    std::uint64_t _protectedSequence{};
    std::uint64_t _protectedReference{};
    std::uint64_t _budgetRound{};
    std::uint64_t _remainingBudget{};
    std::optional<UtcTimestamp> _lastAcknowledgedAt;
    std::uint64_t _firstLoss{};
    std::uint64_t _restartFloor{};
    std::uint64_t _gapCount{};
    bool _anchorPending{};

    bool operator==(const ProgressInputState&) const = default;
  };

  struct ProgressGroupState
  {
    std::uint64_t _lastSelectedInput{progress_no_index};

    bool operator==(const ProgressGroupState&) const = default;
  };

  struct ProgressReceipt
  {
    ProgressReceiptState _state{ProgressReceiptState::Pending};
    std::uint64_t _consumerIncarnation{};
    std::uint64_t _issuance{};
    std::optional<UtcTimestamp> _dequeuedAt;
    std::optional<UtcTimestamp> _acknowledgedAt;

    bool operator==(const ProgressReceipt&) const = default;
  };

  struct ProgressGap
  {
    std::uint64_t _first{};
    std::uint64_t _last{};
    std::uint64_t _anchorSequence{};
    std::uint64_t _anchorReference{};

    bool operator==(const ProgressGap&) const = default;
  };

  struct ProgressImage
  {
    std::uint64_t _generation{};
    ProgressState _source;
    std::uint64_t _inputIndex{progress_no_index};
    ProgressInputState _input;
    std::uint64_t _groupIndex{progress_no_index};
    ProgressGroupState _group;
    // Zero changes no receipt; otherwise belongs to _inputIndex's ledger.
    std::uint64_t _receiptSequence{};
    ProgressReceipt _receipt;
    std::uint64_t _gapEntry{};
    ProgressGap _gap;
  };

  struct ProgressSnapshot
  {
    std::uint64_t _generation{};
    ProgressState _source;
  };

  // Bounded operations construct one after-image inside the progress owner.
  // A prepared image accompanies OutcomeUnknown so its exact token/time can
  // be retained for settlement. Only a successful outcome permits hint repair.
  struct ProgressUpdate
  {
    std::optional<ProgressImage> _image;
    OperationResult _outcome;
  };

  enum class ProgressCheckpoint
  {
    PartialImage,
    ImageWritten,
    BeforeSelector,
    SelectorPublished,
    PartialReceipt,
    ReceiptInstalled,
    PartialInput,
    InputInstalled,
    PartialGroup,
    GroupInstalled,
    PartialSource,
    SourceInstalled,
    BeforeApplied,
    AppliedPublished,
    PartialGap,
    GapInstalled
  };

  class ProgressObserver
  {
  public:
    virtual ~ProgressObserver() = default;
    virtual OperationResult checkpoint(ProgressCheckpoint point) = 0;
  };

  class ProgressStore
  {
  public:
    ProgressStore() noexcept;
    ~ProgressStore();
    ProgressStore(ProgressStore&&) noexcept;
    ProgressStore& operator=(ProgressStore&&) noexcept;
    ProgressStore(const ProgressStore&) = delete;
    ProgressStore& operator=(const ProgressStore&) = delete;

    static OperationResult create(const ProgressOptions& options);
    // The actual progress inode is the common Source owner. The coordinator
    // validates and claims every connection before its first progress commit.
    static Result<ProgressStore> open(const ProgressOptions& options, ProgressObserver* observer = nullptr,
                                       bool threadBound = true);
    static Result<ProgressStore> open_claimed(const ProgressOptions& options, mapped::NativeClaim claim,
        ProgressObserver* observer = nullptr, bool threadBound = true,
        std::optional<TaskClaim> actor = {});
    Result<ProgressSnapshot> snapshot() const;
    Result<ProgressInputState> input(std::size_t index) const;
    Result<ProgressGroupState> group(std::size_t index) const;
    Result<std::size_t> group_count() const;
    // Receipt presence never independently establishes message acceptance.
    Result<ProgressReceipt> receipt(std::size_t input, std::uint64_t sequence) const;
    Result<ProgressGap> gap(std::size_t input, std::uint64_t entry) const;
    // A Fair coordinator requests replenishment only after resolving that no
    // ready input has allowance. The store installs the round and one debit.
    // A WeightedRandom coordinator supplies the proposed state only after a
    // draw. An empty proposal preserves the current state, including zero.
    ProgressUpdate issue(TaskClaim actor, std::size_t input, std::uint64_t sequence,
        std::uint64_t protectedReference, UtcTimestamp dequeuedAt, bool replenishFair = false,
        std::optional<std::uint64_t> randomAfterState = {});
    ProgressUpdate acknowledge(DeliveryToken token, UtcTimestamp acknowledgedAt);
    ProgressUpdate release(DeliveryToken token);
    ProgressUpdate commit_gap(TaskClaim actor, std::size_t input, std::uint64_t first,
        std::uint64_t last, std::uint64_t anchorReference);
    // None persists only loss notification/anchor settlement; ordinary
    // unacknowledged messages still require no operation image.
    ProgressUpdate settle_none(TaskClaim actor, std::size_t input, std::uint64_t sequence);
    OperationResult commit(const ProgressImage& image);
    // Settles only the selected absolute image. Hints are reconciled by the
    // coordinator, including when selected==applied after interrupted hints.
    OperationResult recover();

  private:
    struct State;
    explicit ProgressStore(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };
} // namespace angaria::detail::recorded
