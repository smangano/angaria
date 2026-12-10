#include "angaria/detail/byte_operations.h"
#include "angaria/detail/identity_helpers.h"
#include "angaria/detail/wire_codes.h"

#include "ephemeral_broker.h"
#include "ephemeral_geometry.h"
#include "message_retention.h"
#include "native_atomic.h"
#include "native_identity.h"
#include "public_runtime.h"
#include "queue_pressure_sampling.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <iomanip>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <type_traits>

#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace angaria::detail
{
  namespace
  {
    enum class Role
    {
      Writer,
      Source
    };

    using Clock = std::chrono::steady_clock;

    constexpr std::uint64_t region_magic = 0x32514853474e4141; // Shared Queue ABI v2.
    constexpr std::size_t released_offset = 64;
    constexpr std::size_t published_offset = 128;
    constexpr std::size_t writer_claim_offset = 192;
    constexpr std::size_t source_claim_offset = 200;
    constexpr std::size_t generation_high_offset = 208;
    constexpr std::size_t generation_low_offset = 216;
    constexpr std::uint64_t retired = std::uint64_t{1} << 63;
    constexpr std::uint64_t sequence_limit = retired - 1;

    struct SlotHeader
    {
      std::uint64_t _publicationSequence{};
      std::uint64_t _queueSequence{};
      std::int64_t _publishedNs{};
      std::uint32_t _schemaVersion{};
      std::uint32_t _payloadBytes{};
      std::uint32_t _flags{};
      std::uint16_t _schemaType{};
      std::uint16_t _format{};
    };

    static_assert(std::is_trivially_copyable_v<SlotHeader>);
    static_assert(sizeof(SlotHeader) <= ephemeral_slot_header_bytes);

    struct Region
    {
      ~Region()
      {
        if (!_bytes.empty())
        {
          ::munmap(_bytes.data(), _bytes.size());
        }
      }

      std::unique_ptr<mapped::CoordinationDescriptor> _descriptor;
      std::span<std::byte> _bytes;
      std::optional<mapped::AtomicWord> _released;
      std::optional<mapped::AtomicWord> _published;
      std::optional<mapped::AtomicWord> _writer;
      std::optional<mapped::AtomicWord> _source;

      mapped::AtomicWord& incarnation(Role role)
      {
        return role == Role::Writer ? *_writer : *_source;
      }

      // Retire the same word used to publish, so a concurrent send either
      // committed in this generation or failed without making the slot visible.
      void retire() noexcept
      {
        auto tail = _published->load_acquire();
        while ((tail & retired) == 0 && !_published->compare_exchange(tail, tail | retired))
        {
        }
      }
    };

    [[noreturn]] void native_failure(int error, const char* message)
    {
      const auto code = error == ENOSPC || error == ENOMEM ? ErrorCode::CapacityExceeded : ErrorCode::IoError;
      runtime_fail(code, "ephemeral.region",
                   std::string{message} + ": " + std::generic_category().message(error));
    }

    std::size_t mapping_bytes(const EphemeralQueueResources& options)
    {
      const auto bytes = ephemeral_region_bytes(options._capacity, options._payloadBytes);
      const auto page = ::sysconf(_SC_PAGESIZE);
      if (!bytes || page <= 0)
      {
        runtime_fail(ErrorCode::IoError, "ephemeral.region", "Invalid live Queue storage geometry");
      }
      const auto aligned = checked_align(*bytes, static_cast<std::uint64_t>(page));
      if (!aligned || *aligned > max_ephemeral_region_bytes)
      {
        runtime_fail(ErrorCode::CapacityExceeded, "ephemeral.region", "Queue mapping exceeds the native memory limit");
      }
      return static_cast<std::size_t>(*aligned);
    }

#if !defined(__linux__)
    std::string allocation_name()
    {
      std::random_device random;
      std::ostringstream name;
      name << "/ang" << std::hex << std::setfill('0');
      for (unsigned word = 0; word < 3; ++word)
      {
        name << std::setw(8) << static_cast<std::uint32_t>(random());
      }
      return name.str();
    }
#endif

    std::unique_ptr<mapped::CoordinationDescriptor> allocate_descriptor(std::size_t bytes)
    {
#if defined(__linux__)
      auto descriptor = runtime_value(mapped::open_fork_managed_descriptor([](void*) noexcept
      {
        return ::memfd_create("angaria-ephemeral", MFD_CLOEXEC | MFD_ALLOW_SEALING);
      }, nullptr, "ephemeral.region"));
#else
      // Darwin needs a temporary POSIX name to create memory. Remove it before
      // allocating or publishing any Queue storage. The broker passes the FD.
      auto name = allocation_name();
      auto descriptor = runtime_value(mapped::open_fork_managed_descriptor([](void* context) noexcept
      {
        const auto* path = static_cast<const std::string*>(context)->c_str();
        const auto fd = ::shm_open(path, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0 && ::shm_unlink(path) != 0)
        {
          const auto error = errno;
          ::close(fd);
          errno = error;
          return -1;
        }
        return fd;
      }, &name, "ephemeral.region"));
#endif
      if (::ftruncate(descriptor->_fd, static_cast<off_t>(bytes)) != 0)
      {
        native_failure(errno, "Could not size the shared Queue");
      }
#if defined(__linux__)
      // Reserve the small configured extent before publishing it. Sparse
      // tmpfs allocation failure must never surface as SIGBUS on a send.
      if (const auto error = ::posix_fallocate(descriptor->_fd, 0, static_cast<off_t>(bytes)); error != 0)
      {
        native_failure(error, "Could not reserve shared Queue memory");
      }
      if (::fcntl(descriptor->_fd, F_ADD_SEALS, F_SEAL_GROW | F_SEAL_SHRINK | F_SEAL_SEAL) != 0)
      {
        native_failure(errno, "Could not fix the shared Queue size");
      }
#endif
      return descriptor;
    }

    void validate_region_descriptor(int descriptor, std::size_t bytes)
    {
      struct stat info{};
      if (::fstat(descriptor, &info) != 0)
      {
        native_failure(errno, "Could not inspect the shared Queue");
      }
      if (info.st_size != static_cast<off_t>(bytes) || info.st_uid != ::geteuid())
      {
        runtime_fail(ErrorCode::IoError, "ephemeral.region", "Shared Queue size or owner differs from the sealed topology");
      }
#if defined(__linux__)
      const auto seals = ::fcntl(descriptor, F_GET_SEALS);
      if (seals < 0 || (seals & (F_SEAL_GROW | F_SEAL_SHRINK)) != (F_SEAL_GROW | F_SEAL_SHRINK))
      {
        runtime_fail(ErrorCode::IoError, "ephemeral.region", "Shared Queue has no fixed-size memory reservation");
      }
#endif
    }

    std::unique_ptr<Region> map_region(std::unique_ptr<mapped::CoordinationDescriptor> descriptor,
                                       std::size_t bytes)
    {
      validate_region_descriptor(descriptor->_fd, bytes);
      auto region = std::make_unique<Region>();
      region->_descriptor = std::move(descriptor);
      auto* address = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, region->_descriptor->_fd, 0);
      if (address == MAP_FAILED)
      {
        native_failure(errno, "Could not map the shared Queue");
      }
      region->_bytes = {static_cast<std::byte*>(address), bytes};
      region->_released = runtime_value(mapped::AtomicWord::bind(region->_bytes, released_offset));
      region->_published = runtime_value(mapped::AtomicWord::bind(region->_bytes, published_offset));
      region->_writer = runtime_value(mapped::AtomicWord::bind(region->_bytes, writer_claim_offset));
      region->_source = runtime_value(mapped::AtomicWord::bind(region->_bytes, source_claim_offset));
      return region;
    }

    std::array<std::uint64_t, 8> identity_words(const EphemeralQueueResources& options, SessionId session)
    {
      return {region_magic, session._high, session._low, static_cast<std::uint16_t>(options._queue),
              static_cast<std::uint16_t>(options._producer), static_cast<std::uint16_t>(options._consumer),
              options._capacity, options._payloadBytes};
    }

    std::unique_ptr<Region> create_region(const EphemeralQueueResources& options, SessionId session, std::size_t bytes)
    {
      auto region = map_region(allocate_descriptor(bytes), bytes);
      const auto words = identity_words(options, session);
      for (std::size_t index = 0; index < words.size(); ++index)
      {
        write_unsigned_le<std::uint64_t>(region->_bytes, index * sizeof(std::uint64_t), words[index]);
      }
      const auto generation = new_native_identity();
      write_unsigned_le<std::uint64_t>(region->_bytes, generation_high_offset, generation._high);
      write_unsigned_le<std::uint64_t>(region->_bytes, generation_low_offset, generation._low);
      return region;
    }

    void check_identity(std::span<const std::byte> header, const EphemeralQueueResources& options, SessionId session)
    {
      const auto words = identity_words(options, session);
      for (std::size_t index = 0; index < words.size(); ++index)
      {
        if (read_unsigned_le<std::uint64_t>(header, index * sizeof(std::uint64_t)) != words[index])
        {
          runtime_fail(ErrorCode::IoError, "ephemeral.region", "Shared Queue identity differs from the sealed topology");
        }
      }
    }

    std::filesystem::path broker_base(SessionId session, QueueId queue, bool createDirectory)
    {
      const auto directory = std::filesystem::path{"/tmp"} / ("angaria-eq-" + std::to_string(::geteuid()));
      if (createDirectory && ::mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST)
      {
        native_failure(errno, "Could not create the private Queue rendezvous directory");
      }
      struct stat info{};
      if (::lstat(directory.c_str(), &info) != 0)
      {
        if (!createDirectory && errno == ENOENT)
        {
          return {};
        }
        native_failure(errno, "Could not inspect the Queue rendezvous directory");
      }
      if (!S_ISDIR(info.st_mode) || info.st_uid != ::geteuid() || (info.st_mode & 0777) != 0700)
      {
        runtime_fail(ErrorCode::IoError, "ephemeral.broker", "Queue rendezvous requires a private directory owned by this user");
      }
      std::ostringstream name;
      name << std::hex << std::setfill('0') << std::setw(16) << session._high
           << std::setw(16) << session._low << '-' << static_cast<std::uint16_t>(queue);
      return directory / name.str();
    }

    std::filesystem::path broker_path(const std::filesystem::path& base, Role role)
    {
      auto path = base;
      path += role == Role::Writer ? ".w" : ".r";
      return path;
    }

    std::unique_ptr<Region> load_or_create_region(RuntimeAccess& access,
        const EphemeralQueueResources& options, Role role, const std::filesystem::path& base, SessionId session)
    {
      const auto bytes = mapping_bytes(options);
      const auto other = role == Role::Writer ? Role::Source : Role::Writer;
      auto descriptor = runtime_value(import_ephemeral_descriptor(broker_path(base, other)));
      if (descriptor)
      {
        auto region = map_region(std::move(descriptor), bytes);
        check_identity(region->_bytes, options, session);
        const auto peer = runtime_value(runtime_task_status(access, other == Role::Writer ? options._producer : options._consumer));
        const auto peerIncarnation = region->incarnation(other).load_acquire();
        if (peerIncarnation == 0 || peerIncarnation != peer._incarnation)
        {
          runtime_fail(ErrorCode::IoError, "ephemeral.broker", "Shared Queue peer claim differs from the current Task claim");
        }
        if (peer._attached && region->incarnation(role).load_acquire() == 0 &&
            (region->_published->load_acquire() & retired) == 0)
        {
          return region;
        }
        region->retire();
      }
      return create_region(options, session, bytes);
    }
  }

  Result<QueuePressureStatus> ephemeral_queue_pressure(const EphemeralQueueResources& options, SessionId session)
  {
    try
    {
      const auto base = broker_base(session, options._queue, false);
      if (!base.empty())
      {
        for (const auto role : {Role::Writer, Role::Source})
        {
          auto descriptor = runtime_value(import_ephemeral_descriptor(broker_path(base, role)));
          if (!descriptor)
          {
            continue;
          }

          // Attach only the control prefix through the existing same-user
          // broker. The observer never owns a role or maps live payload slots.
          validate_region_descriptor(descriptor->_fd, mapping_bytes(options));
          auto* address = ::mmap(nullptr, ephemeral_header_bytes, PROT_READ, MAP_SHARED, descriptor->_fd, 0);
          if (address == MAP_FAILED)
          {
            native_failure(errno, "Could not map the shared Queue control prefix");
          }
          const auto unmap = [](void* pointer) { ::munmap(pointer, ephemeral_header_bytes); };
          const std::unique_ptr<void, decltype(unmap)> mapping(address, unmap);
          const std::span<const std::byte> header{static_cast<const std::byte*>(address), ephemeral_header_bytes};
          const auto ownerOffset = role == Role::Writer ? writer_claim_offset : source_claim_offset;
          if (runtime_value(mapped::AtomicReadWord::bind(header, ownerOffset)).load_acquire() == 0)
          {
            // The broker can accept a connection before its opening endpoint
            // publishes the role's incarnation.
            continue;
          }
          check_identity(header, options, session);
          const auto released = runtime_value(mapped::AtomicReadWord::bind(header, released_offset));
          const auto published = runtime_value(mapped::AtomicReadWord::bind(header, published_offset));
          std::uint64_t accepted{};
          const auto sample = sample_credit([&] { return released.load_acquire(); }, [&]
          {
            accepted = published.load_acquire();
            return (accepted & retired) == 0;
          });
          if (sample._state == CreditSampleState::Retired)
          {
            continue;
          }
          if (sample._state == CreditSampleState::Busy)
          {
            runtime_fail(ErrorCode::OperationBusy, "queue.pressure", "Ephemeral slot release changed while sampling");
          }
          const auto returned = sample._returned;
          if (returned > accepted || accepted - returned > options._capacity)
          {
            runtime_fail(ErrorCode::IoError, "queue.pressure", "Ephemeral Queue pressure exceeds its bounds");
          }
          const auto unreturned = accepted - returned;
          const EphemeralQueueGeneration generation{
              read_unsigned_le<std::uint64_t>(header, generation_high_offset),
              read_unsigned_le<std::uint64_t>(header, generation_low_offset)};
          if (generation == EphemeralQueueGeneration{})
          {
            runtime_fail(ErrorCode::IoError, "queue.pressure", "Ephemeral Queue generation identity is missing");
          }
          return QueuePressureStatus{options._queue, DeliveryPolicy::Ephemeral, options._capacity, accepted,
                                     returned, unreturned, options._capacity - unreturned, generation};
        }
      }
      runtime_fail(ErrorCode::NotActive, "queue.pressure", "No live ephemeral Queue generation is available");
    }
    catch (...)
    {
      return runtime_caught_error();
    }
  }

  class EphemeralEndpointState
  {
  public:
    ~EphemeralEndpointState()
    {
      if (_active && mapped::owns_process(_task->_process))
      {
        _region->retire();
      }
    }

    std::span<std::byte> slot(std::uint64_t sequence) const
    {
      const auto index = (sequence - 1) % _options._capacity;
      return _region->_bytes.subspan(ephemeral_header_bytes + index * _stride, _stride);
    }

    std::shared_ptr<TaskState> _task;
    EphemeralQueueResources _options;
    std::shared_ptr<const RecordedSessionResources> _resources;
    std::unique_ptr<Region> _region;
    // The broker stops before the descriptor and mapping are destroyed.
    std::unique_ptr<EphemeralBroker> _broker;
    std::vector<std::shared_ptr<const MessageRetention>> _messageBindings;
    std::mutex _operation;
    std::atomic<bool> _active{false};
    std::uint64_t _stride{};
    std::uint64_t _issued{};
    std::uint64_t _acceptedId{};
    std::uint64_t _acceptedSequence{};
    std::uint64_t _borrowed{};
  };

  namespace
  {
    std::shared_ptr<EphemeralEndpointState> open_endpoint(const std::shared_ptr<TaskState>& task,
        std::shared_ptr<const RecordedSessionResources> resources, EphemeralQueueResources options, Role role)
    {
      runtime_check_messaging_owner(task);
      if (task->_claim._task != (role == Role::Writer ? options._producer : options._consumer))
      {
        runtime_fail(ErrorCode::WrongOwner, "ephemeral.endpoint", "This Task does not own the Queue endpoint");
      }
      std::lock_guard lock(task->_endpointMutex);
      auto& endpoints = role == Role::Writer ? task->_ephemeralWriters : task->_ephemeralSources;
      auto& reservation = endpoints[options._queue];
      if (const auto existing = reservation.lock(); existing && existing->_active.load(std::memory_order_acquire))
      {
        runtime_fail(ErrorCode::OwnershipBusy, "ephemeral.endpoint", "This Task claim already has the endpoint open");
      }
      auto state = std::make_shared<EphemeralEndpointState>();
      state->_task = task;
      state->_options = options;
      state->_resources = std::move(resources);
      state->_stride = *ephemeral_slot_bytes(options._payloadBytes);
      if (role == Role::Source)
      {
        const auto& bindings = *state->_resources->_payloadBindings;
        state->_messageBindings.reserve(bindings.size());
        for (const auto& binding : bindings)
        {
          state->_messageBindings.push_back(std::make_shared<const MessageRetention>(task->_claim._session, binding));
        }
      }

      RuntimeAccess access(task->_session);
      runtime_check_task(access, task);
      const auto base = broker_base(task->_claim._session, options._queue, true);
      state->_region = load_or_create_region(access, options, role, base, task->_claim._session);
      state->_broker = runtime_value(open_ephemeral_broker(broker_path(base, role), state->_region->_descriptor->_fd));
      state->_region->incarnation(role).store_release(task->_claim._incarnation);
      state->_active.store(true, std::memory_order_release);
      reservation = state;
      return state;
    }

    std::unique_lock<std::mutex> lock_endpoint(const std::shared_ptr<EphemeralEndpointState>& state)
    {
      runtime_check_messaging_owner(state ? state->_task : nullptr);
      std::unique_lock lock(state->_operation, std::try_to_lock);
      if (!lock)
      {
        runtime_fail(ErrorCode::OperationBusy, "ephemeral.endpoint", "An operation is already active on the endpoint");
      }
      return lock;
    }

    Region& active_region(EphemeralEndpointState& state)
    {
      if (!state._active.load(std::memory_order_acquire))
      {
        runtime_fail(ErrorCode::InvalidState, "ephemeral.endpoint", "The Queue endpoint is closed");
      }
      return *state._region;
    }

    std::uint64_t live_tail(Region& region)
    {
      const auto tail = region._published->load_acquire();
      if ((tail & retired) != 0)
      {
        runtime_fail(ErrorCode::QueueReset, "ephemeral.endpoint", "The shared Queue generation ended. Reopen both endpoints");
      }
      return tail;
    }

    template <typename Output, typename Operation>
    Output protect(Operation operation)
    {
      try
      {
        return operation();
      }
      catch (...)
      {
        return runtime_caught_error();
      }
    }

    std::size_t binding_index(const EphemeralEndpointState& state, SchemaId schema)
    {
      const auto& bindings = *state._resources->_payloadBindings;
      const auto found = std::ranges::lower_bound(bindings, schema_key(schema), {},
          [](const auto& entry) { return schema_key(entry._schema); });
      if (found == bindings.end() || found->_schema != schema)
      {
        runtime_fail(ErrorCode::SchemaConflict, "message.schema", "Message schema is absent from the sealed catalog");
      }
      return static_cast<std::size_t>(found - bindings.begin());
    }

    SlotHeader read_slot(std::span<const std::byte> slot) noexcept
    {
      SlotHeader result;
      std::memcpy(&result, slot.data(), sizeof(result));
      return result;
    }

    std::uint64_t check_latest(const EphemeralEndpointState& state, PublicationId publication,
                               ErrorCode missing)
    {
      if (publication._producer != state._task->_claim || publication._sequence == 0 ||
          (publication._sequence != state._issued && publication._sequence != state._acceptedId))
      {
        runtime_fail(missing, "ephemeral.publication", "Publication is outside this writer's live outcome window");
      }
      return publication._sequence;
    }

    OperationResult close_endpoint(const std::shared_ptr<EphemeralEndpointState>& state)
    {
      return protect<OperationResult>([&]
      {
        const auto lock = lock_endpoint(state);
        if (state->_active.load(std::memory_order_acquire))
        {
          state->_region->retire();
          state->_broker.reset();
          state->_region.reset();
          state->_active.store(false, std::memory_order_release);
        }
        return std::monostate{};
      });
    }
  }
}

