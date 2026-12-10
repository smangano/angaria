// Public multi-input Source comparison. All participating roles are separately
// executed processes; stdin/stdout carry control, never application traffic.
#include "ipc_comparison_support.h"
#include "build_version.h"
#include "angaria/log.h"

#include <nanomsg/nn.h>
#include <nanomsg/pipeline.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

#include <sys/stat.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <mach/mach.h>
#endif

namespace
{
  using namespace angaria;
  using namespace angaria::benchmarks;
  namespace ipc = angaria::benchmarks::ipc;
  constexpr std::uint64_t packet_magic = 0x414e475351534d31ULL;
  constexpr std::size_t packet_header_bytes = 40;
  constexpr std::size_t row_words = 12;
  // The sidecar has explicit little-endian words, independently decoded by
  // the collector. Producer rows: input, Queue sequence, logical start, ID end,
  // accepted send end, Publication sequence/incarnation, payload hash,
  // backpressure count, status-lookup count, uncertain-send count, first
  // send-call start (credit study) or zero.
  // Consumer rows: input, Queue sequence, logical start, receive end, verified
  // end, ACK end (zero in None/nanomsg), Publication sequence/incarnation,
  // payload hash, global delivery ordinal, empty-probe count, successful
  // receive-call start (credit study) or zero.
  using Row = std::array<std::uint64_t, row_words>;

  struct Options
  {
    std::string _role;
    std::string _profile;
    std::string _layout;
    std::filesystem::path _directory;
    std::filesystem::path _output;
    std::uint64_t _inputs{1};
    std::uint64_t _messages{16384};
    std::uint64_t _warmup{4096};
    std::uint64_t _payloadBytes{64};
    std::uint64_t _ringSlots{8};
    std::uint64_t _actor{};
    std::uint64_t _budgetMs{60000};
    std::uint64_t _skew{1};
    std::uint64_t _burstGapUs{};
    std::uint64_t _burstMessages{8};
    std::uint64_t _offerRate{};
    std::optional<std::size_t> _queueFullYieldAfter;
    std::string _receiveWait;
    std::uint64_t _receiveSliceUs{};
    std::string _sendWait;
    std::uint64_t _receiveStallUs{};
    std::optional<std::uint64_t> _randomSeed;
    std::uint64_t _segmentBytes{};
    bool _storageSnapshot{};
    bool _diskLimited{};
    bool _memoryStudy{};
  };

  bool is_nanomsg(const Options& options)
  {
    return options._profile == "nanomsg";
  }

  bool is_ephemeral(const Options& options)
  {
    return options._profile == "ephemeral-none";
  }

  bool acknowledged(const Options& options)
  {
    return options._profile.ends_with("-required");
  }

  std::uint64_t measured_messages(const Options& options, std::uint64_t input)
  {
    return input == 0 ? options._messages : 1 + (options._messages - 1) / options._skew;
  }

  std::uint64_t measurement_total(const Options& options)
  {
    return options._messages + (options._inputs - 1) * measured_messages(options, 1);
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
      else if (name == "--layout")
      {
        options._layout = argument;
      }
      else if (name == "--directory")
      {
        options._directory = argument;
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
      else if (name == "--ring-slots")
      {
        options._ringSlots = parse_count(argument, name);
      }
      else if (name == "--actor")
      {
        options._actor = parse_count(argument, name);
      }
      else if (name == "--budget-ms")
      {
        options._budgetMs = parse_count(argument, name);
      }
      else if (name == "--skew")
      {
        options._skew = parse_count(argument, name);
      }
      else if (name == "--random-seed")
      {
        options._randomSeed = parse_count(argument, name);
      }
      else if (name == "--receive-wait")
      {
        options._receiveWait = argument;
      }
      else if (name == "--receive-slice-us")
      {
        options._receiveSliceUs = parse_count(argument, name);
        require(options._receiveSliceUs > 0, "Specify a positive receive slice");
      }
      else if (name == "--burst-gap-us")
      {
        options._burstGapUs = parse_count(argument, name);
      }
      else if (name == "--burst-messages")
      {
        options._burstMessages = parse_count(argument, name);
      }
      else if (name == "--offer-rate")
      {
        options._offerRate = parse_count(argument, name);
        require(options._offerRate > 0, "Specify a positive offer rate");
      }
      else if (name == "--queue-full-yield-after")
      {
        const auto interval = parse_count(argument, name);
        require(interval > 0 && interval <= std::numeric_limits<std::size_t>::max(),
                "Specify a positive QueueFull yield interval that fits size_t");
        options._queueFullYieldAfter = static_cast<std::size_t>(interval);
      }
      else if (name == "--send-wait")
      {
        options._sendWait = argument;
      }
      else if (name == "--receive-stall-us")
      {
        options._receiveStallUs = parse_count(argument, name);
      }
      else if (name == "--segment-bytes")
      {
        options._segmentBytes = parse_count(argument, name);
        require(options._segmentBytes > 0, "Specify a positive producer segment size");
      }
      else if (name == "--storage-snapshot")
      {
        require(argument == "1", "Enable the producer storage snapshot with 1");
        options._storageSnapshot = true;
      }
      else if (name == "--disk-limited")
      {
        require(argument == "1", "Enable disk-limited producer storage with 1");
        options._diskLimited = true;
      }
      else if (name == "--memory-study")
      {
        require(argument == "1", "Enable the bounded sidecar and RSS sampling with 1");
        options._memoryStudy = true;
      }
      else
      {
        require(false, "Unknown Source comparison option");
      }
    }
    require(options._role == "setup" || options._role == "producer" || options._role == "consumer", "Unknown role");
    require(options._profile == "rr-none" || options._profile == "rr-required" ||
                options._profile == "strict-none" || options._profile == "strict-required" ||
                options._profile == "fair-none" || options._profile == "fair-required" ||
                options._profile == "weighted-none" || options._profile == "weighted-required" ||
                is_ephemeral(options) || is_nanomsg(options), "Unknown profile");
    require(!options._profile.starts_with("weighted-") || options._randomSeed.has_value(),
            "WeightedRandom comparisons require an explicit seed");
    require(options._layout == "shared" || options._layout == "distinct", "Unknown producer layout");
    require(options._inputs == 1 || options._inputs == 2 || options._inputs == 4 || options._inputs == 8,
            "Use 1, 2, 4 or 8 Source inputs");
    require(options._messages > 0 && options._messages <= 262144 && options._warmup <= 65536 &&
                options._payloadBytes >= 64 && options._payloadBytes <= 4096 && options._payloadBytes % 8 == 0 &&
                options._ringSlots > 0 && options._ringSlots <= 65536 && options._budgetMs > 0 &&
                options._budgetMs <= 600000 && options._skew > 0 && options._skew <= 255 &&
                !options._directory.empty(), "Invalid finite comparison bounds");
    require(options._actor < options._inputs && (options._layout != "shared" || options._actor == 0),
            "Actor does not own this producer layout");
    require(options._role == "setup" || !options._output.empty(), "A worker requires a raw sidecar path");
    require(options._receiveWait.empty() || (is_nanomsg(options) ? options._receiveWait == "nanomsg" :
                options._receiveWait == "spin" || options._receiveWait == "eventfd"), "Invalid receive wait policy");
    require(options._receiveSliceUs <= 100000 && (options._receiveSliceUs == 0 ||
                (!is_nanomsg(options) && !options._receiveWait.empty())), "Invalid receive slice");
    require(options._burstMessages > 0 && options._burstMessages <= 4096 && options._burstGapUs <= 100000 &&
                (options._burstGapUs == 0 || (options._layout == "distinct" && options._skew == 1 &&
                    options._burstGapUs * (1 + (options._messages - 1) / options._burstMessages) <
                        options._budgetMs * 1000)), "Invalid sparse burst schedule");
    require(options._offerRate == 0 || (options._offerRate <= ipc::nanoseconds_per_second &&
                options._inputs == 1 && options._layout == "distinct" && options._burstGapUs == 0 &&
                options._messages * ipc::nanoseconds_per_second / options._offerRate <
                    options._budgetMs * ipc::nanoseconds_per_millisecond), "Invalid uniform offer schedule");
    require(options._sendWait.empty() ||
                ((options._sendWait == "retry" || options._sendWait == "owning-retry" || options._sendWait == "native") &&
                 !is_nanomsg(options) && options._inputs == 1 && options._layout == "distinct" &&
                 !options._receiveWait.empty() && (options._burstGapUs == 0 || options._receiveSliceUs != 0)),
            "Invalid credit comparison lane");
    require(options._receiveStallUs <= 100000 &&
                (options._receiveStallUs == 0 || (!options._sendWait.empty() && options._ringSlots == 1 &&
                  options._messages * options._receiveStallUs < options._budgetMs * 1000)), "Invalid credit release schedule");
    require(!options._queueFullYieldAfter || (!is_nanomsg(options) && options._sendWait != "native"),
            "QueueFull yield intervals require a nonblocking Angaria producer");
    require(!is_ephemeral(options) || (options._inputs == 1 && options._layout == "distinct" &&
                options._sendWait.empty() && (options._receiveWait.empty() || options._receiveWait == "spin")),
            "The ephemeral comparison uses one distinct Queue with immediate sends and Spin receive");
    require(!options._segmentBytes || (!is_ephemeral(options) && !is_nanomsg(options)),
            "Only recorded producers can use segment storage");
    require(!options._storageSnapshot || (options._inputs == 1 && options._layout == "distinct" && !is_ephemeral(options)),
            "A storage snapshot needs the single-input recorded or nanomsg lane");
    require(!options._diskLimited || (options._segmentBytes && options._profile == "strict-none" &&
                options._inputs == 1 && options._layout == "distinct"),
            "Disk-limited storage needs a segmented reliable direct Queue with acknowledgment None");
    require(!options._memoryStudy || (options._storageSnapshot && options._messages >= 4 && options._inputs == 1),
            "Memory sampling needs the single-input storage lane and at least four measured messages");
    return options;
  }

