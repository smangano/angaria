// Two real exec peers compare recorded delivery with its configured freshness
// window. Control pipes carry barriers only; every data byte uses Angaria or
// classic nanomsg IPC. The collector verifies messages AND explicit gap ranges.
#include "ipc_comparison_support.h"
#include "bounded_payload_schedule.h"
#include "build_version.h"
#include "producer_log_format.h"
#include "text_payload_fixture.h"

#include <nanomsg/nn.h>
#include <nanomsg/pipeline.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

#include <unistd.h>

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  namespace ipc = angaria::benchmarks::ipc;
  constexpr std::uint64_t packet_magic = 0x414e47414c4f5331ULL;
  constexpr std::size_t packet_header_bytes = 40;
  constexpr std::size_t body_pattern_period = 256;
  constexpr std::size_t row_words = 12;
  // Kind0 delivered: input, first=last sequence, logical start, receive end,
  // ACK end, publication sequence/incarnation, payload hash, ordinal, empty.
  // Text fixtures leave delivered logical start zero. The verifier joins the
  // producer's timestamp by sequence because the encoded bytes are prepared.
  // Kind1 gap: input, first, last, 0, receive end, 0,0,0,0,ordinal,empty.
  // Kind2 accepted: input, first=last sequence, logical start, send end, 0,
  // publication sequence/incarnation, payload hash, backpressure count,0.
  // Precomputed work uses a checked body hash. Legacy work hashes the whole packet.
  using Row = std::array<std::uint64_t, row_words>;

  struct Options
  {
    std::string _role;
    std::string _profile;
    // Preserve the historical single-pipe control unless a study explicitly
    // requests one real IPC connection for each logical input.
    std::string _nanomsgTopology{"multiplexed"};
    std::filesystem::path _directory;
    std::filesystem::path _output;
    std::uint64_t _inputs{1};
    std::uint64_t _messages{4096};
    std::uint64_t _warmup{256};
    std::uint64_t _payloadBytes{64};
    std::string _payloadSchedule;
    TextPayloadFixture _textFixture{TextPayloadFixture::None};
    PayloadFormat _boundedFormat{PayloadFormat::OpaqueBytes};
    std::uint64_t _ringSlots{64};
    std::uint64_t _consumerDelayMs{};
    std::uint64_t _budgetMs{60000};
    std::uint64_t _intervalNs{};
    bool _precomputedPayload{};
    bool _spinStart{};
  };

  bool nanomsg_profile(const Options& options)
  {
    return options._profile == "nanomsg";
  }

  bool acknowledged(const Options& options)
  {
    return options._profile.ends_with("-required");
  }

  Options parse_options(int argc, char** argv)
  {
    Options options;
    require(argc > 1 && argc % 2 == 1, "Use named option/value pairs");
    for (int index = 1; index < argc; index += 2)
    {
      const std::string_view name{argv[index]};
      const std::string_view argument{argv[index + 1]};
      if (name == "--role")
      {
        options._role = argument;
      }
      else if (name == "--profile")
      {
        options._profile = argument;
      }
      else if (name == "--directory")
      {
        options._directory = argument;
      }
      else if (name == "--nanomsg-topology")
      {
        options._nanomsgTopology = argument;
      }
      else if (name == "--output")
      {
        options._output = argument;
      }
      else if (name == "--inputs")
      {
        options._inputs = parse_count(argument, name);
      }
      else if (name == "--messages")
      {
        options._messages = parse_count(argument, name);
      }
      else if (name == "--warmup")
      {
        options._warmup = parse_count(argument, name);
      }
      else if (name == "--payload-bytes")
      {
        options._payloadBytes = parse_count(argument, name);
      }
      else if (name == "--payload-schedule")
      {
        options._payloadSchedule = argument;
      }
      else if (name == "--payload-fixture")
      {
        require(argument == "fix" || argument == "json", "Use fix or json for a text fixture");
        options._textFixture = argument == "fix" ? TextPayloadFixture::Fix : TextPayloadFixture::Json;
      }
      else if (name == "--bounded-format")
      {
        require(argument == "fix_tag_value" || argument == "sbe", "Use fix_tag_value or sbe for a labeled lane");
        options._boundedFormat = argument == "fix_tag_value" ? PayloadFormat::FixTagValue : PayloadFormat::Sbe;
      }
      else if (name == "--ring-slots")
      {
        options._ringSlots = parse_count(argument, name);
      }
      else if (name == "--consumer-delay-ms")
      {
        options._consumerDelayMs = parse_count(argument, name);
      }
      else if (name == "--budget-ms")
      {
        options._budgetMs = parse_count(argument, name);
      }
      else if (name == "--interval-ns")
      {
        options._intervalNs = parse_count(argument, name);
      }
      else if (name == "--payload-work")
      {
        require(argument == "legacy" || argument == "precomputed", "Invalid payload work mode");
        options._precomputedPayload = argument == "precomputed";
      }
      else if (name == "--start-wait")
      {
        require(argument == "sleep" || argument == "spin", "Invalid benchmark start wait");
        options._spinStart = argument == "spin";
      }
      else
      {
        require(false, "Unknown loss comparison option");
      }
    }
    require(options._role == "setup" || options._role == "producer" || options._role == "consumer", "Invalid role");
    require(options._profile == "recover-none" || options._profile == "recover-required" ||
        options._profile == "loss-none" || options._profile == "loss-required" || options._profile == "nanomsg",
        "Invalid profile");
    require(!options._directory.empty() && (options._role == "setup" || !options._output.empty()), "Missing path");
    require(options._nanomsgTopology == "multiplexed" || options._nanomsgTopology == "separate",
        "Invalid nanomsg topology");
    require(options._inputs >= 1 && options._inputs <= 8 && options._messages >= 1 && options._messages <= 1048576 &&
        options._warmup <= 8192 && options._payloadBytes >= 64 && options._payloadBytes <= 4096 &&
        options._payloadBytes % 8 == 0 && options._ringSlots >= 1 && options._ringSlots <= 65536 &&
        options._consumerDelayMs <= 1000 && options._budgetMs >= 1 && options._budgetMs <= 120000,
        "Invalid finite loss comparison bounds");
    require(options._payloadSchedule.empty() || options._payloadSchedule == "constant" ||
        (options._payloadSchedule == "mixed" && options._payloadBytes == bounded_payload_lengths.back()),
        "Use constant or mixed bounded payloads, with a 1024-byte cap for mixed");
    require(options._payloadSchedule.empty() || (options._inputs == 1 &&
        (nanomsg_profile(options) || options._profile.starts_with("recover-"))),
        "Bounded payload cases use one recoverable or nanomsg input");
    require(options._boundedFormat == PayloadFormat::OpaqueBytes ||
        (!options._payloadSchedule.empty() && !nanomsg_profile(options)),
        "A labeled bounded format requires an Angaria bounded-byte case");
    const auto budgetNs = options._budgetMs * ipc::nanoseconds_per_millisecond;
    require(options._intervalNs == 0 || (options._intervalNs <= budgetNs &&
        options._messages * options._inputs - 1 <= (budgetNs - 1) / options._intervalNs),
        "Measured offer schedule exceeds the benchmark deadline");
    if (options._textFixture != TextPayloadFixture::None)
    {
      constexpr std::uint64_t maxFixtureBytes = 64 * 1024 * 1024;
      const auto expectedFormat = options._textFixture == TextPayloadFixture::Fix && !nanomsg_profile(options) ?
          PayloadFormat::FixTagValue : PayloadFormat::OpaqueBytes;
      require(options._payloadSchedule == "constant" && text_fixture_size(options._payloadBytes) &&
          options._boundedFormat == expectedFormat && !options._precomputedPayload && options._intervalNs == 0 &&
          (options._messages + options._warmup) * options._payloadBytes <= maxFixtureBytes,
          "Text fixtures require a matching bounded format, a supported constant size, and at most 64 MiB of data");
    }
    return options;
  }

  void event(const Options& options, std::string_view name, std::string_view extra = {})
  {
    std::string json = "{\"event\":" + ipc::json_string(name) + ",\"role\":" + ipc::json_string(options._role) +
        ",\"pid\":" + std::to_string(::getpid()) + ",\"version\":" + ipc::json_string(detail::framework_version);
    if (!extra.empty())
    {
      json += ',' + std::string{extra};
    }
    ipc::write_record(json + '}');
  }

  void expect_command(std::string_view name)
  {
    std::string command;
    require(bool(std::getline(std::cin, command)) && command == name, "Unexpected loss comparison barrier");
  }

  std::uint64_t start_command()
  {
    const auto command = ipc::read_command();
    require(command._cmd == "START" && command._t0Ns > 0, "Expected measured START barrier");
    return command._t0Ns;
  }

  class Rows
  {
  public:
    explicit Rows(const Options& options) : _path(options._output)
    {
      _rows.reserve(static_cast<std::size_t>((options._messages + options._warmup) * options._inputs * 2));
    }
    ~Rows()
    {
      try
      {
        flush();
      }
      catch (...)
      {
      }
    }
    void append(const Row& row)
    {
      require(_rows.size() < _rows.capacity(), "Loss sidecar reservation exhausted");
      _rows.push_back(row);
    }
    void flush()
    {
      if (_flushed)
      {
        return;
      }
      std::ofstream output{_path, std::ios::binary | std::ios::trunc};
      require(output.good(), "Cannot open raw loss sidecar");
      constexpr std::string_view magic{"ANGLOSS1"};
      output.write(magic.data(), static_cast<std::streamsize>(magic.size()));
      std::array<std::byte, 8> count{};
      detail::write_unsigned_le<std::uint64_t>(count, 0, _rows.size());
      output.write(reinterpret_cast<const char*>(count.data()), static_cast<std::streamsize>(count.size()));
      std::array<std::byte, row_words * 8> bytes{};
      for (const auto& row : _rows)
      {
        for (std::size_t index = 0; index < row.size(); ++index)
        {
          detail::write_unsigned_le(bytes, index * 8, row[index]);
        }
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      }
      require(output.good(), "Cannot write raw loss sidecar");
      _flushed = true;
    }
  private:
    std::filesystem::path _path;
    std::vector<Row> _rows;
    bool _flushed{};
  };

  class Socket
  {
  public:
    Socket(const Options& options, bool producer, std::size_t input = 0)
    {
      _fd = ::nn_socket(AF_SP, producer ? NN_PUSH : NN_PULL);
      require(_fd >= 0, "Cannot create nanomsg socket");
      try
      {
        const int linger = 0;
        const int buffer = 131072;
        require(::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_LINGER, &linger, sizeof(linger)) == 0 &&
            ::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_SNDBUF, &buffer, sizeof(buffer)) == 0 &&
            ::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_RCVBUF, &buffer, sizeof(buffer)) == 0,
            "Cannot configure nanomsg socket");
        const bool separate = options._nanomsgTopology == "separate";
        const auto count = producer || !separate ? 1 : options._inputs;
        for (std::size_t endpoint = 0; endpoint < count; ++endpoint)
        {
          const auto name = separate ? "loss-" + std::to_string(producer ? input : endpoint) + ".ipc" : "loss.ipc";
          const auto address = "ipc://" + (options._directory / name).string();
          if ((producer ? ::nn_connect(_fd, address.c_str()) : ::nn_bind(_fd, address.c_str())) < 0)
          {
            require(false, "Cannot connect/bind nanomsg IPC socket: " + std::string{::nn_strerror(::nn_errno())});
          }
        }
        if (producer)
        {
          const auto deadline = ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs);
          for (;;)
          {
            ipc::check_deadline(deadline);
            nn_pollfd poll{_fd, NN_POLLOUT, 0};
            const auto ready = ::nn_poll(&poll, 1, 10);
            require(ready >= 0 || ::nn_errno() == EINTR, "nanomsg poll failed");
            if (ready > 0 && (poll.revents & NN_POLLOUT))
            {
              // Each producer socket has exactly one endpoint. Waiting on
              // every socket proves every input pipe is ready before READY.
              break;
            }
          }
        }
      }
      catch (...)
      {
        ::nn_close(_fd);
        _fd = -1;
        throw;
      }
    }
    ~Socket()
    {
      if (_fd >= 0)
      {
        ::nn_close(_fd);
      }
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;
    int fd() const noexcept
    {
      return _fd;
    }
  private:
    int _fd{-1};
  };

  void fill_packet_header(std::span<std::byte> bytes, std::size_t input, std::uint64_t sequence, std::uint64_t start)
  {
    detail::write_unsigned_le(bytes, 0, packet_magic);
    detail::write_unsigned_le<std::uint64_t>(bytes, 8, input);
    detail::write_unsigned_le(bytes, 16, sequence);
    detail::write_unsigned_le(bytes, 24, start);
    detail::write_unsigned_le<std::uint64_t>(bytes, 32, bytes.size());
  }

  template<bool Mixed>
  class PrecomputedPacketBody
  {
  public:
    explicit PrecomputedPacketBody(std::size_t payloadBytes) :
      _pattern(payloadBytes - packet_header_bytes + body_pattern_period - 1)
    {
      // All packet bodies are windows over one repeated ascending byte pattern.
      // Prepare the windows and their hashes before the actors report READY.
      for (std::size_t index = 0; index < _pattern.size(); ++index)
      {
        _pattern[index] = static_cast<std::byte>(index % body_pattern_period);
      }
      for (std::size_t length = 0; length < _digests.size(); ++length)
      {
        const auto bodyBytes = (Mixed ? bounded_payload_lengths[length] : payloadBytes) - packet_header_bytes;
        for (std::size_t offset = 0; offset < body_pattern_period; ++offset)
        {
          _digests[length][offset] = ipc::payload_hash(std::span<const std::byte>{_pattern}.subspan(offset, bodyBytes));
        }
      }
    }

    std::span<const std::byte> body(std::size_t input, std::uint64_t sequence, std::size_t bodyBytes) const
    {
      return std::span<const std::byte>{_pattern}.subspan(body_offset(input, sequence), bodyBytes);
    }

    std::uint64_t digest(std::size_t input, std::uint64_t sequence) const
    {
      const auto length = Mixed ? (sequence - 1) % bounded_payload_lengths.size() : 0;
      return _digests[length][body_offset(input, sequence)];
    }

  private:
    static std::size_t body_offset(std::size_t input, std::uint64_t sequence)
    {
      return (input * 17 + sequence * 31 + packet_header_bytes) % body_pattern_period;
    }

    std::vector<std::byte> _pattern;
    std::array<std::array<std::uint64_t, body_pattern_period>, Mixed ? bounded_payload_lengths.size() : 1> _digests;
  };

  void setup(const Options& options)
  {
    if (nanomsg_profile(options))
    {
      require(std::filesystem::create_directory(options._directory), "nanomsg directory already exists");
      event(options, "SETUP");
      return;
    }
    SessionOptions configuration;
    configuration._name = "Bounded allowed-loss comparison";
    configuration._directory = options._directory;
    configuration._maxLogBytes = 16 * 1024 * 1024;
    configuration._producerLogPublications = options._inputs * (options._warmup + options._messages) + 16;
    // One publication has one destination row. Account for its fixed header,
    // destination and alignment as well as payload, so long studies cannot
    // exhaust the log. Keep historical small-study reservations unchanged.
    const auto recordBytes = detail::checked_align(detail::recorded::publication_fixed_bytes +
        detail::recorded::destination_bytes + options._payloadBytes, detail::recorded::publication_alignment);
    const auto recordsBytes = recordBytes ? detail::checked_multiply(
        configuration._producerLogPublications, *recordBytes) : std::nullopt;
    const auto requiredBytes = recordsBytes ? detail::checked_add(
        detail::recorded::producer_header_bytes, *recordsBytes) : std::nullopt;
    require(requiredBytes.has_value(), "Producer log reservation overflow");
    configuration._producerLogBytes = std::max<std::uint64_t>(*requiredBytes,
        16 * 1024 * 1024 + configuration._producerLogPublications * options._payloadBytes);
    configuration._defaults._ringCapacity = options._ringSlots;
    configuration._limits = CapacityLimits::empty().tasks(3).queues(static_cast<std::uint32_t>(options._inputs))
        .source_sets(1).memberships_per_set(static_cast<std::uint32_t>(options._inputs))
        .fields(1).message_schemas(1).string_pool_bytes(1024);
    auto created = value(Session::create(configuration, TaskDescriptor{"Setup"}));
    auto registry = created._creator.registry();
    const auto producer = value(registry.register_task(TaskDescriptor{"Producer"}));
    const auto consumer = value(registry.register_task(TaskDescriptor{"Consumer"}));
    SourceQueueSetDescriptor descriptor;
    descriptor._name = "Inputs";
    descriptor._owner = consumer;
    descriptor._selection = SelectionPolicy::RoundRobin;
    descriptor._acknowledgment = acknowledged(options) ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
    const auto source = value(registry.register_source_set(descriptor));
    std::vector<QueueId> queues;
    for (std::size_t index = 0; index < options._inputs; ++index)
    {
      QueueDescriptor queue;
      queue._name = "Queue" + std::to_string(index);
      queue._producer = producer;
      queue._sourceSet = source;
      queue._delivery = options._profile.starts_with("loss-") ? DeliveryPolicy::AllowLoss : DeliveryPolicy::RecoverFromLog;
      queues.push_back(value(registry.register_queue(queue)));
    }
    MessageDescriptor message;
    message._name = "LossPayload";
    message._schema = {MessageType{1}, 1};
    if (options._payloadSchedule.empty())
    {
      FieldDescriptor word;
      word._id = FieldId{0xee000001};
      word._name = "Word";
      word._base = EFieldBase::BASE_UINT64;
      word._size = 8;
      const auto field = value(registry.register_field(word));
      message._fields.assign(options._payloadBytes / 8, field);
    }
    else
    {
      message._payloadProfile = PayloadProfile::BoundedBytes;
      message._maxPayloadBytes = options._payloadBytes;
      message._payloadFormat = options._boundedFormat;
    }
    (void)value(registry.register_message(message));
    value(registry.activate_source_set(source));
    for (const auto queue : queues)
    {
      value(registry.activate_queue(queue));
    }
    event(options, "SETUP");
  }

  struct Endpoints
  {
    std::optional<Session> _session;
    std::optional<Task> _task;
    std::optional<SourceQueueSet> _source;
    std::vector<QueueWriter> _writers;
    std::vector<QueueId> _queues;
    SchemaId _schema{};
    std::unique_ptr<Socket> _socket;
    std::vector<std::unique_ptr<Socket>> _senders;

    Endpoints(const Options& options, bool producer)
    {
      if (nanomsg_profile(options))
      {
        if (producer)
        {
          const auto count = options._nanomsgTopology == "separate" ? options._inputs : 1;
          _senders.reserve(static_cast<std::size_t>(count));
          for (std::size_t input = 0; input < count; ++input)
          {
            _senders.push_back(std::make_unique<Socket>(options, true, input));
          }
        }
        else
        {
          _socket = std::make_unique<Socket>(options, false);
        }
        return;
      }
      _session.emplace(value(Session::attach(options._directory)));
      _task.emplace(value(_session->attach_task(producer ? "Producer" : "Consumer")));
      auto registry = _task->registry();
      for (std::size_t input = 0; input < options._inputs; ++input)
      {
        const auto queue = value(registry.find_queue("Queue" + std::to_string(input)));
        _queues.push_back(queue);
        if (producer)
        {
          _writers.push_back(value(_task->open_writer(queue)));
        }
      }
      if (producer || !options._payloadSchedule.empty())
      {
        _schema = value(registry.find_message("LossPayload", 1));
      }
      if (!producer)
      {
        _source.emplace(value(_task->open_source_set("Inputs")));
      }
    }
  };

  template<bool Bounded, bool Mixed, bool TextFixture>
  void produce_stage(const Options& options, Endpoints& endpoints, Rows& rows,
      const PrecomputedPacketBody<Mixed>* prepared, const TextPayloads* fixtures,
      std::uint64_t first, std::uint64_t last, std::uint64_t deadline, std::uint64_t t0 = 0)
  {
    std::vector<std::byte> storage(TextFixture ? 0 : static_cast<std::size_t>(options._payloadBytes));
    std::array<DestinationOutcome, 1> destinations;
    const auto interval = t0 == 0 ? 0 : options._intervalNs;
    for (std::uint64_t sequence = first; sequence <= last; ++sequence)
    {
      const auto packet = std::span<std::byte>{storage}.first(Mixed ? bounded_payload_length(sequence) : storage.size());
      const auto bytes = TextFixture ? fixtures->payload(sequence) : std::span<const std::byte>{packet};
      for (std::size_t input = 0; input < options._inputs; ++input)
      {
        const auto start = TextFixture || interval == 0 ? ipc::monotonic_ns() :
            ipc::spin_until(t0 + ((sequence - first) * options._inputs + input) * interval, deadline);
        if constexpr (!TextFixture)
        {
          fill_packet_header(packet, input, sequence, start);
          if (prepared)
          {
            const auto body = prepared->body(input, sequence, packet.size() - packet_header_bytes);
            std::memcpy(packet.data() + packet_header_bytes, body.data(), body.size());
          }
          else
          {
            for (std::size_t index = packet_header_bytes; index < packet.size(); ++index)
            {
              packet[index] = static_cast<std::byte>((input * 17 + sequence * 31 + index) & 255);
            }
          }
        }
        std::uint64_t publication = sequence;
        std::uint64_t incarnation = 1;
        std::uint64_t pressure{};
        if (!endpoints._senders.empty())
        {
          const auto sender = options._nanomsgTopology == "separate" ? input : 0;
          while (::nn_send(endpoints._senders[sender]->fd(), bytes.data(), bytes.size(), NN_DONTWAIT) < 0)
          {
            require(::nn_errno() == EAGAIN || ::nn_errno() == EINTR, "nanomsg send failed");
            if ((++pressure & 255) == 0)
            {
              ipc::check_deadline(deadline);
            }
            std::this_thread::yield();
          }
        }
        else
        {
          const auto id = value(endpoints._task->next_publication_id());
          publication = id._sequence;
          incarnation = id._producer._incarnation;
          MessageHeader header;
          header._schema = endpoints._schema;
          if constexpr (Bounded)
          {
            header._format = options._boundedFormat;
          }
          header._payloadBytes = bytes.size();
          const MessageView message{header, bytes};
          for (;;)
          {
            const auto sent = endpoints._writers[input].send(id, message, destinations);
            if (sent._error == ErrorCode::None && sent._status == PublicationStatus::Accepted)
            {
              check_report(sent, id, endpoints._queues[input]);
              require(sent._destinations[0]._queueSequence == sequence, "Producer Queue sequence changed");
              break;
            }
            require(sent._error == ErrorCode::None && sent._status == PublicationStatus::Rejected &&
                sent._destinations.size() == 1 && sent._destinations[0]._reason == ErrorCode::QueueFull,
                "Unexpected or uncertain publication outcome; retain this failed attempt");
            if ((++pressure & 255) == 0)
            {
              ipc::check_deadline(deadline);
            }
            std::this_thread::yield();
          }
        }
        const auto accepted = ipc::monotonic_ns();
        rows.append({2, input, sequence, sequence, start, accepted, 0, publication, incarnation,
            TextFixture ? fixtures->hash(sequence) :
                (prepared ? prepared->digest(input, sequence) : ipc::payload_hash(bytes)), pressure, 0});
      }
    }
  }

  template<bool Bounded, bool Mixed, bool TextFixture>
  void consume_stage(const Options& options, Endpoints& endpoints, Rows& rows,
      const PrecomputedPacketBody<Mixed>* prepared, const TextPayloads* fixtures,
      std::vector<std::uint64_t>& covered, std::uint64_t last, std::uint64_t deadline)
  {
    std::vector<std::byte> received(static_cast<std::size_t>(options._payloadBytes));
    std::uint64_t empty{};
    std::uint64_t ordinal{};
    std::vector<std::uint64_t> anchors(covered.size());
    while (std::any_of(covered.begin(), covered.end(), [&](auto sequence) { return sequence < last; }))
    {
      std::optional<Delivery> delivery;
      std::span<const std::byte> bytes;
      std::uint64_t publication{};
      std::uint64_t incarnation{};
      std::uint64_t observed{};
      if (endpoints._socket)
      {
        const auto count = ::nn_recv(endpoints._socket->fd(), received.data(), received.size(), NN_DONTWAIT);
        if (count < 0)
        {
          require(::nn_errno() == EAGAIN || ::nn_errno() == EINTR, "nanomsg receive failed");
          if ((++empty & 255) == 0)
          {
            ipc::check_deadline(deadline);
          }
          std::this_thread::yield();
          continue;
        }
        if constexpr (Mixed)
        {
          require(static_cast<std::size_t>(count) <= received.size(), "Truncated nanomsg payload");
          bytes = std::span<const std::byte>{received}.first(static_cast<std::size_t>(count));
        }
        else
        {
          require(static_cast<std::size_t>(count) == received.size(), "Truncated nanomsg payload");
          bytes = received;
        }
        observed = ipc::monotonic_ns();
      }
      else
      {
        auto result = endpoints._source->receive();
        if (const auto* error = std::get_if<Error>(&result))
        {
          throw BenchmarkFailure{*error};
        }
        if (std::holds_alternative<ReceiveTimeout>(result))
        {
          if ((++empty & 255) == 0)
          {
            ipc::check_deadline(deadline);
          }
          continue;
        }
        observed = ipc::monotonic_ns();
        if (const auto* gap = std::get_if<DeliveryGap>(&result))
        {
          const auto found = std::find(endpoints._queues.begin(), endpoints._queues.end(), gap->_queue);
          require(found != endpoints._queues.end() && options._profile.starts_with("loss-"), "Foreign/forbidden gap");
          const auto input = static_cast<std::size_t>(found - endpoints._queues.begin());
          require(gap->_firstSequence == covered[input] + 1 && gap->_lastSequence >= gap->_firstSequence &&
              gap->_lastSequence < last && anchors[input] == 0,
              "Gap overlaps, replaces a protected anchor or has no accepted resume message");
          rows.append({1, input, gap->_firstSequence, gap->_lastSequence, 0, observed, 0, 0, 0, 0, ++ordinal, empty});
          covered[input] = gap->_lastSequence;
          anchors[input] = gap->_lastSequence + 1;
          empty = 0;
          continue;
        }
        const MessageView* message = std::get_if<MessageView>(&result);
        if (const auto* selected = std::get_if<Delivery>(&result))
        {
          delivery = *selected;
          message = &delivery->_message;
        }
        require(message != nullptr && acknowledged(options) == delivery.has_value(), "Wrong receive result mode");
        bytes = message->_payload;
        if constexpr (Bounded)
        {
          require(bytes.size() >= packet_header_bytes && bytes.size() <= options._payloadBytes &&
              message->_header._payloadBytes == bytes.size() && message->_header._format == options._boundedFormat &&
              message->_header._schema == endpoints._schema, "Wrong bounded Message header or payload length");
        }
        else
        {
          require(bytes.size() == options._payloadBytes, "Wrong message payload length");
        }
        publication = message->_header._publication._sequence;
        incarnation = message->_header._publication._producer._incarnation;
        require(message->_header._queue && message->_header._queueSequence, "Missing delivery Queue header");
        if constexpr (TextFixture)
        {
          require(message->_header._queue == endpoints._queues.front() &&
              message->_header._queueSequence == covered.front() + 1, "Wrong destination header");
        }
        else
        {
          const auto input = detail::read_unsigned_le<std::uint64_t>(bytes, 8);
          require(input < endpoints._queues.size() && message->_header._queue == endpoints._queues[input] &&
              message->_header._queueSequence == detail::read_unsigned_le<std::uint64_t>(bytes, 16), "Wrong destination header");
        }
      }
      std::uint64_t input{};
      std::uint64_t sequence{};
      std::uint64_t start{};
      std::uint64_t hash{};
      if constexpr (TextFixture)
      {
        sequence = covered.front() + 1;
        const auto expected = fixtures->payload(sequence);
        require(std::equal(bytes.begin(), bytes.end(), expected.begin(), expected.end()),
            "Missing, duplicate, reordered or changed FIX or JSON payload");
        hash = fixtures->hash(sequence);
      }
      else
      {
        require((Mixed ? bytes.size() >= packet_header_bytes : bytes.size() == options._payloadBytes) &&
            detail::read_unsigned_le<std::uint64_t>(bytes, 0) == packet_magic &&
            detail::read_unsigned_le<std::uint64_t>(bytes, 32) == bytes.size(), "Invalid loss packet envelope");
        input = detail::read_unsigned_le<std::uint64_t>(bytes, 8);
        sequence = detail::read_unsigned_le<std::uint64_t>(bytes, 16);
        if constexpr (Mixed)
        {
          require(sequence != 0 && bytes.size() == bounded_payload_length(sequence), "Wrong scheduled payload length");
        }
        start = detail::read_unsigned_le<std::uint64_t>(bytes, 24);
        require(input < covered.size() && sequence == covered[input] + 1 && sequence <= last && start <= observed,
            "Missing, duplicate or reordered delivery");
        require(anchors[input] == 0 || sequence == anchors[input], "Protected resume anchor was not delivered");
        anchors[input] = 0;
        if (prepared)
        {
          const auto body = prepared->body(input, sequence, bytes.size() - packet_header_bytes);
          require(std::memcmp(bytes.data() + packet_header_bytes, body.data(), body.size()) == 0, "Payload changed");
          hash = prepared->digest(input, sequence);
        }
        else
        {
          for (std::size_t index = packet_header_bytes; index < bytes.size(); ++index)
          {
            require(bytes[index] == static_cast<std::byte>((input * 17 + sequence * 31 + index) & 255), "Payload changed");
          }
          hash = ipc::payload_hash(bytes);
        }
      }
      std::uint64_t ack{};
      if (delivery)
      {
        value(endpoints._source->acknowledge(delivery->_token));
        ack = ipc::monotonic_ns();
      }
      if (endpoints._socket)
      {
        publication = sequence, incarnation = 1;
      }
      rows.append({0, input, sequence, sequence, start, observed, ack, publication, incarnation, hash, ++ordinal, empty});
      covered[input] = sequence;
      empty = 0;
    }
  }

  template<bool Bounded, bool Mixed, bool TextFixture = false>
  void peer(const Options& options)
  {
    const bool producer = options._role == "producer";
    Endpoints endpoints{options, producer};
    Rows rows{options};
    std::optional<PrecomputedPacketBody<Mixed>> prepared;
    if (options._precomputedPayload)
    {
      prepared.emplace(static_cast<std::size_t>(options._payloadBytes));
    }
    const auto* body = prepared ? &*prepared : nullptr;
    std::vector<std::uint64_t> covered(static_cast<std::size_t>(options._inputs));
    std::string topology = "\"logical_inputs\":" + std::to_string(options._inputs);
    std::optional<TextPayloads> payloads;
    const TextPayloads* fixtures = nullptr;
    if constexpr (TextFixture)
    {
      fixtures = &payloads.emplace(options._textFixture, options._payloadBytes, options._warmup + options._messages);
      topology += ",\"payload_fixture\":" + ipc::json_string(options._textFixture == TextPayloadFixture::Fix ? "fix" : "json") +
          ",\"payload_bytes\":" + std::to_string(options._payloadBytes);
    }
    if (nanomsg_profile(options))
    {
      const auto connections = options._nanomsgTopology == "separate" ? options._inputs : 1;
      topology += ",\"nanomsg_topology\":" + ipc::json_string(options._nanomsgTopology) +
          ",\"nanomsg_push_sockets\":" + std::to_string(connections) +
          ",\"nanomsg_pull_sockets\":1,\"nanomsg_connections\":" + std::to_string(connections) +
          ",\"nanomsg_buffer_bytes\":131072";
    }
    if (options._precomputedPayload || options._intervalNs != 0)
    {
      topology += ",\"payload_work\":" + ipc::json_string(options._precomputedPayload ? "precomputed" : "legacy") +
          ",\"interval_ns\":" + std::to_string(options._intervalNs);
    }
    if (options._spinStart)
    {
      topology += ",\"start_wait\":\"spin\"";
    }
    event(options, "READY", topology);
    expect_command("WARMUP");
    auto deadline = ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs);
    if (options._warmup)
    {
      if (producer)
      {
        produce_stage<Bounded, Mixed, TextFixture>(options, endpoints, rows, body, fixtures, 1, options._warmup, deadline);
      }
      else
      {
        consume_stage<Bounded, Mixed, TextFixture>(options, endpoints, rows, body, fixtures, covered, options._warmup, deadline);
      }
    }
    event(options, "WARM");
    const auto t0 = start_command();
    deadline = ipc::deadline_ns(t0, options._budgetMs);
    const auto scheduled = t0 + (producer ? 0 : options._consumerDelayMs * ipc::nanoseconds_per_millisecond);
    if (options._spinStart)
    {
      (void)ipc::spin_until(scheduled, deadline);
    }
    else
    {
      (void)ipc::wait_until(scheduled, deadline);
    }
    const auto activeStart = ipc::monotonic_ns();
    const auto cpuStart = ipc::process_cpu_ns();
    const auto final = options._warmup + options._messages;
    if (producer)
    {
      produce_stage<Bounded, Mixed, TextFixture>(options, endpoints, rows, body, fixtures,
          options._warmup + 1, final, deadline, t0);
    }
    else
    {
      consume_stage<Bounded, Mixed, TextFixture>(options, endpoints, rows, body, fixtures, covered, final, deadline);
    }
    const auto end = ipc::monotonic_ns();
    const auto cpu = ipc::process_cpu_ns() - cpuStart;
    event(options, "DONE", "\"t0_ns\":" + std::to_string(t0) + ",\"active_start_ns\":" + std::to_string(activeStart) +
        ",\"end_ns\":" + std::to_string(end) + ",\"cpu_ns\":" + std::to_string(cpu));
    expect_command("FINISH");
    // FINISH is sent only after both peers report DONE. Large sidecar writes
    // must not compete with the other peer's remaining measured work.
    rows.flush();
  }
}

int main(int argc, char** argv)
{
  try
  {
    const auto options = parse_options(argc, argv);
    if (options._role == "setup")
    {
      setup(options);
    }
    else if (options._textFixture != TextPayloadFixture::None)
    {
      peer<true, false, true>(options);
    }
    else if (options._payloadSchedule.empty())
    {
      peer<false, false>(options);
    }
    else if (options._payloadSchedule == "mixed")
    {
      peer<true, true>(options);
    }
    else
    {
      peer<true, false>(options);
    }
    return 0;
  }
  catch (const BenchmarkFailure& failure)
  {
    ipc::write_record("{\"event\":\"ERROR\",\"message\":" + ipc::json_string(failure._error._path + ": " + failure._error._message) + '}');
  }
  catch (const std::exception& failure)
  {
    ipc::write_record("{\"event\":\"ERROR\",\"message\":" + ipc::json_string(failure.what()) + '}');
  }
  return 1;
}