namespace angaria
{
  using namespace detail;

  EphemeralQueueWriter::EphemeralQueueWriter(std::shared_ptr<EphemeralEndpointState> state)
      : _state(std::move(state))
  {
  }

  EphemeralSource::EphemeralSource(std::shared_ptr<EphemeralEndpointState> state)
      : _state(std::move(state))
  {
  }

  Result<EphemeralQueueWriter> Task::open_ephemeral_writer(QueueId queue)
  {
    return protect<Result<EphemeralQueueWriter>>([&]
    {
      auto resources = runtime_task_resources(_state, queue, {}, {}, true, true);
      const auto found = resources->_ephemeralQueues.find(queue);
      if (found == resources->_ephemeralQueues.end())
      {
        runtime_fail(ErrorCode::UnsupportedPolicy, "ephemeral.queue", "Queue is outside the ephemeral transport profile");
      }
      const auto options = found->second;
      return EphemeralQueueWriter{open_endpoint(_state, std::move(resources), options, Role::Writer)};
    });
  }

  Result<EphemeralQueueWriter> Task::open_ephemeral_writer(std::string_view queue)
  {
    return protect<Result<EphemeralQueueWriter>>([&]
    {
      runtime_check_task_owner(_state);
      return open_ephemeral_writer(runtime_value(Registry{_state->_session, _state}.find_queue(queue)));
    });
  }

