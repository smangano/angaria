// Focused public receive timings on a preconfigured, empty Source. The
// comparison setup process creates the Session before this worker attaches.
#include "ipc_comparison_support.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <latch>
#include <stop_token>
#include <string_view>
#include <thread>
#include <variant>

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  using namespace std::chrono_literals;
  constexpr auto idle_time = 25ms;
  constexpr auto cancel_lease_time = 2s;
  constexpr auto cancel_delay = 2ms;

  std::uint64_t monotonic_ns()
  {
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
  }

  void measure_idle(SourceQueueSet& source)
  {
    const auto cpuBefore = ipc::process_cpu_ns();
    const auto start = monotonic_ns();
    const auto result = source.receive(idle_time);
    const auto finish = monotonic_ns();
    const auto cpu = ipc::process_cpu_ns() - cpuBefore;
    require(std::holds_alternative<ReceiveTimeout>(result), "Expected timeout on empty Source");
    std::cout << "idle," << start << ',' << start + std::chrono::nanoseconds{idle_time}.count()
              << ",0," << finish << ',' << cpu << std::endl;
  }

  void measure_cancel(SourceQueueSet& source)
  {
    std::stop_source stop;
    std::latch entered{1};
    std::uint64_t requested{};
    std::jthread requester([&]
    {
      entered.wait();
      std::this_thread::sleep_for(cancel_delay);
      requested = monotonic_ns();
      stop.request_stop();
    });
    const auto start = monotonic_ns();
    entered.count_down();
    const auto result = source.receive(cancel_lease_time, stop.get_token());
    const auto finish = monotonic_ns();
    requester.join();
    const auto* error = std::get_if<Error>(&result);
    require(error && error->_code == ErrorCode::Cancelled, "Expected cancellation on empty Source");
    require(start <= requested && requested <= finish, "Cancellation is outside the measured receive");
    std::cout << "cancel," << start << ',' << start + std::chrono::nanoseconds{cancel_lease_time}.count()
              << ',' << requested << ',' << finish << ",0" << std::endl;
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 4, "Use SESSION_DIRECTORY IDLE_SAMPLES CANCEL_SAMPLES");
    const auto idle = parse_count(argv[2], "idle samples");
    const auto cancel = parse_count(argv[3], "cancel samples");
    require(idle > 0 && idle <= 256 && cancel > 0 && cancel <= 4096, "Invalid sample population");
    auto session = value(Session::attach(std::filesystem::path{argv[1]}));
    auto task = value(session.attach_task("Consumer"));
    auto source = value(task.open_source_set("Inputs"));
    std::cout << "operation,start_ns,deadline_ns,cancel_ns,finish_ns,cpu_ns\n";
    for (std::uint64_t count = 0; count < idle; ++count)
    {
      measure_idle(source);
    }
    for (std::uint64_t count = 0; count < cancel; ++count)
    {
      measure_cancel(source);
    }
    value(source.close());
    return 0;
  }
  catch (const BenchmarkFailure& failure)
  {
    std::cerr << detail::error_name(failure._error._code) << ": " << failure._error._message << '\n';
    return 1;
  }
  catch (const std::exception& failure)
  {
    std::cerr << failure.what() << '\n';
    return 1;
  }
}
