#pragma once

#include "angaria/identities.h"
#include "angaria/types.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace angaria
{
  enum class TaskKind
  {
    Process,
    Thread
  };

  enum class EntityState
  {
    Draft,
    Active
  };

  enum class StorageMapping
  {
    TwoPlane,
    Segmented
  };

  enum class SelectionPolicy
  {
    Strict,
    Fair,
    WeightedRandom,
    RoundRobin
  };

  enum class WaitPolicy
  {
    Spin,
    EventFd
  };

  enum class DeliveryPolicy
  {
    RecoverFromLog,
    AllowLoss,
    Ephemeral
  };

  enum class AcceptancePolicy
  {
    AllDestinations,
    Partial
  };

  enum class AcknowledgmentMode
  {
    Required,
    None
  };

  enum class PayloadFormat
  {
    Binary,
    Json,
    Xml,
    Csv,
    Text,
    OpaqueBytes,
    FixTagValue,
    Sbe
  };

  enum class PayloadProfile
  {
    FixedBinary,
    BoundedBytes
  };

  using UtcTimestamp = std::chrono::sys_time<std::chrono::nanoseconds>;

  // These descriptors own process-local values. Mapped representations have a separate layout.
  struct CapacityLimits
  {
    constexpr CapacityLimits() noexcept = default;

    std::uint32_t _tasks{16};
    std::uint32_t _queues{128};
    std::uint32_t _sourceSets{16};
    std::uint32_t _publishingSets{16};
    std::uint32_t _membershipsPerSet{32};
    std::uint32_t _fields{256};
    std::uint32_t _messageSchemas{128};
    std::uint32_t _symbols{1024};
    std::uint64_t _stringPoolBytes{1048576};

    // Lvalues update in place; temporary chains return owning values.
    constexpr CapacityLimits& tasks(std::uint32_t count) & noexcept
    {
      _tasks = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits tasks(std::uint32_t count) && noexcept
    {
      return tasks(count);
    }

    constexpr CapacityLimits& queues(std::uint32_t count) & noexcept
    {
      _queues = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits queues(std::uint32_t count) && noexcept
    {
      return queues(count);
    }

    constexpr CapacityLimits& source_sets(std::uint32_t count) & noexcept
    {
      _sourceSets = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits source_sets(std::uint32_t count) && noexcept
    {
      return source_sets(count);
    }

    constexpr CapacityLimits& publishing_sets(std::uint32_t count) & noexcept
    {
      _publishingSets = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits publishing_sets(std::uint32_t count) && noexcept
    {
      return publishing_sets(count);
    }

    constexpr CapacityLimits& memberships_per_set(std::uint32_t count) & noexcept
    {
      _membershipsPerSet = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits memberships_per_set(std::uint32_t count) && noexcept
    {
      return memberships_per_set(count);
    }

    constexpr CapacityLimits& fields(std::uint32_t count) & noexcept
    {
      _fields = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits fields(std::uint32_t count) && noexcept
    {
      return fields(count);
    }

    constexpr CapacityLimits& message_schemas(std::uint32_t count) & noexcept
    {
      _messageSchemas = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits message_schemas(std::uint32_t count) && noexcept
    {
      return message_schemas(count);
    }

    constexpr CapacityLimits& symbols(std::uint32_t count) & noexcept
    {
      _symbols = count;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits symbols(std::uint32_t count) && noexcept
    {
      return symbols(count);
    }

    constexpr CapacityLimits& string_pool_bytes(std::uint64_t bytes) & noexcept
    {
      _stringPoolBytes = bytes;
      return *this;
    }

    [[nodiscard]] constexpr CapacityLimits string_pool_bytes(std::uint64_t bytes) && noexcept
    {
      return string_pool_bytes(bytes);
    }

    [[nodiscard]] static constexpr CapacityLimits empty() noexcept
    {
      return CapacityLimits{}
          .tasks(0)
          .queues(0)
          .source_sets(0)
          .publishing_sets(0)
          .memberships_per_set(0)
          .fields(0)
          .message_schemas(0)
          .symbols(0)
          .string_pool_bytes(0);
    }
  };

  struct PolicyDefaults
  {
    std::uint64_t _ringCapacity{1024};
    DeliveryPolicy _delivery{DeliveryPolicy::RecoverFromLog};
    SelectionPolicy _selection{SelectionPolicy::Strict};
    WaitPolicy _wait{WaitPolicy::Spin};
    AcceptancePolicy _acceptance{AcceptancePolicy::AllDestinations};
    AcknowledgmentMode _acknowledgment{AcknowledgmentMode::Required};
  };

  struct SessionOptions
  {
    std::string _name{};
    std::string _applicationVersion{};
    std::filesystem::path _directory{};
    std::uint64_t _maxLogBytes{};
    StorageMapping _storage{StorageMapping::TwoPlane};
    std::optional<std::uint64_t> _segmentBytes{};
    CapacityLimits _limits{};
    PolicyDefaults _defaults{};
    // Per-Task recording reservations, separate from the administrative journal.
    std::uint64_t _producerLogBytes{64 * 1024 * 1024};
    std::uint64_t _producerLogPublications{65536};
  };

  struct TaskDescriptor
  {
    std::string _name{};
    TaskKind _kind{TaskKind::Process};
    std::optional<TaskId> _process{};
    std::string _doc{};
    std::optional<std::uint64_t> _producerLogBytes{};
    std::optional<std::uint64_t> _producerLogPublications{};
    // When present, recorded storage is allocated in this quantum on demand.
    std::optional<std::uint64_t> _producerLogSegmentBytes{};
    bool _producerLogDiskLimited{};
  };

  // Empty policy overrides inherit the recorded session defaults before activation.
  struct SourceQueueSetDescriptor
  {
    std::string _name{};
    TaskId _owner{};
    std::optional<SelectionPolicy> _selection{};
    std::optional<WaitPolicy> _wait{};
    std::optional<std::uint64_t> _randomSeed{};
    std::string _doc{};
    std::optional<AcknowledgmentMode> _acknowledgment{};
  };

  struct QueueDescriptor
  {
    std::string _name{};
    TaskId _producer{};
    SourceQueueSetId _sourceSet{};
    std::uint8_t _priority{1};
    std::optional<std::uint64_t> _ringCapacity{};
    std::optional<DeliveryPolicy> _delivery{};
    std::string _doc{};
    // Required for Ephemeral delivery. Each slot reserves this payload bound.
    std::optional<std::uint64_t> _ephemeralPayloadBytes{};
  };

  struct PublishingQueueSetDescriptor
  {
    std::string _name{};
    TaskId _owner{};
    std::vector<QueueId> _destinations{};
    std::optional<AcceptancePolicy> _acceptance{};
    std::string _doc{};
  };

  enum class FieldLogicalKind
  {
    None,
    Boolean,
    Bits,
    Enumeration,
    FixedAscii,
    Date,
    Time,
    DateTime,
    Timestamp,
    Duration,
    Sequence,
    Guid,
    Array,
    Tuple,
    RepeatingGroup,
    Symbol,
    Utf8String
  };

  enum class DateShape
  {
    CalendarDate,
    YearMonth,
    Year,
    MonthDay
  };

  enum class ClockNotation
  {
    TwentyFourHour,
    TwelveHour
  };

  enum class ZoneRepresentation
  {
    Utc,
    RecordedOffset
  };

  enum class DurationUnit
  {
    Years,
    Months,
    Days,
    Hours,
    Minutes,
    Seconds,
    Milliseconds,
    Microseconds,
    Nanoseconds
  };

  // Metadata numbers retain signedness and the entire 64-bit range. The
  // storage base supplies their encoded width and imposes its numeric bounds.
  using EnumerationNumber = std::variant<std::int64_t, std::uint64_t>;

  struct EnumeratorDescriptor
  {
    std::string _name;
    EnumerationNumber _value;

    bool operator==(const EnumeratorDescriptor&) const = default;
  };

  struct FieldLogicalMetadata
  {
    FieldLogicalKind _kind{FieldLogicalKind::None};
    std::vector<EnumeratorDescriptor> _enumerators{};
    DateShape _dateShape{DateShape::CalendarDate};
    ClockNotation _clockNotation{ClockNotation::TwentyFourHour};
    ZoneRepresentation _zone{ZoneRepresentation::Utc};
    // Array stores one element Field and its repeat count. Tuple stores ordered
    // member Fields and a zero count. RepeatingGroup stores ordered row Fields
    // and its maximum row count. Each reference names an immutable definition.
    std::vector<FieldId> _compoundFields{};
    std::uint32_t _compoundCount{};
    // Symbol counts Unicode scalar values. Utf8String counts encoded bytes.
    // Pooled Fields require an explicit positive limit. Other kinds use zero.
    std::uint32_t _textLimit{};

    bool operator==(const FieldLogicalMetadata&) const = default;
  };

  using FieldBound = std::variant<std::int64_t, std::uint64_t, double>;

  struct FieldConstraints
  {
    std::optional<FieldBound> _minimum{};
    std::optional<FieldBound> _maximum{};
    std::optional<std::string> _pattern{};
    std::optional<std::string> _units{};

    constexpr bool empty() const noexcept
    {
      return !_minimum && !_maximum && !_pattern && !_units;
    }

    bool operator==(const FieldConstraints&) const = default;
  };

  struct FieldDescriptor
  {
    FieldId _id{};
    std::string _name{};
    EFieldBase _base{EFieldBase::BASE_NONE};
    std::uint32_t _size{};
    std::string _doc{};
    FieldLogicalMetadata _logical{};
    FieldConstraints _constraints{};
  };

  struct MessageDescriptor
  {
    SchemaId _schema{};
    std::string _name{};
    std::vector<FieldId> _fields{};
    std::string _doc{};
    PayloadProfile _payloadProfile{PayloadProfile::FixedBinary};
    std::optional<std::uint64_t> _maxPayloadBytes{};
    std::optional<PayloadFormat> _payloadFormat{};

    constexpr PayloadFormat payload_format() const noexcept
    {
      return _payloadFormat.value_or(_payloadProfile == PayloadProfile::FixedBinary
          ? PayloadFormat::Binary : PayloadFormat::OpaqueBytes);
    }
  };
  struct RegistrationMetadata
  {
    TaskId _createdBy{};
    UtcTimestamp _createdAt{};
    std::uint64_t _revision{};
  };

  // Snapshot entries own their strings and lists. They do not retain a Session
  // or Task claim, and later Registry updates do not change an earlier copy.
  struct TaskSnapshot
  {
    TaskId _id{};
    TaskDescriptor _descriptor;
    RegistrationMetadata _registration;
  };

  struct QueueSnapshot
  {
    QueueId _id{};
    QueueDescriptor _descriptor;
    RegistrationMetadata _registration;
    EntityState _state{EntityState::Draft};
  };

  struct SourceSnapshot
  {
    SourceQueueSetId _id{};
    SourceQueueSetDescriptor _descriptor;
    RegistrationMetadata _registration;
    EntityState _state{EntityState::Draft};
    std::vector<QueueId> _members;
  };

  struct PublishingSnapshot
  {
    PublishingQueueSetId _id{};
    PublishingQueueSetDescriptor _descriptor;
    RegistrationMetadata _registration;
    EntityState _state{EntityState::Draft};
    std::uint64_t _topologyRevision{};
  };

  struct FieldSnapshot
  {
    FieldDescriptor _descriptor;
    RegistrationMetadata _registration;
  };

  struct MessageSnapshot
  {
    MessageDescriptor _descriptor;
    RegistrationMetadata _registration;
  };

  struct RegistrySnapshot
  {
    // Registry revisions describe definition changes. Live Task attachment and
    // publication issuance have separate state and are not historical entries.
    std::uint64_t _revision{};
    std::uint64_t _currentRevision{};
    std::vector<TaskSnapshot> _tasks;
    std::vector<QueueSnapshot> _queues;
    std::vector<SourceSnapshot> _sources;
    std::vector<PublishingSnapshot> _publishing;
    std::vector<FieldSnapshot> _fields;
    std::vector<MessageSnapshot> _messages;
  };

  // One producer's record-area budget and committed occupancy. The four
  // reserved/remaining counts are zero for disk-limited recording.
  // Bytes exclude the main file header and include committed segment overhead.
  // Records include committed Partial retries.
  struct ProducerCapacity
  {
    std::uint64_t _usedBytes{};
    std::uint64_t _reservedBytes{};
    std::uint64_t _remainingBytes{};
    std::uint64_t _usedRecords{};
    std::uint64_t _reservedRecords{};
    std::uint64_t _remainingRecords{};
    bool _diskLimited{};
    std::optional<std::uint64_t> _allocatedBytes{};
    std::optional<std::uint64_t> _filesystemAvailableBytes{};
  };

  // An inclusive publication and Queue sequence range. An empty log has no
  // publication IDs and both Queue sequences are zero.
  struct RecordedRetainedRange
  {
    std::optional<PublicationId> _firstPublication;
    std::optional<PublicationId> _lastPublication;
    std::uint64_t _firstQueueSequence{};
    std::uint64_t _lastQueueSequence{};
    bool _hasExpiredHistory{};
  };

  // Limit an operator's read-only scan. The bounds cover the file and index
  // reservations of a bounded log, or the retained bytes (including the
  // control header) and committed physical records of a disk-limited log.
  struct ResourceScanLimits
  {
    std::uint64_t _maxBytes{1073741824};
    std::uint64_t _maxRecords{1048576};
  };

  struct RecordedQueueRetainedRange
  {
    QueueId _queue{};
    // Inclusive accepted sequence bounds. An empty range uses zero for both.
    std::uint64_t _firstSequence{};
    std::uint64_t _lastSequence{};
    bool _hasExpiredHistory{};
  };

  // The producer's usage and all ranges come from the same validated tail.
  // Publication bounds describe originals. Queue bounds include accepted
  // retries, and the capacity record count includes physical retry records.
  struct RecordedProducerStatus
  {
    ProducerCapacity _capacity;
    std::optional<PublicationId> _firstPublication;
    std::optional<PublicationId> _lastPublication;
    std::vector<RecordedQueueRetainedRange> _queues;
  };

  struct RecordedReclamation
  {
    RecordedRetainedRange _retained;
    // Sum of the payload and index file lengths removed by this invocation.
    std::uint64_t _reclaimedBytes{};
  };

  struct TaskRuntimeInfo
  {
    TaskId _task{};
    std::uint64_t _processId{};
    std::uint64_t _threadId{};
    std::uint64_t _incarnation{};
    std::uint64_t _restartCount{};
    std::optional<UtcTimestamp> _lastAttachedAt{};
    bool _attached{};
  };

  struct EphemeralQueueGeneration
  {
    std::uint64_t _high{};
    std::uint64_t _low{};

    bool operator==(const EphemeralQueueGeneration&) const = default;
  };

  // An instantaneous transport sample from one Queue. The returned watermark
  // describes consumed recorded credit or released ephemeral slots. Processing
  // acknowledgment and producer storage limits are independent of this sample.
  struct QueuePressureStatus
  {
    QueueId _queue{};
    DeliveryPolicy _delivery{DeliveryPolicy::RecoverFromLog};
    std::uint64_t _ringCapacity{};
    std::uint64_t _acceptedSequence{};
    std::uint64_t _returnedSequence{};
    // Accepted minus returned. For AllowLoss this is lag across the log and
    // can exceed the configured freshness window.
    std::uint64_t _unreturned{};
    std::optional<std::uint64_t> _availableCredits{};
    // Present only for ephemeral Queues. Compare before using counter deltas.
    std::optional<EphemeralQueueGeneration> _ephemeralGeneration{};
  };

  enum class FileAttachmentPolicy
  {
    Compatible,
    ExactWireLayout
  };

  struct SessionMetadata
  {
    SessionId _session{};
    TaskId _createdBy{};
    UtcTimestamp _createdAt{};
    std::string _angariaVersion{};
    std::string _applicationVersion{};
    std::string _creatorUser{};
  };

} // namespace angaria
