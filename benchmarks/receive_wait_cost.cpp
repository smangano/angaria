// Time public waits on an empty Source or a full one-credit Queue.
// A separate comparison process creates the Session before this worker attaches.
#include "ipc_comparison_support.h"

#include <array>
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

  template <typename Wait, typename Timeout>
  void measure_idle(Wait& wait, Timeout& timed_out)
  {
    const auto cpuBefore = ipc::process_cpu_ns();
    const auto start = monotonic_ns();
    const auto result = wait(idle_time, {});
    const auto finish = monotonic_ns();
    const auto cpu = ipc::process_cpu_ns() - cpuBefore;
    require(timed_out(result), "Expected the blocked operation to time out");
    std::cout << "idle," << start << ',' << start + std::chrono::nanoseconds{idle_time}.count()
              << ",0," << finish << ',' << cpu << std::endl;
  }

  template <typename Wait>
  void measure_cancel(Wait& wait)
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
    const auto result = wait(cancel_lease_time, stop.get_token());
    const auto finish = monotonic_ns();
    requester.join();
    const auto* error = std::get_if<Error>(&result);
    require(error && error->_code == ErrorCode::Cancelled, "Expected cancellation of the blocked operation");
    require(start <= requested && requested <= finish, "Cancellation is outside the measured wait");
    std::cout << "cancel," << start << ',' << start + std::chrono::nanoseconds{cancel_lease_time}.count()
              << ',' << requested << ',' << finish << ",0" << std::endl;
  }

  template <typename Wait, typename Timeout>
  void measure(std::uint64_t idle, std::uint64_t cancel, Wait wait, Timeout timed_out)
  {
    std::cout << "operation,start_ns,deadline_ns,cancel_ns,finish_ns,cpu_ns\n";
    for (std::uint64_t count = 0; count < idle; ++count)
    {
      measure_idle(wait, timed_out);
    }
    for (std::uint64_t count = 0; count < cancel; ++count)
    {
      measure_cancel(wait);
    }
  }

  void measure_producer(Session& session, std::uint64_t idle, std::uint64_t cancel)
  {
    auto task = value(session.attach_task("Producer0"));
    auto registry = session.registry();
    auto writer = value(task.open_writer(value(registry.find_queue("Input0"))));
    std::array<std::byte, 64> payload{};
    MessageHeader header;
    header._schema = value(registry.find_message("SourcePayload", 1));
    header._payloadBytes = payload.size();
    const MessageView message{header, payload};
    const auto initial = value(task.next_publication_id());
    const auto accepted = value(writer.send(initial, message));
    require(accepted._status == AcceptanceStatus::Accepted && accepted._destinations.size() == 1 &&
                accepted._destinations.front()._queueSequence == 1, "Expected the first send to fill the Queue");
    // The same absent ID is used through all timeouts and cancellations.
    const auto pending = value(task.next_publication_id());
    measure(idle, cancel, [&](std::chrono::nanoseconds timeout, std::stop_token stop)
    {
      return writer.send_wait(pending, message, timeout, stop);
    }, [](const Result<PublicationOutcome>& result)
    {
      const auto* error = std::get_if<Error>(&result);
      return error && error->_code == ErrorCode::SendTimeout;
    });
    require(value(task.publication_status(pending))._status == AcceptanceStatus::Rejected,
            "A timed-out or canceled wait recorded the pending ID");
  }

  void measure_receiver(Session& session, std::uint64_t idle, std::uint64_t cancel)
  {
    auto task = value(session.attach_task("Consumer"));
    auto source = value(task.open_source_set("Inputs"));
    measure(idle, cancel, [&](std::chrono::nanoseconds timeout, std::stop_token stop)
    {
      return source.receive(timeout, stop);
    }, [](const ReceiveResult& result)
    {
      return std::holds_alternative<ReceiveTimeout>(result);
    });
    value(source.close());
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 4 || (argc == 5 && std::string_view{argv[4]} == "producer"),
            "Use SESSION_DIRECTORY IDLE_SAMPLES CANCEL_SAMPLES [producer]");
    const auto idle = parse_count(argv[2], "idle samples");
    const auto cancel = parse_count(argv[3], "cancel samples");
    require(idle > 0 && idle <= 256 && cancel > 0 && cancel <= 4096, "Invalid sample population");
    auto session = value(Session::attach(std::filesystem::path{argv[1]}));
    if (argc == 5)
    {
      measure_producer(session, idle, cancel);
    }
    else
    {
      measure_receiver(session, idle, cancel);
    }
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
