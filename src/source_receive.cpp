#include "source_runtime_state.h"

#include <chrono>
#include <limits>
#include <mutex>
#include <thread>
#include <variant>
#include <utility>

namespace angaria::detail
{
  namespace
  {
    void require_active(const SourceQueueSetState& state)
    {
      if (!state._reservation || state._reservation->_phase.load(std::memory_order_acquire) != SourcePhase::Active)
      {
        runtime_fail(ErrorCode::InvalidState, "source", "Source is closed");
      }
    }
  }

  ReceiveResult runtime_receive_source(const std::shared_ptr<SourceQueueSetState>& state, std::chrono::nanoseconds timeout)
  {
    try
    {
      const auto task = runtime_source_task(state);
      if (timeout.count() < 0)
      {
        runtime_fail(ErrorCode::InvalidArgument, "source.timeout", "Receive timeout cannot be negative");
      }
      const auto start = timeout.count() == 0 ? std::chrono::steady_clock::time_point{} : std::chrono::steady_clock::now();
      const auto remaining = std::chrono::steady_clock::time_point::max() - start;
      if (timeout > remaining)
      {
        runtime_fail(ErrorCode::InvalidArgument, "source.timeout", "Receive timeout exceeds the clock range");
      }
      const auto deadline = start + timeout;
      for (;;)
      {
        {
          std::lock_guard lock(state->_mutex);
          require_active(*state);
          auto result = runtime_value(state->_consumer.try_receive());
          if (result)
          {
            return std::visit([](auto&& message) -> ReceiveResult
            {
              return std::forward<decltype(message)>(message);
            }, std::move(*result));
          }
        }
        if (timeout.count() == 0 || std::chrono::steady_clock::now() >= deadline)
        {
          return ReceiveTimeout{};
        }
        std::this_thread::yield();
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
      const auto task = runtime_source_task(state);
      std::lock_guard lock(state->_mutex);
      require_active(*state);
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
      const auto task = runtime_source_task(state);
      std::lock_guard lock(state->_mutex);
      require_active(*state);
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
    return detail::runtime_receive_source(_state, timeout);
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
