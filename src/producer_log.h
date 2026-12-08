#pragma once

#include "producer_log_format.h"
#include "native_file.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <type_traits>
#include <vector>

namespace angaria::detail
{
  struct PayloadBinding;
}

namespace angaria::detail::recorded
{
  struct ProducerLogPaths
  {
    std::filesystem::path _log;
    std::filesystem::path _owner;
  };

  struct ProducerPublishingBinding
  {
    PublishingQueueSetId _id{};
    std::uint64_t _topologyRevision{};
    std::vector<QueueId> _destinations;
    AcceptancePolicy _acceptance{AcceptancePolicy::AllDestinations};
    // Populated in the log's validated local copy for retry-enabled sets.
    std::vector<std::size_t> _retryDestinationOrder{};
  };

  struct ProducerLogOptions
  {
    ProducerLogHeader _header;
    // Frozen outgoing Queue identities supplied by the checked catalog owner.
    // Opening copies this bounded list; normal operations do not consult Session.
    std::vector<QueueId> _queues;
    // All Queue and Source options for a producer share the catalog's frozen
    // ordered membership. Open validates it before keeping a local index.
    std::shared_ptr<const std::vector<ProducerPublishingBinding>> _publishingSets{};
    // Sorted exact schema bindings supplied by public sealed admission. The
    // private prepared-storage fixtures may omit a catalog for codec tests.
    std::shared_ptr<const std::vector<PayloadBinding>> _payloadBindings{};

    std::span<const ProducerPublishingBinding> publishing_sets() const noexcept
    {
      return _publishingSets ? std::span<const ProducerPublishingBinding>{*_publishingSets}
                             : std::span<const ProducerPublishingBinding>{};
    }
  };

  // Limits for an archive's bounded-memory scan of retained disk history.
  struct ProducerScanBounds
  {
    std::uint64_t _bytes;
    std::uint64_t _records;
  };

  struct ProducerAppendRequest
  {
    PublicationId _publication{};
    QueueId _queue{};
    MessageView _message;
    std::uint64_t _schemaReference{};
    std::uint64_t _topologyRevision{};
    // The upper layer samples its acceptance clock. No clock or schema lookup
    // is hidden in this prepared-storage primitive; epoch zero is valid.
    // On an accepted-ID retry, the recorded timestamp wins over a new sample.
    UtcTimestamp _publishedAt{};
  };

  struct ProducerAppendResult
  {
    LogReference _reference;
    std::uint64_t _recordOrdinal{};
    std::uint64_t _queueSequence{}; // Direct sequence only. A Publishing result uses zero.
    bool _duplicate{};
  };

  struct SendWaitControl
  {
    std::chrono::steady_clock::time_point _deadline;
    const std::stop_token& _stop;

    // The maximum time point represents a nonblocking, zero-duration attempt.
    OperationResult check() const;
  };

  struct ProducerPublishingAppendRequest
  {
    PublicationId _publication{};
    PublishingQueueSetId _publishingSet{};
    std::span<const QueueId> _destinations;
    MessageView _message;
    std::uint64_t _schemaReference{};
    std::uint64_t _topologyRevision{};
    UtcTimestamp _publishedAt{};
    // In snapshot order. Zero means a full Queue. An empty span marks all
    // destinations eligible. Repeating an accepted ID ignores current credit.
    std::span<const std::uint64_t> _eligibleSequences{};
  };

  // Routing-only projection of an already validated immutable publication.
  // It does not provide a message view; selected delivery validates view(ref).
  struct ProducerRoute
  {
    LogReference _reference;
    QueueId _queue{};
    std::uint64_t _queueSequence{};

    bool operator==(const ProducerRoute&) const = default;
  };

  enum class ProducerLogCheckpoint
  {
    RecoveryBeforeScan,
    PartialMaterialization,
    BeforeCommit,
    AfterCommit,
    SegmentBeforePublish,
    RetentionBeforePublish,
    RetentionAfterPublish,
    RetentionAfterUnlink
  };

  // Private qualification seam, absent from ordinary opens. RecoveryBeforeScan
  // holds the actual log claim before cold committed-prefix validation begins.
  // It adds no checkpoint to ordinary messaging. PartialMaterialization
  // deliberately writes a provisional prefix before the ordinary complete codec
  // write; it represents an interrupted suffix, not a per-word hardware proof.
  // Observers may pause/terminate the process or return a synthetic error, but
  // must not reenter the log or modify its mappings.
  class ProducerLogObserver
  {
  public:
    virtual ~ProducerLogObserver() = default;
    virtual OperationResult checkpoint(ProducerLogCheckpoint point) = 0;
  };

