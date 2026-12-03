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

  struct ReadinessInput
  {
    QueueId _queue;
    TaskId _producer;
    mapped::FileIdentity _producerLog;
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
    struct State;
    explicit SourceNotification(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  struct ProducerReadiness
  {
    SourceQueueSetId _source;
    QueueId _queue;
    TaskId _producer;
    mapped::AtomicWord _word;
    mapped::FileIdentity _connection;
  };

  // A producer endpoint retains the mappings for its EventFd routes. Mark
  // accepted routes and then flush once under that endpoint's serialization.
  class ProducerNotification
  {
  public:
    static Result<std::unique_ptr<ProducerNotification>> open(SessionId session,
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
    explicit ProducerNotification(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };
}
