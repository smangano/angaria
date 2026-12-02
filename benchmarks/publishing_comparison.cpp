// A producer and one process per destination exercise public Publishing or
// one classic nanomsg IPC PUSH/PULL pair for each destination.
#include "ipc_comparison_support.h"
#include "build_version.h"
#include "producer_log_format.h"

#include <nanomsg/nn.h>
#include <nanomsg/pipeline.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>
#include <unistd.h>

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  namespace ipc = angaria::benchmarks::ipc;
  namespace wire = angaria::detail::recorded;

  constexpr std::size_t max_destinations = 8;
  constexpr int socket_buffer_bytes = 131072;
  constexpr std::string_view sidecar_magic{"ANGPUB63"};

  struct Options
  {
    std::string _role;
    std::string _profile;
    std::filesystem::path _directory;
    std::filesystem::path _output;
    std::uint64_t _actor{};
    std::uint64_t _destinations{1};
    std::uint64_t _payloadBytes{64};
    std::uint64_t _history{8192};
    std::uint64_t _warmup{4096};
    std::uint64_t _messages{16384};
    std::uint64_t _credits{8};
    std::uint64_t _pauseAt{};
    std::uint64_t _pauseMs{};
    std::uint64_t _budgetMs{30000};
    std::uint64_t _heldDestinations{};
    bool _allowLoss{};

    std::uint64_t total() const noexcept
    {
      return _history + _warmup + _messages;
    }
    bool is_nanomsg() const noexcept
    {
      return _profile == "nanomsg";
    }
    bool is_required() const noexcept
    {
      return _profile == "native-required" || _profile == "partial-required";
    }
    bool is_partial() const noexcept
    {
      return _profile == "partial-required" || _profile == "partial-none";
    }
  };

  Options options_from(int argc, char** argv)
  {
    Options options;
    require(argc > 1 && argc % 2 == 1, "Use named option/value pairs");
    for (int index = 1; index < argc; index += 2)
    {
      const std::string_view name{argv[index]};
      const std::string_view value{argv[index + 1]};
      if (name == "--role") options._role = value;
      else if (name == "--profile") options._profile = value;
      else if (name == "--directory") options._directory = value;
      else if (name == "--output") options._output = value;
      else if (name == "--actor") options._actor = parse_count(value, name);
      else if (name == "--destinations") options._destinations = parse_count(value, name);
      else if (name == "--payload-bytes") options._payloadBytes = parse_count(value, name);
      else if (name == "--history") options._history = parse_count(value, name);
      else if (name == "--warmup") options._warmup = parse_count(value, name);
      else if (name == "--messages") options._messages = parse_count(value, name);
      else if (name == "--credits") options._credits = parse_count(value, name);
      else if (name == "--pause-at") options._pauseAt = parse_count(value, name);
      else if (name == "--pause-ms") options._pauseMs = parse_count(value, name);
      else if (name == "--budget-ms") options._budgetMs = parse_count(value, name);
      else if (name == "--held-destinations") options._heldDestinations = parse_count(value, name);
      else if (name == "--allow-loss")
      {
        const auto enabled = parse_count(value, name);
        require(enabled <= 1, "AllowLoss must be zero or one");
        options._allowLoss = enabled == 1;
      }
      else require(false, "Unknown Publishing comparison option");
    }
    const bool consumer = options._role == "consumer";
    require(consumer || options._role == "producer" || options._role == "setup", "Unknown role");
    require(options.is_nanomsg() || options.is_partial() || options.is_required() || options._profile == "native-none",
            "Unknown profile");
    require(!options._directory.empty() && (options._role == "setup" || !options._output.empty()), "Missing path");
    require((consumer && options._actor >= 1 && options._actor <= options._destinations) ||
                (!consumer && options._actor == 0),
            "Invalid actor for this role");
    require(options._destinations >= 1 && options._destinations <= max_destinations &&
                ipc::valid_payload_size(options._payloadBytes) && options._history <= 65536 && options._warmup <= 65536 &&
                options._messages >= 1 && options._messages <= 65536 && options._credits >= 1 &&
                options._credits <= (options.is_partial() ? 16385 : 128) &&
                options._budgetMs >= 1 && options._budgetMs <= 120000,
            "Invalid finite Publishing comparison bounds");
    require((options._pauseAt == 0 && options._pauseMs == 0) ||
                (options._pauseAt >= 1 && options._pauseAt <= options._messages && options._pauseMs >= 1 &&
                    options._pauseMs <= 1000 && options._pauseMs < options._budgetMs),
            "A consumer pause requires a measured message index and bounded duration");
    require(options.is_partial() ?
                (options._history == 0 && options._warmup == 1 && options._pauseAt == 0 &&
                 options._credits == options._messages + 1 && options._heldDestinations <= options._destinations &&
                 (!options._allowLoss || options._heldDestinations < options._destinations)) :
                (options._heldDestinations == 0 && !options._allowLoss),
            "Partial cohorts require one priming record and enough credit on every active destination");
    return options;
  }

  // Timestamps share CLOCK_MONOTONIC. Worker and coordinator correlate every
  // payload with its logical sequence and its producer/consumer observations.
  struct Observation
  {
    std::uint64_t _sequence{};
    std::uint64_t _scheduled{};
    std::uint64_t _logicalStart{};
    std::uint64_t _callBegin{};
    std::uint64_t _callEnd{};
    std::uint64_t _completed{};
    std::uint64_t _acknowledged{};
    std::uint64_t _librarySequence{};
    std::uint64_t _incarnation{};
    std::uint64_t _queueSequence{};
    std::uint64_t _hash{};
    std::uint64_t _retries{};
    std::uint64_t _apiNs{};
    std::uint64_t _destination{};
    std::uint64_t _idBegin{};
    std::uint64_t _idEnd{};
    std::uint64_t _successfulNs{};

    std::array<std::uint64_t, 17> words() const noexcept
    {
      return {_sequence, _scheduled, _logicalStart, _callBegin, _callEnd, _completed, _acknowledged,
              _librarySequence, _incarnation, _queueSequence, _hash, _retries, _apiNs, _destination, _idBegin, _idEnd,
              _successfulNs};
    }
  };

  class Observations
  {
  public:
    explicit Observations(const Options& options) : _path(options._output)
    {
      const auto multiplier = options.is_nanomsg() && options._role == "producer" ? 1 + options._destinations : 1;
      _rows.reserve(static_cast<std::size_t>(options.total() * multiplier));
    }

    ~Observations()
    {
      // Preserve every completed attempt and the available prefix on a bounded
      // transport/validation failure. A signal may still leave no sidecar.
      try
      {
        flush();
      }
      catch (...)
      {
      }
    }

    void append(const Observation& observation)
    {
      require(_rows.size() < _rows.capacity(), "Publishing observation reservation exhausted");
      _rows.push_back(observation);
    }

    void flush()
    {
      if (_flushed)
      {
        return;
      }
      std::ofstream output{_path, std::ios::binary | std::ios::trunc};
      require(output.good(), "Cannot open Publishing observation sidecar");
      output.write(sidecar_magic.data(), static_cast<std::streamsize>(sidecar_magic.size()));
      std::array<std::byte, 8> count{};
      detail::write_unsigned_le<std::uint64_t>(count, 0, _rows.size());
      output.write(reinterpret_cast<const char*>(count.data()), static_cast<std::streamsize>(count.size()));
      std::array<std::byte, 17 * 8> bytes{};
      for (const auto& row : _rows)
      {
        const auto words = row.words();
        for (std::size_t index = 0; index < words.size(); ++index)
        {
          detail::write_unsigned_le(bytes, index * 8, words[index]);
        }
        output.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      }
      require(output.good(), "Cannot write Publishing observation sidecar");
      _flushed = true;
    }

  private:
    std::filesystem::path _path;
    std::vector<Observation> _rows;
    bool _flushed{};
  };

  void event(const Options& options, std::string_view name, std::string_view fields = {})
  {
    std::string body = "{\"event\":" + ipc::json_string(name) + ",\"role\":" + ipc::json_string(options._role) +
        ",\"actor\":" + std::to_string(options._actor) + ",\"pid\":" + std::to_string(::getpid()) +
        ",\"version\":" + ipc::json_string(detail::framework_version);
    if (!fields.empty())
    {
      body += ',' + std::string{fields};
    }
    ipc::write_record(body + '}');
  }

  std::string name_for(std::string_view prefix, std::uint64_t actor)
  {
    return std::string{prefix} + std::to_string(actor);
  }

  void setup(const Options& options)
  {
    if (options.is_nanomsg())
    {
      require(std::filesystem::create_directory(options._directory), "nanomsg directory already exists");
      event(options, "SETUP", "\"reserved_producer_bytes\":0,\"bytes_per_record\":0");
      return;
    }
    const auto rawBytes = wire::publication_fixed_bytes + wire::destination_bytes * options._destinations +
        options._payloadBytes;
    const auto recordBytes = detail::checked_align(rawBytes, wire::publication_alignment);
    require(recordBytes.has_value(), "Cannot align Publishing record size");
    SessionOptions configuration;
    configuration._name = "Matched public Publishing";
    configuration._directory = options._directory;
    configuration._maxLogBytes = 16 * 1024 * 1024;
    configuration._producerLogPublications = options.total() + std::max<std::uint64_t>(options._credits, 16);
    configuration._producerLogBytes = wire::producer_header_bytes + configuration._producerLogPublications * *recordBytes;
    configuration._defaults._ringCapacity = options._credits;
    const auto count = static_cast<std::uint32_t>(options._destinations);
    configuration._limits = CapacityLimits::empty().tasks(count + 2).queues(count).source_sets(count).publishing_sets(1)
        .memberships_per_set(count).fields(1).message_schemas(1).string_pool_bytes(1024);
    auto created = value(Session::create(configuration, TaskDescriptor{"Setup"}));
    auto registry = created._creator.registry();
    const auto producer = value(registry.register_task(TaskDescriptor{"Producer"}));

    FieldDescriptor word;
    word._id = FieldId{0xee000001};
    word._name = "Word";
    word._base = EFieldBase::BASE_UINT64;
    word._size = 8;
    const auto field = value(registry.register_field(word));
    MessageDescriptor message;
    message._name = "BenchmarkPayload";
    message._schema = {MessageType{1}, 1};
    message._fields.assign(options._payloadBytes / 8, field);
    (void)value(registry.register_message(message));

    PublishingQueueSetDescriptor publishing;
    publishing._name = "Broadcast";
    publishing._owner = producer;
    publishing._acceptance = options.is_partial() ? AcceptancePolicy::Partial : AcceptancePolicy::AllDestinations;
    for (std::uint64_t actor = 1; actor <= options._destinations; ++actor)
    {
      const auto consumer = value(registry.register_task(TaskDescriptor{name_for("Consumer", actor)}));
      SourceQueueSetDescriptor source;
      source._name = name_for("Source", actor);
      source._owner = consumer;
      source._selection = SelectionPolicy::Strict;
      source._acknowledgment = options.is_required() ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
      const auto sourceId = value(registry.register_source_set(source));
      QueueDescriptor queue;
      queue._name = name_for("Queue", actor);
      queue._producer = producer;
      queue._sourceSet = sourceId;
      queue._delivery = options._allowLoss && actor == options._destinations ? DeliveryPolicy::AllowLoss :
                                                                            DeliveryPolicy::RecoverFromLog;
      if (actor <= options._heldDestinations)
      {
        queue._ringCapacity = 1;
      }
      const auto queueId = value(registry.register_queue(queue));
      publishing._destinations.push_back(queueId);
      value(registry.activate_source_set(sourceId));
      value(registry.activate_queue(queueId));
    }
    const auto set = value(registry.register_publishing_set(publishing));
    value(registry.activate_publishing_set(set));
    event(options, "SETUP", "\"reserved_producer_bytes\":" + std::to_string(configuration._producerLogBytes) +
        ",\"bytes_per_record\":" + std::to_string(*recordBytes) +
        ",\"max_producer_records\":" + std::to_string(configuration._producerLogPublications) +
        ",\"producer_log\":" + ipc::json_string("producer-" +
            std::to_string(static_cast<std::uint16_t>(producer)) + ".messages.ang"));
  }

  class Socket
  {
  public:
    Socket(const Options& options, bool producer, std::uint64_t destination)
    {
      _fd = ::nn_socket(AF_SP, producer ? NN_PUSH : NN_PULL);
      require(_fd >= 0, "Cannot create nanomsg socket");
      try
      {
        const int linger = 0;
        require(::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_LINGER, &linger, sizeof(linger)) == 0 &&
                    ::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_SNDBUF, &socket_buffer_bytes, sizeof(socket_buffer_bytes)) == 0 &&
                    ::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_RCVBUF, &socket_buffer_bytes, sizeof(socket_buffer_bytes)) == 0,
                "Cannot configure nanomsg socket");
        _sendBytes = buffer_size(NN_SNDBUF);
        _receiveBytes = buffer_size(NN_RCVBUF);
        const auto address = "ipc://" + (options._directory / (name_for("edge", destination) + ".ipc")).string();
        const auto endpoint = producer ? ::nn_connect(_fd, address.c_str()) : ::nn_bind(_fd, address.c_str());
        if (endpoint < 0)
        {
          require(false, "Cannot connect/bind nanomsg IPC socket: " + std::string{::nn_strerror(::nn_errno())});
        }
      }
      catch (...)
      {
        ::nn_close(_fd);
        throw;
      }
    }

    ~Socket()
    {
      ::nn_close(_fd);
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    int buffer_size(int option) const
    {
      int actual{};
      std::size_t size = sizeof(actual);
      require(::nn_getsockopt(_fd, NN_SOL_SOCKET, option, &actual, &size) == 0 && size == sizeof(actual) && actual > 0,
              "Cannot read the actual nanomsg buffer setting");
      return actual;
    }

    void wait_writable(std::uint64_t deadline) const
    {
      nn_pollfd poll{_fd, NN_POLLOUT, 0};
      for (;;)
      {
        const auto ready = ::nn_poll(&poll, 1, std::min(10, ipc::remaining_ms(deadline)));
        require(ready >= 0 || ::nn_errno() == EINTR, "nanomsg connect poll failed");
        if (ready > 0 && (poll.revents & NN_POLLOUT))
        {
          return;
        }
      }
    }

    int fd() const noexcept { return _fd; }
    int send_bytes() const noexcept { return _sendBytes; }
    int receive_bytes() const noexcept { return _receiveBytes; }

  private:
    int _fd{-1};
    int _sendBytes{};
    int _receiveBytes{};
  };

  struct Endpoints
  {
    explicit Endpoints(const Options& options, bool producer)
    {
      if (options.is_nanomsg())
      {
        if (!producer)
        {
          _sockets.push_back(std::make_unique<Socket>(options, false, options._actor));
          return;
        }
        for (std::uint64_t destination = 1; destination <= options._destinations; ++destination)
        {
          _sockets.push_back(std::make_unique<Socket>(options, true, destination));
        }
        const auto deadline = ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs);
        for (const auto& socket : _sockets)
        {
          socket->wait_writable(deadline);
        }
        return;
      }

      _session.emplace(value(Session::attach(options._directory)));
      _task.emplace(value(_session->attach_task(producer ? "Producer" : name_for("Consumer", options._actor))));
      auto registry = _task->registry();
      _producer = value(registry.find_task("Producer"));
      _schema = value(registry.find_message("BenchmarkPayload", 1));
      if (producer)
      {
        _publishing.emplace(value(_task->open_publishing_set("Broadcast")));
        for (std::uint64_t destination = 1; destination <= options._destinations; ++destination)
        {
          _queues.push_back(value(registry.find_queue(name_for("Queue", destination))));
        }
      }
      else
      {
        _source.emplace(value(_task->open_source_set(name_for("Source", options._actor))));
        _queues.push_back(value(registry.find_queue(name_for("Queue", options._actor))));
      }
    }

    std::optional<Session> _session;
    std::optional<Task> _task;
    std::optional<PublishingQueueSet> _publishing;
    std::optional<SourceQueueSet> _source;
    std::vector<std::unique_ptr<Socket>> _sockets;
    std::vector<QueueId> _queues;
    TaskId _producer{};
    SchemaId _schema{};
  };

  void count_retry(Observation& observation, std::uint64_t deadline)
  {
    if ((++observation._retries & 255U) == 0)
    {
      ipc::check_deadline(deadline);
    }
    std::this_thread::yield();
  }

  template <bool Partial>
  void send_native(const Options& options, Endpoints& endpoints, Observation& row, std::span<const std::byte> bytes,
      std::uint64_t deadline)
  {
    row._idBegin = ipc::monotonic_ns();
    const auto id = value(endpoints._task->next_publication_id());
    row._idEnd = ipc::monotonic_ns();
    row._librarySequence = id._sequence;
    row._incarnation = id._producer._incarnation;
    MessageHeader header;
    header._schema = endpoints._schema;
    header._payloadBytes = bytes.size();
    const MessageView message{header, bytes};
    std::array<DestinationOutcome, max_destinations> destinations;
    row._callBegin = ipc::monotonic_ns();
    for (;;)
    {
      const auto begin = ipc::monotonic_ns();
      const auto report = endpoints._publishing->publish(id, message, destinations);
      const auto end = ipc::monotonic_ns();
      row._apiNs += end - begin;
      if (report._error != ErrorCode::None)
      {
        throw BenchmarkFailure{Error{report._error, "Public Publishing returned an operation error", "benchmark.publish"}};
      }
      require(report._publication == id && report._destinations.size() == endpoints._queues.size(),
              "Public Publishing omitted the publication or a destination");
      if constexpr (Partial)
      {
        // The unmeasured priming record fills one credit on each withheld
        // route. Every other route reserves enough space for the entire burst.
        const auto held = row._sequence == 1 ? 0 : options._heldDestinations;
        const auto status = held == 0 ? PublicationStatus::Accepted :
            (held == options._destinations ? PublicationStatus::Rejected : PublicationStatus::Partial);
        require(report._status == status, "Partial transport did not observe the planned credit state");
        std::uint64_t acceptedMask{};
        for (std::size_t index = 0; index < endpoints._queues.size(); ++index)
        {
          const auto& destination = report._destinations[index];
          require(destination._queue == endpoints._queues[index], "Partial Publishing changed destination order");
          if (index < held)
          {
            require(destination._status == DestinationStatus::Rejected &&
                        destination._reason == ErrorCode::QueueFull && !destination._queueSequence,
                    "Withheld destination must report full credit and no sequence");
          }
          else
          {
            require(destination._status == DestinationStatus::Accepted &&
                        destination._reason == ErrorCode::None && destination._queueSequence == row._sequence,
                    "Eligible destination must accept with its own next Queue sequence");
            acceptedMask |= std::uint64_t{1} << index;
          }
        }
        // Partial producer sidecars use the route word for the accepted mask.
        row._destination = acceptedMask;
        row._callEnd = end;
        row._successfulNs = end - begin;
        return;
      }
      if (report._status == PublicationStatus::Accepted)
      {
        for (std::size_t index = 0; index < endpoints._queues.size(); ++index)
        {
          const auto& destination = report._destinations[index];
          require(destination._queue == endpoints._queues[index] && destination._status == DestinationStatus::Accepted &&
                      destination._reason == ErrorCode::None && destination._queueSequence == row._sequence,
                  "Public Publishing returned an unexpected accepted destination");
        }
        row._callEnd = end;
        row._successfulNs = end - begin;
        return;
      }
      require(report._status == PublicationStatus::Rejected &&
                  std::ranges::all_of(report._destinations, [](const auto& destination)
                  {
                    return destination._status == DestinationStatus::Rejected && !destination._queueSequence;
                  }) && std::ranges::any_of(report._destinations, [](const auto& destination)
                  {
                    return destination._reason == ErrorCode::QueueFull;
                  }),
              "Unexpected or uncertain public Publishing outcome");
      count_retry(row, deadline);
    }
  }

  void send_nanomsg(Endpoints& endpoints, Observations& rows, Observation& logical, std::span<const std::byte> bytes,
      std::uint64_t deadline)
  {
    // Each socket has exactly one receiver. All copies retain the same
    // logical-send start, and the socket calls retain separate cost boundaries.
    logical._callBegin = ipc::monotonic_ns();
    for (std::size_t index = 0; index < endpoints._sockets.size(); ++index)
    {
      Observation edge = logical;
      edge._destination = index + 1;
      edge._retries = 0;
      edge._apiNs = 0;
      edge._successfulNs = 0;
      edge._callBegin = ipc::monotonic_ns();
      for (;;)
      {
        const auto begin = ipc::monotonic_ns();
        const auto sent = ::nn_send(endpoints._sockets[index]->fd(), bytes.data(), bytes.size(), NN_DONTWAIT);
        const auto end = ipc::monotonic_ns();
        edge._apiNs += end - begin;
        if (sent >= 0)
        {
          require(static_cast<std::size_t>(sent) == bytes.size(), "nanomsg short send");
          edge._callEnd = end;
          edge._completed = end;
          edge._successfulNs = end - begin;
          break;
        }
        require(::nn_errno() == EAGAIN || ::nn_errno() == EINTR, "nanomsg send failed");
        count_retry(edge, deadline);
      }
      logical._retries += edge._retries;
      logical._apiNs += edge._apiNs;
      logical._successfulNs += edge._successfulNs;
      logical._callEnd = edge._callEnd;
      rows.append(edge);
    }
  }

  template <bool Partial>
  void produce(const Options& options, Endpoints& endpoints, Observations& rows, std::span<std::byte> bytes,
      std::uint64_t first, std::uint64_t end, std::uint64_t scheduled, std::uint64_t deadline)
  {
    for (auto sequence = first; sequence < end; ++sequence)
    {
      Observation row;
      row._sequence = sequence;
      row._logicalStart = ipc::monotonic_ns();
      // This is a finite unpaced cohort. T0 is the earliest release time for
      // every measured message, while logical start retains actual admission.
      row._scheduled = scheduled ? scheduled : row._logicalStart;
      ipc::fill_payload(bytes, sequence, row._scheduled, row._logicalStart);
      row._hash = ipc::payload_hash(bytes);
      if constexpr (Partial)
      {
        send_native<true>(options, endpoints, row, bytes, deadline);
      }
      else if (options.is_nanomsg())
      {
        send_nanomsg(endpoints, rows, row, bytes, deadline);
      }
      else
      {
        send_native<false>(options, endpoints, row, bytes, deadline);
      }
      row._completed = row._callEnd;
      rows.append(row);
    }
  }

  void pull_nanomsg(Endpoints& endpoints, Observation& row, std::span<std::byte> bytes, std::uint64_t deadline)
  {
    row._callBegin = ipc::monotonic_ns();
    for (;;)
    {
      const auto begin = ipc::monotonic_ns();
      const auto count = ::nn_recv(endpoints._sockets.front()->fd(), bytes.data(), bytes.size(), NN_DONTWAIT);
      const auto end = ipc::monotonic_ns();
      row._apiNs += end - begin;
      if (count >= 0)
      {
        require(static_cast<std::size_t>(count) == bytes.size(), "Unexpected nanomsg payload length");
        row._callEnd = end;
        row._successfulNs = end - begin;
        return;
      }
      require(::nn_errno() == EAGAIN || ::nn_errno() == EINTR, "nanomsg receive failed");
      count_retry(row, deadline);
    }
  }

  ReceiveResult pull_native(Endpoints& endpoints, Observation& row, std::uint64_t deadline)
  {
    row._callBegin = ipc::monotonic_ns();
    for (;;)
    {
      const auto begin = ipc::monotonic_ns();
      auto result = endpoints._source->receive();
      const auto end = ipc::monotonic_ns();
      row._apiNs += end - begin;
      if (const auto* error = std::get_if<Error>(&result))
      {
        throw BenchmarkFailure{*error};
      }
      if (!std::holds_alternative<ReceiveTimeout>(result))
      {
        row._callEnd = end;
        row._successfulNs = end - begin;
        return result;
      }
      count_retry(row, deadline);
    }
  }

  void consume(const Options& options, Endpoints& endpoints, Observations& rows, std::span<std::byte> buffer,
      std::uint64_t first, std::uint64_t end, std::uint64_t scheduled, std::uint64_t deadline,
      std::array<std::uint64_t, 2>& pause)
  {
    for (auto sequence = first; sequence < end; ++sequence)
    {
      if (scheduled != 0 && options._actor == options._destinations && options._pauseAt != 0 &&
          sequence == first + options._pauseAt - 1)
      {
        pause[0] = ipc::monotonic_ns();
        pause[1] = ipc::wait_until(ipc::deadline_ns(pause[0], options._pauseMs), deadline);
      }
      Observation row;
      row._sequence = sequence;
      row._destination = options._actor;
      std::optional<DeliveryToken> token;
      std::span<const std::byte> bytes = buffer;
      if (options.is_nanomsg())
      {
        pull_nanomsg(endpoints, row, buffer, deadline);
      }
      else
      {
        const auto result = pull_native(endpoints, row, deadline);
        const auto* message = std::get_if<MessageView>(&result);
        if (const auto* delivery = std::get_if<Delivery>(&result))
        {
          token = delivery->_token;
          message = &delivery->_message;
        }
        require(message && token.has_value() == options.is_required(), "Native receive failed or returned a gap");
        const auto& header = message->_header;
        require(header._queue == endpoints._queues.front() && header._queueSequence == sequence &&
                    header._schema == endpoints._schema && header._publication._producer._task == endpoints._producer,
                "Wrong native destination, sequence, schema or producer");
        row._librarySequence = header._publication._sequence;
        row._incarnation = header._publication._producer._incarnation;
        row._queueSequence = *header._queueSequence;
        bytes = message->_payload;
      }
      const auto envelope = ipc::validate_payload(bytes, sequence);
      require(bytes.size() == options._payloadBytes && envelope._scheduledNs <= envelope._logicalStartNs &&
                  envelope._logicalStartNs <= row._callEnd && (!scheduled || scheduled == envelope._scheduledNs),
              "Received payload size or shared clock boundary differs");
      row._scheduled = envelope._scheduledNs;
      row._logicalStart = envelope._logicalStartNs;
      row._hash = ipc::payload_hash(bytes);
      row._completed = ipc::monotonic_ns();
      if (token)
      {
        value(endpoints._source->acknowledge(*token));
        row._acknowledged = ipc::monotonic_ns();
      }
      rows.append(row);
    }
  }

  std::string clock_metadata()
  {
    const auto begin = ipc::monotonic_ns();
    std::uint64_t end = begin;
    for (int i = 0; i < 256; ++i)
    {
      end = ipc::monotonic_ns();
    }
    return "\"clock\":\"CLOCK_MONOTONIC\",\"clock_resolution_ns\":" +
        std::to_string(ipc::clock_resolution_ns()) + ",\"clock_read_mean_ns\":" + std::to_string((end - begin) / 256);
  }

  void peer(const Options& options)
  {
    const bool producer = options._role == "producer";
    const bool withheld = !producer && options._actor <= options._heldDestinations;
    Endpoints endpoints{options, producer};
    Observations rows{options};
    std::array<std::byte, 1024> buffer{};
    auto bytes = std::span{buffer}.first(static_cast<std::size_t>(options._payloadBytes));
    std::string metadata = clock_metadata();
    if (options.is_nanomsg())
    {
      metadata += ",\"socket_buffers\":[";
      for (std::size_t i = 0; i < endpoints._sockets.size(); ++i)
      {
        if (i != 0)
        {
          metadata += ',';
        }
        const auto& socket = *endpoints._sockets[i];
        metadata += "{\"requested\":" + std::to_string(socket_buffer_bytes) + ",\"send\":" +
            std::to_string(socket.send_bytes()) + ",\"receive\":" + std::to_string(socket.receive_bytes()) + '}';
      }
      metadata += ']';
    }
    event(options, "READY", metadata);
    auto next = ipc::read_command();
    while (next._cmd == "CLOCK")
    {
      event(options, "CLOCK", "\"clock_ns\":" + std::to_string(ipc::monotonic_ns()) +
          ",\"nonce\":" + std::to_string(next._nonce));
      next = ipc::read_command();
    }
    require(next._cmd == "PRELOAD", "Expected PRELOAD barrier");
    std::array<std::uint64_t, 2> pause{};
    const auto work = [&](std::uint64_t first, std::uint64_t end, std::uint64_t scheduled, std::uint64_t deadline)
    {
      if (producer)
      {
        if (options.is_partial())
        {
          produce<true>(options, endpoints, rows, bytes, first, end, scheduled, deadline);
        }
        else
        {
          produce<false>(options, endpoints, rows, bytes, first, end, scheduled, deadline);
        }
      }
      else
      {
        consume(options, endpoints, rows, bytes, first, end, scheduled, deadline, pause);
      }
    };
    work(1, options._history + 1, 0, ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs));
    event(options, "PRELOADED");
    require(ipc::read_command()._cmd == "READY", "Expected warmup barrier");
    if (!withheld)
    {
      work(options._history + 1, options._history + options._warmup + 1, 0,
          ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs));
    }
    event(options, "WARM");
    next = ipc::read_command();
    require(next._cmd == "START" && next._t0Ns != 0, "Expected measured START barrier");
    const auto dispatch = ipc::monotonic_ns();
    const auto deadline = ipc::deadline_ns(next._t0Ns, options._budgetMs);
    const auto active = ipc::wait_until(next._t0Ns, deadline);
    const auto before = ipc::process_resources();
    if (!withheld)
    {
      work(options._history + options._warmup + 1, options.total() + 1, next._t0Ns, deadline);
    }
    const auto end = ipc::monotonic_ns();
    const auto resources = ipc::resource_difference(ipc::process_resources(), before);
    const auto threads = ipc::thread_count();
    event(options, "DONE", "\"t0_ns\":" + std::to_string(next._t0Ns) +
        ",\"start_received_ns\":" + std::to_string(dispatch) + ",\"active_start_ns\":" + std::to_string(active) +
        ",\"end_ns\":" + std::to_string(end) + ",\"user_ns\":" + std::to_string(resources._userNs) +
        ",\"system_ns\":" + std::to_string(resources._systemNs) + ",\"minor_faults\":" + std::to_string(resources._minorFaults) +
        ",\"major_faults\":" + std::to_string(resources._majorFaults) + ",\"peak_rss_bytes\":" +
        std::to_string(ipc::peak_rss_bytes()) + ",\"threads\":" + (threads ? std::to_string(*threads) : "null") +
        ",\"pause_begin_ns\":" + std::to_string(pause[0]) + ",\"pause_end_ns\":" + std::to_string(pause[1]));
    if (options.is_partial())
    {
      require(ipc::read_command()._cmd == "DRAIN", "Expected post-measurement DRAIN barrier");
      if (withheld)
      {
        work(1, 2, 0, ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs));
      }
      if (!producer)
      {
        require(std::holds_alternative<ReceiveTimeout>(endpoints._source->receive()),
                "A destination retained a delivery outside the expected acceptance population");
      }
      event(options, "DRAINED", "\"priming_deliveries\":" + std::to_string(withheld ? 1 : 0) +
          ",\"drain_end_ns\":" + std::to_string(ipc::monotonic_ns()));
    }
    require(ipc::read_command()._cmd == "FINISH", "Expected FINISH barrier");
    rows.flush();
  }
}

int main(int argc, char** argv)
{
  try
  {
    const auto options = options_from(argc, argv);
    if (options._role == "setup")
    {
      setup(options);
    }
    else
    {
      peer(options);
    }
    return 0;
  }
  catch (const BenchmarkFailure& failure)
  {
    std::cerr << "Publishing benchmark error " << static_cast<int>(failure._error._code) << ": "
              << failure._error._message << '\n';
  }
  catch (const std::exception& failure)
  {
    std::cerr << failure.what() << '\n';
  }
  return 1;
}