  struct OwnedPublicationRecord
  {
    MessageHeader _header;
    LogReference _reference;
    std::uint64_t _recordOrdinal{};
    std::uint64_t _catalogRevision{};
    std::uint64_t _schemaReference{};
    std::uint64_t _topologyRevision{};
    std::vector<DestinationRecord> _destinations;
    std::vector<std::byte> _payload;
    PublishingQueueSetId _publishingSet{};
    AcceptancePolicy _acceptance{AcceptancePolicy::AllDestinations};
  };

  class ProducerReplayCursor
  {
  public:
    std::uint64_t committed_end() const noexcept;
    std::uint64_t retained_bytes() const noexcept;
    std::uint64_t first_ordinal() const noexcept;
    std::size_t record_count() const noexcept;

  private:
    friend class ProducerLogReader;
    SessionId _session{};
    TaskId _producer{};
    std::uint64_t _device{};
    std::uint64_t _inode{};
    std::uint64_t _end{};
    std::uint64_t _start{producer_header_bytes};
    std::size_t _base{};
    std::size_t _index{};
    std::size_t _limit{};
  };

  class ProducerLog
  {
  public:
    ProducerLog() noexcept;
    ~ProducerLog();
    ProducerLog(ProducerLog&&) noexcept;
    ProducerLog& operator=(ProducerLog&&) noexcept;
    ProducerLog(const ProducerLog&) = delete;
    ProducerLog& operator=(const ProducerLog&) = delete;

    // Offline bootstrap, with existing parent directories. Do not race opens
    // against creation; the eventual Session bootstrap publishes these resources.
    static OperationResult create(const ProducerLogPaths& paths, const ProducerLogOptions& options);
    // An authoritative actor is supplied only by a caller retaining that live
    // Task claim and serializing its shared writer. It disables this primitive's
    // standalone thread affinity; public Thread ownership stays in TaskState.
    // Retain one log owner for the claim's entire ID-issuance lifetime. Reopening
    // the same actor supports failed setup before an owner escapes, rather than
    // promising persistence of issued-but-unaccepted IDs between log objects.
    static Result<ProducerLog> open_writer(const ProducerLogPaths& paths,
                                           const ProducerLogOptions& options,
                                           ProducerLogObserver* observer = nullptr,
                                           std::optional<TaskClaim> actor = {});

    Result<TaskClaim> claim() const;
    Result<PublicationId> next_publication_id();
    // ID-only admission for a new append, without reserving or retiring the ID.
    // Resolve accepted retries through lookup before applying this check.
    OperationResult check_new_publication(PublicationId publication) const;
    OperationResult check_waiting_publication(PublicationId publication) const;
    // A full Queue can still fail permanently if this direct record cannot
    // fit in the remaining reserved byte or record capacity.
    OperationResult check_direct_capacity(const ProducerAppendRequest& request) const;
    // Direct point-to-point prepared append. Assigns record/Queue sequence and
    // records one Accepted destination. Schema/payload semantic validation and
    // ring-credit admission remain the upper layer's responsibility.
    Result<ProducerAppendResult> append(const ProducerAppendRequest& request);
    Result<ProducerAppendResult> append_wait(const ProducerAppendRequest& request, const SendWaitControl& wait,
                                            ProducerLogObserver* observer);
    // The caller already checked schema and credit for the entire ordered set.
    // Commits one immutable snapshot and advances only eligible Queue sequences.
    Result<ProducerAppendResult> append(const ProducerPublishingAppendRequest& request);
    Result<ProducerAppendResult> append_retry(const PublicationRecordView& original,
                                             std::span<const std::uint64_t> sequences, UtcTimestamp enqueuedAt);
    Result<PublicationStatus> publication_outcomes(const PublicationRecordView& original,
                                                  std::span<DestinationOutcome> outcomes) const;
    // Actor-owned lookup is settled, not a query against another live writer.
    Result<std::optional<LogReference>> lookup(PublicationId publication) const;
    Result<PublicationRecordView> view(const LogReference& reference) const;
    Result<std::uint64_t> committed_end() const;
    Result<std::size_t> record_count() const;
    // The public Task holds its producer mutex while reading this snapshot.
    Result<ProducerCapacity> capacity() const;
    Result<RecordedRetainedRange> retained_range() const;
    Result<RecordedReclamation> reclaim_recorded_prefix(std::uint64_t through, std::uint64_t returnedCredit);
    // Derived accepted Queue progress, rebuilt at open and advanced at commit.
    // Reading it does not inspect files or traverse retained Publications.
    Result<std::uint64_t> queue_sequence(QueueId queue) const;

