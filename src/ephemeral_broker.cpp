#include "ephemeral_broker.h"

#include "native_file_state.h"

#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <variant>

#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/eventfd.h>
#else
#include <sys/event.h>
#endif

namespace angaria::detail
{
  namespace
  {
    using Clock = std::chrono::steady_clock;
    using namespace std::chrono_literals;
    using Descriptor = std::unique_ptr<mapped::CoordinationDescriptor>;
    constexpr auto exchange_timeout = 250ms;
    constexpr char descriptor_marker = 'E';

    struct Address
    {
      sockaddr_un _native{};
      socklen_t _size{};
    };

    Result<Address> address_of(const std::filesystem::path& path)
    {
      Address address;
      const auto& bytes = path.native();
      if (!path.is_absolute() || bytes.size() >= sizeof(address._native.sun_path) ||
          bytes.find('\0') != std::filesystem::path::string_type::npos)
      {
        return mapped::storage_error(ErrorCode::InvalidArgument, path, "Invalid ephemeral broker pathname");
      }
      address._native.sun_family = AF_UNIX;
      std::memcpy(address._native.sun_path, bytes.c_str(), bytes.size() + 1);
      address._size = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + bytes.size() + 1);
#if defined(__APPLE__)
      address._native.sun_len = static_cast<decltype(address._native.sun_len)>(address._size);
#endif
      return address;
    }

    const sockaddr* socket_address(const Address& address) noexcept
    {
      return reinterpret_cast<const sockaddr*>(&address._native);
    }

    int fail_descriptor(int fd) noexcept
    {
      const auto error = errno;
      ::close(fd);
      errno = error;
      return -1;
    }

#if !defined(__linux__)
    int prepare_socket(int fd) noexcept
    {
      if (fd == -1)
      {
        return -1;
      }
      const auto flags = ::fcntl(fd, F_GETFL);
      const int suppressSigpipe = 1;
      if (flags == -1 || ::fcntl(fd, F_SETFL, flags | O_NONBLOCK) == -1 ||
          ::fcntl(fd, F_SETFD, FD_CLOEXEC) == -1 ||
          ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &suppressSigpipe, sizeof(suppressSigpipe)) == -1)
      {
        return fail_descriptor(fd);
      }
      return fd;
    }
#endif

    Result<Descriptor> open_socket(const std::filesystem::path& path)
    {
      return mapped::open_fork_managed_descriptor([](void*) noexcept
      {
#if defined(__linux__)
        return ::socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
#else
        return prepare_socket(::socket(AF_UNIX, SOCK_STREAM, 0));
#endif
      }, nullptr, path);
    }

    Result<Descriptor> duplicate(int fd, const std::filesystem::path& path)
    {
      return mapped::open_fork_managed_descriptor([](void* context) noexcept
      {
        return ::fcntl(*static_cast<const int*>(context), F_DUPFD_CLOEXEC, 0);
      }, &fd, path);
    }

    bool same_user(int socket) noexcept
    {
#if defined(__linux__)
      ucred peer{};
      socklen_t length = sizeof(peer);
      return ::getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &peer, &length) == 0 &&
             length == sizeof(peer) && peer.uid == ::geteuid() && peer.pid > 0;
#else
      uid_t user{};
      gid_t group{};
      return ::getpeereid(socket, &user, &group) == 0 && user == ::geteuid();