  Result<EphemeralSource> Task::open_ephemeral_source(SourceQueueSetId source)
  {
    return protect<Result<EphemeralSource>>([&]
    {
      auto resources = runtime_task_resources(_state, {}, source, {}, true, true);
      const auto found = resources->_ephemeralSources.find(source);
      if (found == resources->_ephemeralSources.end())
      {
        runtime_fail(ErrorCode::UnsupportedPolicy, "ephemeral.source", "Source is outside the ephemeral transport profile");
      }
      const auto options = resources->_ephemeralQueues.at(found->second);
      return EphemeralSource{open_endpoint(_state, std::move(resources), options, Role::Source)};
    });
  }

  Result<EphemeralSource> Task::open_ephemeral_source(std::string_view source)
  {
    return protect<Result<EphemeralSource>>([&]
    {
      runtime_check_task_owner(_state);
      return open_ephemeral_source(runtime_value(Registry{_state->_session, _state}.find_source_set(source)));
    });
  }

  Result<PublicationId> EphemeralQueueWriter::next_publication_id()
  {
    return protect<Result<PublicationId>>([&]
    {
      const auto lock = lock_endpoint(_state);
      (void)live_tail(active_region(*_state));
      auto& counter = _state->_task->_ephemeralSequence;
      auto previous = counter.load(std::memory_order_relaxed);
      do
      {
        if (previous == sequence_limit)
        {
          runtime_fail(ErrorCode::CapacityExceeded, "ephemeral.publication", "Task publication sequence is exhausted");
        }
      }
      while (!counter.compare_exchange_weak(previous, previous + 1, std::memory_order_relaxed));
      _state->_issued = previous + 1;
      return PublicationId{_state->_task->_claim, _state->_issued};
    });
  }

