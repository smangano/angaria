#pragma once

#include "angaria/runtime.h"

#include <cstdint>
#include <iosfwd>
#include <memory>
#include <optional>
#include <vector>

namespace angaria
{
  namespace detail
  {
    struct LogArchiveState;
    struct LogCursorState;
  }

  struct ArchiveLimits
  {
    // Native encoded bytes, including the Publication header/destinations.
    std::uint64_t _maxRecordBytes{1048576};
    // Bounds configured record reservations for bounded producers and captured
    // record counts for disk-limited producers. Retries also use record slots.
    std::uint64_t _maxRecords{1048576};
    // Bounds file reservations for bounded producers and committed logical
    // bytes for disk-limited producers. This is independent of mapped memory.
    std::uint64_t _maxArchiveBytes{1073741824};
    // Aggregate rendered inspection bytes, including the archive summary and
    // each complete native-destination/decoded-message unit. Export is separate.
    std::uint64_t _maxTextBytes{16777216};
  };

  struct LoggedAcceptanceOutcome
  {
    QueueId _queue{};
    DestinationStatus _acceptance{DestinationStatus::Accepted};
    ErrorCode _reason{ErrorCode::None};
    // Rejected destinations have zero sequence and a default enqueue time.
    std::uint64_t _queueSequence{};
    UtcTimestamp _enqueuedAt{};
  };

  struct LogRecord
  {
    // Owns bytes and exact schema decoding context. This is a publication
    // header, without invented consumer observations or acknowledgment rights.
    Message _message;
    std::uint64_t _topologyRevision{};
    std::vector<LoggedAcceptanceOutcome> _destinations;
    PublishingQueueSetId _publishingSet{}; // Invalid for a direct Queue publication.
  };

  struct LogFilter
  {
    std::optional<TaskId> _producer;
    std::optional<SchemaId> _schema;
    // Iterate this Queue's accepted sequences, including later accepts of old
    // publication IDs. Each result owns the full ordered outcome at the cut.
    std::optional<QueueId> _queue;
  };

  class LogCursor
  {
  public:
    ~LogCursor();
    LogCursor(LogCursor&&) noexcept;
    LogCursor& operator=(LogCursor&&) noexcept;
    LogCursor(const LogCursor&) = delete;
    LogCursor& operator=(const LogCursor&) = delete;

    // Empty means exhaustion of this frozen cut, not a live receive timeout.
    // Owning records remain valid after the cursor, archive or Session closes.
    Result<std::optional<LogRecord>> read_next();
    OperationResult rewind();

  private:
    friend class LogArchive;
    explicit LogCursor(std::shared_ptr<detail::LogCursorState> state);
    std::shared_ptr<detail::LogCursorState> _state;
  };

  class LogArchive
  {
  public:
    LogArchive(LogArchive&&) noexcept = default;
    LogArchive& operator=(LogArchive&&) noexcept = default;
    LogArchive(const LogArchive&) = default;
    LogArchive& operator=(const LogArchive&) = default;

    // Acquires immutable accepted prefixes while producers keep working. The
    // Session must already have admitted messaging. Capturing does not attach a
    // Task, seal setup, acknowledge processing or recover a producer's log.
    // Each producer has its own committed-tail cut; there is no global instant
    // or original consumer receive order. Between streams, iteration uses Task
    // ID order. Within each producer it emits original publications in append
    // order unless a Queue filter selects that Queue's acceptance order.
    // Destination outcomes include successful retries inside the frozen cut.
    // Receipt snapshots, standalone catalog bundles and execution traces remain
    // later APIs. Segmented logs can grow during a cut. A captured archive and
    // its cursors hold a retention guard where prefix reclamation is supported.
    // Backing files must remain in place for the lifetime of those readers.
    static Result<LogArchive> capture_live(Session& session, ArchiveLimits limits = {});
    // Freeze only the recorded producer of this Queue. The full sealed catalog
    // remains available. Limits apply to the selected producer, including its
    // other recorded destinations. Unknown Queues return NotFound and an
    // ephemeral Queue returns HistoryUnavailable.
    static Result<LogArchive> capture_queue_producer(Session& session, QueueId queue, ArchiveLimits limits = {});

    SessionId session() const noexcept;
    // Counts original publications once each, independent of retry records.
    std::uint64_t publication_count() const noexcept;
    Result<RegistrySnapshot> catalog() const;
    // Read-only namespace required to decode exported pooled payloads.
    Result<TextPools> text_pools() const;
    Result<LogCursor> publications(LogFilter filter = {}) const;
    // Replay an inclusive, one-based sequence interval from a recorded Queue
    // in this frozen cut. Omit lastSequence to read through the cut. A start
    // immediately after the cut with no lastSequence returns an empty cursor.
    // A zero/reversed range is InvalidArgument. Bounds beyond the cut and
    // missing Queues are NotFound, and expired or ephemeral history is
    // HistoryUnavailable. The returned publications retain original identity
    // and cumulative destination outcomes. No message is sent or acknowledged.
    Result<LogCursor> replay_queue(QueueId queue, std::uint64_t firstSequence,
                                  std::optional<std::uint64_t> lastSequence = {}) const;
    // Uses MessageInspector's exact schema-aware rendering and its default
    // 16 MiB catalog budget. Capacity errors leave only complete output units;
    // an I/O failure can leave a partial final unit in the caller-owned stream.
    OperationResult inspect(std::ostream& output) const;
    // Render the selected replay under the same whole-unit inspection budget.
    OperationResult inspect_queue(std::ostream& output, QueueId queue, std::uint64_t firstSequence,
                                 std::optional<std::uint64_t> lastSequence = {}) const;
    // The existing flat MessageCapture encoding exports publication headers
    // and payloads only. Keep the matching catalog() for schema decoding. This
    // is not a self-contained catalog/receipt bundle. I/O failure may leave a
    // complete prefix and a partial last record in the borrowed output stream.
    OperationResult export_capture(std::ostream& output) const;

  private:
    static Result<LogArchive> capture(Session& session, ArchiveLimits limits, std::optional<QueueId> queue);
    explicit LogArchive(std::shared_ptr<detail::LogArchiveState> state);
    std::shared_ptr<detail::LogArchiveState> _state;
  };
} // namespace angaria
