// The coordinator and producer are separate processes. Test pipes carry
// checkpoints and timing counters while public Angaria endpoints carry data.
#include "build_version.h"
#include "ipc_comparison_support.h"
#include "native_process.h"
#include "producer_log_format.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  namespace ipc = angaria::benchmarks::ipc;
  namespace support = angaria::test_support;
  namespace wire = angaria::detail::recorded;

  constexpr SchemaId tick_schema{MessageType{1}, 1};
  constexpr std::array route_names{"Held", "Ready"};
  constexpr std::array task_names{"Held consumer", "Ready consumer"};
  constexpr std::array source_names{"Held source", "Ready source"};

  struct Workload
  {
    bool _retry{};
    std::size_t _payloadBytes{};
    std::uint64_t _history{};
    std::uint64_t _backlog{};
  };

  Workload parse_workload(char** arguments)
  {
    const std::string_view profile = arguments[0];
    const auto payload = parse_count(arguments[1], "payload-bytes");
    const auto history = parse_count(arguments[2], "history");
    const auto backlog = parse_count(arguments[3], "backlog");
    require((profile == "all" || profile == "retry") && ipc::valid_payload_size(payload) &&
                payload <= 1024 && backlog >= 2 && backlog <= 512 && history <= 8192 &&
                history >= backlog && history % backlog == 0,
            "Use an all or retry profile, 32–1024 payload bytes, and a history divisible by a 2–512-message backlog");
    return {profile == "retry", static_cast<std::size_t>(payload), history, backlog};
  }

  std::uint64_t record_bytes(std::uint64_t width, std::uint64_t routes)
  {
    const auto bytes = detail::checked_align(wire::publication_fixed_bytes + routes * wire::destination_bytes + width,
                                              wire::publication_alignment);
    require(bytes.has_value(), "Producer record geometry overflow");
    return *bytes;
  }

  CreatedSession create_session(const std::filesystem::path& directory, Workload workload)
  {
    SessionOptions options;
    options._name = "Publishing recovery cost";
    options._directory = directory;
    options._maxLogBytes = 1'048'576;
    options._limits = CapacityLimits::empty().tasks(4).queues(2).source_sets(2).publishing_sets(1)
        .memberships_per_set(2).fields(1).message_schemas(1).string_pool_bytes(0);
    options._defaults._ringCapacity = workload._backlog;
    options._producerLogPublications = (workload._history + workload._backlog) * (workload._retry ? 3 : 1) + 1;
    options._producerLogBytes = wire::producer_header_bytes +
        options._producerLogPublications * record_bytes(workload._payloadBytes, 2);
    auto created = value(Session::create(options, TaskDescriptor{"Setup"}));
    auto registry = created._creator.registry();
    const auto producer = value(registry.register_task(TaskDescriptor{"Producer"}));
    FieldDescriptor word;
    word._id = FieldId{0xee000001};
    word._name = "Benchmark word";
    word._base = EFieldBase::BASE_UINT64;
    word._size = 8;
    const auto field = value(registry.register_field(word));
    MessageDescriptor schema;
    schema._name = "Benchmark tick";
    schema._schema = tick_schema;
    schema._fields.assign(workload._payloadBytes / sizeof(std::uint64_t), field);
    value(registry.register_message(schema));
    PublishingQueueSetDescriptor set;
    set._name = "Ticks";
    set._owner = producer;
    set._acceptance = workload._retry ? AcceptancePolicy::Partial : AcceptancePolicy::AllDestinations;
    for (std::size_t route = 0; route != route_names.size(); ++route)
    {
      SourceQueueSetDescriptor source;
      source._name = source_names[route];
      source._owner = value(registry.register_task(TaskDescriptor{task_names[route]}));
      source._acknowledgment = AcknowledgmentMode::Required;
      const auto sourceId = value(registry.register_source_set(source));
      QueueDescriptor queue;
      queue._name = route_names[route];
      queue._producer = producer;
      queue._sourceSet = sourceId;
      const auto queueId = value(registry.register_queue(queue));
      value(registry.activate_source_set(sourceId));
      value(registry.activate_queue(queueId));
      set._destinations.push_back(queueId);
    }
    value(registry.activate_publishing_set(value(registry.register_publishing_set(set))));
    return created;
  }

  using QueueIds = std::array<QueueId, 2>;
  using Sources = std::array<SourceQueueSet, 2>;
  using Outcomes = std::array<DestinationOutcome, 2>;
  using Sample = std::array<std::uint64_t, 5>;

  QueueIds queues(Session& session)
  {
    auto registry = session.registry();
    return {value(registry.find_queue(route_names[0])), value(registry.find_queue(route_names[1]))};
  }

  SourceQueueSet open_source(Session& session, std::size_t route)
  {
    auto task = value(session.attach_task(task_names[route]));
    return value(task.open_source_set(source_names[route]));
  }

  std::uint64_t right_sequence(std::uint64_t begin, std::uint64_t index)
  {
    return begin + index + 1;
  }

  std::uint64_t left_sequence(Workload work, std::uint64_t begin, std::uint64_t index)
  {
    return work._retry ? begin * 2 + work._backlog + index + 1 : right_sequence(begin, index);
  }

  std::uint64_t filler_sequence(std::uint64_t begin, std::uint64_t index)
  {
    return begin * 2 + index + 1;
  }

  void verify_row(const DestinationOutcome& row, QueueId queue, std::uint64_t sequence)
  {
    require(row._queue == queue && (sequence == 0 ?
                (row._status == DestinationStatus::Rejected && row._reason == ErrorCode::QueueFull && !row._queueSequence) :
                (row._status == DestinationStatus::Accepted && row._reason == ErrorCode::None && row._queueSequence == sequence)),
            "Publishing outcome changed Queue, sequence or credit status");
  }

  void verify_publish(const PublicationReport& report, PublicationId publication, QueueIds routes,
                      std::uint64_t left, std::uint64_t right)
  {
    require(report._error == ErrorCode::None && report._publication == publication &&
                report._status == (left == 0 ? PublicationStatus::Partial : PublicationStatus::Accepted) &&
                report._destinations.size() == routes.size(),
            "Publishing report differs from the expected acceptance");
    verify_row(report._destinations[0], routes[0], left);
    verify_row(report._destinations[1], routes[1], right);
  }

  MessageView tick(std::span<std::byte> bytes, std::uint64_t sequence)
  {
    MessageHeader header;
    header._schema = tick_schema;
    header._payloadBytes = bytes.size();
    ipc::fill_payload(bytes, sequence, 0, ipc::monotonic_ns());
    return {header, bytes};
  }

  struct Receipt
  {
    UtcTimestamp _publishedAt;
    std::uint64_t _began;
    std::uint64_t _received;
    std::uint64_t _acknowledged;
  };

  Receipt receive(SourceQueueSet& source, QueueId queue, PublicationId id, std::uint64_t queueSequence,
                  std::uint64_t logical, std::size_t payloadBytes)
  {
    const auto event = source.receive(std::chrono::seconds{1});
    const auto* delivery = std::get_if<Delivery>(&event);
    require(delivery != nullptr, "Required route did not return the expected delivery");
    const auto& message = delivery->_message;
    require(message._header._publication == id && message._header._queue == queue &&
                message._header._queueSequence == queueSequence && message._header._schema == tick_schema &&
                message._payload.size() == payloadBytes,
            "Replay changed Queue sequence, publication claim or schema");
    auto envelope = ipc::validate_payload(message._payload, logical);
    const auto publishedAt = message._header._publishedAt;
    const auto received = ipc::monotonic_ns();
    require(envelope._scheduledNs == 0 && envelope._logicalStartNs != 0 && envelope._logicalStartNs <= received,
            "Replay changed the payload clock envelope");
    value(source.acknowledge(delivery->_token));
    return {publishedAt, envelope._logicalStartNs, received, ipc::monotonic_ns()};
  }

  void prepare(Workload work, Task& task, PublishingQueueSet& publisher, QueueIds routes,
               std::span<std::byte> payload, std::uint64_t begin)
  {
    Outcomes rows;
    if (work._retry)
    {
      // Fill one Queue with direct messages. All of the following original
      // Publishing attempts must then take the true Partial acceptance path.
      auto writer = value(task.open_writer(routes[0]));
      for (std::uint64_t index = 0; index != work._backlog; ++index)
      {
        const auto sequence = filler_sequence(begin, index);
        const auto id = value(task.next_publication_id());
        const auto report = writer.send(id, tick(payload, (begin + index) * 2 + 1), rows);
        check_report(report, id, routes[0]);
        verify_row(report._destinations[0], routes[0], sequence);
      }
    }
    for (std::uint64_t index = 0; index != work._backlog; ++index)
    {
      const auto id = value(task.next_publication_id());
      require(id._sequence == left_sequence(work, begin, index), "Initial owner ID order changed");
      const auto report = publisher.publish(id, tick(payload, (begin + index) * 2 + 2), rows);
      verify_publish(report, id, routes, work._retry ? 0 : left_sequence(work, begin, index),
                     right_sequence(begin, index));
    }
  }

  void release_fillers(Workload work, Sources& sources, QueueIds routes, TaskClaim origin, std::uint64_t begin)
  {
    if (!work._retry)
    {
      return;
    }
    for (std::uint64_t index = 0; index != work._backlog; ++index)
    {
      const auto sequence = filler_sequence(begin, index);
      receive(sources[0], routes[0], {origin, sequence}, sequence, (begin + index) * 2 + 1, work._payloadBytes);
    }
  }

  void complete_retries(Workload work, PublishingQueueSet& publisher, QueueIds routes, TaskClaim origin,
                        std::uint64_t begin)
  {
    if (!work._retry)
    {
      return;
    }
    Outcomes rows;
    const auto subset = std::span{routes}.first<1>();
    for (std::uint64_t index = 0; index != work._backlog; ++index)
    {
      const auto left = left_sequence(work, begin, index);
      const PublicationId original{origin, left};
      const auto report = publisher.retry(original, subset, rows);
      verify_publish(report, original, routes, left, right_sequence(begin, index));
    }
  }

  void collect(Workload work, Sources& sources, QueueIds routes, TaskClaim origin, std::uint64_t begin,
               std::vector<Sample>* samples = nullptr, std::uint64_t catchUpStart = 0,
               std::uint64_t recoveryStart = 0)
  {
    for (std::uint64_t index = 0; index != work._backlog; ++index)
    {
      const auto left = left_sequence(work, begin, index);
      const auto right = right_sequence(begin, index);
      const auto logical = (begin + index) * 2 + 2;
      const PublicationId original{origin, left};
      const auto first = receive(sources[1], routes[1], original, right, logical, work._payloadBytes);
      const auto last = receive(sources[0], routes[0], original, left, logical, work._payloadBytes);
      require(first._began == last._began && first._publishedAt == last._publishedAt,
              "Retry changed the original payload or publication time");
      if (samples)
      {
        require(first._began <= recoveryStart && recoveryStart <= catchUpStart && catchUpStart <= last._received,
                "Cross-process monotonic clock or benchmark phase moved backward");
        samples->push_back({index + 1, recoveryStart - first._began, last._received - recoveryStart,
                            last._received - catchUpStart, last._acknowledged - catchUpStart});
      }
    }
  }

  void finish_worker(Workload work, Task& task, PublishingQueueSet& publisher, QueueIds routes,
                     TaskClaim origin, std::span<std::byte> payload, std::uint64_t reopenNs)
  {
    const auto lastLeft = left_sequence(work, work._history, work._backlog - 1);
    const auto lastRight = work._history + work._backlog;
    const PublicationId pending{origin, lastLeft};
    Outcomes rows;
    const auto statusStart = ipc::monotonic_ns();
    const auto retained = task.publication_status(pending, rows);
    const auto statusNs = ipc::monotonic_ns() - statusStart;
    verify_publish(retained, pending, routes, work._retry ? 0 : lastLeft, lastRight);
    support::report('A');
    support::report(task.claim()._incarnation);
    support::report(reopenNs);
    support::report(statusNs);
    support::wait_for_parent();
    complete_retries(work, publisher, routes, origin, work._history);
    support::report('D');
    support::wait_for_parent();

    // A fresh publication on the continuing or replacement claim must follow
    // the same Queue sequences even though its publication incarnation differs.
    const auto sentinel = value(task.next_publication_id());
    const auto report = publisher.publish(sentinel, tick(payload, lastRight * 2 + 2), rows);
    verify_publish(report, sentinel, routes, lastLeft + 1, lastRight + 1);
    support::report('S');
    support::report(sentinel._sequence);
  }

  void run_worker(Workload work, const std::filesystem::path& directory, std::uint64_t priorIncarnation)
  {
    auto session = value(Session::attach(directory));
    const auto routes = queues(session);
    std::vector<std::byte> payload(work._payloadBytes);
    const auto opening = ipc::monotonic_ns();
    auto task = value(session.attach_task("Producer"));
    auto publisher = value(task.open_publishing_set("Ticks"));
    const auto opened = ipc::monotonic_ns();
    if (priorIncarnation == 0)
    {
      {
        Sources sources{open_source(session, 0), open_source(session, 1)};
        for (std::uint64_t begin = 0; begin != work._history; begin += work._backlog)
        {
          prepare(work, task, publisher, routes, payload, begin);
          release_fillers(work, sources, routes, task.claim(), begin);
          complete_retries(work, publisher, routes, task.claim(), begin);
          collect(work, sources, routes, task.claim(), begin);
        }
      }
      support::report('W');
      support::report(task.claim()._incarnation);
      support::wait_for_parent();
      prepare(work, task, publisher, routes, payload, work._history);
      support::report('B');
      support::wait_for_parent();
      finish_worker(work, task, publisher, routes, task.claim(), payload, 0);
      return;
    }
    auto original = task.claim();
    original._incarnation = priorIncarnation;
    require(task.claim()._incarnation > priorIncarnation, "Replacement did not advance the producer claim");
    finish_worker(work, task, publisher, routes, original, payload, opened - opening);
  }

  std::uint64_t committed_bytes(const std::filesystem::path& directory, TaskId producer)
  {
    const auto name = "producer-" + std::to_string(static_cast<std::uint16_t>(producer)) + ".messages.ang";
    std::ifstream log(directory / name, std::ios::binary);
    std::array<std::byte, sizeof(std::uint64_t)> tail{};
    log.seekg(wire::committed_tail_offset);
    log.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail.size()));
    require(static_cast<bool>(log), "Could not read the quiescent producer tail");
    const auto end = detail::read_unsigned_le<std::uint64_t>(tail, 0);
    require(end >= wire::producer_header_bytes, "Invalid producer committed tail");
    return end - wire::producer_header_bytes;
  }

  void write_samples(std::ostream& output, std::span<const Sample> samples)
  {
    output << "sample,pending_age_ns,recovery_to_delivery_ns,catch_up_to_delivery_ns,catch_up_to_ack_ns\n";
    for (const auto& row : samples)
    {
      for (std::size_t index = 0; index != row.size(); ++index)
      {
        output << row[index] << (index + 1 == row.size() ? '\n' : ',');
      }
    }
    output.flush();
    require(static_cast<bool>(output), "Could not preserve recovery samples");
  }

  void measure(const std::filesystem::path& executable, std::string_view profile, bool replace, Workload work,
               const std::filesystem::path& directory, std::ostream& raw)
  {
    auto created = create_session(directory, work);
    const auto routes = queues(created._session);
    const auto producer = value(created._session.registry().find_task("Producer"));
    const std::vector<std::string> initial{executable.string(), "worker", std::string{profile},
        std::to_string(work._payloadBytes), std::to_string(work._history), std::to_string(work._backlog),
        directory.string(), "0"};
    auto peer = std::make_unique<support::NativeProcess>(initial);
    peer->expect('W');
    const TaskClaim origin{created._session.identity(), producer, peer->receive<std::uint64_t>()};
    Sources sources{open_source(created._session, 0), open_source(created._session, 1)};
    peer->proceed();
    peer->expect('B');
    auto replacement = initial;
    replacement.back() = std::to_string(origin._incarnation);

    const auto recoveryStart = ipc::monotonic_ns();
    if (replace)
    {
      peer->terminate();
      peer = std::make_unique<support::NativeProcess>(replacement);
    }
    else
    {
      peer->proceed();
    }
    peer->expect('A');
    const auto incarnation = peer->receive<std::uint64_t>();
    const auto reopenNs = peer->receive<std::uint64_t>();
    const auto statusNs = peer->receive<std::uint64_t>();
    const auto ready = ipc::monotonic_ns();
    require((replace ? incarnation > origin._incarnation && reopenNs != 0 :
                      incarnation == origin._incarnation && reopenNs == 0) && reopenNs <= ready - recoveryStart,
            "Process recovery checkpoint returned the wrong claim or timer");

    std::vector<Sample> samples;
    samples.reserve(work._backlog);
    const auto catchUpStart = ipc::monotonic_ns();
    try
    {
      release_fillers(work, sources, routes, origin, work._history);
      peer->proceed();
      collect(work, sources, routes, origin, work._history, &samples, catchUpStart, recoveryStart);
      peer->expect('D');
    }
    catch (...)
    {
      write_samples(raw, samples);
      throw;
    }
    const auto catchUpEnd = ipc::monotonic_ns();
    write_samples(raw, samples);
    peer->proceed();
    peer->expect('S');
    const auto lastRight = work._history + work._backlog;
    const auto lastLeft = lastRight * (work._retry ? 2 : 1);
    const PublicationId sentinel{{origin._session, origin._task, incarnation}, peer->receive<std::uint64_t>()};
    require(sentinel._sequence == (replace ? 1 : lastLeft + 1), "Fresh publication began on the wrong sequence");
    receive(sources[0], routes[0], sentinel, lastLeft + 1, lastRight * 2 + 2, work._payloadBytes);
    receive(sources[1], routes[1], sentinel, lastRight + 1, lastRight * 2 + 2, work._payloadBytes);
    peer->wait_success();
    for (auto& source : sources)
    {
      const auto empty = source.receive();
      require(std::holds_alternative<ReceiveTimeout>(empty), "A verified route contained an extra delivery");
    }

    const auto expectedBytes = (lastRight + 1) * record_bytes(work._payloadBytes, 2) +
        (work._retry ? lastRight * (record_bytes(work._payloadBytes, 1) + record_bytes(0, 1)) : 0);
    const auto bytes = committed_bytes(directory, producer);
    require(bytes == expectedBytes, "Matched work committed a different physical byte population");
    std::cout << "{\"framework\":\"" << detail::framework_version << "\",\"profile\":\"" << profile
              << "\",\"mode\":\"" << (replace ? "replacement" : "uninterrupted")
              << "\",\"payload_bytes\":" << work._payloadBytes << ",\"history\":" << work._history
              << ",\"backlog\":" << work._backlog << ",\"prior_incarnation\":" << origin._incarnation
              << ",\"active_incarnation\":" << incarnation << ",\"verified_logical\":" << samples.size()
              << ",\"verified_deliveries\":" << samples.size() * 2
              << ",\"verified_fillers\":" << (work._retry ? samples.size() : 0)
              << ",\"committed_bytes\":" << bytes << ",\"record_count\":"
              << lastRight * (work._retry ? 3 : 1) + 1 << ",\"writer_reopen_ns\":" << reopenNs
              << ",\"status_ns\":" << statusNs << ",\"transition_ns\":" << ready - recoveryStart
              << ",\"setup_after_ready_ns\":" << catchUpStart - ready
              << ",\"catch_up_ns\":" << catchUpEnd - catchUpStart
              << ",\"clock_resolution_ns\":" << ipc::clock_resolution_ns() << "}\n";
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 8, "Usage: angaria_publishing_recovery_cost <all|retry> <payload-bytes> <history> "
                       "<backlog> <uninterrupted|replacement> <fresh-session-directory> <new-samples.csv>");
    if (std::string_view{argv[1]} == "worker")
    {
      run_worker(parse_workload(argv + 2), argv[6], parse_count(argv[7], "prior incarnation"));
      return 0;
    }
    const std::string_view mode = argv[5];
    const bool replace = mode == "replacement";
    require(replace || mode == "uninterrupted", "Choose uninterrupted or replacement");
    require(!std::filesystem::exists(argv[7]), "Raw sample path already exists");
    std::ofstream raw(argv[7]);
    require(static_cast<bool>(raw), "Could not open raw sample path");
    measure(std::filesystem::absolute(argv[0]), argv[1], replace, parse_workload(argv + 1), argv[6], raw);
    return 0;
  }
  catch (const BenchmarkFailure& failure)
  {
    std::cerr << failure._error._path << ": " << failure._error._message << '\n';
  }
  catch (const std::exception& failure)
  {
    std::cerr << failure.what() << '\n';
  }
  return 1;
}
