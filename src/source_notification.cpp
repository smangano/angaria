#include "source_notification.h"

#include <utility>

#if defined(__linux__)
#include "angaria/detail/byte_operations.h"
#include "coordination_descriptor.h"
#include "native_file_state.h"
#include "recorded_queue.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <limits>
#include <span>
#include <string_view>
#include <thread>

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/sysmacros.h>
#include <sys/un.h>
#include <unistd.h>
#endif

namespace angaria::detail::recorded
{
  namespace
  {
    Error notification_error(ErrorCode code, std::string message)
    {
      return {code, std::move(message), "source.notification"};
    }

#if defined(__linux__)
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    // Cold broker exchange runs on independent workers. Its deadline includes
    // scheduling both peers and checking their local kernel lock ownership.
    constexpr auto exchange_timeout = 50ms;
    enum class Direction : std::uint16_t
    {
      Readiness,
      Credit
    };
    constexpr std::uint64_t phase_mask = 3;
    constexpr std::uint64_t inactive = 0;
    constexpr std::uint64_t idle = 1;
    constexpr std::uint64_t armed = 2;
    constexpr std::uint64_t pending = 3;
    constexpr std::uint64_t protocol = 1;
    constexpr char descriptor_response = 'R';
    const std::filesystem::path diagnostic{"source.notification"};
    using Descriptor = std::unique_ptr<mapped::CoordinationDescriptor>;
    using Request = std::array<std::byte, 40>;

    class Socket
    {
    public:
      explicit Socket(int fd) noexcept : _fd(fd)
      {
      }

      ~Socket()
      {
        if (_fd != -1)
        {
          ::close(_fd);
        }
      }

      Socket(const Socket&) = delete;
      Socket& operator=(const Socket&) = delete;
      const int _fd;
    };

    Result<Descriptor> open_event()
    {
      return mapped::open_fork_managed_descriptor([](void*) noexcept
      {
        return ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
      }, nullptr, diagnostic);
    }

    bool signal_event(int fd) noexcept
    {
      constexpr std::uint64_t one = 1;
      auto written = ::write(fd, &one, sizeof(one));
      if (written < 0 && errno == EINTR)
      {
        written = ::write(fd, &one, sizeof(one));
      }
      return written == sizeof(one) || (written < 0 && errno == EAGAIN);
    }

    int drain_event(int fd) noexcept
    {
      std::uint64_t count{};
      const auto received = ::read(fd, &count, sizeof(count));
      // A hint left by an interrupted read can only cause an extra wake.
      if (received == sizeof(count) || (received < 0 && (errno == EAGAIN || errno == EINTR)))
      {
        return 0;
      }
      return received < 0 ? errno : EIO;
    }

    int wait_until(std::span<pollfd> fds, Clock::time_point deadline) noexcept
    {
      for (;;)
      {
        const auto remaining = deadline - Clock::now();
        if (remaining <= Clock::duration::zero())
        {
          return 0;
        }
        const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(remaining);
        const auto nanos = std::chrono::duration_cast<std::chrono::nanoseconds>(remaining - seconds);
        const timespec timeout{static_cast<time_t>(seconds.count()), static_cast<long>(nanos.count())};
        const auto result = ::ppoll(fds.data(), fds.size(), &timeout, nullptr);
        if (result >= 0 || errno != EINTR)
        {
          return result;
        }
      }
    }

    struct Address
    {
      sockaddr_un _socket{};
      socklen_t _size{};
    };

    std::uint16_t broker_endpoint(SourceQueueSetId source, QueueId queue, Direction direction) noexcept
    {
      return direction == Direction::Readiness ? static_cast<std::uint16_t>(source) : static_cast<std::uint16_t>(queue);
    }

    Address broker_address(SessionId session, std::uint16_t endpoint, std::uint64_t generation,
        Direction direction) noexcept
    {
      Address address;
      address._socket.sun_family = AF_UNIX;
      const auto size = std::snprintf(address._socket.sun_path + 1, sizeof(address._socket.sun_path) - 1,
          "angaria-%c1-%016llx-%016llx-%04x-%016llx",
          direction == Direction::Readiness ? 'r' : 'c',
          static_cast<unsigned long long>(session._high), static_cast<unsigned long long>(session._low),
          static_cast<unsigned int>(endpoint), static_cast<unsigned long long>(generation));
      address._size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + 1 + size);
      return address;
    }

