#include "source_notification.h"
#include "source_runtime_state.h"

#include <chrono>
#include <thread>
#include <utility>
#include <variant>

namespace angaria::detail
{
  namespace
  {
    using Clock = std::chrono::steady_clock;

    void preflight_source(const std::shared_ptr<SourceQueueSetState>& state)
    {
      // Binding copies the Task's owner affinity. Keep the original diagnostic
      // path for missing, closed, or foreign handles before touching the slot.
      if (!state || !mapped::owns_process(state->_process) ||
          (state->_threadAffine && state->_ownerThread != std::this_thread::get_id()) ||
          !state->_reservation || state->_reservation->_phase.load(std::memory_order_acquire) != SourcePhase::Active)
      {
        (void)runtime_source_task(state);
      }
    }

    void require_active_owner(const SourceQueueSetState& state)
    {
      if (!state._reservation || state._reservation->_phase.load(std::memory_order_acquire) != SourcePhase::Active)
      {
        runtime_fail(ErrorCode::InvalidState, "source", "Source is closed");
      }
      // Close clears the retained Task only while holding this same slot. Use
      // the live claim by reference instead of atomically copying its handle.
      runtime_check_messaging_owner(state._task);
    }

    void check_stop(const std::stop_token& stop)
    {
      if (stop.stop_requested())
      {
        runtime_fail(ErrorCode::Cancelled, "source", "Receive was cancelled");
      }
    }

    ReceiveResult delivery_result(recorded::RecordedReceive&& result)
    {
      return std::visit([](auto&& message) -> ReceiveResult
      {
        return std::forward<decltype(message)>(message);
      }, std::move(result));
    }

    struct ReadinessArm
    {
      recorded::SourceNotification& _notification;

      ~ReadinessArm()
      {
        _notification.disarm();
      }
    };
  }

  ReceiveResult runtime_receive_source(const std::shared_ptr<SourceQueueSetState>& state,
                                       std::chrono::nanoseconds timeout, const std::stop_token& stop)
  {
    try
    {
      const bool finite = timeout.count() > 0;
      const auto start = finite ? Clock::now() : Clock::time_point{};
      preflight_source(state);
      if (timeout.count() < 0)
      {
        runtime_fail(ErrorCode::InvalidArgument, "source.timeout", "Receive timeout cannot be negative");
      }
      if (timeout > Clock::time_point::max() - start)
      {
        runtime_fail(ErrorCode::InvalidArgument, "source.timeout", "Receive timeout exceeds the clock range");
      }
      const auto deadline = finite ? start + timeout : Clock::time_point::max();
      const recorded::ReceiveControl controls{deadline, stop};
      const auto* control = finite || stop.stop_possible() ? &controls : nullptr;
      check_stop(stop);
      SourceOperationScope operation(state->_operation);
      for (;;)
      {
        const auto previous = operation.try_acquire(SourceOperation::Receive);
        if (previous == SourceOperation::Idle)
        {
          break;
        }
        if (!finite || previous == SourceOperation::Receive)
        {
          runtime_fail(ErrorCode::OperationBusy, "source", "A conflicting operation is active on this Source");
        }
        check_stop(stop);
        if (Clock::now() >= deadline)
        {
          return ReceiveTimeout{};
        }
        std::this_thread::yield();
      }
      require_active_owner(*state);
      check_stop(stop);
      auto* notification = finite ? state->_consumer.notification() : nullptr;
      for (;;)
      {
        auto result = runtime_value(state->_consumer.probe(control));
        if (auto* delivered = std::get_if<recorded::RecordedReceive>(&result))
        {
          return delivery_result(std::move(*delivered));
        }
        check_stop(stop);
        if (!finite || std::get<recorded::ReceiveProbeState>(result) == recorded::ReceiveProbeState::TimedOut ||
            Clock::now() >= deadline)
        {
          return ReceiveTimeout{};
        }
        if (notification && std::get<recorded::ReceiveProbeState>(result) == recorded::ReceiveProbeState::Empty)
        {
          auto* observer = state->_consumer.observer();
          if (observer)
          {
            runtime_value(observer->checkpoint(recorded::RecordedQueueCheckpoint::ReceiveBeforeArm));
          }
          const ReadinessArm arm{*notification};
          runtime_value(notification->arm(observer));
          if (observer)
          {
            runtime_value(observer->checkpoint(recorded::RecordedQueueCheckpoint::ReceiveAfterArm));
          }
          // Confirm readiness against a fresh producer cut after registering
          // interest. An unfinished routing scan continues without polling.
          result = runtime_value(state->_consumer.probe(control));
          if (auto* delivered = std::get_if<recorded::RecordedReceive>(&result))
          {
            return delivery_result(std::move(*delivered));
          }
          if (std::get<recorded::ReceiveProbeState>(result) == recorded::ReceiveProbeState::Empty)
          {
            if (observer)
            {
              runtime_value(observer->checkpoint(recorded::RecordedQueueCheckpoint::ReceiveBeforePoll));
            }
            check_stop(stop);
            if (Clock::now() < deadline)
            {
              runtime_value(notification->park(deadline, stop, observer));
            }
          }
          check_stop(stop);
          if (Clock::now() >= deadline)
          {
            return ReceiveTimeout{};
          }
        }
        else
        {
          std::this_thread::yield();
        }
      }
    }
    catch (...)
    {
      return runtime_caught_error();
    }
  }

  OperationResult runtime_acknowledge_source(const std::shared_ptr<SourceQueueSetState>& state, const DeliveryToken& token)
  {
    try
    {
      preflight_source(state);
      SourceOperationScope operation(state->_operation);
      operation.acquire_mutation();
      require_active_owner(*state);
      return state->_consumer.acknowledge(token);
    }
    catch (...)
    {
      return runtime_caught_error();
    }
  }

  OperationResult runtime_release_source_delivery(const std::shared_ptr<SourceQueueSetState>& state, const DeliveryToken& token)
  {
    try
    {
      preflight_source(state);
      SourceOperationScope operation(state->_operation);
      operation.acquire_mutation();
      require_active_owner(*state);
      return state->_consumer.release(token);
    }
    catch (...)
    {
      return runtime_caught_error();
    }
  }
}

namespace angaria
{
  ReceiveResult SourceQueueSet::receive(std::chrono::nanoseconds timeout)
  {
    return receive(timeout, {});
  }

  ReceiveResult SourceQueueSet::receive(std::chrono::nanoseconds timeout, std::stop_token stop)
  {
    return detail::runtime_receive_source(_state, timeout, stop);
  }

  OperationResult SourceQueueSet::acknowledge(const DeliveryToken& token)
  {
    return detail::runtime_acknowledge_source(_state, token);
  }

  OperationResult SourceQueueSet::release(const DeliveryToken& token)
  {
    return detail::runtime_release_source_delivery(_state, token);
  }
}