  std::string producer_name(const Options& options, std::uint64_t input)
  {
    return options._layout == "shared" ? "Producer" : "Producer" + std::to_string(input);
  }

  std::string queue_name(std::uint64_t input)
  {
    return "Input" + std::to_string(input);
  }

  void event(const Options& options, std::string_view name, SessionId session = {},
             TaskClaim claim = {}, const std::string& more = {})
  {
    std::string line = "{\"event\":" + ipc::json_string(name) + ",\"role\":" + ipc::json_string(options._role) +
        ",\"profile\":" + ipc::json_string(options._profile) + ",\"layout\":" + ipc::json_string(options._layout) +
        ",\"inputs\":" + std::to_string(options._inputs) + ",\"actor\":" + std::to_string(options._actor) +
        ",\"messages\":" + std::to_string(options._messages) + ",\"warmup\":" + std::to_string(options._warmup) +
        ",\"payload_bytes\":" + std::to_string(options._payloadBytes) + ",\"ring_slots\":" + std::to_string(options._ringSlots) +
        ",\"budget_ms\":" + std::to_string(options._budgetMs) + ",\"skew\":" + std::to_string(options._skew) +
        ",\"pid\":" + std::to_string(::getpid()) +
        ",\"version\":" + ipc::json_string(detail::framework_version) +
        ",\"clock\":\"CLOCK_MONOTONIC\",\"clock_resolution_ns\":" + std::to_string(ipc::clock_resolution_ns()) +
        ",\"session_high\":" + std::to_string(session._high) + ",\"session_low\":" + std::to_string(session._low) +
        ",\"task\":" + std::to_string(static_cast<std::uint16_t>(claim._task)) +
        ",\"incarnation\":" + std::to_string(claim._incarnation) +
        ",\"nanomsg_version\":" + ipc::json_string(ANGARIA_NANOMSG_VERSION) +
        ",\"nanomsg_commit\":" + ipc::json_string(ANGARIA_NANOMSG_COMMIT) +
        ",\"nanomsg_archive_sha256\":" + ipc::json_string(ANGARIA_NANOMSG_ARCHIVE_SHA256) +
        ",\"socket_buffer_bytes\":131072,\"row_bytes\":96,\"instrumentation_enabled\":false";
    if (options._randomSeed)
    {
      line += ",\"random_seed\":" + std::to_string(*options._randomSeed);
    }
    if (!options._receiveWait.empty())
    {
      line += ",\"receive_wait\":" + ipc::json_string(options._receiveWait) +
          ",\"burst_gap_us\":" + std::to_string(options._burstGapUs) +
          ",\"burst_messages\":" + std::to_string(options._burstMessages);
    }
    if (options._receiveSliceUs)
    {
      line += ",\"receive_slice_us\":" + std::to_string(options._receiveSliceUs);
    }
    if (options._offerRate)
    {
      line += ",\"offer_rate\":" + std::to_string(options._offerRate);
    }
    if (options._queueFullYieldAfter)
    {
      line += ",\"queue_full_yield_after\":" + std::to_string(*options._queueFullYieldAfter);
    }
    if (options._segmentBytes)
    {
      line += ",\"segment_bytes\":" + std::to_string(options._segmentBytes);
    }
    if (options._storageSnapshot)
    {
      line += ",\"storage_snapshot\":1";
    }
    if (options._diskLimited)
    {
      line += ",\"disk_limited\":1";
    }
    if (options._memoryStudy)
    {
      line += ",\"memory_study\":1";
    }
    if (!options._sendWait.empty())
    {
      line += ",\"send_wait\":" + ipc::json_string(options._sendWait) +
          ",\"receive_stall_us\":" + std::to_string(options._receiveStallUs);
    }
    if (!more.empty())
    {
      line += ',' + more;
    }
    ipc::write_record(line + '}');
  }