    Result<Descriptor> open_broker(SessionId session, std::uint16_t endpoint, std::uint64_t generation,
        Direction direction)
    {
      auto address = broker_address(session, endpoint, generation, direction);
      return mapped::open_fork_managed_descriptor([](void* context) noexcept
      {
        const auto& bound = *static_cast<const Address*>(context);
        const auto fd = ::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (fd != -1 && (::bind(fd, reinterpret_cast<const sockaddr*>(&bound._socket), bound._size) != 0 ||
                          ::listen(fd, SOMAXCONN) != 0))
        {
          const auto error = errno;
          ::close(fd);
          errno = error;
          return -1;
        }
        return fd;
      }, &address, diagnostic);
    }

    Request binding_request(SessionId session, SourceQueueSetId source, std::uint64_t generation,
        QueueId queue, TaskId producer, Direction direction) noexcept
    {
      Request bytes{};
      write_unsigned_le<std::uint64_t>(bytes, 0, protocol);
      write_unsigned_le<std::uint64_t>(bytes, 8, session._high);
      write_unsigned_le<std::uint64_t>(bytes, 16, session._low);
      write_unsigned_le<std::uint64_t>(bytes, 24, generation);
      write_unsigned_le<std::uint16_t>(bytes, 32, static_cast<std::uint16_t>(source));
      write_unsigned_le<std::uint16_t>(bytes, 34, static_cast<std::uint16_t>(queue));
      write_unsigned_le<std::uint16_t>(bytes, 36, static_cast<std::uint16_t>(producer));
      write_unsigned_le<std::uint16_t>(bytes, 38, static_cast<std::uint16_t>(direction));
      return bytes;
    }

