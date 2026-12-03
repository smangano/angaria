#pragma once

#include "public_runtime.h"

#include <atomic>
#include <memory>
#include <stop_token>
#include <thread>
#include <variant>

namespace angaria::detail
{
  enum class SourcePhase
  {
    Active,
    Closed
  };

  enum class SourceOperation
  {
    Idle,
    Receive,
    Mutation
  };

  // Every operation owns one Source reservation. A parked receive holds only
  // this slot, and conflicting calls can observe it without waiting on a lock.
  class SourceOperationScope
  {
  public:
    explicit SourceOperationScope(std::atomic<SourceOperation>& slot) noexcept : _slot(slot)
    {
    }

    ~SourceOperationScope()
    {
      if (_operation != SourceOperation::Idle)
      {
        _slot.store(SourceOperation::Idle, std::memory_order_release);
        if (_operation == SourceOperation::Mutation)
        {
          _slot.notify_all();
        }
      }
    }

    SourceOperationScope(const SourceOperationScope&) = delete;
    SourceOperationScope& operator=(const SourceOperationScope&) = delete;

    SourceOperation try_acquire(SourceOperation operation) noexcept
    {
      auto previous = SourceOperation::Idle;
      if (_slot.compare_exchange_strong(previous, operation, std::memory_order_acquire, std::memory_order_relaxed))
      {
        _operation = operation;
      }
      return previous;
    }

    void acquire_mutation()
    {
      for (;;)
      {
        const auto previous = try_acquire(SourceOperation::Mutation);
        if (previous == SourceOperation::Idle)
        {
          return;
        }
        if (previous == SourceOperation::Receive)
        {
          runtime_fail(ErrorCode::OperationBusy, "source", "A receive is already active on this Source");
        }
        _slot.wait(SourceOperation::Mutation, std::memory_order_relaxed);
      }
    }

  private:
    std::atomic<SourceOperation>& _slot;
    SourceOperation _operation{SourceOperation::Idle};
  };

  struct SourceReservation
  {
    SourceQueueSetId _id{};
    TaskClaim _claim;
    std::atomic<SourcePhase> _phase{SourcePhase::Active};
  };

  class SourceQueueSetState
  {
  public:
    ~SourceQueueSetState();
    std::shared_ptr<TaskState> _task;
    mapped::ProcessToken _process;
    std::thread::id _ownerThread;
    bool _threadAffine{};
    SourceQueueSetId _id{};
    std::shared_ptr<SourceReservation> _reservation;
    recorded::RecordedSource _consumer;
    std::atomic<SourceOperation> _operation{SourceOperation::Idle};
    bool _registered{};
  };

  std::shared_ptr<TaskState> runtime_source_task(const std::shared_ptr<SourceQueueSetState>& state);
  OperationResult runtime_close_source(const std::shared_ptr<SourceQueueSetState>& state);
  ReceiveResult runtime_receive_source(const std::shared_ptr<SourceQueueSetState>& state,
                                       std::chrono::nanoseconds timeout, const std::stop_token& stop);
  OperationResult runtime_acknowledge_source(const std::shared_ptr<SourceQueueSetState>& state, const DeliveryToken& token);
  OperationResult runtime_release_source_delivery(const std::shared_ptr<SourceQueueSetState>& state, const DeliveryToken& token);
}