  void fill_packet(std::span<std::byte> bytes, std::uint64_t input, std::uint64_t sequence,
                   std::uint64_t logicalStart)
  {
    detail::write_unsigned_le(bytes, 0, packet_magic);
    detail::write_unsigned_le(bytes, 8, input);
    detail::write_unsigned_le(bytes, 16, sequence);
    detail::write_unsigned_le(bytes, 24, logicalStart);
    detail::write_unsigned_le<std::uint64_t>(bytes, 32, 1);
    for (std::size_t index = packet_header_bytes; index != bytes.size(); ++index)
    {
      bytes[index] = static_cast<std::byte>((input * 17 + sequence * 31 + index) & 255);
    }
  }

  void validate_packet(std::span<const std::byte> bytes, std::uint64_t inputs)
  {
    require(bytes.size() >= packet_header_bytes && detail::read_unsigned_le<std::uint64_t>(bytes, 0) == packet_magic &&
                detail::read_unsigned_le<std::uint64_t>(bytes, 32) == 1, "Invalid Source packet envelope");
    const auto input = detail::read_unsigned_le<std::uint64_t>(bytes, 8);
    const auto sequence = detail::read_unsigned_le<std::uint64_t>(bytes, 16);
    require(input < inputs && sequence > 0, "Invalid input or Queue sequence");
    for (std::size_t index = packet_header_bytes; index != bytes.size(); ++index)
    {
      require(bytes[index] == static_cast<std::byte>((input * 17 + sequence * 31 + index) & 255),
              "Source packet body changed");
    }
  }

  class Rows
  {
  public:
    Rows(std::filesystem::path path, std::uint64_t count, bool streamRows)
        : _path(std::move(path)), _limit(count)
    {
      if (streamRows)
      {
        _stream.open(_path, std::ios::binary | std::ios::trunc);
        write_header(_stream, 0);
      }
      _rows.reserve(static_cast<std::size_t>(streamRows ? stream_batch_size : count));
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
      require(_count < _limit, "Raw sidecar reservation exhausted");
      _rows.push_back(row);
      ++_count;
      if (_stream.is_open() && _rows.size() == stream_batch_size)
      {
        write_rows(_stream);
        _rows.clear();
      }
    }
    void flush()
    {
      if (_flushed)
      {
        return;
      }
      if (_stream.is_open())
      {
        write_rows(_stream);
        _stream.seekp(0);
        write_header(_stream, _count);
        _stream.close();
        require(!_stream.fail(), "Cannot finish raw Source sample sidecar");
      }
      else
      {
        std::ofstream stream{_path, std::ios::binary | std::ios::trunc};
        write_header(stream, _count);
        write_rows(stream);
      }
      _flushed = true;
    }

  private:
    // Long runs stream bounded batches for occupancy sampling. The matched
    // latency runs still retain all timing rows in RAM until after FINISH.
    static constexpr std::uint64_t stream_batch_size = 256;

    static void write_header(std::ofstream& stream, std::uint64_t rows)
    {
      require(stream.good(), "Cannot open raw Source sample sidecar");
      std::array<std::byte, 16> header{};
      constexpr std::string_view magic{"ANGASRC1"};
      for (std::size_t index = 0; index != magic.size(); ++index)
      {
        header[index] = static_cast<std::byte>(magic[index]);
      }
      detail::write_unsigned_le<std::uint64_t>(header, 8, rows);
      stream.write(reinterpret_cast<const char*>(header.data()), static_cast<std::streamsize>(header.size()));
      require(stream.good(), "Cannot write raw Source sample header");
    }

    void write_rows(std::ofstream& stream) const
    {
      std::array<std::byte, row_words * 8> bytes{};
      for (const auto& row : _rows)
      {
        for (std::size_t index = 0; index != row.size(); ++index)
        {
          detail::write_unsigned_le(bytes, index * 8, row[index]);
        }
        stream.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
      }
      require(stream.good(), "Cannot write raw Source sample sidecar");
    }

    std::filesystem::path _path;
    std::uint64_t _limit{};
    std::uint64_t _count{};
    std::ofstream _stream;
    std::vector<Row> _rows;
    bool _flushed{};
  };

  class Socket
  {
  public:
    Socket(const Options& options, bool producer)
    {
      _fd = ::nn_socket(AF_SP, producer ? NN_PUSH : NN_PULL);
      require(_fd >= 0, "Cannot open nanomsg socket");
      try
      {
        const int linger = 0;
        const int buffer = 131072;
        require(::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_LINGER, &linger, sizeof(linger)) == 0 &&
                    ::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_SNDBUF, &buffer, sizeof(buffer)) == 0 &&
                    ::nn_setsockopt(_fd, NN_SOL_SOCKET, NN_RCVBUF, &buffer, sizeof(buffer)) == 0,
                "Cannot configure nanomsg socket");
        const auto address = "ipc://" + (options._directory / "source.ipc").string();
        const auto endpoint = producer ? ::nn_connect(_fd, address.c_str()) : ::nn_bind(_fd, address.c_str());
        require(endpoint >= 0, "Cannot bind/connect nanomsg IPC endpoint");
        if (producer)
        {
          wait(NN_POLLOUT, ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs));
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
    void wait(short direction, std::uint64_t deadline)
    {
      for (;;)
      {
        ipc::check_deadline(deadline);
        nn_pollfd poll{_fd, direction, 0};
        const auto result = ::nn_poll(&poll, 1, std::min(10, ipc::remaining_ms(deadline)));
        if (result < 0 && ::nn_errno() == EINTR)
        {
          continue;
        }
        require(result >= 0, "nanomsg readiness poll failed");
        if (result != 0 && (poll.revents & direction) != 0)
        {
          return;
        }
      }
    }

  private:
    int _fd{-1};
  };

  template <typename Descriptor>
  void set_producer_storage(Descriptor& descriptor, const Options& options)
  {
    if (options._segmentBytes == 0)
    {
      return;
    }
    if constexpr (requires { descriptor._producerLogSegmentBytes = options._segmentBytes; })
    {
      descriptor._producerLogSegmentBytes = options._segmentBytes;
    }
    else
    {
      require(false, "This revision does not support producer log segments");
    }
    if (options._diskLimited)
    {
      if constexpr (requires { descriptor._producerLogDiskLimited = true; })
      {
        descriptor._producerLogDiskLimited = true;
      }
      else
      {
        require(false, "This revision does not support disk-limited producer logs");
      }
    }
  }

