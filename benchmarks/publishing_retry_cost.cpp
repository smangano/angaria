// Finite public roundtrips isolate retry costs from scheduler and IPC variance.
// The direct control delivers the same payload as a new publication and keeps
// the initial Partial result. It cannot preserve the original ID on both paths.
#include "build_version.h"
#include "bounded_payload_schedule.h"
#include "ipc_comparison_support.h"
#include "producer_log_format.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  namespace wire = angaria::detail::recorded;
  namespace ipc = angaria::benchmarks::ipc;

  constexpr std::uint64_t warmup = 128;
  constexpr SchemaId tick_schema{MessageType{1}, 1};

  std::uint64_t now_ns()
  {
    // The standard steady clock supplies sub-microsecond samples on macOS.
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
  }

  struct Topology
  {
    CreatedSession _created;
    TaskId _producer;
    std::array<TaskId, 2> _consumers;
    std::array<QueueId, 2> _queues;
    std::array<SourceQueueSetId, 2> _sources;
    PublishingQueueSetId _publishing;
  };

  Topology create_topology(const std::filesystem::path& directory, std::uint64_t count,
                           std::size_t payloadBytes, bool acknowledged, bool bounded)
  {
    SessionOptions options;
    options._name = "Publishing retry cost";
    options._directory = directory;
    options._maxLogBytes = 1'048'576;
    options._limits = CapacityLimits::empty().tasks(4).queues(2).source_sets(2).publishing_sets(1)
        .memberships_per_set(2).fields(1).message_schemas(1).string_pool_bytes(0);
    options._defaults._ringCapacity = 1;
    const auto initialBytes = detail::checked_align(
        wire::publication_fixed_bytes + 2 * wire::destination_bytes + payloadBytes, wire::publication_alignment);
    require(initialBytes.has_value(), "Cannot align the benchmark record reservation");
    options._producerLogPublications = count * 3;
    // Keep room for another largest record; LogFull in the measured Session
    // is driven by the committed record count in both workload paths.
    options._producerLogBytes = wire::producer_header_bytes + (options._producerLogPublications + 1) * *initialBytes;
    Topology topology{value(Session::create(options, TaskDescriptor{"Setup"})), {}, {}, {}, {}, {}};
    auto registry = topology._created._creator.registry();
    topology._producer = value(registry.register_task(TaskDescriptor{"Producer"}));
    MessageDescriptor schema;
    schema._name = "BenchmarkTick";
    schema._schema = tick_schema;
    if (bounded)
    {
      schema._payloadProfile = PayloadProfile::BoundedBytes;
      schema._maxPayloadBytes = payloadBytes;
    }
    else
    {
      FieldDescriptor word;
      word._id = FieldId{0xee000001};
      word._name = "BenchmarkWord";
      word._base = EFieldBase::BASE_UINT64;
      word._size = 8;
      const auto field = value(registry.register_field(word));
      schema._fields.assign(payloadBytes / 8, field);
    }
    value(registry.register_message(schema));
    for (std::size_t route = 0; route < topology._queues.size(); ++route)
    {
      const auto suffix = std::to_string(route);
      const auto consumer = value(registry.register_task(TaskDescriptor{"Consumer" + suffix}));
      SourceQueueSetDescriptor source;
      source._name = "Source" + suffix;
      source._owner = consumer;
      source._acknowledgment = acknowledged ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
      const auto sourceId = value(registry.register_source_set(source));
      QueueDescriptor queue;
      queue._name = "Route" + suffix;
      queue._producer = topology._producer;
      queue._sourceSet = sourceId;
      topology._consumers[route] = consumer;
      topology._sources[route] = sourceId;
      topology._queues[route] = value(registry.register_queue(queue));
      value(registry.activate_source_set(sourceId));
      value(registry.activate_queue(topology._queues[route]));
    }
    PublishingQueueSetDescriptor set;
    set._name = "Ticks";
    set._owner = topology._producer;
    set._acceptance = AcceptancePolicy::Partial;
    set._destinations.assign(topology._queues.begin(), topology._queues.end());
    topology._publishing = value(registry.register_publishing_set(set));
    value(registry.activate_publishing_set(topology._publishing));
    return topology;
  }

  void require_accepted(const DestinationOutcome& row, QueueId queue, std::uint64_t sequence)
  {
    require(row._queue == queue && row._status == DestinationStatus::Accepted &&
                row._reason == ErrorCode::None && row._queueSequence == sequence,
            "Unexpected accepted destination");
  }

  void require_partial(const PublicationReport& report, PublicationId publication, std::span<const QueueId, 2> queues,
                       std::uint64_t sequence)
  {
    require(report._error == ErrorCode::None && report._status == PublicationStatus::Partial &&
                report._publication == publication && report._destinations.size() == 2,
            "Expected the initial Partial outcome");
    const auto& blocked = report._destinations[0];
    require(blocked._queue == queues[0] && blocked._status == DestinationStatus::Rejected &&
                blocked._reason == ErrorCode::QueueFull && !blocked._queueSequence,
            "Expected the first destination to be full");
    require_accepted(report._destinations[1], queues[1], sequence);
  }

  void require_complete(const PublicationReport& report, PublicationId publication, std::span<const QueueId> queues,
                        std::uint64_t sequence)
  {
    require(report._error == ErrorCode::None && report._status == PublicationStatus::Accepted &&
                report._publication == publication && report._destinations.size() == queues.size(),
            "Expected every destination in the result to be accepted");
    for (std::size_t route = 0; route < queues.size(); ++route)
    {
      require_accepted(report._destinations[route], queues[route], sequence);
    }
  }

  struct Receipt
  {
    UtcTimestamp _publishedAt;
    std::uint64_t _receivedNs;
  };

  template<bool Bounded>
  Receipt receive_tick(SourceQueueSet& source, QueueId queue, PublicationId publication, std::uint64_t sequence,
                       std::size_t payloadBytes, bool acknowledged)
  {
    const auto event = source.receive();
    const auto* delivery = std::get_if<Delivery>(&event);
    const auto* message = std::get_if<MessageView>(&event);
    require(acknowledged ? delivery != nullptr : message != nullptr, "Could not receive the expected Tick");
    const auto& view = acknowledged ? delivery->_message : *message;
    require(view._header._publication == publication && view._header._queue == queue &&
                view._header._queueSequence == sequence && view._header._schema == tick_schema &&
                view._payload.size() == payloadBytes,
            "Tick identity, Queue sequence, schema or length mismatch");
    if constexpr (Bounded)
    {
      require(view._header._format == PayloadFormat::OpaqueBytes && view._header._payloadBytes == payloadBytes,
              "Bounded Tick format or header length changed");
    }
    const auto envelope = ipc::validate_payload<Bounded>(view._payload, sequence);
    require(envelope._scheduledNs == 0 && envelope._logicalStartNs == 0, "Tick envelope changed in transit");
    const Receipt receipt{view._header._publishedAt, now_ns()};
    if (acknowledged)
    {
      value(source.acknowledge(delivery->_token));
    }
    return receipt;
  }

  std::uint64_t committed_bytes(const std::filesystem::path& directory, TaskId producer)
  {
    const auto name = "producer-" + std::to_string(static_cast<std::uint16_t>(producer)) + ".messages.ang";
    std::ifstream log(directory / name, std::ios::binary);
    std::array<std::byte, sizeof(std::uint64_t)> tail;
    log.seekg(wire::committed_tail_offset);
    log.read(reinterpret_cast<char*>(tail.data()), static_cast<std::streamsize>(tail.size()));
    require(static_cast<bool>(log), "Could not read the quiescent producer's committed tail");
    const auto end = detail::read_unsigned_le<std::uint64_t>(tail, 0);
    require(end >= wire::producer_header_bytes, "Invalid producer committed tail");
    return end - wire::producer_header_bytes;
  }

  using Sample = std::array<std::uint64_t, 8>;

  struct Trial
  {
    PublicationId _last;
    std::uint64_t _fullNs;
    std::uint64_t _totalNs;
  };

  template<bool Bounded>
  Trial collect(Topology& topology, std::uint64_t count, std::span<std::byte> storage, bool retry, bool acknowledged,
                std::vector<Sample>& samples, std::vector<std::uint64_t>& twoRouteSamples)
  {
    auto& session = topology._created._session;
    auto producer = value(session.attach_task(topology._producer));
    auto publisher = value(producer.open_publishing_set(topology._publishing));
    const auto queues = std::span<const QueueId, 2>{topology._queues};
    const auto blockedQueue = queues.first<1>();
    const auto completedQueues = retry ? std::span<const QueueId>{queues} : std::span<const QueueId>{blockedQueue};
    auto writer = value(producer.open_writer(blockedQueue.front()));
    auto delayedTask = value(session.attach_task(topology._consumers[0]));
    auto currentTask = value(session.attach_task(topology._consumers[1]));
    auto delayed = value(delayedTask.open_source_set(topology._sources[0]));
    auto current = value(currentTask.open_source_set(topology._sources[1]));
    std::array<DestinationOutcome, 2> rows;
    MessageHeader header;
    header._schema = tick_schema;
    header._format = Bounded ? PayloadFormat::OpaqueBytes : PayloadFormat::Binary;
    header._payloadBytes = storage.size();
    MessageView tick{header, storage};

    std::uint64_t measuredBegin{};
    PublicationId completed;
    for (std::uint64_t cycle = 0; cycle < count + warmup; ++cycle)
    {
      auto payload = storage;
      if constexpr (Bounded)
      {
        payload = storage.first(bounded_payload_length(cycle + 1));
        header._payloadBytes = payload.size();
        tick = MessageView{header, payload};
      }
      const auto filler = cycle * 2 + 1;
      const auto incoming = filler + 1;
      if (cycle == warmup)
      {
        measuredBegin = now_ns();
      }
      ipc::fill_payload<Bounded>(payload, filler, 0, 0);
      const auto gap = value(producer.next_publication_id());
      const auto beforeBoth = Bounded ? now_ns() : 0;
      const auto both = publisher.publish(gap, tick, rows);
      if constexpr (Bounded)
      {
        const auto afterBoth = now_ns();
        if (cycle >= warmup)
        {
          twoRouteSamples.push_back(afterBoth - beforeBoth);
        }
      }
      require_complete(both, gap, queues, filler);
      receive_tick<Bounded>(current, queues[1], gap, filler, payload.size(), acknowledged);

      ipc::fill_payload<Bounded>(payload, incoming, 0, 0);
      const auto original = value(producer.next_publication_id());
      const auto beforePublish = now_ns();
      const auto initial = publisher.publish(original, tick, rows);
      const auto afterPublish = now_ns();
      require_partial(initial, original, queues, incoming);
      const auto first = receive_tick<Bounded>(current, queues[1], original, incoming, payload.size(), acknowledged);

      const auto beforeBlocked = now_ns();
      const auto held = retry ? publisher.retry(original, blockedQueue, rows) : producer.publication_status(original, rows);
      const auto afterBlocked = now_ns();
      require_partial(held, original, queues, incoming);
      receive_tick<Bounded>(delayed, queues[0], gap, filler, payload.size(), acknowledged);

      const auto beforeCompletion = now_ns();
      completed = retry ? original : value(producer.next_publication_id());
      const auto result = retry ? publisher.retry(completed, blockedQueue, rows) : writer.send(completed, tick, rows);
      const auto afterCompletion = now_ns();
      require_complete(result, completed, completedQueues, incoming);
      const auto last = receive_tick<Bounded>(delayed, queues[0], completed, incoming, payload.size(), acknowledged);
      const auto completeNs = now_ns();
      require(!retry || first._publishedAt == last._publishedAt, "Retry changed the publication time");

      const auto beforeKnown = now_ns();
      const auto settled = retry ? publisher.retry(completed, blockedQueue, rows) : producer.publication_status(completed, rows);
      const auto afterKnown = now_ns();
      require_complete(settled, completed, completedQueues, incoming);
      if (cycle >= warmup)
      {
        samples.push_back({cycle - warmup + 1, beforePublish - measuredBegin, afterPublish - beforePublish,
            afterBlocked - beforeBlocked, afterCompletion - beforeCompletion, last._receivedNs - beforePublish,
            completeNs - beforePublish, afterKnown - beforeKnown});
      }
    }
    const auto measuredEnd = now_ns();
    const auto pastCapacity = value(producer.next_publication_id());
    const auto beforeFull = now_ns();
    const auto full = publisher.publish(pastCapacity, tick, rows);
    const auto afterFull = now_ns();
    require(full._error == ErrorCode::LogFull, "Expected one additional initial appending call to report LogFull");
    const auto known = retry ? publisher.retry(completed, blockedQueue, rows) : producer.publication_status(completed, rows);
    require_complete(known, completed, completedQueues, (count + warmup) * 2);
    return {completed, afterFull - beforeFull, measuredEnd - measuredBegin};
  }

  void write_samples(std::ostream& output, std::span<const Sample> samples,
                     std::span<const std::uint64_t> twoRouteSamples, bool bounded)
  {
    output << "sample,publish_offset_ns,initial_publish_ns,blocked_probe_ns,completion_call_ns,"
              "verified_delivery_ns,verified_completion_ns,known_probe_ns";
    output << (bounded ? ",two_route_publish_ns\n" : "\n");
    for (std::size_t row = 0; row < samples.size(); ++row)
    {
      const auto& sample = samples[row];
      for (std::size_t index = 0; index < sample.size(); ++index)
      {
        output << sample[index] << (index + 1 == sample.size() && !bounded ? '\n' : ',');
      }
      if (bounded)
      {
        output << twoRouteSamples[row] << '\n';
      }
    }
    output.flush();
    require(static_cast<bool>(output), "Could not preserve the timing samples");
  }
} // namespace

