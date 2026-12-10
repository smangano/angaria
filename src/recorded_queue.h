#pragma once

// Private fixed-topology transport beneath public Task admission. Established
// endpoints use cached bindings and retain no Session administrative gate.
#include "producer_log.h"
#include "recorded_progress.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <stop_token>
#include <variant>

namespace angaria::detail::recorded
{
  struct RecordedSchemaBinding
  {
    SchemaId _schema{};
    std::uint64_t _reference{};
  };

  struct RecordedQueueOptions
  {
    ProducerLogPaths _producerPaths;
    std::filesystem::path _connectionPath;
    // All inputs in one Source bind the same consumer-owned progress file.
    // Empty selects <connectionPath>.progress for a one-input fixture.
    std::filesystem::path _progressPath;
    bool _acknowledged{};
    std::uint8_t _priority{1};
    DeliveryPolicy _delivery{DeliveryPolicy::RecoverFromLog};
    WaitPolicy _wait{WaitPolicy::Spin};
    ProducerLogOptions _log;
    // Supplied by the checked, sealed catalog owner. No endpoint consults
    // Session or reconstructs this snapshot during normal communication.
    std::shared_ptr<const RegistrySnapshot> _catalog;
    QueueId _queue{};
    SourceQueueSetId _source{};
    TaskId _consumer{};
    SchemaId _schema{};
    std::uint64_t _schemaReference{};
    std::uint64_t _topologyRevision{};
    std::uint64_t _generation{1};
    std::uint64_t _capacity{32};
    // Public admission shares the complete schema bindings through _log.
    // Private fixtures can supply exact schema references here or use the
    // single-schema shorthand above.
    std::vector<RecordedSchemaBinding> _schemaBindings;
  };

  Result<QueuePressureStatus> queue_pressure(const RecordedQueueOptions& options, ResourceScanLimits limits);

  class RecordedQueueObserver;
  class SourceNotification;
  class CreditWaitNotification;
  enum class RecordedQueueCheckpoint;

  struct RecordedSourceOptions
  {
    std::vector<RecordedQueueOptions> _inputs;
    SelectionPolicy _selection{SelectionPolicy::Strict};
    // Required for shared Source bootstrap; every input is bound to this path.
    // Empty uses the first input's progress path/one-input fallback.
    std::filesystem::path _progressPath;
  };

  using RecordedReceive = std::variant<Delivery, MessageView, DeliveryGap>;

  enum class ReceiveProbeState
  {
    Empty,
    ScanContinuation,
    TimedOut
  };
  using RecordedProbe = std::variant<RecordedReceive, ReceiveProbeState>;

  struct ReceiveControl
  {
    std::chrono::steady_clock::time_point _deadline;
    const std::stop_token& _stop;
  };

  // One owner, scheduler and processing pin for all input connections.
  class RecordedSource
  {
  public:
    RecordedSource() noexcept;
    ~RecordedSource();
    RecordedSource(RecordedSource&&) noexcept;
    RecordedSource& operator=(RecordedSource&&) noexcept;
    RecordedSource(const RecordedSource&) = delete;
    RecordedSource& operator=(const RecordedSource&) = delete;

    static Result<RecordedSource> open(const RecordedSourceOptions& options,
        RecordedQueueObserver* observer = nullptr, ProgressObserver* progressObserver = nullptr,
        std::optional<TaskClaim> actor = {});
    static Result<RecordedSource> open(RecordedSourceOptions&& options,
        RecordedQueueObserver* observer = nullptr, ProgressObserver* progressObserver = nullptr,
        std::optional<TaskClaim> actor = {});
    Result<TaskClaim> claim() const;
    Result<std::optional<RecordedReceive>> try_receive(std::optional<UtcTimestamp> dequeuedAt = {});
    Result<RecordedProbe> probe(const ReceiveControl* control, std::optional<UtcTimestamp> dequeuedAt = {});
    SourceNotification* notification() const noexcept;
    RecordedQueueObserver* observer() const noexcept;
    OperationResult acknowledge(DeliveryToken token, std::optional<UtcTimestamp> acknowledgedAt = {});
    OperationResult release(DeliveryToken token);
    OperationResult close();
    Result<ProgressSnapshot> progress() const;
    Result<ProgressInputState> input_progress(std::size_t input) const;
    Result<ProgressReceipt> receipt(std::size_t input, std::uint64_t sequence);

