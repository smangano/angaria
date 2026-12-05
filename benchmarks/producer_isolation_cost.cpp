// Step 8.1 uses one Session with two independent public producer Tasks and
// Sources. Child processes send application data only through their Queues.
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
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <variant>
#include <vector>

#include <unistd.h>

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  using namespace std::chrono_literals;
  namespace ipc = angaria::benchmarks::ipc;
  namespace process = angaria::test_support;
  namespace wire = angaria::detail::recorded;

  constexpr SchemaId order_schema{MessageType{1}, 1};
  constexpr SchemaId telemetry_schema{MessageType{2}, 1};
  constexpr std::size_t order_width = 64;
  constexpr std::uint64_t order_credits = 64;
  constexpr std::uint64_t warmup_count = 256;
  constexpr std::uint64_t saturation_count = 4096;
  constexpr std::uint64_t repeated_rejections = 256;
  constexpr std::array<std::string_view, 4> roles{"order-producer", "order-consumer", "telemetry-producer",
                                                "telemetry-consumer"};

  struct Workload
  {
    std::string_view _profile;
    bool _pressure;
    std::uint64_t _messages;

    bool stalled() const noexcept { return _profile == "stall-replace"; }
    std::size_t telemetry_width() const noexcept { return _profile == "bytes" ? 1024 : 64; }
    std::uint64_t phases() const noexcept { return stalled() ? 3 : 2; }
  };

  Workload parse_workload(char** arguments)
  {
    const std::string_view profile = arguments[0];
    const std::string_view mode = arguments[1];
    const auto messages = parse_count(arguments[2], "orders per phase");
    require((profile == "records" || profile == "bytes" || profile == "stall-replace") &&
                (mode == "control" || mode == "pressure") && messages > 0 && messages <= 16384,
            "Use records, bytes or stall-replace, control or pressure, and 1–16384 orders per phase");
    return {profile, mode == "pressure", messages};
  }

  std::uint64_t record_bytes(std::size_t payload)
  {
    const auto bytes = detail::checked_align(wire::publication_fixed_bytes + wire::destination_bytes + payload,
                                            wire::publication_alignment);
    require(bytes.has_value(), "Producer record geometry overflow");
    return *bytes;
  }

  struct Link
  {
    TaskId _producer;
    TaskId _consumer;
    SourceQueueSetId _source;
    QueueId _queue;
  };

  Link configure_link(Registry& registry, std::string_view name, std::uint64_t credits,
                      std::uint64_t reservation, std::uint64_t records)
  {
    const auto label = std::string{name};
    TaskDescriptor producer{label + "Producer"};
    producer._producerLogBytes = reservation;
    producer._producerLogPublications = records;
    const auto producerId = value(registry.register_task(producer));
    const auto consumerId = value(registry.register_task(TaskDescriptor{label + "Consumer"}));
    SourceQueueSetDescriptor source;
    source._name = label + "Source";
    source._owner = consumerId;
    source._acknowledgment = AcknowledgmentMode::Required;
    source._selection = SelectionPolicy::RoundRobin;
    source._wait = WaitPolicy::Spin;
    const auto sourceId = value(registry.register_source_set(source));
    QueueDescriptor queue;
    queue._name = label;
    queue._producer = producerId;
    queue._sourceSet = sourceId;
    queue._ringCapacity = credits;
    const auto queueId = value(registry.register_queue(queue));
    value(registry.activate_source_set(sourceId));
    value(registry.activate_queue(queueId));
    return {producerId, consumerId, sourceId, queueId};
  }

  void register_schema(Registry& registry, SchemaId id, FieldId word, std::size_t width,
                       std::string_view name)
  {
    MessageDescriptor schema;
    schema._name = name;
    schema._schema = id;
    schema._fields.assign(width / sizeof(std::uint64_t), word);
    value(registry.register_message(schema));
  }

  template<typename T>
  void report(char event, const T& state)
  {
    static_assert(std::is_trivially_copyable_v<T>);
    process::report(event);
    process::report(&state, sizeof(state));
  }

  struct RoleIdentity
  {
    TaskClaim _claim;
    std::uint64_t _pid;
    std::uint64_t _time;
  };

  void ready(const Task& task)
  {
    report('R', RoleIdentity{task.claim(), static_cast<std::uint64_t>(::getpid()), ipc::monotonic_ns()});
  }

  void capacity_json(const ProducerCapacity& capacity)
  {
    std::cout << "{\"used_bytes\":" << capacity._usedBytes << ",\"reserved_bytes\":" << capacity._reservedBytes
              << ",\"remaining_bytes\":" << capacity._remainingBytes << ",\"used_records\":" << capacity._usedRecords
              << ",\"reserved_records\":" << capacity._reservedRecords << ",\"remaining_records\":"
              << capacity._remainingRecords << '}';
  }

  struct Sender
  {
    Task& _task;
    QueueWriter _writer;
    SchemaId _schema;
    std::span<std::byte> _payload;

    ErrorCode send(std::uint64_t sequence, std::uint64_t offered, bool waitForCredit)
    {
      ipc::fill_payload(_payload, sequence, 0, offered);
      MessageHeader header;
      header._schema = _schema;
      header._payloadBytes = _payload.size();
      const auto publication = value(_task.next_publication_id());
      const auto deadline = ipc::deadline_ns(offered, 2000);
      std::array<DestinationOutcome, 1> destinations;
      for (;;)
      {
        const auto result = _writer.send(publication, MessageView{header, _payload}, destinations);
        if (result._error == ErrorCode::LogFull)
        {
          return result._error;
        }
        if (result._error == ErrorCode::QueueFull ||
            (result._error == ErrorCode::None && result._status == PublicationStatus::Rejected &&
             result._destinations.size() == 1 && result._destinations.front()._reason == ErrorCode::QueueFull))
        {
          if (!waitForCredit)
          {
            return ErrorCode::QueueFull;
          }
          ipc::check_deadline(deadline);
          std::this_thread::yield();
          continue;
        }
        check_report(result, publication, _writer.id());
        require(result._destinations.front()._queueSequence == sequence && publication._sequence == sequence,
                "Accepted publication or Queue sequence differs");
        return ErrorCode::None;
      }
    }

    void expect(std::uint64_t sequence, ErrorCode expected, bool waitForCredit = true)
    {
      require(send(sequence, ipc::monotonic_ns(), waitForCredit) == expected, "Unexpected telemetry send outcome");
    }
  };

  struct Received
  {
    PublicationId _publication;
    DeliveryToken _token;
    std::uint64_t _offered;
    std::uint64_t _delivered;
    std::uint64_t _hash;
  };

  Received receive(SourceQueueSet& source, SchemaId schema, std::size_t width, std::uint64_t sequence)
  {
    const auto result = source.receive(2s);
    const auto delivered = ipc::monotonic_ns();
    const auto* item = std::get_if<Delivery>(&result);
    require(item && item->_message._header._schema == schema && item->_message._payload.size() == width &&
                item->_token._sequence == sequence && item->_message._header._publication._sequence == sequence,
            "Unexpected Required delivery identity or payload length");
    const auto envelope = ipc::validate_payload(item->_message._payload, sequence);
    require(envelope._scheduledNs == 0 && envelope._logicalStartNs <= delivered, "Invalid delivered order timestamp");
    return {item->_message._header._publication, item->_token, envelope._logicalStartNs, delivered,
            ipc::payload_hash(item->_message._payload)};
  }

  struct Span
  {
    std::uint64_t _begin;
    std::uint64_t _end;
  };

  std::filesystem::path sender_samples(const std::filesystem::path& receiver)
  {
    return receiver.parent_path() / (receiver.stem().string() + "-sends.csv");
  }

  template<typename Row>
  void write_rows(std::ostream& trace, std::span<const Row> rows)
  {
    for (const auto& row : rows)
    {
      bool first = true;
      for (const auto field : row)
      {
        if (!first)
        {
          trace << ',';
        }
        first = false;
        trace << field;
      }
      trace << '\n';
    }
    trace.flush();
    require(static_cast<bool>(trace), "Could not preserve order observations");
  }

  void order_producer(Workload work, Task& task, const std::filesystem::path& path)
  {
    std::array<std::byte, order_width> payload{};
    Sender sender{task, value(task.open_writer("Orders")), order_schema, payload};
    std::ofstream trace(sender_samples(path));
    require(static_cast<bool>(trace), "Could not open sender samples");
    using Row = std::array<std::uint64_t, 6>;
    std::vector<Row> rows(work._messages);
    trace << "phase,queue_sequence,publication_sequence,offered_ns,accepted_ns,payload_hash\n";
    ready(task);
    report('C', value(task.producer_capacity()));
    std::uint64_t sequence = 0;
    for (std::uint64_t phase = 0; phase <= work.phases(); ++phase)
    {
      process::wait_for_parent();
      const auto begin = ipc::monotonic_ns();
      const auto count = phase == 0 ? warmup_count : work._messages;
      for (std::uint64_t index = 0; index < count; ++index)
      {
        ++sequence;
        const auto offered = ipc::monotonic_ns();
        require(sender.send(sequence, offered, true) == ErrorCode::None, "Order publication failed");
        const auto accepted = ipc::monotonic_ns();
        if (phase != 0)
        {
          rows[index] = {phase, sequence, sequence, offered, accepted, ipc::payload_hash(payload)};
        }
      }
      report('D', Span{begin, ipc::monotonic_ns()});
      process::wait_for_parent();
      if (phase != 0)
      {
        write_rows<Row>(trace, rows);
      }
      process::report('F');
    }
    report('C', value(task.producer_capacity()));
  }

  void order_consumer(Workload work, Task& task, const std::filesystem::path& path)
  {
    auto source = value(task.open_source_set("OrdersSource"));
    std::ofstream trace(path);
    require(static_cast<bool>(trace), "Could not open receiver samples");
    using Row = std::array<std::uint64_t, 10>;
    std::vector<Row> rows(work._messages);
    trace << "phase,queue_sequence,publication_sequence,producer_task,producer_incarnation,consumer_incarnation,"
             "offered_ns,delivery_ns,ack_ns,payload_hash\n";
    ready(task);
    std::uint64_t sequence = 0;
    for (std::uint64_t phase = 0; phase <= work.phases(); ++phase)
    {
      process::wait_for_parent();
      const auto begin = ipc::monotonic_ns();
      const auto count = phase == 0 ? warmup_count : work._messages;
      for (std::uint64_t index = 0; index < count; ++index)
      {
        ++sequence;
        const auto message = receive(source, order_schema, order_width, sequence);
        value(source.acknowledge(message._token));
        const auto acknowledged = ipc::monotonic_ns();
        if (phase != 0)
        {
          rows[index] = {phase, sequence, message._publication._sequence,
                         static_cast<std::uint16_t>(message._publication._producer._task),
                         message._publication._producer._incarnation, message._token._consumer._incarnation,
                         message._offered, message._delivered, acknowledged, message._hash};
        }
      }
      report('D', Span{begin, ipc::monotonic_ns()});
      process::wait_for_parent();
      if (phase != 0)
      {
        write_rows<Row>(trace, rows);
      }
      process::report('F');
    }
  }

  struct Saturation
  {
    Span _burst;
    ProducerCapacity _early;
    ProducerCapacity _full;
  };

  struct Pressure
  {
    Span _span;
    ProducerCapacity _capacity;
  };

  void telemetry_producer(Workload work, Task& task)
  {
    std::vector<std::byte> payload(work.telemetry_width());
    Sender sender{task, value(task.open_writer("Telemetry")), telemetry_schema, payload};
    ready(task);
    report('C', value(task.producer_capacity()));
    process::wait_for_parent();
    if (work._pressure && work.stalled())
    {
      sender.expect(1, ErrorCode::None);
      process::report('S');
      process::wait_for_parent();
      sender.expect(2, ErrorCode::None);
      const auto begin = ipc::monotonic_ns();
      sender.expect(3, ErrorCode::QueueFull, false);
      report('Q', Pressure{{begin, ipc::monotonic_ns()}, value(task.producer_capacity())});
      process::wait_for_parent();
    }
    else if (work._pressure)
    {
      const auto begin = ipc::monotonic_ns();
      for (std::uint64_t sequence = 1; sequence <= saturation_count / 2; ++sequence)
      {
        sender.expect(sequence, ErrorCode::None);
      }
      const auto early = value(task.producer_capacity());
      for (auto sequence = saturation_count / 2 + 1; sequence <= saturation_count; ++sequence)
      {
        sender.expect(sequence, ErrorCode::None);
      }
      sender.expect(saturation_count + 1, ErrorCode::LogFull);
      report('L', Saturation{{begin, ipc::monotonic_ns()}, early, value(task.producer_capacity())});
      process::wait_for_parent();
      const auto exhausted = ipc::monotonic_ns();
      for (std::uint64_t i = 0; i < repeated_rejections; ++i)
      {
        sender.expect(saturation_count + 2 + i, ErrorCode::LogFull);
      }
      report('L', Pressure{{exhausted, ipc::monotonic_ns()}, value(task.producer_capacity())});
      process::wait_for_parent();
    }
    report('C', value(task.producer_capacity()));
  }

  struct Held
  {
    PublicationId _publication;
    DeliveryToken _token;
    std::uint64_t _time;
  };

  struct Drained
  {
    Span _span;
    std::uint64_t _acknowledged;
    PublicationId _publication;
  };

  void telemetry_consumer(Workload work, Task& task, bool replacement)
  {
    if (replacement)
    {
      // Attachment yields a fresh process claim. The Source opens during
      // the independent timed order phase below, after the parent releases it.
      ready(task);
      process::wait_for_parent();
      const auto begin = ipc::monotonic_ns();
      auto source = value(task.open_source_set("TelemetrySource"));
      const auto first = receive(source, telemetry_schema, work.telemetry_width(), 1);
      report('I', Held{first._publication, first._token, first._delivered});
      value(source.acknowledge(first._token));
      const auto second = receive(source, telemetry_schema, work.telemetry_width(), 2);
      value(source.acknowledge(second._token));
      report('A', Drained{{begin, ipc::monotonic_ns()}, 2, second._publication});
      return;
    }

    auto source = value(task.open_source_set("TelemetrySource"));
    ready(task);
    process::wait_for_parent();
    if (!work._pressure)
    {
      return;
    }
    if (work.stalled())
    {
      const auto first = receive(source, telemetry_schema, work.telemetry_width(), 1);
      report('H', Held{first._publication, first._token, first._delivered});
      // Hold the original Required receipt across QueueFull and order progress.
      process::wait_for_parent();
      throw std::runtime_error("Stalled telemetry consumer should be terminated at the held receipt");
    }
    const auto begin = ipc::monotonic_ns();
    PublicationId last;
    for (std::uint64_t sequence = 1; sequence <= saturation_count; ++sequence)
    {
      const auto message = receive(source, telemetry_schema, work.telemetry_width(), sequence);
      value(source.acknowledge(message._token));
      last = message._publication;
    }
    report('A', Drained{{begin, ipc::monotonic_ns()}, saturation_count, last});
    process::wait_for_parent();
  }

  RoleIdentity collect_identity(process::NativeProcess& peer, std::string_view role, SessionId session, TaskId task)
  {
    peer.expect('R');
    const auto who = peer.receive<RoleIdentity>();
    require(who._claim._session == session && who._claim._task == task && who._claim._incarnation != 0 &&
                who._pid != static_cast<std::uint64_t>(::getpid()), "Worker did not open its registered Task independently");
    std::cout << "{\"event\":\"ROLE\",\"role\":" << ipc::json_string(role) << ",\"task\":"
              << static_cast<std::uint16_t>(who._claim._task) << ",\"incarnation\":" << who._claim._incarnation
              << ",\"pid\":" << who._pid << ",\"timestamp_ns\":" << who._time << "}" << std::endl;
    return who;
  }

  void finish_order_phase(process::NativeProcess& producer, process::NativeProcess& consumer,
                          std::string_view label, std::uint64_t dispatch)
  {
    producer.expect('D');
    const auto sent = producer.receive<Span>();
    consumer.expect('D');
    const auto received = consumer.receive<Span>();
    const auto collected = ipc::monotonic_ns();
    std::cout << "{\"event\":\"ORDER_PHASE\",\"phase\":" << ipc::json_string(label)
              << ",\"dispatched_ns\":" << dispatch << ",\"send_begin_ns\":" << sent._begin
              << ",\"send_end_ns\":" << sent._end << ",\"receive_begin_ns\":" << received._begin
              << ",\"receive_end_ns\":" << received._end << ",\"collected_ns\":" << collected << "}" << std::endl;
    // Keep disk writes and sidecar formatting outside the measured interval.
    producer.proceed();
    consumer.proceed();
    producer.expect('F');
    consumer.expect('F');
  }

  void capacity_event(std::string_view role, std::string_view checkpoint, const ProducerCapacity& capacity)
  {
    std::cout << "{\"event\":\"CAPACITY\",\"role\":" << ipc::json_string(role)
              << ",\"checkpoint\":" << ipc::json_string(checkpoint) << ",\"capacity\":";
    capacity_json(capacity);
    std::cout << "}" << std::endl;
  }

  void held_event(std::string_view event, const Held& item)
  {
    std::cout << "{\"event\":" << ipc::json_string(event) << ",\"sequence\":" << item._token._sequence
              << ",\"publication_sequence\":" << item._publication._sequence << ",\"producer_task\":"
              << static_cast<std::uint16_t>(item._publication._producer._task)
              << ",\"producer_incarnation\":" << item._publication._producer._incarnation
              << ",\"consumer_incarnation\":" << item._token._consumer._incarnation
              << ",\"issuance\":" << item._token._issuance << ",\"timestamp_ns\":" << item._time << "}" << std::endl;
  }

  void drained_event(const Drained& progress)
  {
    std::cout << "{\"event\":\"TELEMETRY_DRAINED\",\"begin_ns\":" << progress._span._begin
              << ",\"end_ns\":" << progress._span._end << ",\"confirmed_ack\":" << progress._acknowledged
              << ",\"last_publication_sequence\":" << progress._publication._sequence << ",\"producer_task\":"
              << static_cast<std::uint16_t>(progress._publication._producer._task)
              << ",\"producer_incarnation\":" << progress._publication._producer._incarnation << "}" << std::endl;
  }

  struct Orders
  {
    process::NativeProcess& _producer;
    process::NativeProcess& _consumer;

    std::uint64_t start()
    {
      const auto dispatch = ipc::monotonic_ns();
      _consumer.proceed();
      _producer.proceed();
      return dispatch;
    }

    void finish(std::string_view phase, std::uint64_t dispatch)
    {
      finish_order_phase(_producer, _consumer, phase, dispatch);
    }

    void run(std::string_view phase)
    {
      finish(phase, start());
    }
  };

  void exercise_saturation(Orders& orders, process::NativeProcess& sender, process::NativeProcess& receiver)
  {
    // Start the live telemetry burst before releasing the independent order
    // workers. Thereafter the exhausted producer cannot gain space by draining.
    receiver.proceed();
    sender.proceed();
    const auto dispatch = orders.start();
    sender.expect('L');
    const auto saturation = sender.receive<Saturation>();
    receiver.expect('A');
    const auto drained = receiver.receive<Drained>();
    std::cout << "{\"event\":\"BURST\",\"begin_ns\":" << saturation._burst._begin << ",\"log_full_ns\":"
              << saturation._burst._end << ",\"accepted\":" << saturation_count << ",\"rejected\":1"
              << ",\"early\":";
    capacity_json(saturation._early);
    std::cout << ",\"full\":";
    capacity_json(saturation._full);
    std::cout << "}" << std::endl;
    drained_event(drained);
    orders.finish("burst", dispatch);
    const auto exhausted = orders.start();
    sender.proceed();
    sender.expect('L');
    const auto repeat = sender.receive<Pressure>();
    std::cout << "{\"event\":\"EXHAUSTED\",\"begin_ns\":" << repeat._span._begin << ",\"end_ns\":"
              << repeat._span._end << ",\"log_full_rejections\":" << repeated_rejections << ",\"capacity\":";
    capacity_json(repeat._capacity);
    std::cout << "}" << std::endl;
    orders.finish("exhausted", exhausted);
  }

  template<typename Spawn>
  void exercise_replacement(Orders& orders, process::NativeProcess& sender, process::NativeProcess& receiver,
                            RoleIdentity original, Spawn&& spawn, SessionId session, TaskId consumer)
  {
    sender.proceed();
    sender.expect('S');
    receiver.proceed();
    receiver.expect('H');
    const auto held = receiver.receive<Held>();
    held_event("HELD", held);
    sender.proceed();
    sender.expect('Q');
    const auto full = sender.receive<Pressure>();
    std::cout << "{\"event\":\"QUEUE_FULL\",\"begin_ns\":" << full._span._begin << ",\"end_ns\":"
              << full._span._end << ",\"accepted\":2,\"rejected\":1,\"capacity\":";
    capacity_json(full._capacity);
    std::cout << "}" << std::endl;
    orders.run("stalled");

    const auto killing = ipc::monotonic_ns();
    receiver.terminate();
    const auto reaped = ipc::monotonic_ns();
    std::cout << "{\"event\":\"TERMINATED\",\"begin_ns\":" << killing << ",\"reaped_ns\":"
              << reaped << ",\"pid\":" << original._pid << ",\"signal\":\"SIGKILL\"}" << std::endl;
    // This phase completes before a replacement even exists.
    orders.run("absent");

    auto replacement = spawn("telemetry-replacement");
    const auto current = collect_identity(replacement, "telemetry-replacement", session, consumer);
    require(current._pid != original._pid && current._claim._incarnation > original._claim._incarnation,
            "Expected a fresh process and advanced consumer claim");
    const auto dispatch = orders.start();
    replacement.proceed();
    replacement.expect('I');
    const auto reissued = replacement.template receive<Held>();
    require(reissued._publication == held._publication && reissued._token._sequence == held._token._sequence &&
                reissued._token._consumer == current._claim, "Replacement did not reissue the same retained message");
    held_event("REISSUED", reissued);
    replacement.expect('A');
    drained_event(replacement.template receive<Drained>());
    orders.finish("replacement", dispatch);
    replacement.wait_success();
  }

  void run(const std::filesystem::path& executable, Workload work, const std::filesystem::path& directory,
           const std::filesystem::path& samples)
  {
    require(!std::filesystem::exists(samples) && !std::filesystem::exists(sender_samples(samples)),
            "Raw order sample paths must be new");
    SessionOptions options;
    options._name = "Producer isolation benchmark";
    options._directory = directory;
    options._maxLogBytes = 1'048'576;
    options._limits = CapacityLimits::empty().tasks(5).queues(2).source_sets(2).memberships_per_set(1).fields(1)
        .message_schemas(2).string_pool_bytes(0);
    auto created = value(Session::create(options, TaskDescriptor{"Setup"}));
    auto registry = created._creator.registry();
    FieldDescriptor word;
    word._id = FieldId{0xee000001};
    word._name = "Benchmark word";
    word._base = EFieldBase::BASE_UINT64;
    word._size = 8;
    const auto field = value(registry.register_field(word));
    register_schema(registry, order_schema, field, order_width, "Order");
    register_schema(registry, telemetry_schema, field, work.telemetry_width(), "Telemetry");
    const auto ordersCount = warmup_count + work.phases() * work._messages + order_credits;
    const auto order = configure_link(registry, "Orders", order_credits,
                                      wire::producer_header_bytes + ordersCount * record_bytes(order_width), ordersCount);
    const auto telemetryRecords = work._profile == "bytes" ? 2 * saturation_count : saturation_count;
    // Byte pressure fits the same accepted population as record pressure, then
    // leaves one alignment unit, too little for another telemetry record.
    const auto telemetryArea = work._profile == "bytes"
        ? saturation_count * record_bytes(work.telemetry_width()) + wire::publication_alignment
        : 2 * saturation_count * record_bytes(work.telemetry_width());
    const auto telemetry = configure_link(registry, "Telemetry", work.stalled() ? 1 : 64,
                                          wire::producer_header_bytes + telemetryArea, telemetryRecords);
    const auto session = created._session.identity();
    std::cout << "{\"event\":\"SETUP\",\"framework\":" << ipc::json_string(detail::framework_version)
              << ",\"profile\":" << ipc::json_string(work._profile) << ",\"mode\":"
              << ipc::json_string(work._pressure ? "pressure" : "control") << ",\"orders_per_phase\":"
              << work._messages << ",\"warmup\":" << warmup_count << ",\"session_high\":" << session._high
              << ",\"session_low\":" << session._low << ",\"telemetry_payload_bytes\":" << work.telemetry_width()
              << ",\"order_queue\":" << static_cast<std::uint16_t>(order._queue) << ",\"telemetry_queue\":"
              << static_cast<std::uint16_t>(telemetry._queue) << ",\"order_source\":"
              << static_cast<std::uint16_t>(order._source) << ",\"telemetry_source\":"
              << static_cast<std::uint16_t>(telemetry._source) << ",\"clock_resolution_ns\":"
              << ipc::clock_resolution_ns() << "}" << std::endl;
    const auto spawn = [&](std::string_view role)
    {
      return process::NativeProcess{{executable.string(), "worker", std::string{work._profile},
          work._pressure ? "pressure" : "control", std::to_string(work._messages), directory.string(),
          samples.string(), std::string{role}}};
    };
    auto orderSender = spawn(roles[0]);
    auto orderReceiver = spawn(roles[1]);
    auto telemetrySender = spawn(roles[2]);
    auto telemetryReceiver = spawn(roles[3]);
    collect_identity(orderSender, roles[0], session, order._producer);
    orderSender.expect('C');
    capacity_event(roles[0], "initial", orderSender.receive<ProducerCapacity>());
    collect_identity(orderReceiver, roles[1], session, order._consumer);
    collect_identity(telemetrySender, roles[2], session, telemetry._producer);
    telemetrySender.expect('C');
    capacity_event(roles[2], "initial", telemetrySender.receive<ProducerCapacity>());
    const auto original = collect_identity(telemetryReceiver, roles[3], session, telemetry._consumer);

    Orders peer{orderSender, orderReceiver};
    peer.run("warmup");
    if (work._pressure && work.stalled())
    {
      exercise_replacement(peer, telemetrySender, telemetryReceiver, original, spawn, session, telemetry._consumer);
    }
    else if (work._pressure)
    {
      exercise_saturation(peer, telemetrySender, telemetryReceiver);
    }
    else if (work.stalled())
    {
      peer.run("stalled");
      peer.run("absent");
      peer.run("replacement");
    }
    else
    {
      peer.run("burst");
      peer.run("exhausted");
    }
    telemetrySender.proceed();
    telemetrySender.expect('C');
    capacity_event(roles[2], "final", telemetrySender.receive<ProducerCapacity>());
    telemetrySender.wait_success();
    if (!work._pressure || !work.stalled())
    {
      telemetryReceiver.proceed();
      telemetryReceiver.wait_success();
    }
    orderSender.expect('C');
    capacity_event(roles[0], "final", orderSender.receive<ProducerCapacity>());
    orderSender.wait_success();
    orderReceiver.wait_success();
    std::cout << "{\"event\":\"FINISHED\"}" << std::endl;
  }

  void worker(Workload work, const std::filesystem::path& directory, const std::filesystem::path& samples,
              std::string_view role)
  {
    auto session = value(Session::attach(directory));
    if (role == roles[0])
    {
      auto task = value(session.attach_task("OrdersProducer"));
      order_producer(work, task, samples);
    }
    else if (role == roles[1])
    {
      auto task = value(session.attach_task("OrdersConsumer"));
      order_consumer(work, task, samples);
    }
    else if (role == roles[2])
    {
      auto task = value(session.attach_task("TelemetryProducer"));
      telemetry_producer(work, task);
    }
    else
    {
      require(role == roles[3] || role == "telemetry-replacement", "Unknown benchmark role");
      auto task = value(session.attach_task("TelemetryConsumer"));
      telemetry_consumer(work, task, role == "telemetry-replacement");
    }
  }
}

int main(int argc, char** argv)
{
  try
  {
    if (argc == 8 && std::string_view{argv[1]} == "worker")
    {
      worker(parse_workload(argv + 2), argv[5], argv[6], argv[7]);
      return 0;
    }
    require(argc == 6, "Usage: angaria_producer_isolation_cost PROFILE MODE ORDERS_PER_PHASE SESSION_DIRECTORY SAMPLES_CSV");
    run(std::filesystem::absolute(argv[0]), parse_workload(argv + 1), argv[4], argv[5]);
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