  void setup(const Options& options)
  {
    if (is_nanomsg(options))
    {
      require(std::filesystem::create_directory(options._directory), "Temporary socket directory already exists");
      event(options, "SETUP");
      return;
    }
    const auto producers = options._layout == "shared" ? 1 : options._inputs;
    const auto perProducer = options._layout == "shared"
        ? options._warmup * options._inputs + measurement_total(options) : options._warmup + options._messages;
    // The immutable recording reserve includes every warmup and measured
    // publication, including all N writers sharing one producer stream.
    const auto recordBytes = ((160 + options._payloadBytes + 63) / 64) * 64;
    SessionOptions configuration;
    configuration._name = "Multi-input Source comparison";
    configuration._applicationVersion = "1";
    configuration._directory = options._directory;
    configuration._maxLogBytes = 64ULL * 1024 * 1024;
    configuration._producerLogPublications = std::max<std::uint64_t>(1024, perProducer);
    configuration._producerLogBytes = std::max<std::uint64_t>(64ULL * 1024 * 1024,
        4096 + configuration._producerLogPublications * recordBytes);
    if (options._segmentBytes && !options._diskLimited)
    {
      require(options._segmentBytes >= 4096 + recordBytes, "A producer extent cannot fit one sample record");
      const auto recordsPerExtent = (options._segmentBytes - 4096) / recordBytes;
      const auto extents = 1 + (configuration._producerLogPublications - 1) / recordsPerExtent;
      configuration._producerLogBytes = std::max(configuration._producerLogBytes,
          ipc::checked_add(4096, ipc::checked_multiply(extents, options._segmentBytes)));
    }
    require(configuration._producerLogBytes <= 512ULL * 1024 * 1024, "Finite producer reserve exceeds 512 MiB");
    configuration._defaults._ringCapacity = options._ringSlots;
    configuration._limits = CapacityLimits::empty().tasks(static_cast<std::uint32_t>(producers + 2))
        .queues(static_cast<std::uint32_t>(options._inputs)).source_sets(1)
        .memberships_per_set(static_cast<std::uint32_t>(options._inputs)).fields(1).message_schemas(1)
        .string_pool_bytes(16384);
    TaskDescriptor creator;
    creator._name = "Setup";
    auto created = value(Session::create(configuration, creator));
    auto registry = created._creator.registry();
    std::vector<TaskId> producersIds;
    for (std::uint64_t input = 0; input != producers; ++input)
    {
      TaskDescriptor descriptor;
      descriptor._name = producer_name(options, input);
      set_producer_storage(descriptor, options);
      producersIds.push_back(value(registry.register_task(descriptor)));
    }
    TaskDescriptor sink;
    sink._name = "Consumer";
    const auto consumer = value(registry.register_task(sink));
    SourceQueueSetDescriptor source;
    source._name = "Inputs";
    source._owner = consumer;
    source._wait = options._receiveWait == "eventfd" ? WaitPolicy::EventFd : WaitPolicy::Spin;
    source._selection = SelectionPolicy::Strict;
    if (options._profile.starts_with("rr-"))
    {
      source._selection = SelectionPolicy::RoundRobin;
    }
    else if (options._profile.starts_with("fair-"))
    {
      source._selection = SelectionPolicy::Fair;
    }
    else if (options._profile.starts_with("weighted-"))
    {
      source._selection = SelectionPolicy::WeightedRandom;
      source._randomSeed = options._randomSeed;
    }
    source._acknowledgment = acknowledged(options) ? AcknowledgmentMode::Required : AcknowledgmentMode::None;
    const auto sourceId = value(registry.register_source_set(source));
    if (source._randomSeed)
    {
      require(value(registry.describe_source_set(sourceId))._randomSeed == source._randomSeed,
              "WeightedRandom effective seed differs from the measured seed");
    }
    std::vector<QueueId> queues;
    for (std::uint64_t input = 0; input != options._inputs; ++input)
    {
      QueueDescriptor queue;
      queue._name = queue_name(input);
      queue._producer = producersIds[options._layout == "shared" ? 0 : input];
      queue._sourceSet = sourceId;
      queue._priority = static_cast<std::uint8_t>(input == 0 ? options._skew : 1);
      if (is_ephemeral(options))
      {
        queue._delivery = DeliveryPolicy::Ephemeral;
        queue._ephemeralPayloadBytes = options._payloadBytes;
      }
      queues.push_back(value(registry.register_queue(queue)));
    }
    FieldDescriptor word;
    word._id = FieldId{0xee000001};
    word._name = "Word";
    word._base = EFieldBase::BASE_UINT64;
    word._size = 8;
    const auto field = value(registry.register_field(word));
    MessageDescriptor message;
    message._name = "SourcePayload";
    message._schema = {MessageType{1}, 1};
    message._fields.assign(options._payloadBytes / 8, field);
    (void)value(registry.register_message(message));
    value(registry.activate_source_set(sourceId));
    for (const auto queue : queues)
    {
      value(registry.activate_queue(queue));
    }
    event(options, "SETUP", created._session.identity());
  }

  std::uint64_t begin_measurement(const Options& options, SessionId session, TaskClaim claim)
  {
    event(options, "WARM", session, claim);
    const auto command = ipc::read_command();
    require(command._cmd == "START", "Expected START after warmup");
    const auto deadline = ipc::deadline_ns(command._t0Ns, options._budgetMs);
    (void)ipc::spin_until(command._t0Ns, deadline);
    return command._t0Ns;
  }

  std::string resource_fields(const ipc::ProcessResources& resources, std::uint64_t start, std::uint64_t end,
                              std::uint64_t t0, std::uint64_t count, std::uint64_t acknowledgments)
  {
    return "\"phase_start_ns\":" + std::to_string(start) + ",\"phase_end_ns\":" + std::to_string(end) +
        ",\"t0_ns\":" + std::to_string(t0) + ",\"measured_count\":" + std::to_string(count) +
        ",\"acknowledgments\":" + std::to_string(acknowledgments) +
        ",\"user_ns\":" + std::to_string(resources._userNs) + ",\"system_ns\":" + std::to_string(resources._systemNs) +
        ",\"minor_faults\":" + std::to_string(resources._minorFaults) +
        ",\"major_faults\":" + std::to_string(resources._majorFaults);
  }

  std::string peak_rss_field(const Options& options)
  {
    return options._storageSnapshot ? ",\"peak_rss_bytes\":" + std::to_string(ipc::peak_rss_bytes()) : "";
  }

