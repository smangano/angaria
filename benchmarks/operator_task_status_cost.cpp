// Compare identical ownership observations through the point and batch APIs.
// Setup, Session attachment, cross-checking, and output are outside the timer.
#include "angaria/detail/error_support.h"
#include "angaria/runtime.h"

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace
{
  using namespace angaria;
  using Clock = std::chrono::steady_clock;

  struct ApiFailure
  {
    Error _error;
  };

  std::uint32_t positive_count(std::string_view text, std::uint32_t maximum)
  {
    std::uint32_t result{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() ||
        result == 0 || result > maximum)
    {
      throw std::runtime_error("Task and pair counts must be positive and within the usage limit");
    }
    return result;
  }

  std::vector<TaskRuntimeInfo> point_statuses(const Registry& registry, const std::vector<TaskId>& ids)
  {
    std::vector<TaskRuntimeInfo> result;
    result.reserve(ids.size());
    for (const auto id : ids)
    {
      result.push_back(detail::value_or_throw<ApiFailure>(registry.task_status(id)));
    }
    return result;
  }

  void verify_statuses(const std::vector<TaskRuntimeInfo>& observed,
                       const std::vector<TaskRuntimeInfo>& expected)
  {
    if (observed.size() != expected.size())
    {
      throw std::runtime_error("Ownership observation changed its result count");
    }
    for (std::size_t index = 0; index < observed.size(); ++index)
    {
      const auto& left = observed[index];
      const auto& right = expected[index];
      if (left._task != right._task || left._processId != right._processId ||
          left._threadId != right._threadId || left._incarnation != right._incarnation ||
          left._restartCount != right._restartCount || left._lastAttachedAt != right._lastAttachedAt ||
          left._attached != right._attached)
      {
        throw std::runtime_error("Ownership observations differ");
      }
    }
  }

  struct Sample
  {
    std::uint32_t _pair;
    bool _batch;
    std::int64_t _elapsedNs;
  };

  void compare(const std::filesystem::path& directory, std::uint32_t tasks, std::uint32_t pairs)
  {
    SessionOptions options;
    options._name = "OperatorTaskStatusBenchmark";
    options._directory = directory;
    options._maxLogBytes = 8 * 1024 * 1024;
    options._limits = CapacityLimits::empty().tasks(tasks);
    auto created = detail::value_or_throw<ApiFailure>(Session::create(options, TaskDescriptor{"LiveOwner"}));
    std::vector<TaskId> ids{created._creator.claim()._task};
    auto setup = created._creator.registry();
    for (std::uint32_t index = 1; index < tasks; ++index)
    {
      ids.push_back(detail::value_or_throw<ApiFailure>(
          setup.register_task(TaskDescriptor{"RegisteredTask" + std::to_string(index)})));
    }
    auto session = detail::value_or_throw<ApiFailure>(Session::attach(directory));
    const auto observer = session.registry();
    const auto expected = point_statuses(observer, ids);
    if (!expected.front()._attached)
    {
      throw std::runtime_error("Expected the creator to hold a live claim");
    }
    verify_statuses(detail::value_or_throw<ApiFailure>(observer.task_statuses()), expected);

    std::vector<Sample> samples;
    samples.reserve(2 * pairs);
    const auto sample = [&](std::uint32_t pair, bool batch)
    {
      const auto start = Clock::now();
      const auto observed = batch ? detail::value_or_throw<ApiFailure>(observer.task_statuses()) :
                                   point_statuses(observer, ids);
      const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
      verify_statuses(observed, expected);
      if (pair > 0)
      {
        samples.push_back({pair, batch, elapsed});
      }
    };
    for (std::uint32_t pair = 0; pair <= pairs; ++pair)
    {
      const bool batchFirst = pair % 2 == 0;
      sample(pair, batchFirst);
      sample(pair, !batchFirst);
    }

    std::cout << "tasks,pair,observer,elapsed_ns\n";
    for (const auto& item : samples)
    {
      std::cout << tasks << ',' << item._pair << ',' << (item._batch ? "batch" : "point") <<
          ',' << item._elapsedNs << '\n';
    }
  }
}

int main(int argc, char** argv)
{
  if (argc != 4)
  {
    std::cerr << "Usage: angaria_operator_task_status_cost NEW_SESSION_DIRECTORY TASKS(1..128) PAIRS(1..500)\n";
    return 2;
  }
  try
  {
    compare(argv[1], positive_count(argv[2], 128), positive_count(argv[3], 500));
    return 0;
  }
  catch (const ApiFailure& failure)
  {
    std::cerr << detail::error_name(failure._error._code) << " at " << failure._error._path <<
        ": " << failure._error._message << '\n';
  }
  catch (const std::exception& failure)
  {
    std::cerr << failure.what() << '\n';
  }
  return 1;
}