    bool owns_file_claim(int socket, mapped::FileIdentity identity, Clock::time_point deadline) noexcept
    {
      ucred peer{};
      socklen_t length = sizeof(peer);
      if (::getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &peer, &length) != 0 ||
          length != sizeof(peer) || peer.uid != ::geteuid() || peer.pid <= 0)
      {
        return false;
      }
      // The kernel reports flock PID and inode in the mounted PID namespace.
      // An inconclusive ownership check leaves the descriptor unbound.
      const auto close_file = [](FILE* file) noexcept
      {
        std::fclose(file);
      };
      const std::unique_ptr<FILE, decltype(close_file)> locks(std::fopen("/proc/locks", "re"), close_file);
      if (!locks)
      {
        return false;
      }
      const auto device = static_cast<dev_t>(identity._device);
      std::array<char, 256> line{};
      for (unsigned int row = 0; row < 4096 && Clock::now() < deadline &&
           std::fgets(line.data(), static_cast<int>(line.size()), locks.get()); ++row)
      {
        int pid{};
        unsigned int deviceMajor{}, deviceMinor{};
        unsigned long long inode{};
        if (std::sscanf(line.data(), "%*u: FLOCK ADVISORY WRITE %d %x:%x:%llu", &pid, &deviceMajor, &deviceMinor,
                &inode) == 4 && pid == peer.pid && deviceMajor == major(device) && deviceMinor == minor(device) &&
            inode == identity._inode)
        {
          return true;
        }
      }
      return false;
    }

    struct Packet
    {
      ssize_t _bytes{-1};
      int _descriptor{-1};
    };

    Packet receive_packet(int fd, std::span<std::byte> bytes, bool expectDescriptor) noexcept
    {
      alignas(cmsghdr) std::array<char, CMSG_SPACE(2 * sizeof(int))> control{};
      iovec data{bytes.data(), bytes.size()};
      msghdr message{};
      message.msg_iov = &data;
      message.msg_iovlen = 1;
      message.msg_control = control.data();
      message.msg_controllen = control.size();
      Packet packet;
      packet._bytes = ::recvmsg(fd, &message, MSG_CMSG_CLOEXEC);
      if (packet._bytes < 0)
      {
        return packet;
      }
      bool valid = (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC)) == 0 &&
          static_cast<std::size_t>(packet._bytes) == bytes.size();
      for (auto* header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header))
      {
        if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS ||
            header->cmsg_len < CMSG_LEN(0))
        {
          valid = false;
          continue;
        }
        const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (std::size_t index = 0; index < count; ++index)
        {
          int descriptor{};
          std::memcpy(&descriptor, CMSG_DATA(header) + index * sizeof(int), sizeof(int));
          if (expectDescriptor && packet._descriptor == -1)
          {
            packet._descriptor = descriptor;
          }
          else
          {
            ::close(descriptor);
            valid = false;
          }
        }
        valid = valid && header->cmsg_len == CMSG_LEN(sizeof(int));
      }
      if (!valid || (expectDescriptor && packet._descriptor == -1))
      {
        if (packet._descriptor != -1)
        {
          ::close(packet._descriptor);
        }
        return {};
      }
      return packet;
    }

    void send_descriptor(int socket, int descriptor) noexcept
    {
      auto marker = descriptor_response;
      iovec data{&marker, 1};
      alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int))> control{};
      msghdr message{};
      message.msg_iov = &data;
      message.msg_iovlen = 1;
      message.msg_control = control.data();
      message.msg_controllen = control.size();
      auto* header = CMSG_FIRSTHDR(&message);
      header->cmsg_level = SOL_SOCKET;
      header->cmsg_type = SCM_RIGHTS;
      header->cmsg_len = CMSG_LEN(sizeof(int));
      std::memcpy(CMSG_DATA(header), &descriptor, sizeof(descriptor));
      ::sendmsg(socket, &message, MSG_NOSIGNAL);
    }

    bool is_nonblocking_event(int descriptor) noexcept
    {
      const auto flags = ::fcntl(descriptor, F_GETFL);
      if (flags < 0 || !(flags & O_NONBLOCK) || (flags & O_ACCMODE) != O_RDWR)
      {
        return false;
      }
      // The peer must pass an eventfd. A nonblocking descriptor alone can
      // still produce SIGPIPE or target unrelated I/O on a best-effort write.
      constexpr std::string_view expected = "anon_inode:[eventfd]";
      std::array<char, 32> name{};
      std::array<char, expected.size() + 1> destination{};
      std::snprintf(name.data(), name.size(), "/proc/self/fd/%d", descriptor);
      return ::readlink(name.data(), destination.data(), destination.size()) == static_cast<ssize_t>(expected.size()) &&
          std::string_view(destination.data(), expected.size()) == expected;
    }

    Descriptor discover(SessionId session, const ProducerReadiness& route, std::uint64_t generation,
        Direction direction)
    {
      const auto deadline = Clock::now() + exchange_timeout;
      const auto address = broker_address(session, broker_endpoint(route._source, route._queue, direction),
          generation, direction);
      const Socket socket(::socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0));
      if (socket._fd == -1 ||
          ::connect(socket._fd, reinterpret_cast<const sockaddr*>(&address._socket), address._size) != 0 ||
          !owns_file_claim(socket._fd, route._peerClaim, deadline))
      {
        return {};
      }

      const auto request = binding_request(session, route._source, generation, route._queue, route._producer, direction);
      if (::send(socket._fd, request.data(), request.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(request.size()))
      {
        return {};
      }
      pollfd ready{socket._fd, POLLIN, 0};
      if (wait_until(std::span{&ready, 1}, deadline) <= 0 || !(ready.revents & POLLIN))
      {
        return {};
      }
      auto fd = socket._fd;
      auto descriptor = mapped::open_fork_managed_descriptor([](void* context) noexcept
      {
        const auto socketFd = *static_cast<const int*>(context);
        std::array<std::byte, 1> payload{};
        const auto packet = receive_packet(socketFd, payload, true);
        if (packet._descriptor == -1 || payload.front() != static_cast<std::byte>(descriptor_response) ||
            !is_nonblocking_event(packet._descriptor))
        {
          if (packet._descriptor != -1)
          {
            ::close(packet._descriptor);
          }
          errno = EPROTO;
          return -1;
        }
        return packet._descriptor;
      }, &fd, diagnostic);
      if (auto* owned = std::get_if<Descriptor>(&descriptor))
      {
        return std::move(*owned);
      }
      return {};
    }

    class Worker
    {
    public:
      OperationResult start(void* (*run)(void*) noexcept, void* context)
      {
        auto process = mapped::bind_process_token(diagnostic);
        if (const auto* error = std::get_if<Error>(&process))
        {
          return *error;
        }
        _process = std::get<mapped::ProcessToken>(process);
        auto signal = open_event();
        if (auto* error = std::get_if<Error>(&signal))
        {
          return std::move(*error);
        }
        _signal = std::move(std::get<Descriptor>(signal));
        const auto result = ::pthread_create(&_thread, nullptr, run, context);
        if (result != 0)
        {
          return mapped::native_io_error(diagnostic, "start notification worker", result);
        }
        _started = true;
        return std::monostate{};
      }

      ~Worker()
      {
        stop_and_join();
      }

      void stop_and_join() noexcept
      {
        // There is no surviving worker thread in a fork child. The native
        // descriptor registry closed that child's inherited resources.
        if (_started && mapped::owns_process(_process))
        {
          _stopping.store(true, std::memory_order_release);
          while (!signal_event(_signal->_fd) && errno == EINTR)
          {
          }
          ::pthread_join(_thread, nullptr);
          _started = false;
        }
      }

      bool stopping() const noexcept
      {
        return _stopping.load(std::memory_order_acquire);
      }

      Descriptor _signal;

    private:
      mapped::ProcessToken _process;
      std::atomic_bool _stopping{false};
      pthread_t _thread{};
      bool _started{};
    };

    bool update_phase(mapped::AtomicWord& word, std::uint64_t generation, std::uint64_t phase,
        std::optional<std::uint64_t> previous = {}) noexcept
    {
      auto observed = word.load_acquire();
      while ((observed & ~phase_mask) == generation && (observed & phase_mask) != inactive &&
             (!previous || (observed & phase_mask) == *previous))
      {
        if (word.compare_exchange(observed, generation | phase))
        {
          return true;
        }
      }
      return false;
    }
