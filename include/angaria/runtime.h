#pragma once

#include "angaria/message.h"
#include "angaria/registry.h"
#include "angaria/results.h"

#include <chrono>
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>
#include <string_view>
#include <variant>

namespace angaria
{
  namespace detail
  {
    class TaskState;
    class QueueWriterState;
    class SourceQueueSetState;
    class PublishingQueueSetState;
    struct SourceAccess;
    struct WriterAccess;
    struct ConfigurationPlan;
  } // namespace detail

  struct CreatedSession;

  // Acknowledged Sources return Delivery; acknowledgment-free Sources return a
  // borrowed MessageView. Both expose the same MessageHeader and owning copy.
  // AllowLoss inputs can also report an exact skipped Queue sequence range.
  using ReceiveResult = std::variant<Delivery, MessageView, DeliveryGap, ReceiveTimeout, Error>;

  class QueueWriter
  {
  public:
    QueueWriter(QueueWriter&&) noexcept = default;
    QueueWriter& operator=(QueueWriter&&) noexcept = default;
    QueueWriter(const QueueWriter&) = delete;
    QueueWriter& operator=(const QueueWriter&) = delete;

    QueueId id() const;
    // A committed processing lower bound for this Queue. It may lag after a
    // consumer interruption and cannot cross a skipped sequence under AllowLoss.
    // Unacknowledged Sources return UnsupportedPolicy.
    Result<std::uint64_t> acknowledged_sequence() const;
    // Reads schema/format/payloadBytes/flags and borrowed bytes. Explicit ID
    // and runtime clocks establish stored provenance; input header is unchanged.
    Result<PublicationOutcome> send(PublicationId publication, MessageView message);
    PublicationReport send(PublicationId publication, MessageView message,
                           std::span<DestinationOutcome> outcomes);
    // A bounded reliable-Queue wait. Keep the borrowed payload unchanged
    // through return and retain the caller-issued ID to resolve uncertainty.
    Result<PublicationOutcome> send_wait(PublicationId publication, MessageView message,
                                         std::chrono::nanoseconds timeout, std::stop_token stop = {});

  private:
    friend class Task;
    friend struct detail::WriterAccess;
    explicit QueueWriter(std::shared_ptr<detail::QueueWriterState> state);
    std::shared_ptr<detail::QueueWriterState> _state;
  };

  class SourceQueueSet
  {
  public:
    ~SourceQueueSet();
    SourceQueueSet(SourceQueueSet&&) noexcept;
    SourceQueueSet& operator=(SourceQueueSet&&) noexcept;
    SourceQueueSet(const SourceQueueSet&) = delete;
    SourceQueueSet& operator=(const SourceQueueSet&) = delete;

    SourceQueueSetId id() const;
    ReceiveResult receive(std::chrono::nanoseconds timeout = std::chrono::nanoseconds{0});
    // Request cancellation with a stop source from another thread. Competing
    // operations on this Source return OperationBusy while receive is active.
    ReceiveResult receive(std::chrono::nanoseconds timeout, std::stop_token stop);
    OperationResult acknowledge(const DeliveryToken& token);
    OperationResult release(const DeliveryToken& token);
    OperationResult close();

  private:
    friend class Task;
    friend struct detail::SourceAccess;
    explicit SourceQueueSet(std::shared_ptr<detail::SourceQueueSetState> state);
    std::shared_ptr<detail::SourceQueueSetState> _state;
  };

  class PublishingQueueSet
  {
  public:
    PublishingQueueSet(PublishingQueueSet&&) noexcept = default;
    PublishingQueueSet& operator=(PublishingQueueSet&&) noexcept = default;
    PublishingQueueSet(const PublishingQueueSet&) = delete;
    PublishingQueueSet& operator=(const PublishingQueueSet&) = delete;

    PublishingQueueSetId id() const;
    Result<PublicationOutcome> publish(PublicationId publication, MessageView message);
    PublicationReport publish(PublicationId publication, MessageView message,
                              std::span<DestinationOutcome> outcomes);
    // For a retained Partial-policy publication, retry the named Queues
    // using the original payload. The result buffer covers the full snapshot
    // and reports cumulative outcomes in the original destination order.
    PublicationReport retry(PublicationId publication, std::span<const QueueId> destinations,
                            std::span<DestinationOutcome> outcomes);

  private:
    friend class Task;
    explicit PublishingQueueSet(std::shared_ptr<detail::PublishingQueueSetState> state);
    std::shared_ptr<detail::PublishingQueueSetState> _state;
  };

  class Task
  {
  public:
    Task(Task&&) noexcept = default;
    Task& operator=(Task&&) noexcept = default;
    Task(const Task&) = delete;
    Task& operator=(const Task&) = delete;

    TaskClaim claim() const;
    Registry registry() const;
    // Open identity/ownership handles for Active entities. Handles retain this
    // Task's claim; Source openings are exclusive within the claim.
    Result<QueueWriter> open_writer(QueueId queue);
    Result<QueueWriter> open_writer(std::string_view queue);
    Result<SourceQueueSet> open_source_set(SourceQueueSetId source);
    Result<SourceQueueSet> open_source_set(std::string_view source);
    Result<PublishingQueueSet> open_publishing_set(PublishingQueueSetId publisher);
    Result<PublishingQueueSet> open_publishing_set(std::string_view publisher);
    Result<PublicationId> next_publication_id();
    // Snapshot the attached Task's recorded producer capacity in a sealed
    // Session. This reports retained storage, independently of Queue credit.
    // A Task with no outgoing recorded Queue returns NotActive.
    Result<ProducerCapacity> producer_capacity() const;
    Result<PublicationOutcome> publication_status(PublicationId publication);
    PublicationReport publication_status(PublicationId publication, std::span<DestinationOutcome> outcomes);

  private:
    friend class Session;
    explicit Task(std::shared_ptr<detail::TaskState> state);
    std::shared_ptr<detail::TaskState> _state;
  };

  class Session
  {
  public:
    Session(Session&&) noexcept = default;
    Session& operator=(Session&&) noexcept = default;
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    static Result<CreatedSession> create(const SessionOptions& options, const TaskDescriptor& creator);
    static Result<CreatedSession> create_from_file(const std::filesystem::path& configuration,
                                                   std::string_view creator);
    static Result<Session> attach(const std::filesystem::path& directory);
    static Result<Session> attach_from_file(const std::filesystem::path& configuration);

    SessionId identity() const;
    Result<SessionMetadata> metadata() const;
    Result<SessionOptions> options() const;
    Registry registry() const;
    Result<Task> attach_task(TaskId task);
    Result<Task> attach_task(std::string_view task);

  private:
    friend class LogArchive;
    static Result<CreatedSession> create_configured(const SessionOptions& options,
                                                     const TaskDescriptor& creator,
                                                     const detail::ConfigurationPlan* configuration);
    explicit Session(std::shared_ptr<detail::SessionState> state);
    std::shared_ptr<detail::SessionState> _state;
  };
  struct CreatedSession
  {
    Session _session;
    Task _creator;
  };
} // namespace angaria