  Result<std::uint64_t> EphemeralQueueWriter::send(PublicationId publication, MessageView message)
  {
    return protect<Result<std::uint64_t>>([&]() -> Result<std::uint64_t>
    {
      const auto lock = lock_endpoint(_state);
      auto& region = active_region(*_state);
      auto tail = live_tail(region);
      const auto id = check_latest(*_state, publication, ErrorCode::HistoryUnavailable);
      if (message._payload.size() > _state->_options._payloadBytes)
      {
        runtime_fail(ErrorCode::PayloadTooLarge, "message.payload", "Message exceeds the ephemeral Queue payload bound");
      }
      if (message._header._payloadBytes != message._payload.size())
      {
        runtime_fail(ErrorCode::InvalidArgument, "message.payload", "Declared payload length differs from supplied bytes");
      }
      const auto type = static_cast<std::uint16_t>(message._header._schema._type);
      const auto format = wire::encode(message._header._format, wire::payload_formats);
      if (!format)
      {
        runtime_fail(ErrorCode::UnsupportedPolicy, "message.format", "Unknown payload format");
      }
      if (id == _state->_acceptedId)
      {
        const auto slot = _state->slot(_state->_acceptedSequence);
        const auto prior = read_slot(slot);
        if (prior._schemaType != type || prior._schemaVersion != message._header._schema._version ||
            prior._format != *format || prior._flags != message._header._flags ||
            prior._payloadBytes != message._payload.size() ||
            !std::ranges::equal(message._payload, slot.subspan(ephemeral_slot_header_bytes, prior._payloadBytes)))
        {
          runtime_fail(ErrorCode::Conflict, "ephemeral.publication", "Retry differs from the accepted publication");
        }
        return _state->_acceptedSequence;
      }

      const auto credit = region._released->load_acquire();
      if (credit > tail || tail - credit > _state->_options._capacity)
      {
        runtime_fail(ErrorCode::IoError, "ephemeral.credit", "Shared Queue credit is outside its bounded interval");
      }
      if (tail - credit == _state->_options._capacity)
      {
        // Backpressure is expected. Keep both diagnostics within the small
        // string storage of the supported standard libraries.
        return Error{ErrorCode::QueueFull, "Queue is full", "queue.credit"};
      }
      if (tail == sequence_limit)
      {
        runtime_fail(ErrorCode::CapacityExceeded, "ephemeral.sequence", "Queue sequence is exhausted");
      }
      const auto& binding = _state->_resources->_payloadBindings->at(binding_index(*_state, message._header._schema));
      runtime_value(MessageAccess::validate_outgoing(message, binding));

      const auto sequence = tail + 1;
      const SlotHeader header{id, sequence, runtime_now_ns(), message._header._schema._version,
                              static_cast<std::uint32_t>(message._payload.size()), message._header._flags, type, *format};
      const auto slot = _state->slot(sequence);
      std::memcpy(slot.data(), &header, sizeof(header));
      if (!message._payload.empty())
      {
        std::memcpy(slot.data() + ephemeral_slot_header_bytes, message._payload.data(), message._payload.size());
      }
      if (!region._published->compare_exchange(tail, sequence))
      {
        runtime_fail(ErrorCode::QueueReset, "ephemeral.endpoint", "The Queue generation ended before the send committed");
      }
      _state->_acceptedId = id;
      _state->_acceptedSequence = sequence;
      return sequence;
    });
  }