  private:
    template <bool Waiting>
    Result<ProducerAppendResult> append_direct(const ProducerAppendRequest& request, const SendWaitControl* wait,
                                               ProducerLogObserver* observer);
    struct State;
    explicit ProducerLog(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  class ProducerLogReader
  {
  public:
    ProducerLogReader() noexcept;
    ~ProducerLogReader();
    ProducerLogReader(ProducerLogReader&&) noexcept;
    ProducerLogReader& operator=(ProducerLogReader&&) noexcept;
    ProducerLogReader(const ProducerLogReader&) = delete;
    ProducerLogReader& operator=(const ProducerLogReader&) = delete;

    // Unbound thread affinity requires external serialization (public Task or
    // archive cursor); process/fork ownership is still checked in both modes.
    static Result<ProducerLogReader> open(const std::filesystem::path& logPath,
                                          const ProducerLogOptions& options, bool threadBound = true,
                                          std::optional<ProducerScanBounds> bounds = {});
    // Validate only newly acquired committed ranges and freeze an explicit cut.
    Result<ProducerReplayCursor> capture();
    // Reposition inside this frozen cut using the validated record index. Its
    // immediate successor denotes exhaustion without including a newer record.
    OperationResult seek_ordinal(ProducerReplayCursor& cursor, std::uint64_t ordinal) const;
    Result<std::optional<PublicationRecordView>> next(ProducerReplayCursor& cursor) const;
    Result<PublicationRecordView> original(const PublicationRecordView& retry) const;
    // Explicit live extension of this cursor. After its current cut is
    // exhausted, include at most one additional record, validating at most one
    // newly committed record. Other cursor copies remain frozen. An empty
    // poll only acquires the tail; ordinary polls allocate no storage.
    Result<std::optional<PublicationRecordView>> poll_next(ProducerReplayCursor& cursor);
    // Bounded live extension through an immutable tail already acquired by
    // this reader (committed_end/capture). No new tail load; one record at most,
    // decoded once when newly indexed. Never exposes post-cut publications or
    // rescans a prefix. A supplied integer cannot establish new commitment.
    Result<std::optional<PublicationRecordView>> poll_next(ProducerReplayCursor& cursor,
                                                            std::uint64_t committedCut);
    // A cached direct record for a different Queue advances one cursor step
    // without constructing a view. A skipped record and an empty cut are distinct.
    Result<std::optional<PublicationRecordView>> poll_queue(ProducerReplayCursor& cursor,
                                                             std::uint64_t committedCut, QueueId queue, bool& skipped);
    // Uses the same cursor/cut validation and bounded indexing as poll_next.
    // A newly committed record is fully validated before returning its route.
    // Cached routing relies on accepted bytes remaining immutable in the held
    // log inode; external edits to committed bytes are unsupported. The chosen
    // message must still pass view(reference) before exposure to an application.
    Result<std::optional<ProducerRoute>> poll_route(ProducerReplayCursor& cursor,
                                                    std::uint64_t committedCut);
    // A committed record without this Queue still consumes one cursor step.
    // Its route carries a valid reference and an invalid Queue/zero sequence.
    Result<std::optional<ProducerRoute>> poll_route(ProducerReplayCursor& cursor,
                                                    std::uint64_t committedCut, QueueId queue);
    Result<PublicationRecordView> view(const LogReference& reference) const;
    Result<OwnedPublicationRecord> copy_record(const LogReference& reference,
                                               std::uint64_t maxPayloadBytes) const;
    Result<std::uint64_t> committed_end() const;

    Result<mapped::FileIdentity> file_identity() const;

    // Cached accepted progress for one Queue in this producer's shared log.
    // Capture/poll validation advances it; this query does not scan storage.
    Result<std::uint64_t> queue_sequence(QueueId queue) const;
    // Summarize the currently validated cut without acquiring a later tail.
    Result<RecordedProducerStatus> resource_status() const;

  private:
    struct State;
    explicit ProducerLogReader(std::unique_ptr<State> state) noexcept;
    void check_cursor(const ProducerReplayCursor& cursor) const;
    template <bool Decode, bool Filter = false>
    Result<std::optional<std::conditional_t<Decode, PublicationRecordView, ProducerRoute>>> poll_at(
        ProducerReplayCursor& cursor, std::uint64_t committedCut, QueueId queue = QueueId::Invalid,
        bool* skipped = nullptr);
    std::unique_ptr<State> _state;
  };
} // namespace angaria::detail::recorded