#endif
  }

#if defined(__linux__)
  struct SourceNotification::State
  {
    ~State()
    {
      if (_registered && mapped::owns_process(_process))
      {
        for (auto& input : _inputs)
        {
          update_phase(input._word, _generation, inactive);
        }
      }
      _worker.stop_and_join();
    }

    void answer(int client) const noexcept
    {
      const auto deadline = Clock::now() + exchange_timeout;
      std::array<pollfd, 2> ready{{{client, POLLIN, 0}, {_worker._signal->_fd, POLLIN, 0}}};
      if (wait_until(ready, deadline) <= 0 || !(ready[0].revents & POLLIN) || _worker.stopping())
      {
        return;
      }
      Request request{};
      if (receive_packet(client, request, false)._bytes != static_cast<ssize_t>(request.size()))
      {
        return;
      }
      const auto queue = static_cast<QueueId>(read_unsigned_le<std::uint16_t>(request, 34));
      const auto input = std::lower_bound(_inputs.begin(), _inputs.end(), queue, [](const auto& item, QueueId id)
      {
        return item._queue < id;
      });
      if (input == _inputs.end() || input->_queue != queue ||
          request != binding_request(_session, _source, _generation, queue, input->_producer, _direction) ||
          !owns_file_claim(client, input->_peerClaim, deadline))
      {
        return;
      }
      const auto live = input->_word.load_acquire();
      if ((live & ~phase_mask) == _generation && (live & phase_mask) != inactive)
      {
        send_descriptor(client, _event->_fd);
      }
    }

    void run() const noexcept
    {
      while (!_worker.stopping())
      {
        std::array<pollfd, 2> fds{{{_worker._signal->_fd, POLLIN, 0}, {_broker->_fd, POLLIN, 0}}};
        const auto result = ::poll(fds.data(), fds.size(), -1);
        if (result < 0 && errno == EINTR)
        {
          continue;
        }
        if (result <= 0 || _worker.stopping() || (fds[1].revents & (POLLERR | POLLNVAL | POLLHUP)))
        {
          return;
        }
        if (fds[1].revents & POLLIN)
        {
          const Socket client(::accept4(_broker->_fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC));
          if (client._fd != -1)
          {
            answer(client._fd);
          }
          else if (errno == EMFILE || errno == ENFILE)
          {
            // Leave descriptor exhaustion on the watchdog without busy
            // polling a readable listen socket that cannot accept clients.
            pollfd stop{_worker._signal->_fd, POLLIN, 0};
            wait_until(std::span{&stop, 1}, Clock::now() + notification_watchdog);
          }
        }
      }
    }

    SessionId _session;
    SourceQueueSetId _source;
    std::vector<ReadinessInput> _inputs;
    Direction _direction{Direction::Readiness};
    std::uint64_t _generation{};
    mapped::ProcessToken _process;
    bool _registered{};
    Descriptor _broker;
    Descriptor _event;
    Descriptor _stopEvent;
    Worker _worker;
  };

  struct ProducerNotification::State
  {
    ~State()
    {
      _worker.stop_and_join();
    }

    struct Cache
    {
      explicit Cache(ProducerReadiness proof) : _proof(proof)
      {
      }

      ProducerReadiness _proof;
      // The worker replaces the descriptor. The producer tries to pin it
      // through write without waiting for a concurrent cache refresh.
      std::atomic_flag _pin = ATOMIC_FLAG_INIT;
      Descriptor _descriptor;
      std::uint64_t _cachedGeneration{};
      std::atomic<std::uint64_t> _request{};
      std::uint64_t _wakeGeneration{};
    };

    struct Route
    {
      QueueId _queue;
      mapped::AtomicWord _word;
      Cache* _cache;
    };

    bool emit_hint(int descriptor) noexcept
    {
      if (signal_event(descriptor))
      {
        return true;
      }
      _wakeFailures.fetch_add(1, std::memory_order_relaxed);
      return false;
    }

    void refresh(Cache& cache, std::uint64_t generation, bool repairWake) noexcept
    {
      try
      {
        if (cache._cachedGeneration == generation && (!repairWake || emit_hint(cache._descriptor->_fd)))
        {
          return;
        }
        auto descriptor = discover(_session, cache._proof, generation, _direction);
        const auto live = cache._proof._word.load_acquire();
        if (!descriptor || _worker.stopping() || (live & ~phase_mask) != generation || (live & phase_mask) == inactive)
        {
          return;
        }
        while (cache._pin.test_and_set(std::memory_order_acquire))
        {
          if (_worker.stopping())
          {
            return;
          }
          std::this_thread::yield();
        }
        auto previous = std::move(cache._descriptor);
        cache._descriptor = std::move(descriptor);
        cache._cachedGeneration = generation;
        cache._pin.clear(std::memory_order_release);
        // A commit that raced discovery can now use this descriptor. Startup
        // prewarming has no work to signal until a route actually requests it.
        if (repairWake)
        {
          emit_hint(cache._descriptor->_fd);
        }
      }
      catch (...)
      {
        // Discovery is optional after setup. An allocation or resource
        // failure leaves authoritative acceptance and watchdog progress intact.
      }
    }

    void run() noexcept
    {
      for (auto& cache : _caches)
      {
        if (_worker.stopping())
        {
          return;
        }
        const auto live = cache->_proof._word.load_acquire();
        if ((live & phase_mask) != inactive)
        {
          refresh(*cache, live & ~phase_mask, false);
        }
      }
      while (!_worker.stopping())
      {
        pollfd ready{_worker._signal->_fd, POLLIN, 0};
        const auto result = ::poll(&ready, 1, -1);
        if (result == -1 && errno == EINTR)
        {
          continue;
        }
        if (result <= 0 || !(ready.revents & POLLIN) || drain_event(ready.fd) != 0)
        {
          return;
        }
        for (auto& cache : _caches)
        {
          auto generation = cache->_request.load(std::memory_order_acquire);
          while (generation != 0 && !_worker.stopping())
          {
            refresh(*cache, generation, true);
            if (cache->_request.compare_exchange_strong(generation, 0, std::memory_order_acq_rel))
            {
              break;
            }
          }
        }
      }
    }

    SessionId _session;
    Direction _direction{Direction::Readiness};
    std::vector<std::unique_ptr<Cache>> _caches;
    std::vector<Route> _routes;
    std::vector<Cache*> _wakes;
    std::atomic<std::uint64_t> _wakeFailures{};
    Worker _worker;
  };
