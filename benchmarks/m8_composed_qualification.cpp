// Qualify separate recorded-order and ephemeral-telemetry Tasks in one Session.
// The control uses the same order pacing and maintenance schedule as pressure.
// Child pipes coordinate phase boundaries. Application frames use the Queues.
#include "angaria/log.h"
#include "ipc_comparison_support.h"
#include "native_process.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

#include <poll.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  using namespace std::chrono_literals;
  namespace ipc = angaria::benchmarks::ipc;
  namespace process = angaria::test_support;
  namespace fs = std::filesystem;

  constexpr std::uint64_t cycles = 4;
  constexpr std::uint64_t default_orders = 4096;
  constexpr std::uint64_t offer_interval_ns = 40'000;
  constexpr std::uint64_t extent_bytes = 32 * 1024;
  constexpr std::uint64_t order_slots = 64;
  constexpr std::uint64_t telemetry_slots = 64;
  constexpr std::size_t order_bytes = 64;
  constexpr std::size_t telemetry_bytes = 1024;
  constexpr std::uint64_t telemetry_mapping_bytes = 256 + telemetry_slots * (64 + telemetry_bytes);
  constexpr std::string_view order_producer = "OrderProducer";
  constexpr std::string_view order_consumer = "OrderConsumer";
  constexpr std::string_view order_queue = "Orders";
  constexpr std::string_view order_source = "OrderInput";
  constexpr std::string_view order_schema = "OrderFrame";
  constexpr std::string_view telemetry_producer = "TelemetryProducer";
  constexpr std::string_view telemetry_consumer = "TelemetryConsumer";
  constexpr std::string_view telemetry_queue = "Telemetry";
  constexpr std::string_view telemetry_source = "TelemetryInput";
  constexpr std::string_view telemetry_schema = "TelemetryFrame";

  struct SessionDirectory
  {
    SessionDirectory()
    {
      // Keep the independent ephemeral broker's Unix socket pathname short.
      std::string pattern{"/tmp/angaria-m8-XXXXXX"};
      const auto* directory = ::mkdtemp(pattern.data());
      require(directory != nullptr, "Cannot create private benchmark Session directory");
      _path = fs::path{directory};
    }

    ~SessionDirectory()
    {
      std::error_code ignored;
      fs::remove_all(_path, ignored);
    }

    fs::path _path;
  };

  struct Link
  {
    TaskId _producer{};
    SourceQueueSetId _source{};
    QueueId _queue{};
  };

  Link configure_link(Registry& registry, TaskDescriptor producer, std::string_view consumer, std::string_view source,
                      std::string_view queue, std::uint64_t slots, bool ephemeral)
  {
    const auto producerId = value(registry.register_task(producer));
    SourceQueueSetDescriptor input;
    input._name = source;
    input._owner = value(registry.register_task(TaskDescriptor{std::string{consumer}}));
    input._acknowledgment = AcknowledgmentMode::None;
    input._selection = SelectionPolicy::Strict;
    input._wait = WaitPolicy::Spin;
    const auto sourceId = value(registry.register_source_set(input));
    QueueDescriptor connection;
    connection._name = queue;
    connection._producer = producerId;
    connection._sourceSet = sourceId;
    connection._ringCapacity = slots;
    if (ephemeral)
    {
      connection._delivery = DeliveryPolicy::Ephemeral;
      connection._ephemeralPayloadBytes = telemetry_bytes;
    }
    const auto queueId = value(registry.register_queue(connection));
    value(registry.activate_source_set(sourceId));
    value(registry.activate_queue(queueId));
    return {producerId, sourceId, queueId};
  }

  void configure_schema(Registry& registry, MessageType type, std::string_view name, std::size_t width)
  {
    MessageDescriptor descriptor;
    descriptor._name = name;
    descriptor._schema = {type, 1};
    descriptor._payloadProfile = PayloadProfile::BoundedBytes;
    descriptor._maxPayloadBytes = width;
    value(registry.register_message(descriptor));
  }

  MessageHeader frame_header(Session& session, std::string_view schema, std::size_t width)
  {
    MessageHeader result;
    result._schema = value(session.registry().find_message(schema, 1));
    result._format = PayloadFormat::OpaqueBytes;
    result._payloadBytes = width;
    return result;
  }

  template<typename T>
  void report(char stage, const T& state)
  {
    static_assert(std::is_trivially_copyable_v<T>);
    process::report(stage);
    process::report(&state, sizeof(state));
  }

  template<typename T>
  T read_report(process::NativeProcess& worker, char stage)
  {
    worker.expect(stage);
    return worker.receive<T>();
  }

  std::uint64_t peak_rss_bytes()
  {
    rusage usage{};
    require(::getrusage(RUSAGE_SELF, &usage) == 0, "Cannot read process peak RSS");
#if defined(__APPLE__)
    return static_cast<std::uint64_t>(usage.ru_maxrss);
#else
    return static_cast<std::uint64_t>(usage.ru_maxrss) * 1024;
#endif
  }

  struct Ready
  {
    std::uint64_t _incarnation{};
    std::uint64_t _pid{};
  };

  void ready(const Task& task)
  {
    report('R', Ready{task.claim()._incarnation, static_cast<std::uint64_t>(::getpid())});
  }

  struct Offer
  {
    std::uint64_t _sequence{};
    std::uint64_t _scheduled{};
    std::uint64_t _offered{};
    std::uint64_t _accepted{};
    std::uint64_t _incarnation{};
    std::uint64_t _payloadHash{};
    std::uint64_t _queueFull{};
  };

  struct Maintenance
  {
    std::uint64_t _reclaimStart{};
    std::uint64_t _reclaimEnd{};
    std::uint64_t _first{};
    std::uint64_t _last{};
    std::uint64_t _beforeBytes{};
    std::uint64_t _afterBytes{};
    std::uint64_t _removedBytes{};
    std::uint64_t _retainedRecords{};
    std::uint64_t _peakRssBytes{};
  };

  bool queue_full(const PublicationReport& result)
  {
    return result._error == ErrorCode::QueueFull ||
      (result._error == ErrorCode::None && result._status == PublicationStatus::Rejected &&
       result._destinations.size() == 1 && result._destinations.front()._reason == ErrorCode::QueueFull);
  }

  Offer send_order(Task& task, QueueWriter& writer, const MessageHeader& header, std::uint64_t sequence,
                   std::uint64_t scheduled, std::uint64_t deadline)
  {
    std::array<std::byte, order_bytes> payload;
    const auto offered = ipc::spin_until(scheduled, deadline);
    ipc::fill_payload(payload, sequence, scheduled, offered);
    const auto id = value(task.next_publication_id());
    require(id._sequence == sequence, "Recorded publication ID sequence changed");
    std::array<DestinationOutcome, 1> outcomes;
    std::uint64_t full{};
    for (;;)
    {
      const auto result = writer.send(id, {header, payload}, outcomes);
      if (queue_full(result))
      {
        ++full;
        ipc::check_deadline(deadline);
        continue;
      }
      const auto accepted = ipc::monotonic_ns();
      check_report(result, id, writer.id());
      require(result._destinations.front()._queueSequence == sequence, "Recorded send accepted out of sequence");
      return {sequence, scheduled, offered, accepted, id._producer._incarnation, ipc::payload_hash(payload), full};
    }
  }

  Maintenance reclaim_orders(Task& task, QueueWriter& writer, std::uint64_t last)
  {
    const auto before = value(task.producer_capacity());
    require(before._diskLimited && before._allocatedBytes.has_value(), "Recorded order capacity is not disk-limited");
    const auto started = ipc::monotonic_ns();
    const auto result = value(writer.reclaim_recorded_prefix(last));
    const auto completed = ipc::monotonic_ns();
    const auto after = value(task.producer_capacity());
    const auto first = result._retained._firstQueueSequence;
    require(after._allocatedBytes && first > 1 && first <= last && last == result._retained._lastQueueSequence &&
              result._retained._hasExpiredHistory && result._reclaimedBytes > 0 &&
              after._usedRecords == last - first + 1 && *after._allocatedBytes + result._reclaimedBytes == *before._allocatedBytes,
            "Reclamation failed to preserve a nonempty, matching retained suffix");
    const auto expired = task.publication_status(PublicationId{task.claim(), 1});
    const auto* error = std::get_if<Error>(&expired);
    require(error && error->_code == ErrorCode::HistoryUnavailable, "Expired recorded ID still has a known outcome");
    const auto retained = value(task.publication_status(PublicationId{task.claim(), first}));
    require(retained._status == AcceptanceStatus::Accepted, "First retained recorded ID lost acceptance");
    return {started, completed, first, last, *before._allocatedBytes, *after._allocatedBytes, result._reclaimedBytes,
            after._usedRecords, peak_rss_bytes()};
  }

  void produce_orders(Session& session, const fs::path& output, std::uint64_t count)
  {
    auto task = value(session.attach_task(order_producer));
    auto writer = value(task.open_writer(order_queue));
    const auto header = frame_header(session, order_schema, order_bytes);
    std::ofstream offers(output / "offers.csv");
    offers.exceptions(std::ios::badbit | std::ios::failbit);
    offers << "cycle,sequence,scheduled_ns,offered_ns,accepted_ns,producer_incarnation,payload_hash,queue_full\n";
    std::vector<Offer> samples(count);
    ready(task);
    for (std::uint64_t cycle = 1; cycle <= cycles; ++cycle)
    {
      process::wait_for_parent();
      const auto start = ipc::monotonic_ns();
      const auto end = start + 2 * ipc::nanoseconds_per_second;
      for (std::uint64_t index = 0; index < count; ++index)
      {
        const auto sequence = (cycle - 1) * count + index + 1;
        samples[index] = send_order(task, writer, header, sequence, start + index * offer_interval_ns, end);
        if (index == 0)
        {
          process::report('B');
        }
      }
      for (const auto& sample : samples)
      {
        offers << cycle << ',' << sample._sequence << ',' << sample._scheduled << ',' << sample._offered << ','
               << sample._accepted << ',' << sample._incarnation << ',' << sample._payloadHash << ','
               << sample._queueFull << '\n';
      }
      offers.flush();
      process::report('D');
      // The coordinator waits for the Source to close before requesting a cut.
      process::wait_for_parent();
      report('M', reclaim_orders(task, writer, cycle * count));
    }
  }

  struct DeliverySample
  {
    std::uint64_t _sequence{};
    std::uint64_t _scheduled{};
    std::uint64_t _offered{};
    std::uint64_t _delivered{};
    std::uint64_t _incarnation{};
    std::uint64_t _payloadHash{};
  };

  const MessageView& order_view(const ReceiveResult& result, const MessageHeader& header, QueueId queue)
  {
    if (const auto* error = std::get_if<Error>(&result))
    {
      throw BenchmarkFailure{*error};
    }
    const auto* message = std::get_if<MessageView>(&result);
    require(message && message->_header._schema == header._schema && message->_header._format == header._format &&
            message->_header._queue == queue && message->_payload.size() == order_bytes,
            "Recorded Source returned no matching order frame");
    return *message;
  }

  DeliverySample verify_order(const MessageView& message, std::uint64_t sequence, TaskId producer, std::uint64_t delivered)
  {
    const auto& header = message._header;
    require(header._queueSequence == sequence && header._publication._sequence == sequence &&
            header._publication._producer._task == producer, "Recorded delivery changed its Queue or publication identity");
    const auto envelope = ipc::validate_payload(message._payload, sequence);
    require(envelope._scheduledNs <= envelope._logicalStartNs && envelope._logicalStartNs <= delivered,
            "Recorded order timestamps were inconsistent");
    return {sequence, envelope._scheduledNs, envelope._logicalStartNs, delivered, header._publication._producer._incarnation,
            ipc::payload_hash(message._payload)};
  }

  struct Catchup
  {
    std::uint64_t _openStart{};
    std::uint64_t _openEnd{};
    std::uint64_t _replayEnd{};
    std::uint64_t _first{};
    std::uint64_t _records{};
    std::uint64_t _peakRssBytes{};
  };

  Catchup verify_suffix(SourceQueueSet& source, const MessageHeader& header, QueueId queue, TaskId producer,
                        std::uint64_t last, std::uint64_t openStart, std::uint64_t openEnd)
  {
    std::uint64_t first{};
    std::uint64_t sequence{};
    do
    {
      const auto result = source.receive(2s);
      const auto& view = order_view(result, header, queue);
      if (first == 0)
      {
        first = view._header._queueSequence.value_or(0);
        require(first > 1 && first <= last, "Replacement Source started outside the retained history");
        sequence = first;
      }
      verify_order(view, sequence, producer, ipc::monotonic_ns());
    } while (sequence++ < last);
    require(std::holds_alternative<ReceiveTimeout>(source.receive()), "Replacement Source delivered extra old frames");
    return {openStart, openEnd, ipc::monotonic_ns(), first, last - first + 1, peak_rss_bytes()};
  }

  void consume_orders(Session& session, const fs::path& output, std::uint64_t count)
  {
    auto task = value(session.attach_task(order_consumer));
    auto source = value(task.open_source_set(order_source));
    const auto header = frame_header(session, order_schema, order_bytes);
    const auto queue = value(session.registry().find_queue(order_queue));
    const auto producer = value(session.registry().find_task(order_producer));
    std::ofstream deliveries(output / "orders.csv");
    deliveries.exceptions(std::ios::badbit | std::ios::failbit);
    deliveries << "cycle,sequence,scheduled_ns,offered_ns,delivered_ns,producer_incarnation,payload_hash\n";
    std::vector<DeliverySample> samples(count);
    ready(task);
    for (std::uint64_t cycle = 1; cycle <= cycles; ++cycle)
    {
      process::wait_for_parent();
      for (std::uint64_t index = 0; index < count; ++index)
      {
        const auto sequence = (cycle - 1) * count + index + 1;
        const auto result = source.receive(2s);
        const auto delivered = ipc::monotonic_ns();
        samples[index] = verify_order(order_view(result, header, queue), sequence, producer, delivered);
      }
      const auto closed = ipc::monotonic_ns();
      value(source.close());
      for (const auto& sample : samples)
      {
        deliveries << cycle << ',' << sample._sequence << ',' << sample._scheduled << ',' << sample._offered << ','
                   << sample._delivered << ',' << sample._incarnation << ',' << sample._payloadHash << '\n';
      }
      deliveries.flush();
      report('D', closed);
      process::wait_for_parent();
      const auto started = ipc::monotonic_ns();
      source = value(task.open_source_set(order_source));
      const auto opened = ipc::monotonic_ns();
      report('C', verify_suffix(source, header, queue, producer, cycle * count, started, opened));
    }
    value(source.close());
  }

  struct Flood
  {
    std::uint64_t _started{};
    std::uint64_t _sampled{};
    std::uint64_t _rejected{};
    std::uint64_t _peakRssBytes{};
  };

  void produce_telemetry(Session& session)
  {
    auto task = value(session.attach_task(telemetry_producer));
    auto writer = value(task.open_ephemeral_writer(telemetry_queue));
    const auto header = frame_header(session, telemetry_schema, telemetry_bytes);
    std::array<std::byte, telemetry_bytes> payload;
    ready(task);
    process::wait_for_parent();
    for (std::uint64_t sequence = 1; sequence <= telemetry_slots; ++sequence)
    {
      const auto id = value(writer.next_publication_id());
      ipc::fill_payload(payload, sequence, 0, 0);
      require(value(writer.send(id, {header, payload})) == sequence, "Ephemeral producer did not fill in FIFO order");
    }
    const auto blocked = value(writer.next_publication_id());
    ipc::fill_payload(payload, telemetry_slots + 1, 0, 0);
    const auto started = ipc::monotonic_ns();
    std::uint64_t rejected{};
    for (;;)
    {
      const auto result = writer.send(blocked, {header, payload});
      const auto* error = std::get_if<Error>(&result);
      require(error && error->_code == ErrorCode::QueueFull, "Telemetry retry did not preserve the full Queue");
      if (++rejected == 1)
      {
        report('F', started);
      }
      if (rejected % 256 == 0)
      {
        pollfd input{STDIN_FILENO, POLLIN, 0};
        if (::poll(&input, 1, 0) > 0)
        {
          require((input.revents & POLLIN) != 0, "Telemetry controller closed unexpectedly");
          process::wait_for_parent();
          report('S', Flood{started, ipc::monotonic_ns(), rejected, peak_rss_bytes()});
        }
      }
    }
  }

  void verify_telemetry(EphemeralSource& source, TaskId producer, const Ready& ready)
  {
    const auto result = source.receive(2s);
    const auto* message = std::get_if<MessageView>(&result);
    require(message && message->_header._queueSequence == 1 &&
            message->_header._publication._producer._task == producer &&
            message->_header._publication._producer._incarnation == ready._incarnation &&
            message->_payload.size() == telemetry_bytes,
            "Ephemeral Source did not receive sequence one of the expected generation");
    ipc::validate_payload(message->_payload, 1);
    // Keep its borrowed slot occupied. The remaining slots stay unread.
  }

  void write_flood(std::ostream& events, const Ready& ready, std::uint64_t started, process::NativeProcess& telemetry)
  {
    telemetry.proceed();
    const auto flood = read_report<Flood>(telemetry, 'S');
    require(flood._started == started && flood._rejected > 0, "Telemetry flood is missing original rejections");
    events << "{\"event\":\"telemetry_flood\",\"pid\":" << ready._pid << ",\"incarnation\":" << ready._incarnation
           << ",\"started_ns\":" << flood._started << ",\"sampled_ns\":" << flood._sampled
           << ",\"queue_full\":" << flood._rejected << ",\"rss_peak_bytes\":" << flood._peakRssBytes << "}\n";
    events.flush();
  }

  std::string id_text(auto id)
  {
    return std::to_string(static_cast<std::uint16_t>(id));
  }

  void verify_telemetry_files(const fs::path& session, const Link& link)
  {
    const auto queue = "queue-" + id_text(link._queue) + ".transport.ang";
    const auto progress = "source-" + id_text(link._source) + ".progress.ang";
    const auto log = "producer-" + id_text(link._producer) + ".messages.ang";
    require(!fs::exists(session / queue) && !fs::exists(session / progress) && !fs::exists(session / log),
            "Ephemeral Queue created a persistent transport, progress or payload file");
  }

  std::uint64_t allocated_order_blocks(const fs::path& session, TaskId producer)
  {
    const auto base = "producer-" + id_text(producer) + ".messages.ang";
    std::uint64_t bytes{};
    for (const auto& entry : fs::directory_iterator(session))
    {
      const auto name = entry.path().filename().string();
      if (name == base || name.starts_with(base + ".segment-") || name.starts_with(base + ".index-"))
      {
        struct stat status{};
        require(::stat(entry.path().c_str(), &status) == 0 && status.st_blocks >= 0,
                "Cannot read filesystem blocks allocated to the order recording");
        bytes += static_cast<std::uint64_t>(status.st_blocks) * 512;
      }
    }
    return bytes;
  }

  void verify_archive(Session& session, const Link& orders, const Link& telemetry, std::uint64_t first, std::uint64_t last)
  {
    auto archive = value(LogArchive::capture_live(session));
    require(archive.publication_count() == last - first + 1, "Archive contains more than the retained recorded suffix");
    LogFilter orderFilter;
    orderFilter._queue = orders._queue;
    auto cursor = value(archive.publications(orderFilter));
    for (auto sequence = first; sequence <= last; ++sequence)
    {
      const auto record = value(cursor.read_next());
      require(record && record->_message._header._publication._producer._task == orders._producer &&
              record->_message._header._publication._sequence == sequence && record->_destinations.size() == 1 &&
              record->_destinations.front()._queueSequence == sequence,
              "Archive changed a retained recorded publication or Queue sequence");
      ipc::validate_payload(record->_message._payload, sequence);
    }
    require(!value(cursor.read_next()), "Archive cursor returned extra recorded publications");
    LogFilter telemetryFilter;
    telemetryFilter._queue = telemetry._queue;
    const auto result = archive.publications(telemetryFilter);
    const auto* error = std::get_if<Error>(&result);
    require(error && error->_code == ErrorCode::HistoryUnavailable, "Archive reported retained ephemeral history");
  }

  void write_cycle(std::ostream& events, std::uint64_t cycle, std::uint64_t closed, const Maintenance& log,
                   const Catchup& source, std::uint64_t blocks)
  {
    events << "{\"event\":\"cycle\",\"cycle\":" << cycle << ",\"source_close_started_ns\":" << closed
           << ",\"reclaim_started_ns\":" << log._reclaimStart << ",\"reclaim_finished_ns\":" << log._reclaimEnd
           << ",\"source_open_started_ns\":" << source._openStart << ",\"source_open_finished_ns\":" << source._openEnd
           << ",\"catchup_finished_ns\":" << source._replayEnd << ",\"retained_first\":" << log._first
           << ",\"retained_last\":" << log._last << ",\"catchup_records\":" << source._records
           << ",\"allocated_before_bytes\":" << log._beforeBytes << ",\"allocated_after_bytes\":" << log._afterBytes
           << ",\"removed_bytes\":" << log._removedBytes << ",\"filesystem_allocated_after_bytes\":" << blocks
           << ",\"order_producer_rss_peak_bytes\":" << log._peakRssBytes
           << ",\"order_consumer_rss_peak_bytes\":" << source._peakRssBytes << "}\n";
    events.flush();
  }

  void qualify(std::string_view mode, const fs::path& output, const fs::path& binary, std::uint64_t count)
  {
    require(mode == "control" || mode == "pressure", "Use a control or pressure attempt");
    require(count >= 512 && count <= 16384, "Use 512–16,384 orders per cycle");
    require(fs::create_directory(output), "Attempt directory already exists or its parent is missing");
    std::ofstream events(output / "events.jsonl");
    events.exceptions(std::ios::badbit | std::ios::failbit);

    SessionDirectory temporary;
    SessionOptions options;
    options._name = "Composed Milestone 8 qualification";
    options._directory = temporary._path / "session";
    options._maxLogBytes = 1024 * 1024;
    options._limits = CapacityLimits::empty().tasks(5).queues(2).source_sets(2).memberships_per_set(1).message_schemas(2);
    auto created = value(Session::create(options, TaskDescriptor{"Setup"}));
    auto& session = created._session;
    auto registry = created._creator.registry();
    configure_schema(registry, MessageType{1}, order_schema, order_bytes);
    configure_schema(registry, MessageType{2}, telemetry_schema, telemetry_bytes);
    TaskDescriptor recorder{std::string{order_producer}};
    recorder._producerLogDiskLimited = true;
    recorder._producerLogSegmentBytes = extent_bytes;
    const auto orders = configure_link(registry, recorder, order_consumer, order_source, order_queue, order_slots, false);
    const auto telemetry = configure_link(registry, TaskDescriptor{std::string{telemetry_producer}}, telemetry_consumer,
                                          telemetry_source, telemetry_queue, telemetry_slots, true);
    const auto page = ::sysconf(_SC_PAGESIZE);
    require(page > 0, "Cannot read local mapping page size");
    const auto mapping = (telemetry_mapping_bytes + static_cast<std::uint64_t>(page) - 1) /
      static_cast<std::uint64_t>(page) * static_cast<std::uint64_t>(page);
    events << "{\"event\":\"plan\",\"mode\":\"" << mode << "\",\"cycles\":" << cycles
           << ",\"orders_per_cycle\":" << count << ",\"offer_interval_ns\":" << offer_interval_ns
           << ",\"order_payload_bytes\":" << order_bytes << ",\"order_credit\":" << order_slots
           << ",\"order_extent_bytes\":" << extent_bytes << ",\"ephemeral_payload_bytes\":" << telemetry_bytes
           << ",\"ephemeral_slots\":" << telemetry_slots << ",\"ephemeral_memory_bytes_per_generation\":" << mapping
           << ",\"page_bytes\":" << page << ",\"clock_resolution_ns\":" << ipc::clock_resolution_ns() << "}\n";
    events.flush();

    const auto directory = options._directory.string();
    const auto executable = binary.string();
    const auto target = output.string();
    const auto messages = std::to_string(count);
    process::NativeProcess producer({executable, "order-producer", directory, target, messages});
    process::NativeProcess consumer({executable, "order-consumer", directory, target, messages});
    const auto producerReady = read_report<Ready>(producer, 'R');
    const auto consumerReady = read_report<Ready>(consumer, 'R');
    require(producerReady._pid != consumerReady._pid && producerReady._pid != static_cast<std::uint64_t>(::getpid()) &&
            consumerReady._pid != static_cast<std::uint64_t>(::getpid()), "Order endpoints are not independent processes");
    events << "{\"event\":\"order_peers\",\"producer_pid\":" << producerReady._pid
           << ",\"consumer_pid\":" << consumerReady._pid << ",\"producer_incarnation\":" << producerReady._incarnation
           << ",\"consumer_incarnation\":" << consumerReady._incarnation << "}\n";
    events.flush();

    auto telemetryTask = value(session.attach_task(telemetry_consumer));
    std::optional<EphemeralSource> input;
    std::optional<process::NativeProcess> flood;
    Ready telemetryReady{};
    std::uint64_t floodStarted{};
    if (mode == "pressure")
    {
      input.emplace(value(telemetryTask.open_ephemeral_source(telemetry_source)));
      flood.emplace(std::vector<std::string>{executable, "telemetry-producer", directory});
      telemetryReady = read_report<Ready>(*flood, 'R');
      flood->proceed();
      floodStarted = read_report<std::uint64_t>(*flood, 'F');
      verify_telemetry(*input, telemetry._producer, telemetryReady);
      verify_telemetry_files(options._directory, telemetry);
    }

    std::uint64_t retainedFirst{};
    for (std::uint64_t cycle = 1; cycle <= cycles; ++cycle)
    {
      consumer.proceed();
      producer.proceed();
      producer.expect('B');
      if (mode == "pressure" && cycle == 2)
      {
        write_flood(events, telemetryReady, floodStarted, *flood);
        const auto killStarted = ipc::monotonic_ns();
        flood->terminate();
        const auto killed = ipc::monotonic_ns();
        std::this_thread::sleep_for(10ms);
        const auto replacementStarted = ipc::monotonic_ns();
        flood.emplace(std::vector<std::string>{executable, "telemetry-producer", directory});
        const auto replacementReady = read_report<Ready>(*flood, 'R');
        const auto retired = input->receive();
        const auto* error = std::get_if<Error>(&retired);
        require(error && error->_code == ErrorCode::QueueReset &&
                replacementReady._incarnation > telemetryReady._incarnation && replacementReady._pid != telemetryReady._pid,
                "An independently replaced telemetry writer did not reset the stale Source");
        value(input->close());
        input.emplace(value(telemetryTask.open_ephemeral_source(telemetry_source)));
        flood->proceed();
        floodStarted = read_report<std::uint64_t>(*flood, 'F');
        verify_telemetry(*input, telemetry._producer, replacementReady);
        verify_telemetry_files(options._directory, telemetry);
        events << "{\"event\":\"telemetry_replacement\",\"cycle\":" << cycle
               << ",\"kill_started_ns\":" << killStarted << ",\"killed_ns\":" << killed
               << ",\"replacement_started_ns\":" << replacementStarted << ",\"resumed_ns\":" << ipc::monotonic_ns()
               << ",\"old_pid\":" << telemetryReady._pid << ",\"new_pid\":" << replacementReady._pid
               << ",\"old_incarnation\":" << telemetryReady._incarnation << ",\"new_incarnation\":"
               << replacementReady._incarnation << ",\"queue_resets\":1,\"fresh_sequence\":1"
               << ",\"unread_retired_frames\":" << telemetry_slots - 1 << "}\n";
        events.flush();
        telemetryReady = replacementReady;
      }
      producer.expect('D');
      const auto closed = read_report<std::uint64_t>(consumer, 'D');
      producer.proceed();
      const auto log = read_report<Maintenance>(producer, 'M');
      consumer.proceed();
      const auto catchup = read_report<Catchup>(consumer, 'C');
      require(log._first == catchup._first && log._retainedRecords == catchup._records,
              "Replacement Source and writer disagree about the retained history");
      const auto blocks = allocated_order_blocks(options._directory, orders._producer);
      write_cycle(events, cycle, closed, log, catchup, blocks);
      retainedFirst = log._first;
    }

    if (flood)
    {
      write_flood(events, telemetryReady, floodStarted, *flood);
      verify_telemetry_files(options._directory, telemetry);
      flood->terminate();
      value(input->close());
    }
    producer.wait_success();
    consumer.wait_success();
    verify_archive(session, orders, telemetry, retainedFirst, cycles * count);
    events << "{\"event\":\"complete\",\"verified_orders\":" << cycles * count
           << ",\"archive_records\":" << cycles * count - retainedFirst + 1
           << ",\"ephemeral_backing_files\":0,\"ephemeral_archive_records\":0,\"coordinator_rss_peak_bytes\":"
           << peak_rss_bytes() << "}\n";
    events.flush();
    std::cout << mode << " verified " << cycles * count << " fresh orders and retained replay\n";
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc >= 2, "Expected control|pressure <new-attempt-directory> [orders-per-cycle]");
    const std::string_view role = argv[1];
    if (role == "order-producer" || role == "order-consumer")
    {
      require(argc == 5, "Order worker expected Session, output and order count");
      auto session = value(Session::attach(argv[2]));
      const auto count = parse_count(argv[4], "orders per cycle");
      if (role == "order-producer")
      {
        produce_orders(session, argv[3], count);
      }
      else
      {
        consume_orders(session, argv[3], count);
      }
    }
    else if (role == "telemetry-producer")
    {
      require(argc == 3, "Telemetry worker expected a Session directory");
      auto session = value(Session::attach(argv[2]));
      produce_telemetry(session);
    }
    else
    {
      require(argc == 3 || argc == 4, "Expected control|pressure <new-attempt-directory> [orders-per-cycle]");
      const auto count = argc == 4 ? parse_count(argv[3], "orders per cycle") : default_orders;
      qualify(role, fs::absolute(argv[2]), fs::canonical(argv[0]), count);
    }
    return 0;
  }
  catch (const BenchmarkFailure& failure)
  {
    std::cerr << "Composed qualification (" << (argc >= 2 ? argv[1] : "launch") << ") "
              << failure._error._path << ": " << failure._error._message << '\n';
  }
  catch (const std::exception& error)
  {
    std::cerr << "Composed qualification (" << (argc >= 2 ? argv[1] : "launch") << "): " << error.what() << '\n';
  }
  return 1;
}
