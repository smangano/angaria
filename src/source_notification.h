#pragma once

#include "native_atomic.h"
#include "native_file.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <vector>

namespace angaria::detail::recorded
{
  class RecordedQueueObserver;
  class CreditWaitNotification;
  inline constexpr auto notification_watchdog = std::chrono::milliseconds{10};

  struct ReadinessInput
  {
    QueueId _queue;
    TaskId _producer;
    mapped::FileIdentity _peerClaim;
    mapped::AtomicWord _word;
  };

  // The owning Source retains all input mappings until this registration ends.
  class SourceNotification
  {
  public:
    static Result<std::unique_ptr<SourceNotification>> open(SessionId session, SourceQueueSetId source,
        std::vector<ReadinessInput> inputs);
    ~SourceNotification();

    OperationResult arm(RecordedQueueObserver* observer = nullptr);
    void disarm() noexcept;
    OperationResult park(std::chrono::steady_clock::time_point deadline, std::stop_token stop,
        RecordedQueueObserver* observer = nullptr);

    SourceNotification(const SourceNotification&) = delete;
    SourceNotification& operator=(const SourceNotification&) = delete;

  private:
    friend class CreditWaitNotification;
    struct State;
    static Result<std::unique_ptr<State>> open_registration(SessionId session, SourceQueueSetId source,
        std::vector<ReadinessInput> inputs, bool credit);
    explicit SourceNotification(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  // One producer-owned registration per Queue. Its mapping must survive
  // descriptor retirement, including when the creating writer closes first.
  class CreditWaitNotification
  {
  public:
    static Result<std::unique_ptr<CreditWaitNotification>> open(SessionId session, SourceQueueSetId source,
        QueueId queue, TaskId producer, mapped::FileIdentity consumerConnection, mapped::AtomicWord word,
        std::shared_ptr<void> connectionLifetime = {});

    OperationResult arm();
    void disarm() noexcept;
    OperationResult park(std::chrono::steady_clock::time_point deadline, std::stop_token stop,
        RecordedQueueObserver* observer = nullptr);

  private:
    CreditWaitNotification(std::shared_ptr<void> connectionLifetime,
        std::unique_ptr<SourceNotification::State> state) noexcept;
    std::shared_ptr<void> _connectionLifetime;
    SourceNotification _notification;
  };

  struct ProducerReadiness
  {
    SourceQueueSetId _source;
    QueueId _queue;
    TaskId _producer;
    mapped::AtomicWord _word;
    mapped::FileIdentity _peerClaim;
  };

  // The signaling endpoint retains the mappings for its EventFd routes. Mark
  // accepted routes or returned credit and flush under endpoint serialization.
  class ProducerNotification
  {
  public:
    static Result<std::unique_ptr<ProducerNotification>> open(SessionId session,
        std::vector<ProducerReadiness> routes);
    static Result<std::unique_ptr<ProducerNotification>> open_credit(SessionId session,
        std::vector<ProducerReadiness> routes);
    ~ProducerNotification();

    void mark(QueueId queue) noexcept;
    void flush() noexcept;
    // Internal diagnostics count failed eventfd writes, including a failed
    // dispatch of cache repair. A full counter already represents a wake.
    std::uint64_t wake_failures() const noexcept;

    ProducerNotification(const ProducerNotification&) = delete;
    ProducerNotification& operator=(const ProducerNotification&) = delete;

  private:
    struct State;
    static Result<std::unique_ptr<ProducerNotification>> open_routes(SessionId session,
        std::vector<ProducerReadiness> routes, bool credit);
    explicit ProducerNotification(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };
}