  private:
    struct State;
    explicit RecordedSource(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  // Known unaccepted backpressure, without allocating an Error or retiring the
  // caller's ID. The caller may retry that same ID when credit becomes free.
  struct QueueCreditFull
  {
    std::uint64_t _returnedCredit{};
  };
  using RecordedSendResult = std::variant<ProducerAppendResult, QueueCreditFull, Error>;

  enum class RecordedQueueCheckpoint
  {
    CommittedBeforeHint,
    DescriptorBeforeStamp,
    DescriptorPublished,
    DeliveryBeforeCredit,
    DeliveryAfterCredit,
    AcknowledgmentBeforeHint,
    AcknowledgmentAfterHint,
    ReceiveBeforeMutation,
    ReceiveBeforeArm,
    ReceiveAfterArmInput,
    ReceiveAfterArm,
    ReceiveBeforePoll,
    ReceiveEventReady,
    CreditWaitBlocked,
    CreditWaitBeforeArm,
    CreditWaitAfterArm,
    CreditWaitBeforePoll,
    CreditWaitEventReady,
    CreditWaitWatchdog,
    CreditBeforeNotify
  };

  // Qualification only; ordinary opens have no observer. Callbacks must not
  // reenter endpoints or mutate mappings. The inherited log seam lets process
  // tests stop actual appends without a second production send implementation.
  class RecordedQueueObserver : public ProducerLogObserver
  {
  public:
    OperationResult checkpoint(ProducerLogCheckpoint) override
    {
      return std::monostate{};
    }
    virtual OperationResult checkpoint(RecordedQueueCheckpoint point) = 0;
  };

  // Offline bootstrap, after catalog validation and before publishing paths.
  // Public admission creates a Task log once, then creates each connection.
  // create_recorded_queue is a convenience for private one-connection fixtures.
  OperationResult create_recorded_queue(const RecordedQueueOptions& options);
  OperationResult create_recorded_connection(const RecordedQueueOptions& options);
  OperationResult create_recorded_source(const RecordedSourceOptions& options);
  OperationResult create_recorded_source(RecordedSourceOptions&& options);
  Result<std::uint64_t> recorded_connection_bytes(const RecordedQueueOptions& options);

  class RecordedProducer
  {
  public:
    RecordedProducer() noexcept;
    ~RecordedProducer();
    RecordedProducer(RecordedProducer&&) noexcept;
    RecordedProducer& operator=(RecordedProducer&&) noexcept;
    RecordedProducer(const RecordedProducer&) = delete;
    RecordedProducer& operator=(const RecordedProducer&) = delete;

    static Result<RecordedProducer> open(const RecordedQueueOptions& options,
                                          RecordedQueueObserver* observer = nullptr);
    static Result<RecordedProducer> open_shared(const RecordedQueueOptions& options,
        std::shared_ptr<ProducerLog> log, RecordedQueueObserver* observer = nullptr);
    Result<TaskClaim> claim() const;
    Result<PublicationId> next_publication_id();
    RecordedSendResult try_send(PublicationId publication, const MessageView& message);
    RecordedSendResult try_wait_send(PublicationId publication, const MessageView& message, const SendWaitControl& control);
    // Readiness hints and descriptor setup use the retained connection only.
    // The owning public Queue reserves one waiter across duplicate writers.
    std::uint64_t returned_credit() const noexcept;
    bool uses_credit_notification() const noexcept;
    Result<std::unique_ptr<CreditWaitNotification>> open_credit_notification() const;
    RecordedQueueObserver* observer() const noexcept;
    void set_observer(RecordedQueueObserver* observer) noexcept;
    Result<std::optional<ProducerAppendResult>> lookup(PublicationId publication) const;
    // A possibly lagging committed processing watermark; never inferred from
    // transport credit. Exact latest receipt inspection belongs to its owner.
    Result<std::uint64_t> acknowledged_sequence() const;
    Result<RecordedRetainedRange> recorded_retained_range() const;
    Result<RecordedReclamation> reclaim_recorded_prefix(std::uint64_t throughQueueSequence);

  private:
    template <bool Waiting>
    RecordedSendResult try_direct(PublicationId publication, const MessageView& message, const SendWaitControl* control);
    struct State;
    explicit RecordedProducer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  // Public Tasks serialize these shared-log publishers with their direct writers.
  class RecordedPublishing
  {
  public:
    RecordedPublishing() noexcept;
    ~RecordedPublishing();
    RecordedPublishing(RecordedPublishing&&) noexcept;
    RecordedPublishing& operator=(RecordedPublishing&&) noexcept;

    static Result<RecordedPublishing> open_shared(std::shared_ptr<const ProducerPublishingBinding> binding,
        std::span<const RecordedQueueOptions* const> queues, std::shared_ptr<ProducerLog> log,
        RecordedQueueObserver* observer = nullptr);
    Result<PublicationStatus> publish(PublicationId publication, const MessageView& message,
                                      std::span<DestinationOutcome> outcomes);
    Result<PublicationStatus> retry(PublicationId publication, std::span<const QueueId> destinations,
                                    std::span<DestinationOutcome> outcomes);

  private:
    struct State;
    explicit RecordedPublishing(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  class RecordedConsumer
  {
  public:
    RecordedConsumer() noexcept;
    ~RecordedConsumer();
    RecordedConsumer(RecordedConsumer&&) noexcept;
    RecordedConsumer& operator=(RecordedConsumer&&) noexcept;
    RecordedConsumer(const RecordedConsumer&) = delete;
    RecordedConsumer& operator=(const RecordedConsumer&) = delete;

    static Result<RecordedConsumer> open(const RecordedQueueOptions& options,
                                          RecordedQueueObserver* observer = nullptr,
                                          std::optional<TaskClaim> actor = {});
    Result<TaskClaim> claim() const;
    // Nonblocking. A call ends the preceding borrow, including timeout/error.
    // Received views retain exact schema decoding metadata; copy_message()
    // preserves their complete observed headers and bytes beyond this handle.
    Result<std::optional<MessageView>> try_receive();

  private:
    struct State;
    explicit RecordedConsumer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  struct RecordedConsumerProgress
  {
    std::uint64_t _generation{};
    ProgressState _source;
    ProgressInputState _input;
  };

  class RecordedAcknowledgedConsumer
  {
  public:
    RecordedAcknowledgedConsumer() noexcept;
    ~RecordedAcknowledgedConsumer();
    RecordedAcknowledgedConsumer(RecordedAcknowledgedConsumer&&) noexcept;
    RecordedAcknowledgedConsumer& operator=(RecordedAcknowledgedConsumer&&) noexcept;
    RecordedAcknowledgedConsumer(const RecordedAcknowledgedConsumer&) = delete;
    RecordedAcknowledgedConsumer& operator=(const RecordedAcknowledgedConsumer&) = delete;

    static Result<RecordedAcknowledgedConsumer> open(const RecordedQueueOptions& options,
        RecordedQueueObserver* observer = nullptr, ProgressObserver* progressObserver = nullptr,
        std::optional<TaskClaim> actor = {});
    Result<TaskClaim> claim() const;
    // Timestamp overrides are private qualification inputs; an absent value
    // samples the runtime UTC clock. Existing pins retain their original time.
    Result<std::optional<Delivery>> try_receive(std::optional<UtcTimestamp> dequeuedAt = {});
    OperationResult acknowledge(DeliveryToken token, std::optional<UtcTimestamp> acknowledgedAt = {});
    OperationResult release(DeliveryToken token);
    OperationResult close();
    Result<RecordedConsumerProgress> progress() const;
    Result<ProgressReceipt> receipt(std::uint64_t sequence);

  private:
    struct State;
    explicit RecordedAcknowledgedConsumer(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };
} // namespace angaria::detail::recorded