int main(int argc, char** argv)
{
  try
  {
    require(argc == 7, "Usage: angaria_publishing_retry_cost <retry|direct|bounded-retry|bounded-direct> <required|none> "
                       "<payload-bytes> <samples> <fresh-session-directory> <new-samples.csv>");
    const std::string_view mode = argv[1];
    const std::string_view ack = argv[2];
    const bool retry = mode == "retry" || mode == "bounded-retry";
    const bool bounded = mode.starts_with("bounded-");
    const auto payloadBytes = parse_count(argv[3], "payload-bytes");
    const auto count = parse_count(argv[4], "samples");
    require((retry || mode == "direct" || mode == "bounded-direct") && (ack == "required" || ack == "none") &&
                (bounded ? payloadBytes == bounded_payload_lengths.back() : ipc::valid_payload_size(payloadBytes)) &&
                count >= 1 && count <= 16'384,
            "Invalid retry benchmark options");
    require(!std::filesystem::exists(argv[6]), "Sample destination already exists");
    std::ofstream output(argv[6]);
    require(static_cast<bool>(output), "Could not open raw sample file");
    std::vector<Sample> samples;
    samples.reserve(count);
    std::vector<std::uint64_t> twoRouteSamples;
    if (bounded)
    {
      twoRouteSamples.reserve(count);
    }
    std::vector<std::byte> payload(payloadBytes);
    auto topology = create_topology(argv[5], count + warmup, payload.size(), ack == "required", bounded);
    std::optional<Trial> trial;
    try
    {
      trial.emplace(bounded ? collect<true>(topology, count, payload, retry, ack == "required", samples, twoRouteSamples)
                            : collect<false>(topology, count, payload, retry, ack == "required", samples, twoRouteSamples));
    }
    catch (...)
    {
      write_samples(output, samples, twoRouteSamples, bounded);
      throw;
    }
    write_samples(output, samples, twoRouteSamples, bounded);
    const auto bytes = committed_bytes(argv[5], topology._producer);

    // Dropping the first owner before measuring replacement makes this an
    // actual producer reopen. Lookup verifies that outcomes were reconstructed.
    const auto reopenStart = now_ns();
    auto replacement = value(topology._created._session.attach_task(topology._producer));
    auto publisher = value(replacement.open_publishing_set(topology._publishing));
    const auto reopenEnd = now_ns();
    std::array<DestinationOutcome, 2> rows;
    const auto queues = std::span<const QueueId>{topology._queues};
    require_complete(replacement.publication_status(trial->_last, rows), trial->_last,
                     retry ? queues : queues.first<1>(), (count + warmup) * 2);
    std::cout << "{\"framework\":\"" << detail::framework_version << "\",\"mode\":\"" << mode
              << "\",\"acknowledgment\":\"" << ack << "\",\"payload_bytes\":" << payloadBytes
              << ",\"warmup_cycles\":" << warmup << ",\"verified_logical\":" << samples.size()
              << ",\"verified_measured_deliveries\":" << samples.size() * 4
              << ",\"measured_ns\":" << trial->_totalNs << ",\"committed_bytes\":" << bytes
              << ",\"record_count\":" << (count + warmup) * 3
              << ",\"logfull_call_ns\":" << trial->_fullNs << ",\"replacement_reopen_ns\":" << reopenEnd - reopenStart
              << "}\n";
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
