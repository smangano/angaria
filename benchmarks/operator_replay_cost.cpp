// Compare the same late 16-message replay using a full archive and a targeted
// cut. The fixture keeps both producer claims live, with no consumer progress.
#include "angaria/detail/byte_operations.h"
#include "angaria/detail/error_support.h"
#include "angaria/log.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
  using namespace angaria;
  using Clock = std::chrono::steady_clock;

  constexpr std::uint64_t records = 4096;
  constexpr auto first = records - 15;
  constexpr std::uint32_t pairs = 60;

  struct ApiFailure
  {
    Error _error;
  };

  template<typename T>
  T value(Result<T> result)
  {
    return detail::value_or_throw<ApiFailure>(std::move(result));
  }

  void require(bool valid, std::string_view message)
  {
    if (!valid)
    {
      throw std::runtime_error(std::string{message});
    }
  }

  struct Fixture
  {
    CreatedSession _session;
    Task _other;
    QueueId _queue;
  };

  Fixture prepare(const std::filesystem::path& path)
  {
    SessionOptions sessionOptions;
    sessionOptions._directory = path;
    sessionOptions._name = "Targeted replay cost";
    sessionOptions._maxLogBytes = 4 * 1024 * 1024;
    auto session = value(Session::create(sessionOptions, TaskDescriptor{"Target"}));
    auto registry = session._creator.registry();
    const auto otherId = value(registry.register_task(TaskDescriptor{"Other"}));
    const auto consumer = value(registry.register_task(TaskDescriptor{"Consumer"}));

    SourceQueueSetDescriptor source;
    source._name = "Inputs";
    source._owner = consumer;
    source._acknowledgment = AcknowledgmentMode::None;
    const auto sourceId = value(registry.register_source_set(source));

    QueueDescriptor queue;
    queue._name = "Selected";
    queue._producer = session._creator.claim()._task;
    queue._sourceSet = sourceId;
    queue._ringCapacity = records;
    const auto selected = value(registry.register_queue(queue));
    queue._producer = otherId;
    queue._name = "Unrelated";
    const auto unrelated = value(registry.register_queue(queue));
    (void)value(registry.activate_source_set(sourceId));
    (void)value(registry.activate_queue(selected));
    (void)value(registry.activate_queue(unrelated));

    const auto field = value(registry.register_field(
        FieldDescriptor{FieldId{0xee000001}, "Value", EFieldBase::BASE_UINT64, 8}));
    MessageDescriptor message;
    message._name = "Value";
    message._schema = {MessageType{1}, 1};
    message._fields = {field};
    const auto schema = value(registry.register_message(message));
    auto other = value(session._session.attach_task(otherId));

    const auto fill = [&](Task& task, QueueId route)
    {
      auto writer = value(task.open_writer(route));
      MessageHeader header;
      header._schema = schema;
      header._payloadBytes = 8;
      std::array<std::byte, 8> payload{};
      for (std::uint64_t sequence = 1; sequence <= records; ++sequence)
      {
        detail::write_unsigned_le<std::uint64_t>(payload, 0, sequence);
        const auto id = value(task.next_publication_id());
        const auto outcome = value(writer.send(id, MessageView{header, payload}));
        require(outcome._status == AcceptanceStatus::Accepted, "Fixture publication was rejected");
      }
    };
    fill(session._creator, selected);
    fill(other, unrelated);
    return {std::move(session), std::move(other), selected};
  }

  void read_range(Fixture& fixture, bool targeted)
  {
    auto archive = value(targeted ? LogArchive::capture_queue_producer(fixture._session._session, fixture._queue) :
                                    LogArchive::capture_live(fixture._session._session));
    LogFilter filter;
    filter._queue = fixture._queue;
    auto cursor = value(targeted ? archive.replay_queue(fixture._queue, first, records) :
                                  archive.publications(filter));
    std::uint64_t expected{first};
    while (auto current = value(cursor.read_next()))
    {
      require(current->_destinations.size() == 1, "Fixture destination changed");
      const auto& destination = current->_destinations.front();
      if (!targeted && destination._queueSequence < first)
      {
        continue;
      }
      const auto& publication = current->_message._header._publication;
      require(expected <= records && destination._queue == fixture._queue &&
                  destination._queueSequence == expected && publication._producer == fixture._session._creator.claim() &&
                  publication._sequence == expected && current->_message._payload.size() == 8 &&
                  detail::read_unsigned_le<std::uint64_t>(current->_message._payload, 0) == expected,
              "Replay identity, sequence or bytes differ");
      ++expected;
    }
    require(expected == records + 1, "Replay range is incomplete");
  }

  struct Observation
  {
    std::uint32_t _pair;
    std::string_view _operation;
    std::int64_t _ns;
  };

  void measure(const std::filesystem::path& path)
  {
    auto fixture = prepare(path);
    auto& session = fixture._session._session;
    const auto producer = fixture._session._creator.claim()._task;
    std::vector<Observation> observations;
    observations.reserve(4 * pairs);
    const auto measure_one = [&](std::uint32_t pair, std::string_view name, const auto& action)
    {
      const auto start = Clock::now();
      action();
      const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
      if (pair != 0)
      {
        observations.push_back({pair, name, elapsed});
      }
    };
    for (std::uint32_t pair = 0; pair <= pairs; ++pair)
    {
      const bool targetedFirst = pair % 2 == 0;
      const auto measure_replay = [&](bool targeted)
      {
        measure_one(pair, targeted ? "targeted-replay" : "full-archive-replay", [&]
        {
          read_range(fixture, targeted);
        });
      };
      measure_replay(targetedFirst);
      measure_replay(!targetedFirst);
      measure_one(pair, "producer-status", [&]
      {
        const auto status = value(session.recorded_producer_status(producer));
        require(status._capacity._usedRecords == records && status._queues.size() == 1 &&
                    status._queues.front()._firstSequence == 1 && status._queues.front()._lastSequence == records,
                "Producer status did not include the seeded history");
      });
      measure_one(pair, "queue-pressure", [&]
      {
        const auto status = value(session.queue_pressure(fixture._queue));
        require(status._unreturned == records && status._availableCredits == 0,
                "Queue pressure did not report the full Queue");
      });
    }
    std::cout << "pair,operation,elapsed_ns\n";
    for (const auto& sample : observations)
    {
      std::cout << sample._pair << ',' << sample._operation << ',' << sample._ns << '\n';
    }
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_operator_replay_cost NEW_SESSION_DIRECTORY\n";
    return 2;
  }
  try
  {
    measure(argv[1]);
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