  std::uint64_t resident_bytes()
  {
#if defined(__APPLE__)
    mach_task_basic_info_data_t task{};
    mach_msg_type_number_t size = MACH_TASK_BASIC_INFO_COUNT;
    require(::task_info(::mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&task), &size) ==
                KERN_SUCCESS, "Cannot read process resident memory");
    return static_cast<std::uint64_t>(task.resident_size);
#else
    std::ifstream statm{"/proc/self/statm"};
    std::uint64_t totalPages{}, residentPages{};
    const auto pageBytes = ::sysconf(_SC_PAGESIZE);
    require(static_cast<bool>(statm >> totalPages >> residentPages) && pageBytes > 0 && residentPages <= totalPages,
            "Cannot read process resident memory");
    return ipc::checked_multiply(residentPages, static_cast<std::uint64_t>(pageBytes));
#endif
  }

  class MemorySamples
  {
  public:
    MemorySamples(const Options& options, std::uint64_t measured)
        : _enabled(options._memoryStudy), _measured(measured)
    {
    }

    void observe(std::uint64_t completed)
    {
      if (!_enabled || completed != _next)
      {
        return;
      }
      _samples[_count++] = {completed, ipc::monotonic_ns(), resident_bytes(), ipc::peak_rss_bytes()};
      _next = _count < _samples.size() ? _count * _measured / (_samples.size() - 1) : _measured + 1;
    }

    void write(const Options& options) const
    {
      if (!_enabled)
      {
        return;
      }
      require(_count == _samples.size(), "Long run did not collect all resident memory observations");
      auto path = options._output;
      path.replace_extension(".memory.json");
      std::ofstream output{path};
      output << "[";
      for (std::size_t index = 0; index != _count; ++index)
      {
        const auto& sample = _samples[index];
        output << (index == 0 ? "" : ",") << "{\"completed\":" << sample._completed
               << ",\"at_ns\":" << sample._observedNs << ",\"rss_bytes\":" << sample._residentBytes
               << ",\"peak_rss_bytes\":" << sample._peakBytes << "}";
      }
      output << "]\n";
      output.close();
      require(!output.fail(), "Cannot retain resident memory observations");
    }

  private:
    struct Sample
    {
      std::uint64_t _completed{};
      std::uint64_t _observedNs{};
      std::uint64_t _residentBytes{};
      std::uint64_t _peakBytes{};
    };

    bool _enabled{};
    std::uint64_t _measured{};
    std::uint64_t _next{};
    std::size_t _count{};
    std::array<Sample, 5> _samples{};
  };

  // Keep restart and historical reads outside the live transport timing.
  void write_history_probe(const Options& options, Session& session, TaskClaim previous)
  {
    const auto beginRestart = ipc::monotonic_ns();
    auto replacement = value(session.attach_task(producer_name(options, 0)));
    auto writer = value(replacement.open_writer(queue_name(0)));
    const auto beginLookup = ipc::monotonic_ns();
    const PublicationId first{previous, 1};
    auto accepted = value(replacement.publication_status(first));
    const auto beginCapture = ipc::monotonic_ns();
    require(replacement.claim()._incarnation > previous._incarnation &&
                accepted._status == AcceptanceStatus::Accepted && accepted._publication == first,
            "Producer replacement did not resolve the original publication");
    auto archive = value(LogArchive::capture_live(session));
    auto cursor = value(archive.publications());
    const auto beginReplay = ipc::monotonic_ns();
    const auto firstRecord = value(cursor.read_next());
    const auto end = ipc::monotonic_ns();
    require(firstRecord && firstRecord->_message._header._publication == first &&
                firstRecord->_message._payload.size() == options._payloadBytes,
            "Historical replay did not recover the first recorded sample");
    validate_packet(firstRecord->_message._payload, 1);
    require(detail::read_unsigned_le<std::uint64_t>(firstRecord->_message._payload, 16) == 1,
            "Historical replay did not preserve the first Queue sequence");
    auto path = options._output;
    path.replace_extension(".history.json");
    std::ofstream output{path};
    output << "{\"restart_ns\":" << beginLookup - beginRestart << ",\"oldest_lookup_ns\":" << beginCapture - beginLookup
           << ",\"archive_capture_ns\":" << beginReplay - beginCapture << ",\"first_replay_ns\":" << end - beginReplay
           << ",\"oldest_sequence\":1,\"replacement_incarnation\":" << replacement.claim()._incarnation
           << ",\"peak_rss_bytes\":" << ipc::peak_rss_bytes() << "}\n";
    output.close();
    require(!output.fail(), "Cannot retain producer replacement timing");
  }

  // Capture the raw control/header bytes and the first record header at the
  // end of the run. The replay script reads the actual extent and record
  // identities without an extra clock read or a filesystem call per send.
  void write_storage_snapshot(const Options& options, TaskClaim claim)
  {
    if (!options._storageSnapshot)
    {
      return;
    }
    auto outputPath = options._output;
    outputPath.replace_extension(".storage.json");
    std::ofstream output{outputPath, std::ios::binary};
    std::vector<std::filesystem::path> paths;
    if (!is_nanomsg(options))
    {
      const auto control = "producer-" + std::to_string(static_cast<std::uint16_t>(claim._task)) + ".messages.ang";
      for (const auto& entry : std::filesystem::directory_iterator(options._directory))
      {
        const auto name = entry.path().filename().string();
        if (name == control || name.starts_with(control + ".segment-") ||
            (options._diskLimited && name.starts_with(control + ".index-")))
        {
          paths.push_back(entry.path());
        }
      }
      require(!paths.empty(), "Recorded benchmark did not leave its producer storage files");
    }
    std::ranges::sort(paths);
    output << "{\"files\":[";
    bool first = true;
    for (const auto& path : paths)
    {
      struct stat file{};
      require(::lstat(path.c_str(), &file) == 0 && S_ISREG(file.st_mode) && file.st_size > 0 && file.st_blocks >= 0,
              "Cannot inspect the retained producer storage file");
      constexpr std::size_t prefixLimit = 4096 + 128;
      std::array<char, prefixLimit> prefix{};
      const auto prefixBytes = std::min(static_cast<std::uint64_t>(file.st_size), static_cast<std::uint64_t>(prefix.size()));
      std::ifstream input{path, std::ios::binary};
      require(static_cast<bool>(input.read(prefix.data(), static_cast<std::streamsize>(prefixBytes))),
              "Cannot read the producer storage header");
      output << (first ? "" : ",") << "{\"name\":" << ipc::json_string(path.filename().string())
             << ",\"file_bytes\":" << file.st_size
             << ",\"allocated_bytes\":" << ipc::checked_multiply(static_cast<std::uint64_t>(file.st_blocks), 512)
             << ",\"device\":" << static_cast<std::uint64_t>(file.st_dev)
             << ",\"inode\":" << static_cast<std::uint64_t>(file.st_ino)
             << ",\"prefix_hex\":\"";
      first = false;
      for (std::size_t index = 0; index < prefixBytes; ++index)
      {
        const auto byte = static_cast<unsigned char>(prefix[index]);
        output << detail::hex_digit(byte >> 4) << detail::hex_digit(byte);
      }
      output << "\"}";
    }
    output << "]}\n";
    output.close();
    require(static_cast<bool>(output), "Cannot save the producer storage snapshot");
  }

  // The same adapter source builds against the baseline headers, which expose
  // only immediate send. Only the candidate runs this explicitly selected lane.
  template <typename Writer>
  void wait_send(Writer& writer, Task& task, PublicationId publication, MessageView message,
                 QueueId queue, std::uint64_t sequence, std::uint64_t deadline, Row& sample)
  {
    if constexpr (requires { writer.send_wait(publication, message, std::chrono::nanoseconds{}); })
    {
      sample[11] = ipc::monotonic_ns();
      if (sample[11] >= deadline)
      {
        throw ipc::DeadlineExceeded{};
      }
      auto outcome = writer.send_wait(publication, message, std::chrono::nanoseconds{deadline - sample[11]});
      if (const auto* error = std::get_if<Error>(&outcome); error && error->_code == ErrorCode::OutcomeUnknown)
      {
        ++sample[10];
        ++sample[9];
        outcome = task.publication_status(publication);
      }
      sample[4] = ipc::monotonic_ns();
      const auto accepted = value(std::move(outcome));
      require(accepted._publication == publication && accepted._status == AcceptanceStatus::Accepted &&
                  accepted._destinations.size() == 1 && accepted._destinations.front()._queue == queue &&
                  accepted._destinations.front()._status == DestinationStatus::Accepted &&
                  accepted._destinations.front()._reason == ErrorCode::None &&
                  accepted._destinations.front()._queueSequence == sequence,
              "Bounded send did not accept into the expected Queue sequence");
    }
    else
    {
      throw std::invalid_argument("The selected benchmark runtime does not expose send_wait");
    }
  }

  void retry_owning_send(QueueWriter& writer, Task& task, PublicationId publication, MessageView message,
                        QueueId queue, std::uint64_t sequence, std::uint64_t deadline, Row& sample,
                        ipc::YieldAfterN& yieldOnFull)
  {
    sample[11] = ipc::monotonic_ns();
    for (;;)
    {
      ipc::check_deadline(deadline);
      auto sent = writer.send(publication, message);
      if (const auto* error = std::get_if<Error>(&sent);
          error && (error->_code == ErrorCode::OutcomeUnknown || error->_code == ErrorCode::IoError))
      {
        ++sample[10];
        ++sample[9];
        sent = task.publication_status(publication);
      }
      auto outcome = value(std::move(sent));
      require(outcome._publication == publication && outcome._destinations.size() == 1 &&
                  outcome._destinations.front()._queue == queue, "Owning send outcome has the wrong identity");
      const auto& destination = outcome._destinations.front();
      if (outcome._status == AcceptanceStatus::Accepted)
      {
        sample[4] = ipc::monotonic_ns();
        require(destination._status == DestinationStatus::Accepted && destination._reason == ErrorCode::None &&
                    destination._queueSequence == sequence, "Owning send accepted the wrong Queue sequence");
        return;
      }
      require(outcome._status == AcceptanceStatus::Rejected && destination._status == DestinationStatus::Rejected &&
                  destination._reason == ErrorCode::QueueFull && !destination._queueSequence,
              "Owning send did not report Queue credit exhaustion");
      ++sample[8];
      yieldOnFull();
    }
  }

  void produce(const Options& options)
  {
    const auto assigned = options._layout == "shared" ? options._inputs : 1;
    const auto measured = options._layout == "shared"
        ? measurement_total(options) : measured_messages(options, options._actor);
    Rows rows{options._output, assigned * options._warmup + measured, options._memoryStudy};
    std::optional<Session> session;
    std::optional<Task> task;
    std::vector<std::unique_ptr<Socket>> sockets;
    std::vector<QueueWriter> writers;
    std::optional<EphemeralQueueWriter> ephemeral;
    std::vector<QueueId> queues;
    SessionId identity{};
    TaskClaim claim{};
    SchemaId schema{};
    if (is_nanomsg(options))
    {
      sockets.reserve(assigned);
      for (std::uint64_t slot = 0; slot != assigned; ++slot)
      {
        sockets.push_back(std::make_unique<Socket>(options, true));
      }
    }
    else
    {
      session.emplace(value(Session::attach(options._directory)));
      identity = session->identity();
      task.emplace(value(session->attach_task(producer_name(options, options._actor))));
      claim = task->claim();
      auto registry = session->registry();
      schema = value(registry.find_message("SourcePayload", 1));
      if (is_ephemeral(options))
      {
        ephemeral.emplace(value(task->open_ephemeral_writer(queue_name(0))));
      }
      else
      {
        for (std::uint64_t slot = 0; slot != assigned; ++slot)
        {
          const auto input = options._layout == "shared" ? slot : options._actor;
          queues.push_back(value(registry.find_queue(queue_name(input))));
          writers.push_back(value(task->open_writer(queues.back())));
        }
      }
    }
    std::vector<std::byte> payload(options._payloadBytes);
    event(options, "READY", identity, claim);
    require(ipc::read_command()._cmd == "PRELOAD", "Expected PRELOAD before live warmup");
    ipc::YieldAfterN yieldOnFull{options._queueFullYieldAfter.value_or(1)};
    const auto send = [&](std::uint64_t input, std::uint64_t slot, std::uint64_t sequence, std::uint64_t deadline)
    {
      Row sample{};
      sample[0] = input;
      sample[1] = sequence;
      sample[2] = ipc::monotonic_ns();
      fill_packet(payload, input, sequence, sample[2]);
      sample[7] = ipc::payload_hash(payload);
      if (!sockets.empty())
      {
        sample[3] = sample[2];
        for (;;)
        {
          ipc::check_deadline(deadline);
          const auto sent = ::nn_send(sockets[slot]->fd(), payload.data(), payload.size(), NN_DONTWAIT);
          if (sent >= 0)
          {
            require(static_cast<std::size_t>(sent) == payload.size(), "Short nanomsg send");
            break;
          }
          const auto error = ::nn_errno();
          if (error == EINTR)
          {
            continue;
          }
          require(error == EAGAIN, "nanomsg send failed");
          ++sample[8];
          sockets[slot]->wait(NN_POLLOUT, deadline);
        }
      }
      else
      {
        const auto publication = value(ephemeral ? ephemeral->next_publication_id() : task->next_publication_id());
        sample[3] = ipc::monotonic_ns();
        sample[5] = publication._sequence;
        sample[6] = publication._producer._incarnation;
        MessageHeader header;
        header._schema = schema;
        header._payloadBytes = payload.size();
        const MessageView message{header, payload};
        if (ephemeral)
        {
          for (;;)
          {
            ipc::check_deadline(deadline);
            const auto result = ephemeral->send(publication, message);
            if (const auto* accepted = std::get_if<std::uint64_t>(&result))
            {
              require(*accepted == sequence, "Accepted ephemeral Queue sequence differs");
              break;
            }
            const auto& error = std::get<Error>(result);
            if (error._code != ErrorCode::QueueFull)
            {
              throw BenchmarkFailure{error};
            }
            ++sample[8];
            yieldOnFull();
          }
        }
        else if (options._sendWait == "native")
        {
          wait_send(writers[slot], *task, publication, message, queues[slot], sequence, deadline, sample);
        }
        else if (options._sendWait == "owning-retry")
        {
          retry_owning_send(writers[slot], *task, publication, message, queues[slot], sequence, deadline,
                            sample, yieldOnFull);
        }
        else
        {
          if (!options._sendWait.empty())
          {
            sample[11] = ipc::monotonic_ns();
          }
          std::array<DestinationOutcome, 1> destinations;
          for (;;)
          {
            ipc::check_deadline(deadline);
            auto report = writers[slot].send(publication, message, destinations);
            if (ipc::is_uncertain_public_send(report))
            {
              ++sample[10]; // One uncertain send, resolved using its original ID.
              ++sample[9];  // One public status lookup; ordinary acceptance uses none.
              report = task->publication_status(publication, destinations);
              check_report(report, publication, queues[slot]);
            }
            if (report._error == ErrorCode::None && report._status == PublicationStatus::Accepted)
            {
              if (!options._sendWait.empty())
              {
                sample[4] = ipc::monotonic_ns();
              }
              check_report(report, publication, queues[slot]);
              require(report._destinations.front()._queueSequence == sequence, "Accepted Queue sequence differs");
              break;
            }
            const auto full = report._error == ErrorCode::QueueFull ||
                (report._error == ErrorCode::None && report._status == PublicationStatus::Rejected &&
                 report._destinations.size() == 1 && report._destinations.front()._queue == queues[slot] &&
                 report._destinations.front()._reason == ErrorCode::QueueFull);
            require(full, "Public Source comparison send was not accepted or credit-rejected");
            ++sample[8];
            yieldOnFull();
          }
        }
      }
      if (options._sendWait.empty())
      {
        sample[4] = ipc::monotonic_ns();
      }
      rows.append(sample);
    };
    auto deadline = ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs);
    for (std::uint64_t sequence = 1; sequence <= options._warmup; ++sequence)
    {
      for (std::uint64_t slot = 0; slot != assigned; ++slot)
      {
        send(options._layout == "shared" ? slot : options._actor, slot, sequence, deadline);
      }
    }
    const auto t0 = begin_measurement(options, identity, claim);
    const auto resources = ipc::process_resources();
    const auto started = ipc::monotonic_ns();
    deadline = ipc::deadline_ns(t0, options._budgetMs);
    MemorySamples memory{options, measured};
    memory.observe(0);
    if (options._layout == "shared")
    {
      for (std::uint64_t offset = 0; offset != options._messages; ++offset)
      {
        send(0, 0, options._warmup + offset + 1, deadline);
        if (offset % options._skew == 0)
        {
          const auto sequence = options._warmup + offset / options._skew + 1;
          for (std::uint64_t slot = 1; slot != assigned; ++slot)
          {
            send(slot, slot, sequence, deadline);
          }
        }
      }
    }
    else
    {
      for (std::uint64_t offset = 0; offset != measured; ++offset)
      {
        if (options._offerRate != 0)
        {
          // Tight send intervals share one absolute schedule. A late send
          // keeps its actual start timestamp so the collector can measure lag.
          const auto planned = t0 + (offset + 1) * ipc::nanoseconds_per_second / options._offerRate;
          (void)ipc::spin_until(planned, deadline);
        }
        else if (options._burstGapUs != 0 && offset % options._burstMessages == 0)
        {
          // Start each measured burst at the same offered time on every lane.
          // The first burst has a quiet lead interval as well.
          const auto burst = 1 + offset / options._burstMessages;
          (void)ipc::wait_until(t0 + burst * options._burstGapUs * 1000, deadline);
        }
        send(options._actor, 0, options._warmup + offset + 1, deadline);
        memory.observe(offset + 1);
      }
    }
    const auto ended = ipc::monotonic_ns();
    const auto used = ipc::resource_difference(ipc::process_resources(), resources);
    event(options, "DONE", identity, claim,
        resource_fields(used, started, ended, t0, measured, 0) + peak_rss_field(options));
    // Both the socket and ephemeral generation remain live until the
    // receiver confirms its complete suffix. This barrier is outside timing.
    require(ipc::read_command()._cmd == "FINISH", "Expected FINISH after all roles completed");
    if (ephemeral)
    {
      value(ephemeral->close());
    }
    rows.flush();
    memory.write(options);
    if (options._memoryStudy && task)
    {
      writers.clear();
      task.reset();
      write_history_probe(options, *session, claim);
    }
    write_storage_snapshot(options, claim);
  }

  void consume(const Options& options)
  {
    const auto measured = measurement_total(options);
    Rows rows{options._output, options._inputs * options._warmup + measured, options._memoryStudy};
    std::optional<Session> session;
    std::optional<Task> task;
    std::optional<SourceQueueSet> source;
    std::optional<EphemeralSource> ephemeral;
    std::optional<Socket> socket;
    std::vector<QueueId> queues;
    std::vector<TaskId> producerIds;
    SessionId identity{};
    TaskClaim claim{};
    SchemaId schema{};
    if (is_nanomsg(options))
    {
      socket.emplace(options, false);
    }
    else
    {
      session.emplace(value(Session::attach(options._directory)));
      identity = session->identity();
      task.emplace(value(session->attach_task("Consumer")));
      claim = task->claim();
      auto registry = session->registry();
      schema = value(registry.find_message("SourcePayload", 1));
      for (std::uint64_t input = 0; input != options._inputs; ++input)
      {
        queues.push_back(value(registry.find_queue(queue_name(input))));
        producerIds.push_back(value(registry.find_task(producer_name(options, input))));
      }
      if (is_ephemeral(options))
      {
        ephemeral.emplace(value(task->open_ephemeral_source("Inputs")));
      }
      else
      {
        source.emplace(value(task->open_source_set("Inputs")));
      }
    }
    std::vector<std::byte> payload(options._payloadBytes);
    std::vector<std::uint64_t> received(options._inputs);
    std::uint64_t ordinal{};
    const auto receive = [&](std::uint64_t deadline)
    {
      Row sample{};
      std::optional<Delivery> delivery;
      std::optional<MessageView> message;
      for (;;)
      {
        ipc::check_deadline(deadline);
        if (socket)
        {
          const auto count = ::nn_recv(socket->fd(), payload.data(), payload.size(), NN_DONTWAIT);
          const auto ended = ipc::monotonic_ns();
          if (count >= 0)
          {
            require(static_cast<std::size_t>(count) == payload.size(), "Unexpected nanomsg packet size");
            sample[3] = ended;
            break;
          }
          const auto error = ::nn_errno();
          if (error == EINTR)
          {
            continue;
          }
          require(error == EAGAIN, "nanomsg receive failed");
          ++sample[10];
          socket->wait(NN_POLLIN, deadline);
        }
        else
        {
          auto timeout = std::chrono::nanoseconds{0};
          if (options._receiveSliceUs != 0)
          {
            const auto now = ipc::monotonic_ns();
            if (now >= deadline)
            {
              throw ipc::DeadlineExceeded{};
            }
            timeout = std::chrono::nanoseconds{std::min(deadline - now, options._receiveSliceUs * 1000)};
          }
          else if (!options._receiveWait.empty() && options._sendWait.empty())
          {
            timeout = std::chrono::milliseconds{ipc::remaining_ms(deadline)};
          }
          if (!options._sendWait.empty())
          {
            sample[11] = ipc::monotonic_ns();
          }
          auto result = ephemeral ? ephemeral->receive(timeout) : source->receive(timeout);
          const auto ended = ipc::monotonic_ns();
          if (const auto* error = std::get_if<Error>(&result))
          {
            throw BenchmarkFailure{*error};
          }
          if (std::holds_alternative<ReceiveTimeout>(result))
          {
            ++sample[10];
            std::this_thread::yield();
            continue;
          }
          if (auto* selected = std::get_if<Delivery>(&result))
          {
            require(acknowledged(options), "Unexpected processing token in None mode");
            delivery.emplace(std::move(*selected));
            message.emplace(delivery->_message);
          }
          else if (auto* selected = std::get_if<MessageView>(&result))
          {
            require(!acknowledged(options), "Missing processing token in required mode");
            message.emplace(std::move(*selected));
          }
          else
          {
            require(false, "Unexpected gap in recover-from-log comparison");
          }
          sample[3] = ended;
          break;
        }
      }
      const auto bytes = message ? message->_payload : std::span<const std::byte>{payload};
      require(bytes.size() == options._payloadBytes, "Received public payload size differs");
      validate_packet(bytes, options._inputs);
      sample[0] = detail::read_unsigned_le<std::uint64_t>(bytes, 8);
      sample[1] = detail::read_unsigned_le<std::uint64_t>(bytes, 16);
      sample[2] = detail::read_unsigned_le<std::uint64_t>(bytes, 24);
      const auto input = sample[0];
      require(sample[1] == ++received[input] && sample[2] > 0 && sample[2] <= sample[3],
              "Input FIFO or monotonic clock mismatch");
      sample[8] = ipc::payload_hash(bytes);
      sample[9] = ++ordinal;
      if (message)
      {
        const auto& header = message->_header;
        require(header._schema == schema && header._format == PayloadFormat::Binary && header._flags == 0 &&
                    header._payloadBytes == options._payloadBytes && header._queue == queues[input] &&
                    header._queueSequence == sample[1] && header._consumer == claim &&
                    header._publication._producer._session == identity &&
                    header._publication._producer._task == producerIds[input] &&
                    header._publication._producer._incarnation > 0 && header._publication._sequence > 0 &&
                    header._enqueuedAt.has_value() && header._dequeuedAt.has_value(),
                "Public header does not match the input, schema or owned identities");
        sample[6] = header._publication._sequence;
        sample[7] = header._publication._producer._incarnation;
      }
      sample[4] = ipc::monotonic_ns();
      if (delivery)
      {
        require(delivery->_token._sourceSet == source->id() && delivery->_token._queue == queues[input] &&
                    delivery->_token._sequence == sample[1] && delivery->_token._consumer == claim,
                "Delivery token does not match the message/Source");
        value(source->acknowledge(delivery->_token));
        sample[5] = ipc::monotonic_ns();
      }
      rows.append(sample);
    };
    event(options, "READY", identity, claim);
    require(ipc::read_command()._cmd == "PRELOAD", "Expected PRELOAD before live warmup");
    auto deadline = ipc::deadline_ns(ipc::monotonic_ns(), options._budgetMs);
    for (std::uint64_t count = 0; count != options._inputs * options._warmup; ++count)
    {
      receive(deadline);
    }
    for (const auto count : received)
    {
      require(count == options._warmup, "Warmup did not drain every input");
    }
    const auto t0 = begin_measurement(options, identity, claim);
    const auto resources = ipc::process_resources();
    const auto started = ipc::monotonic_ns();
    deadline = ipc::deadline_ns(t0, options._budgetMs);
    MemorySamples memory{options, measured};
    memory.observe(0);
    for (std::uint64_t count = 0; count != measured; ++count)
    {
      if (options._receiveStallUs != 0)
      {
        // Pace the consumer, so the producer's next send encounters an
        // occupied credit at the same offered times in both lanes.
        (void)ipc::wait_until(t0 + (count + 1) * options._receiveStallUs * 1000, deadline);
      }
      receive(deadline);
      memory.observe(count + 1);
    }
    const auto ended = ipc::monotonic_ns();
    const auto used = ipc::resource_difference(ipc::process_resources(), resources);
    for (std::uint64_t input = 0; input != options._inputs; ++input)
    {
      require(received[input] == options._warmup + measured_messages(options, input), "A measured input did not finish");
    }
    if (source)
    {
      value(source->close());
    }
    event(options, "DONE", identity, claim,
        resource_fields(used, started, ended, t0, measured, acknowledged(options) ? measured : 0) + peak_rss_field(options));
    require(ipc::read_command()._cmd == "FINISH", "Expected FINISH after all roles completed");
    if (ephemeral)
    {
      value(ephemeral->close());
    }
    rows.flush();
    memory.write(options);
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
    else if (options._role == "producer")
    {
      produce(options);
    }
    else
    {
      consume(options);
    }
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
  catch (...)
  {
    std::cerr << "Unknown Source comparison failure\n";
  }
  return 1;
}