#else
  struct SourceNotification::State
  {
  };

  struct ProducerNotification::State
  {
  };
#endif

  SourceNotification::SourceNotification(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  SourceNotification::~SourceNotification() = default;

  Result<std::unique_ptr<SourceNotification>> SourceNotification::open(SessionId session, SourceQueueSetId source,
      std::vector<ReadinessInput> inputs)
  {
    auto registration = open_registration(session, source, std::move(inputs), false);
    if (auto* error = std::get_if<Error>(&registration))
    {
      return std::move(*error);
    }
    return std::unique_ptr<SourceNotification>(new SourceNotification(std::get<std::unique_ptr<State>>(std::move(registration))));
  }

  Result<std::unique_ptr<SourceNotification::State>> SourceNotification::open_registration(SessionId session,
      SourceQueueSetId source, std::vector<ReadinessInput> inputs, bool credit)
  {
#if defined(__linux__)
    if (inputs.empty())
    {
      return notification_error(ErrorCode::InvalidArgument, "Readiness registration requires input Queues");
    }
    auto state = std::make_unique<State>();
    state->_session = session;
    state->_source = source;
    state->_direction = credit ? Direction::Credit : Direction::Readiness;
    state->_inputs = std::move(inputs);
    std::sort(state->_inputs.begin(), state->_inputs.end(), [](const auto& left, const auto& right)
    {
      return left._queue < right._queue;
    });
    std::uint64_t generation{};
    for (const auto& input : state->_inputs)
    {
      generation = std::max(generation, input._word.load_acquire() & ~phase_mask);
    }
    if (generation == (std::numeric_limits<std::uint64_t>::max() & ~phase_mask))
    {
      return notification_error(ErrorCode::CapacityExceeded, "Readiness notification generation is exhausted");
    }
    state->_generation = generation + (phase_mask + 1);
    const auto process = mapped::bind_process_token(diagnostic);
    if (const auto* error = std::get_if<Error>(&process))
    {
      return *error;
    }
    state->_process = std::get<mapped::ProcessToken>(process);
    auto event = open_event();
    if (auto* error = std::get_if<Error>(&event))
    {
      return std::move(*error);
    }
    state->_event = std::move(std::get<Descriptor>(event));
    const auto endpoint = broker_endpoint(source, state->_inputs.front()._queue, state->_direction);
    auto broker = open_broker(session, endpoint, state->_generation, state->_direction);
    if (auto* error = std::get_if<Error>(&broker))
    {
      return std::move(*error);
    }
    state->_broker = std::move(std::get<Descriptor>(broker));
    auto worker = state->_worker.start([](void* context) noexcept -> void*
    {
      static_cast<State*>(context)->run();
      return nullptr;
    }, state.get());
    if (auto* error = std::get_if<Error>(&worker))
    {
      return std::move(*error);
    }
    for (auto& input : state->_inputs)
    {
      input._word.store_release(state->_generation | idle);
    }
    state->_registered = true;
    return state;
#else
    static_cast<void>(session);
    static_cast<void>(source);
    static_cast<void>(inputs);
    static_cast<void>(credit);
    return notification_error(ErrorCode::UnsupportedPolicy, "EventFd readiness requires Linux");
#endif
  }

  OperationResult SourceNotification::arm(RecordedQueueObserver* observer)
  {
#if defined(__linux__)
    if (const auto error = drain_event(_state->_event->_fd))
    {
      return mapped::native_io_error(diagnostic, "drain readiness eventfd", error);
    }
    for (auto& input : _state->_inputs)
    {
      if (!update_phase(input._word, _state->_generation, armed))
      {
        disarm();
        return notification_error(ErrorCode::IoError, "Readiness registration lost its owned generation");
      }
      if (observer)
      {
        auto checkpoint = observer->checkpoint(RecordedQueueCheckpoint::ReceiveAfterArmInput);
        if (auto* error = std::get_if<Error>(&checkpoint))
        {
          disarm();
          return std::move(*error);
        }
      }
    }
    return std::monostate{};
#else
    static_cast<void>(observer);
    return notification_error(ErrorCode::UnsupportedPolicy, "EventFd readiness requires Linux");
#endif
  }

  void SourceNotification::disarm() noexcept
  {
#if defined(__linux__)
    for (auto& input : _state->_inputs)
    {
      update_phase(input._word, _state->_generation, idle, armed);
    }
#endif
  }

  OperationResult SourceNotification::park(std::chrono::steady_clock::time_point deadline, std::stop_token stop,
      RecordedQueueObserver* observer)
  {
#if defined(__linux__)
    const auto wake = std::min(deadline, Clock::now() + notification_watchdog);
    const auto wait = [&](int stopFd) -> OperationResult
    {
      std::array<pollfd, 2> fds{{{_state->_event->_fd, POLLIN, 0}, {stopFd, POLLIN, 0}}};
      const auto result = wait_until(fds, wake);
      if (result < 0)
      {
        return mapped::native_io_error(diagnostic, "poll readiness", errno);
      }
      if ((fds[0].revents | fds[1].revents) & (POLLERR | POLLHUP | POLLNVAL))
      {
        return notification_error(ErrorCode::IoError, "Readiness descriptor failed while polling");
      }
      if (observer && (fds[0].revents & POLLIN))
      {
        const auto checkpoint = _state->_direction == Direction::Readiness ?
            RecordedQueueCheckpoint::ReceiveEventReady : RecordedQueueCheckpoint::CreditWaitEventReady;
        return observer->checkpoint(checkpoint);
      }
      if (observer && result == 0 && wake < deadline && _state->_direction == Direction::Credit)
      {
        return observer->checkpoint(RecordedQueueCheckpoint::CreditWaitWatchdog);
      }
      return std::monostate{};
    };

    if (!stop.stop_possible())
    {
      return wait(-1);
    }
    if (stop.stop_requested())
    {
      return std::monostate{};
    }
    if (!_state->_stopEvent)
    {
      auto event = open_event();
      if (auto* error = std::get_if<Error>(&event))
      {
        return std::move(*error);
      }
      _state->_stopEvent = std::move(std::get<Descriptor>(event));
    }
    const auto stopFd = _state->_stopEvent->_fd;
    if (const auto error = drain_event(stopFd))
    {
      return mapped::native_io_error(diagnostic, "drain cancellation eventfd", error);
    }
    const std::stop_callback callback(stop, [stopFd]() noexcept { signal_event(stopFd); });
    return wait(stopFd);
#else
    static_cast<void>(deadline);
    static_cast<void>(stop);
    static_cast<void>(observer);
    return notification_error(ErrorCode::UnsupportedPolicy, "EventFd readiness requires Linux");
#endif
  }

  CreditWaitNotification::CreditWaitNotification(std::shared_ptr<void> connectionLifetime,
      std::unique_ptr<SourceNotification::State> state) noexcept
      : _connectionLifetime(std::move(connectionLifetime)), _notification(std::move(state))
  {
  }

  Result<std::unique_ptr<CreditWaitNotification>> CreditWaitNotification::open(SessionId session, SourceQueueSetId source,
      QueueId queue, TaskId producer, mapped::FileIdentity consumerConnection, mapped::AtomicWord word,
      std::shared_ptr<void> connectionLifetime)
  {
    auto registration = SourceNotification::open_registration(session, source,
        {{queue, producer, consumerConnection, word}}, true);
    if (auto* error = std::get_if<Error>(&registration))
    {
      return std::move(*error);
    }
    return std::unique_ptr<CreditWaitNotification>(new CreditWaitNotification(std::move(connectionLifetime),
        std::get<std::unique_ptr<SourceNotification::State>>(std::move(registration))));
  }

  OperationResult CreditWaitNotification::arm()
  {
    return _notification.arm();
  }

  void CreditWaitNotification::disarm() noexcept
  {
    _notification.disarm();
  }

  OperationResult CreditWaitNotification::park(std::chrono::steady_clock::time_point deadline, std::stop_token stop,
      RecordedQueueObserver* observer)
  {
    return _notification.park(deadline, stop, observer);
  }

  ProducerNotification::ProducerNotification(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  ProducerNotification::~ProducerNotification() = default;

  Result<std::unique_ptr<ProducerNotification>> ProducerNotification::open(SessionId session,
      std::vector<ProducerReadiness> routes)
  {
    return open_routes(session, std::move(routes), false);
  }

  Result<std::unique_ptr<ProducerNotification>> ProducerNotification::open_credit(SessionId session,
      std::vector<ProducerReadiness> routes)
  {
    return open_routes(session, std::move(routes), true);
  }

  Result<std::unique_ptr<ProducerNotification>> ProducerNotification::open_routes(SessionId session,
      std::vector<ProducerReadiness> routes, bool credit)
  {
#if defined(__linux__)
    auto state = std::make_unique<State>();
    state->_session = session;
    state->_direction = credit ? Direction::Credit : Direction::Readiness;
    std::sort(routes.begin(), routes.end(), [](const auto& left, const auto& right)
    {
      return std::pair{left._source, left._queue} < std::pair{right._source, right._queue};
    });
    state->_routes.reserve(routes.size());
    for (const auto& route : routes)
    {
      if (credit || state->_caches.empty() || state->_caches.back()->_proof._source != route._source)
      {
        state->_caches.push_back(std::make_unique<State::Cache>(route));
      }
      state->_routes.push_back({route._queue, route._word, state->_caches.back().get()});
    }
    std::sort(state->_routes.begin(), state->_routes.end(), [](const auto& left, const auto& right)
    {
      return left._queue < right._queue;
    });
    state->_wakes.reserve(state->_caches.size());
    auto worker = state->_worker.start([](void* context) noexcept -> void*
    {
      static_cast<State*>(context)->run();
      return nullptr;
    }, state.get());
    if (auto* error = std::get_if<Error>(&worker))
    {
      return std::move(*error);
    }
    return std::unique_ptr<ProducerNotification>(new ProducerNotification(std::move(state)));
#else
    static_cast<void>(session);
    static_cast<void>(routes);
    static_cast<void>(credit);
    return notification_error(ErrorCode::UnsupportedPolicy, "EventFd readiness requires Linux");
#endif
  }

  void ProducerNotification::mark(QueueId queue) noexcept
  {
#if defined(__linux__)
    const auto route = std::lower_bound(_state->_routes.begin(), _state->_routes.end(), queue, [](const auto& entry, QueueId id)
    {
      return entry._queue < id;
    });
    if (route == _state->_routes.end() || route->_queue != queue)
    {
      return;
    }
    auto observed = route->_word.load_acquire();
    const auto generation = observed & ~phase_mask;
    while ((observed & ~phase_mask) == generation && (observed & phase_mask) != inactive)
    {
      // Even Pending -> Pending participates in the release order observed by
      // the next arm. The authoritative commit already precedes this update.
      if (route->_word.compare_exchange(observed, generation | pending))
      {
        if ((observed & phase_mask) == armed)
        {
          auto* cache = route->_cache;
          if (cache->_wakeGeneration == 0)
          {
            _state->_wakes.push_back(cache);
          }
          cache->_wakeGeneration = generation;
        }
        return;
      }
    }
#else
    static_cast<void>(queue);
#endif
  }

  void ProducerNotification::flush() noexcept
  {
#if defined(__linux__)
    for (auto* cache : _state->_wakes)
    {
      const auto generation = std::exchange(cache->_wakeGeneration, 0);
      bool signaled{};
      if (!cache->_pin.test_and_set(std::memory_order_acquire))
      {
        if (cache->_cachedGeneration == generation)
        {
          signaled = _state->emit_hint(cache->_descriptor->_fd);
        }
        cache->_pin.clear(std::memory_order_release);
      }
      if (!signaled && cache->_request.exchange(generation, std::memory_order_acq_rel) == 0 &&
          !_state->emit_hint(_state->_worker._signal->_fd))
      {
        cache->_request.store(0, std::memory_order_release);
      }
    }
    _state->_wakes.clear();
#endif
  }

  std::uint64_t ProducerNotification::wake_failures() const noexcept
  {
#if defined(__linux__)
    return _state->_wakeFailures.load(std::memory_order_relaxed);
#else
    return 0;
#endif
  }
}