#endif
    }

    int wait_ready(int socket, short events, Clock::time_point deadline) noexcept
    {
      for (;;)
      {
        const auto remaining = deadline - Clock::now();
        if (remaining <= Clock::duration::zero())
        {
          return 0;
        }
        pollfd item{socket, events, 0};
        const auto timeout = std::chrono::ceil<std::chrono::milliseconds>(remaining);
        const auto result = ::poll(&item, 1, static_cast<int>(timeout.count()));
        if (result >= 0 || errno != EINTR)
        {
          return result;
        }
      }
    }

    Result<bool> connect_socket(int socket, const Address& address,
        const std::filesystem::path& path, Clock::time_point deadline)
    {
      if (::connect(socket, socket_address(address), address._size) == 0)
      {
        return true;
      }
      auto error = errno;
      if (error == EINPROGRESS || error == EALREADY || error == EINTR)
      {
        const auto ready = wait_ready(socket, POLLOUT, deadline);
        if (ready < 0)
        {
          return mapped::native_io_error(path, "wait for ephemeral broker connection", errno);
        }
        if (ready == 0)
        {
          return mapped::storage_error(ErrorCode::OperationBusy, path, "Ephemeral broker connection timed out");
        }
        socklen_t size = sizeof(error);
        if (::getsockopt(socket, SOL_SOCKET, SO_ERROR, &error, &size) != 0)
        {
          return mapped::native_io_error(path, "read ephemeral broker connection status", errno);
        }
      }
      if (error == 0 || error == EISCONN)
      {
        return true;
      }
      if (error == ENOENT || error == ECONNREFUSED)
      {
        return false;
      }
      if (error == EAGAIN || error == EWOULDBLOCK)
      {
        return mapped::storage_error(ErrorCode::OperationBusy, path, "Ephemeral broker connection backlog is busy");
      }
      return mapped::native_io_error(path, "connect to ephemeral broker", error);
    }

    bool is_ours(const struct stat& info) noexcept
    {
      return S_ISSOCK(info.st_mode) && info.st_uid == ::geteuid();
    }

    OperationResult remove_refused_socket(const Address& address, const std::filesystem::path& path)
    {
      struct stat original{};
      if (::lstat(path.c_str(), &original) != 0)
      {
        if (errno == ENOENT)
        {
          return std::monostate{};
        }
        return mapped::native_io_error(path, "inspect existing ephemeral broker", errno);
      }
      if (!is_ours(original))
      {
        return mapped::storage_error(ErrorCode::Conflict, path, "Existing ephemeral broker node is not an owned socket");
      }

      auto probe = open_socket(path);
      if (auto* error = std::get_if<Error>(&probe))
      {
        return std::move(*error);
      }
      auto connected = connect_socket(std::get<Descriptor>(probe)->_fd, address, path, Clock::now() + exchange_timeout);
      if (auto* error = std::get_if<Error>(&connected))
      {
        return std::move(*error);
      }
      if (std::get<bool>(connected))
      {
        return mapped::storage_error(ErrorCode::OwnershipBusy, path, "An active ephemeral broker owns the socket");
      }

      // The Session gate excludes another publisher of this broker identity.
      // Recheck the node since its prior owner may have removed it as it closed.
      struct stat current{};
      if (::lstat(path.c_str(), &current) != 0)
      {
        if (errno == ENOENT)
        {
          return std::monostate{};
        }
        return mapped::native_io_error(path, "recheck refused ephemeral broker", errno);
      }
      if (!is_ours(current) || mapped::stat_identity(original) != mapped::stat_identity(current))
      {
        return mapped::storage_error(ErrorCode::OwnershipBusy, path, "Ephemeral broker node changed during discovery");
      }
      if (::unlink(path.c_str()) != 0 && errno != ENOENT)
      {
        return mapped::native_io_error(path, "remove refused ephemeral broker", errno);
      }
      return std::monostate{};
    }

    Result<mapped::FileIdentity> publish_listener(int socket, const Address& address,
        const std::filesystem::path& path)
    {
      if (::bind(socket, socket_address(address), address._size) != 0)
      {
        if (errno != EADDRINUSE)
        {
          return mapped::native_io_error(path, "bind ephemeral broker", errno);
        }
        auto removed = remove_refused_socket(address, path);
        if (auto* error = std::get_if<Error>(&removed))
        {
          return std::move(*error);
        }
        if (::bind(socket, socket_address(address), address._size) != 0)
        {
          return mapped::native_io_error(path, "bind ephemeral broker after stale cleanup", errno);
        }
      }
      struct stat info{};
      if (::lstat(path.c_str(), &info) != 0)
      {
        return mapped::native_io_error(path, "identify bound ephemeral broker", errno);
      }
      if (!is_ours(info))
      {
        return mapped::storage_error(ErrorCode::Conflict, path, "Bound ephemeral broker node changed");
      }
      return mapped::stat_identity(info);
    }

    int receive_descriptor(int socket, bool& disconnected) noexcept
    {
      char marker{};
      iovec bytes{&marker, sizeof(marker)};
      alignas(cmsghdr) std::array<char, CMSG_SPACE(2 * sizeof(int))> control{};
      msghdr message{};
      message.msg_iov = &bytes;
      message.msg_iovlen = 1;
      message.msg_control = control.data();
      message.msg_controllen = control.size();
#if defined(__linux__)
      const auto read = ::recvmsg(socket, &message, MSG_CMSG_CLOEXEC);
#else
      const auto read = ::recvmsg(socket, &message, 0);
#endif
      if (read < 0)
      {
        disconnected = errno == ECONNRESET;
        return -1;
      }
      if (read == 0)
      {
        disconnected = true;
        errno = ECONNRESET;
        return -1;
      }

      auto valid = read == 1 && marker == descriptor_marker && !(message.msg_flags & (MSG_TRUNC | MSG_CTRUNC));
      int descriptor = -1;
      for (auto* header = CMSG_FIRSTHDR(&message); header; header = CMSG_NXTHDR(&message, header))
      {
        if (header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_RIGHTS || header->cmsg_len < CMSG_LEN(0))
        {
          valid = false;
          continue;
        }
        const auto count = (header->cmsg_len - CMSG_LEN(0)) / sizeof(int);
        for (std::size_t i = 0; i < count; ++i)
        {
          int candidate{};
          std::memcpy(&candidate, CMSG_DATA(header) + i * sizeof(int), sizeof(candidate));
          if (descriptor == -1)
          {
            descriptor = candidate;
          }
          else
          {
            ::close(candidate);
            valid = false;
          }
        }
        valid = valid && header->cmsg_len == CMSG_LEN(sizeof(int));
      }
      if (!valid || descriptor == -1)
      {
        errno = EPROTO;
        return descriptor == -1 ? -1 : fail_descriptor(descriptor);
      }
#if !defined(__linux__)
      // The fork registry excludes fork until close-on-exec is installed and
      // this received descriptor is linked.
      if (::fcntl(descriptor, F_SETFD, FD_CLOEXEC) == -1)
      {
        return fail_descriptor(descriptor);
      }
#endif
      return descriptor;
    }

    void send_descriptor(int socket, int descriptor) noexcept
    {
      auto marker = descriptor_marker;
      iovec bytes{&marker, sizeof(marker)};
      alignas(cmsghdr) std::array<char, CMSG_SPACE(sizeof(int))> control{};
      msghdr message{};
      message.msg_iov = &bytes;
      message.msg_iovlen = 1;
      message.msg_control = control.data();
      message.msg_controllen = control.size();
      auto* header = CMSG_FIRSTHDR(&message);
      header->cmsg_level = SOL_SOCKET;
      header->cmsg_type = SCM_RIGHTS;
      header->cmsg_len = CMSG_LEN(sizeof(int));
      std::memcpy(CMSG_DATA(header), &descriptor, sizeof(descriptor));
#if defined(__linux__)
      constexpr int flags = MSG_NOSIGNAL;
#else
      constexpr int flags = 0;
#endif
      // A client never waits on us to consume a request. A disconnected or
      // unread peer cannot stall this nonblocking one-byte transfer.
      while (::sendmsg(socket, &message, flags) < 0 && errno == EINTR)
      {
      }
    }

    Result<Descriptor> accept_client(int listener, const std::filesystem::path& path)
    {
      return mapped::open_fork_managed_descriptor([](void* context) noexcept
      {
        const auto fd = *static_cast<const int*>(context);
#if defined(__linux__)
        return ::accept4(fd, nullptr, nullptr, SOCK_NONBLOCK | SOCK_CLOEXEC);
#else
        return prepare_socket(::accept(fd, nullptr, nullptr));
#endif
      }, &listener, path);
    }

    Result<Descriptor> open_worker_event(int listener, const std::filesystem::path& path)
    {
      return mapped::open_fork_managed_descriptor([](void* context) noexcept
      {
#if defined(__linux__)
        (void)context;
        return ::eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
#else
        const auto socket = *static_cast<const int*>(context);
        const auto event = ::kqueue();
        if (event < 0)
        {
          return -1;
        }
        std::array<struct kevent, 2> changes{};
        EV_SET(&changes[0], 1, EVFILT_USER, EV_ADD | EV_CLEAR, 0, 0, nullptr);
        EV_SET(&changes[1], static_cast<std::uintptr_t>(socket), EVFILT_READ, EV_ADD, 0, 0, nullptr);
        if (::fcntl(event, F_SETFD, FD_CLOEXEC) == -1 ||
            ::kevent(event, changes.data(), static_cast<int>(changes.size()), nullptr, 0, nullptr) == -1)
        {
          return fail_descriptor(event);
        }
        return event;
#endif
      }, &listener, path);
    }

    bool listener_ready(int listener, int workerEvent) noexcept
    {
#if defined(__linux__)
      std::array<pollfd, 2> fds{{{workerEvent, POLLIN, 0}, {listener, POLLIN, 0}}};
      int result;
      do
      {
        result = ::poll(fds.data(), fds.size(), -1);
      } while (result < 0 && errno == EINTR);
      return result > 0 && fds[0].revents == 0 && (fds[1].revents & POLLIN);
#else
      (void)listener;
      struct kevent ready{};
      int count;
      do
      {
        count = ::kevent(workerEvent, nullptr, 0, &ready, 1, nullptr);
      } while (count < 0 && errno == EINTR);
      return count == 1 && ready.filter == EVFILT_READ && !(ready.flags & (EV_ERROR | EV_EOF));
#endif
    }

    void signal_worker(int workerEvent) noexcept
    {
#if defined(__linux__)
      constexpr std::uint64_t one = 1;
      while (::write(workerEvent, &one, sizeof(one)) < 0 && errno == EINTR)
      {
      }
#else
      struct kevent signal{};
      EV_SET(&signal, 1, EVFILT_USER, 0, NOTE_TRIGGER, 0, nullptr);
      while (::kevent(workerEvent, &signal, 1, nullptr, 0, nullptr) < 0 && errno == EINTR)
      {
      }
#endif
    }
  }

  struct EphemeralBroker::State
  {
    ~State()
    {
      if (!mapped::owns_process(_process))
      {
        // The atfork handler closed the child descriptors. The child did not
        // inherit a running worker or ownership of the parent's socket node.
        return;
      }
      struct stat current{};
      // Keep the listener live until its pathname is retired. Otherwise a
      // concurrent opener could observe refusal and replace it as we unlink.
      if (_node && ::lstat(_path.c_str(), &current) == 0 && is_ours(current) &&
          *_node == mapped::stat_identity(current))
      {
        ::unlink(_path.c_str());
      }
      if (_started)
      {
        _stopping.store(true, std::memory_order_release);
        signal_worker(_workerEvent->_fd);
        ::pthread_join(_worker, nullptr);
      }
    }

    void serve() noexcept
    {
      try
      {
        while (!_stopping.load(std::memory_order_acquire) && listener_ready(_listener->_fd, _workerEvent->_fd))
        {
          if (_stopping.load(std::memory_order_acquire))
          {
            return;
          }
          auto client = accept_client(_listener->_fd, _path);
          if (auto* socket = std::get_if<Descriptor>(&client); socket && same_user((*socket)->_fd))
          {
            send_descriptor((*socket)->_fd, _sharedMemory->_fd);
          }
        }
      }
      catch (...)
      {
        // Failed resource allocation cannot escape the pthread entry point.
        // An importer will receive a bounded connection or transfer error.
      }
    }

    std::filesystem::path _path;
    mapped::ProcessToken _process;
    Descriptor _sharedMemory;
    Descriptor _listener;
    Descriptor _workerEvent;
    std::optional<mapped::FileIdentity> _node;
    std::atomic_bool _stopping{false};
    pthread_t _worker{};
    bool _started{};
  };

  EphemeralBroker::EphemeralBroker(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  EphemeralBroker::~EphemeralBroker() = default;

  Result<std::unique_ptr<EphemeralBroker>> open_ephemeral_broker(
      const std::filesystem::path& path, int sharedMemoryFd)
  {
    const auto address = address_of(path);
    if (const auto* error = std::get_if<Error>(&address))
    {
      return *error;
    }
    const auto owner = mapped::bind_process_token(path);
    if (const auto* error = std::get_if<Error>(&owner))
    {
      return *error;
    }

    auto state = std::make_unique<EphemeralBroker::State>();
    state->_path = path;
    state->_process = std::get<mapped::ProcessToken>(owner);
    auto memory = duplicate(sharedMemoryFd, path);
    if (auto* error = std::get_if<Error>(&memory))
    {
      return std::move(*error);
    }
    state->_sharedMemory = std::move(std::get<Descriptor>(memory));
    auto listener = open_socket(path);
    if (auto* error = std::get_if<Error>(&listener))
    {
      return std::move(*error);
    }
    state->_listener = std::move(std::get<Descriptor>(listener));
    const auto fd = state->_listener->_fd;
    auto bound = publish_listener(fd, std::get<Address>(address), path);
    if (auto* error = std::get_if<Error>(&bound))
    {
      return std::move(*error);
    }
    state->_node = std::get<mapped::FileIdentity>(bound);
    if (::listen(fd, SOMAXCONN) != 0)
    {
      return mapped::native_io_error(path, "listen for ephemeral descriptors", errno);
    }
    auto wake = open_worker_event(fd, path);
    if (auto* error = std::get_if<Error>(&wake))
    {
      return std::move(*error);
    }
    state->_workerEvent = std::move(std::get<Descriptor>(wake));
    const auto result = ::pthread_create(&state->_worker, nullptr, [](void* context) noexcept -> void*
    {
      static_cast<EphemeralBroker::State*>(context)->serve();
      return nullptr;
    }, state.get());
    if (result != 0)
    {
      return mapped::native_io_error(path, "start ephemeral descriptor worker", result);
    }
    state->_started = true;
    return std::unique_ptr<EphemeralBroker>(new EphemeralBroker(std::move(state)));
  }

  Result<Descriptor> import_ephemeral_descriptor(const std::filesystem::path& path)
  {
    const auto address = address_of(path);
    if (const auto* error = std::get_if<Error>(&address))
    {
      return *error;
    }
    auto socket = open_socket(path);
    if (auto* error = std::get_if<Error>(&socket))
    {
      return std::move(*error);
    }
    auto fd = std::get<Descriptor>(socket)->_fd;
    const auto deadline = Clock::now() + exchange_timeout;
    auto connected = connect_socket(fd, std::get<Address>(address), path, deadline);
    if (auto* error = std::get_if<Error>(&connected))
    {
      return std::move(*error);
    }
    if (!std::get<bool>(connected))
    {
      return Descriptor{};
    }
    if (!same_user(fd))
    {
      return mapped::storage_error(ErrorCode::WrongOwner, path, "Ephemeral descriptor owner has another effective UID");
    }
    const auto ready = wait_ready(fd, POLLIN, deadline);
    if (ready < 0)
    {
      return mapped::native_io_error(path, "wait for ephemeral descriptor", errno);
    }
    if (ready == 0)
    {
      return mapped::storage_error(ErrorCode::OperationBusy, path, "Ephemeral descriptor transfer timed out");
    }
    struct Transfer
    {
      int _socket;
      bool _disconnected{};
    } transfer{fd};
    auto descriptor = mapped::open_fork_managed_descriptor([](void* context) noexcept
    {
      auto& state = *static_cast<Transfer*>(context);
      int received;
      do
      {
        received = receive_descriptor(state._socket, state._disconnected);
      } while (received == -1 && errno == EINTR);
      return received;
    }, &transfer, path);
    if (transfer._disconnected)
    {
      // Retirement can close an already connected client before the worker
      // passes a descriptor. Discovery can still try the other broker.
      return Descriptor{};
    }
    return descriptor;
  }
}