  Result<std::uint64_t> EphemeralQueueWriter::publication_status(PublicationId publication)
  {
    return protect<Result<std::uint64_t>>([&]
    {
      const auto lock = lock_endpoint(_state);
      if (!_state->_active.load(std::memory_order_acquire) ||
          (active_region(*_state)._published->load_acquire() & retired) != 0)
      {
        runtime_fail(ErrorCode::HistoryUnavailable, "ephemeral.publication", "The Queue generation has ended");
      }
      if (check_latest(*_state, publication, ErrorCode::HistoryUnavailable) != _state->_acceptedId)
      {
        runtime_fail(ErrorCode::NotFound, "ephemeral.publication", "The issued publication has not been accepted");
      }
      return _state->_acceptedSequence;
    });
  }

  ReceiveResult EphemeralSource::receive(std::chrono::nanoseconds timeout, std::stop_token stop)
  {
    return protect<ReceiveResult>([&]() -> ReceiveResult
    {
      const auto lock = lock_endpoint(_state);
      auto& region = active_region(*_state);
      if (timeout.count() < 0)
      {
        runtime_fail(ErrorCode::InvalidArgument, "ephemeral.receive", "Receive timeout cannot be negative");
      }
      if (_state->_borrowed != 0)
      {
        region._released->store_release(_state->_borrowed);
        _state->_borrowed = 0;
      }
      const auto credit = region._released->load_acquire();
      auto deadline = Clock::time_point::min();
      if (timeout.count() != 0)
      {
        const auto now = Clock::now();
        const auto left = Clock::time_point::max() - now;
        deadline = now + std::min(left, std::chrono::duration_cast<Clock::duration>(timeout));
      }
      for (;;)
      {
        if (stop.stop_requested())
        {
          runtime_fail(ErrorCode::Cancelled, "ephemeral.receive", "The receive was canceled");
        }
        const auto tail = live_tail(region);
        if (credit > tail || tail - credit > _state->_options._capacity)
        {
          runtime_fail(ErrorCode::IoError, "ephemeral.credit", "Shared Queue credit is outside its bounded interval");
        }
        if (credit < tail)
        {
          const auto sequence = credit + 1;
          const auto slot = _state->slot(sequence);
          const auto header = read_slot(slot);
          const auto incarnation = region._writer->load_acquire();
          if (header._queueSequence != sequence || header._publicationSequence == 0 || incarnation == 0 ||
              header._payloadBytes > _state->_options._payloadBytes)
          {
            runtime_fail(ErrorCode::IoError, "ephemeral.delivery", "Invalid committed Queue slot");
          }
          const auto format = wire::decode(header._format, wire::payload_formats);
          const SchemaId schema{static_cast<MessageType>(header._schemaType), header._schemaVersion};
          const auto& retention = _state->_messageBindings[binding_index(*_state, schema)];
          if (!format || !retention->_binding.matches_shape(*format, header._payloadBytes))
          {
            runtime_fail(ErrorCode::IoError, "ephemeral.delivery", "Committed Queue slot differs from its schema");
          }
          const auto publishedAt = UtcTimestamp{std::chrono::nanoseconds{header._publishedNs}};
          const auto& claim = _state->_task->_claim;
          MessageHeader messageHeader{schema, *format, {{claim._session, _state->_options._producer, incarnation},
                                header._publicationSequence}, publishedAt, header._payloadBytes, header._flags,
                                _state->_options._queue, sequence, claim, publishedAt,
                                UtcTimestamp{std::chrono::nanoseconds{runtime_now_ns()}}};
          _state->_borrowed = sequence;
          return MessageAccess::borrow_checked(std::move(messageHeader),
              slot.subspan(ephemeral_slot_header_bytes, header._payloadBytes), retention);
        }
        if (timeout.count() == 0 || Clock::now() >= deadline)
        {
          return ReceiveTimeout{};
        }
        std::this_thread::yield();
      }
    });
  }

  OperationResult EphemeralQueueWriter::close()
  {
    return close_endpoint(_state);
  }

  OperationResult EphemeralSource::close()
  {
    return close_endpoint(_state);
  }
}
