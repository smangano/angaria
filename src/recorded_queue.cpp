#include "recorded_queue.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/error_support.h"
#include "angaria/detail/identity_helpers.h"
#include "angaria/detail/wire_codes.h"
#include "fair_budget.h"
#include "message_retention.h"
#include "native_atomic.h"
#include "native_claim.h"
#include "native_file.h"
#include "payload_binding.h"
#include "performance_diagnostics.h"
#include "runtime_state.h"
#include "source_notification.h"
#include "source_random.h"
#include "source_selection_policy.h"
#include "topology_policy.h"

#include <algorithm>
#include <array>
#include <limits>
#include <span>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace angaria::detail::recorded
{
  namespace
  {
    namespace mapped = angaria::detail::mapped;
    constexpr std::size_t connection_prefix_bytes = 4096;
    constexpr std::size_t credit_offset = 256;
    constexpr std::size_t consumer_incarnation_offset = 512;
    constexpr std::size_t acknowledged_sequence_offset = 768;
    constexpr std::size_t readiness_offset = 1024;
    constexpr std::size_t credit_wake_offset = 1280;
    constexpr std::size_t slot_bytes = 64;
    constexpr std::string_view connection_magic = "ANGACONN";
    constexpr std::uint16_t connection_format_major = 5;
    constexpr std::uint16_t connection_format_minor = 3;

    std::filesystem::path progress_path(const RecordedQueueOptions& options)
    {
      if (!options._progressPath.empty())
      {
        return options._progressPath;
      }
      auto path = options._connectionPath;
      path += ".progress";
      return path;
    }

    template <typename T>
    T value(Result<T> result)
    {
      return value_or_throw<CodecFailure>(std::move(result));
    }

    void require(bool condition, ErrorCode code, std::string_view message)
    {
      codec_require(condition, code, "recorded_queue", message);
    }

    template <typename T, typename Function>
    Result<T> protect(Function&& operation)
    {
      try
      {
        return operation();
      }
      catch (const CodecFailure& failure)
      {
        return failure._error;
      }
      catch (...)
      {
        return runtime_caught_error();
      }
    }

    template <typename Entry, typename Id>
    const Entry& selected_snapshot(const std::vector<Entry>& entries, Id id)
    {
      const Entry* selected{};
      for (const auto& entry : entries)
      {
        if (entry._id == id)
        {
          require(!selected, ErrorCode::ConfigurationMismatch, "Duplicate selected catalog identity");
          selected = &entry;
        }
      }
      require(selected, ErrorCode::ConfigurationMismatch, "Selected identity is absent from the frozen catalog");
      return *selected;
    }

    struct BoundSchema
    {
      const PayloadBinding* _payload;
      MessageView _messageTemplate;
    };

    std::shared_ptr<const std::vector<PayloadBinding>> checked_options(const RecordedQueueOptions& options)
    {
      const auto& header = options._log._header;
      value(encode_producer_header(header));
      value(live_profile_compatibility(header, value(mapped::qualify_native_profile())._liveAbiProfile));
      require(!options._connectionPath.empty() && options._connectionPath != options._producerPaths._log &&
                  options._connectionPath != options._producerPaths._owner,
              ErrorCode::InvalidArgument, "Connection path must be nonempty and separate from producer resources");
      {
        const auto path = progress_path(options);
        require(path != options._connectionPath && path != options._producerPaths._log &&
                    path != options._producerPaths._owner,
                ErrorCode::InvalidArgument, "Acknowledged progress must have a separate resource path");
      }
      require(options._queue != QueueId::Invalid && options._source != SourceQueueSetId::Invalid &&
                  options._consumer != TaskId::Invalid &&
                  std::count(options._log._queues.begin(), options._log._queues.end(), options._queue) == 1,
              ErrorCode::UnsupportedPolicy, "Recorded binding requires its outgoing Queue and registered Tasks");
      require(options._capacity != 0 && options._capacity <= 65536 &&
                  options._capacity <= header._publicationCapacity && options._generation != 0 &&
                  options._topologyRevision != 0 &&
                  options._topologyRevision <= header._catalogRevision,
              ErrorCode::InvalidArgument, "Invalid recorded Queue bounds or catalog references");
      require(options._catalog._revision == header._catalogRevision &&
                  options._catalog._currentRevision == header._catalogRevision,
              ErrorCode::ConfigurationMismatch, "Recorded endpoints require the exact sealed catalog revision");
      for (const auto task : {header._producer, options._consumer})
      {
        const auto& definition = selected_snapshot(options._catalog._tasks, task);
        if (definition._descriptor._kind == TaskKind::Thread)
        {
          require(definition._descriptor._process && *definition._descriptor._process != task &&
                      selected_snapshot(options._catalog._tasks, *definition._descriptor._process)._descriptor._kind == TaskKind::Process,
                  ErrorCode::ConfigurationMismatch, "Thread Task requires a registered Process parent");
        }
        else
        {
          require(definition._descriptor._kind == TaskKind::Process && !definition._descriptor._process,
                  ErrorCode::ConfigurationMismatch, "Invalid Process Task definition");
        }
      }
      const auto& queue = selected_snapshot(options._catalog._queues, options._queue);
      const auto& source = selected_snapshot(options._catalog._sources, options._source);
      require(queue._state == EntityState::Active && source._state == EntityState::Active &&
                  queue._descriptor._producer == header._producer && queue._descriptor._sourceSet == options._source &&
                  queue._registration._revision == options._topologyRevision &&
                  source._descriptor._owner == options._consumer &&
                  std::count(source._members.begin(), source._members.end(), options._queue) == 1 &&
                  queue._descriptor._priority == options._priority &&
                  queue._descriptor._delivery.value_or(DeliveryPolicy::RecoverFromLog) == options._delivery &&
                  source._descriptor._wait.value_or(WaitPolicy::Spin) == options._wait,
              ErrorCode::ConfigurationMismatch, "Queue/Source differs from the sealed active topology");
      for (const auto outgoing : options._log._queues)
      {
        const auto& definition = selected_snapshot(options._catalog._queues, outgoing);
        require(definition._descriptor._producer == header._producer,
                ErrorCode::ConfigurationMismatch, "Producer log includes another Task's outgoing Queue");
      }
      for (const auto& binding : options._log.publishing_sets())
      {
        const auto& definition = selected_snapshot(options._catalog._publishing, binding._id);
        require(definition._state == EntityState::Active && definition._descriptor._owner == header._producer &&
                    definition._topologyRevision == binding._topologyRevision &&
                    definition._descriptor._destinations == binding._destinations &&
                    definition._descriptor._acceptance.value_or(AcceptancePolicy::AllDestinations) ==
                        binding._acceptance,
                ErrorCode::ConfigurationMismatch, "Publishing binding differs from the sealed active topology");
      }
      require((!queue._descriptor._ringCapacity || *queue._descriptor._ringCapacity == options._capacity) &&
                  (options._delivery == DeliveryPolicy::RecoverFromLog || options._delivery == DeliveryPolicy::AllowLoss) &&
                  (!source._descriptor._selection || supports_source_selection(*source._descriptor._selection)) &&
                  supports_source_wait(options._wait),
              ErrorCode::UnsupportedPolicy, "Recorded profile does not support the configured delivery, selection or wait policy");
      require(valid_source_priority(source._descriptor._selection.value_or(SelectionPolicy::Strict), options._priority),
              ErrorCode::InvalidArgument, "Fair and WeightedRandom Sources require positive priorities");
      require(source._descriptor._randomSeed.has_value() ==
                  (source._descriptor._selection == SelectionPolicy::WeightedRandom),
              ErrorCode::ConfigurationMismatch, "WeightedRandom Source binding must carry its recorded seed");
      if (options._log._payloadBindings)
      {
        require(!options._log._payloadBindings->empty() &&
                    options._log._payloadBindings->size() == options._catalog._messages.size(),
                ErrorCode::ConfigurationMismatch, "Public recorded binding requires all sealed exact schemas");
        return options._log._payloadBindings;
      }
      auto bindings = options._schemaBindings;
      if (bindings.empty())
      {
        bindings.push_back({options._schema, options._schemaReference});
      }
      else
      {
        require(bindings.size() == options._catalog._messages.size(), ErrorCode::ConfigurationMismatch,
                "Public recorded binding must cache all registered exact schemas");
      }
      std::sort(bindings.begin(), bindings.end(), [](const auto& left, const auto& right)
      {
        return schema_key(left._schema) < schema_key(right._schema);
      });
      auto schemas = std::make_shared<std::vector<PayloadBinding>>();
      schemas->reserve(bindings.size());
      for (const auto& binding : bindings)
      {
        require(binding._reference >= producer_header_bytes && binding._reference % 8 == 0 &&
                    fits_host_size(binding._reference) &&
                    (schemas->empty() || schema_key(schemas->back()._schema) < schema_key(binding._schema)),
                ErrorCode::InvalidArgument, "Invalid or duplicate exact schema binding");
        auto schema = value(PayloadBinding::from_snapshot(options._catalog, binding._schema, binding._reference,
            header._fileBytes));
        require(schema._profile == PayloadProfile::FixedBinary, ErrorCode::ConfigurationMismatch,
                "Bounded-byte Queues require sealed producer payload bindings");
        schemas->push_back(std::move(schema));
      }
      return schemas;
    }

    std::uint64_t connection_size(const RecordedQueueOptions& options)
    {
      // checked_options has already bounded capacity to 65,536.
      return connection_prefix_bytes + options._capacity * slot_bytes;
    }

    using ConnectionHeader = std::array<std::byte, producer_immutable_bytes>;

    constexpr bool uses_credit_wake(const RecordedQueueOptions& options) noexcept
    {
      return options._wait == WaitPolicy::EventFd && options._delivery == DeliveryPolicy::RecoverFromLog;
    }

    constexpr std::uint64_t connection_features(const RecordedQueueOptions& options) noexcept
    {
      return (options._acknowledged ? 7u : 5u) | (options._delivery == DeliveryPolicy::AllowLoss ? 8u : 0u) |
          (options._wait == WaitPolicy::EventFd ? mapped::source_readiness_feature : 0u) |
          (uses_credit_wake(options) ? mapped::queue_credit_wait_feature : 0u);
    }

    ConnectionHeader connection_header(const RecordedQueueOptions& options, mapped::FileIdentity identity,
                                        std::span<const PayloadBinding> schemas, mapped::FileIdentity connectionIdentity,
                                        mapped::FileIdentity progressIdentity = {})
    {
      ConnectionHeader bytes{};
      for (std::size_t index = 0; index != connection_magic.size(); ++index)
      {
        bytes[index] = static_cast<std::byte>(static_cast<unsigned char>(connection_magic[index]));
      }
      const auto& log = options._log._header;
      write_unsigned_le<std::uint16_t>(bytes, 8, connection_format_major);
      write_unsigned_le<std::uint16_t>(bytes, 10, connection_format_minor);
      write_unsigned_le<std::uint32_t>(bytes, 12, connection_prefix_bytes);
      write_unsigned_le<std::uint64_t>(bytes, 16, log._session._high);
      write_unsigned_le<std::uint64_t>(bytes, 24, log._session._low);
      write_unsigned_le<std::uint16_t>(bytes, 32, static_cast<std::uint16_t>(options._queue));
      write_unsigned_le<std::uint16_t>(bytes, 34, static_cast<std::uint16_t>(log._producer));
      write_unsigned_le<std::uint16_t>(bytes, 36, static_cast<std::uint16_t>(options._consumer));
      write_unsigned_le<std::uint16_t>(bytes, 38, static_cast<std::uint16_t>(options._source));
      write_unsigned_le<std::uint64_t>(bytes, 40, log._catalogRevision);
      write_unsigned_le<std::uint16_t>(bytes, 48, static_cast<std::uint16_t>(schemas.front()._schema._type));
      write_unsigned_le<std::uint32_t>(bytes, 52, schemas.front()._schema._version);
      write_unsigned_le<std::uint64_t>(bytes, 56, schemas.front()._reference);
      write_unsigned_le<std::uint64_t>(bytes, 64, options._topologyRevision);
      write_unsigned_le<std::uint64_t>(bytes, 72, options._generation);
      write_unsigned_le<std::uint64_t>(bytes, 80, options._capacity);
      write_unsigned_le<std::uint64_t>(bytes, 88, identity._device);
      write_unsigned_le<std::uint64_t>(bytes, 96, identity._inode);
      write_unsigned_le<std::uint64_t>(bytes, 104, log._fileBytes);
      write_unsigned_le<std::uint64_t>(bytes, 112, log._publicationCapacity);
      write_unsigned_le<std::uint32_t>(bytes, 120, log._liveAbiProfile);
      write_unsigned_le<std::uint16_t>(bytes, 124, log_synchronization_version);
      write_unsigned_le<std::uint16_t>(bytes, 126, 8);
      const auto& primary = schemas.front();
      write_unsigned_le<std::uint64_t>(bytes, 128, primary._profile == PayloadProfile::FixedBinary ? primary._payloadBytes : 0);
      write_unsigned_le<std::uint64_t>(bytes, 136, connection_features(options));
      write_unsigned_le<std::uint64_t>(bytes, 144, connection_size(options));
      write_unsigned_le<std::uint64_t>(bytes, 152, connectionIdentity._device);
      write_unsigned_le<std::uint64_t>(bytes, 160, connectionIdentity._inode);
      write_unsigned_le<std::uint64_t>(bytes, 168, progressIdentity._device);
      write_unsigned_le<std::uint64_t>(bytes, 176, progressIdentity._inode);
      // Bind the complete sealed schema list, including the profile and bound.
      // The caller's catalog authority and revision remain the trust boundary.
      std::uint64_t fingerprint = 14695981039346656037ULL;
      for (const auto& schema : schemas)
      {
        const auto profile = schema._profile == PayloadProfile::BoundedBytes ? std::uint64_t{1} : std::uint64_t{0};
        const std::array words{static_cast<std::uint64_t>(schema._schema._type),
            static_cast<std::uint64_t>(schema._schema._version), schema._reference, profile,
            static_cast<std::uint64_t>(*wire::encode(schema.format(), wire::payload_formats)), schema._payloadBytes};
        for (const auto word : words)
        {
          for (std::size_t byte = 0; byte != 8; ++byte)
          {
            fingerprint ^= static_cast<unsigned char>(word >> (byte * 8));
            fingerprint *= 1099511628211ULL;
          }
        }
      }
      write_unsigned_le<std::uint64_t>(bytes, 184, schemas.size());
      write_unsigned_le<std::uint64_t>(bytes, 192, fingerprint);
      const auto& source = selected_snapshot(options._catalog._sources, options._source);
      const auto selection = source._descriptor._selection.value_or(SelectionPolicy::Strict);
      write_unsigned_le<std::uint16_t>(bytes, 200, *wire::encode(selection, wire::selection_policies));
      write_unsigned_le<std::uint64_t>(bytes, 208, options._priority);
      write_unsigned_le<std::uint64_t>(bytes, 216, source._members.size());
      write_unsigned_le<std::uint16_t>(bytes, 224, *wire::encode(options._delivery, wire::delivery_policies));
      write_unsigned_le<std::uint16_t>(bytes, 226, *wire::encode(options._wait, wire::wait_policies));
      return bytes;
    }

    struct Slot
    {
      mapped::AtomicWord _stamp;
      mapped::AtomicWord _offset;
      mapped::AtomicWord _end;
      mapped::AtomicWord _generation;
    };

    struct Connection
    {
      Connection(const RecordedQueueOptions& options, std::shared_ptr<const std::vector<PayloadBinding>> schemas)
          : _session(options._log._header._session), _producer(options._log._header._producer), _queue(options._queue), _source(options._source),
            _consumer(options._consumer),
            _topologyRevision(options._topologyRevision), _generation(options._generation),
            _capacity(options._capacity), _publicationCapacity(options._log._header._publicationCapacity),
            _delivery(options._delivery), _payloadBindings(std::move(schemas))
      {
      }

      // Consumer lifetime claim closes last, after all mappings and bound data.
      std::optional<mapped::NativeClaim> _claim;
      mapped::NativeFile _file;
      mapped::MappedRegion _mapping;
      std::optional<mapped::AtomicWord> _credit;
      std::optional<mapped::AtomicWord> _incarnation;
      std::optional<mapped::AtomicWord> _acknowledgedSequence;
      std::vector<Slot> _slots;
      std::vector<BoundSchema> _schemas;
      SessionId _session;
      TaskId _producer;
      QueueId _queue;
      SourceQueueSetId _source;
      TaskId _consumer;
      std::uint64_t _topologyRevision;
      std::uint64_t _generation;
      std::uint64_t _capacity;
      std::uint64_t _publicationCapacity;
      std::uint64_t _observedCredit{};
      std::uint64_t _observedAcknowledged{};
      std::thread::id _thread{std::this_thread::get_id()};
      bool _failed{};
      bool _inOperation{};
      bool _threadBound{true};
      DeliveryPolicy _delivery; // Uses trailing padding; keep established hot-member offsets.
      std::shared_ptr<const std::vector<PayloadBinding>> _payloadBindings;
      std::optional<mapped::AtomicWord> _readiness;
      std::optional<mapped::AtomicWord> _creditWake;
      mapped::FileIdentity _identity;
      mapped::FileIdentity _producerLogIdentity;

      void check_thread(bool allowFailed = false) const
      {
        if (_claim)
        {
          value(_claim->check_owner());
        }
        require(!_threadBound || _thread == std::this_thread::get_id(), ErrorCode::WrongOwner, "Recorded endpoint belongs to another thread");
        require(!_inOperation, ErrorCode::InvalidState, "Recorded endpoint cannot reenter an operation");
        require(allowFailed || !_failed, ErrorCode::IoError, "Recorded endpoint requires reopening after validation failure");
      }

      const BoundSchema& schema(SchemaId id, ErrorCode code = ErrorCode::SchemaConflict) const
      {
        // The usual one-schema binding stays one comparison. No codec, Registry
        // snapshot or retention allocation is constructed while messaging.
        if (_schemas.front()._payload->_schema == id)
        {
          return _schemas.front();
        }
        const auto selected = std::lower_bound(_schemas.begin(), _schemas.end(), schema_key(id),
            [](const auto& entry, const auto& key)
            {
              return schema_key(entry._payload->_schema) < key;
            });
        require(selected != _schemas.end() && selected->_payload->_schema == id, code,
                "Message schema is absent from the sealed exact-schema cache");
        return *selected;
      }

      std::uint64_t read_credit(std::uint64_t accepted)
      {
        if (_claim)
        {
          ANGARIA_DIAGNOSTIC_COUNT(ConsumerCreditRefreshes, 1);
        }
        const auto credit = _credit->load_acquire();
        if (credit < _observedCredit || credit > accepted || credit > _publicationCapacity)
        {
          _failed = true;
          require(false, ErrorCode::IoError, "Returned Queue credit is outside accepted monotonic progress");
        }
        _observedCredit = credit;
        return credit;
      }

      Slot& slot(std::uint64_t sequence)
      {
        return _slots[static_cast<std::size_t>((sequence - 1) % _capacity)];
      }
    };

    void publish_hint(Connection& connection, const LogReference& reference, std::uint64_t sequence,
                      std::uint64_t accepted, RecordedQueueObserver* observer = nullptr)
    {
      if (connection._delivery == DeliveryPolicy::AllowLoss || sequence <= connection.read_credit(accepted))
      {
        return; // The loss profile uses the log; catch-up can already return reliable credit.
      }
      auto& slot = connection.slot(sequence);
      slot._offset.store_release(reference._offset);
      slot._end.store_release(reference._end);
      slot._generation.store_release(connection._generation);
      if (observer)
      {
        value(observer->checkpoint(RecordedQueueCheckpoint::DescriptorBeforeStamp));
      }
      slot._stamp.store_release(sequence);
      if (observer)
      {
        value(observer->checkpoint(RecordedQueueCheckpoint::DescriptorPublished));
      }
    }

    void validate_connection_file(const RecordedQueueOptions& options, const mapped::NativeFile& file,
                                  mapped::FileIdentity connectionIdentity, mapped::FileIdentity logIdentity,
                                  std::span<const PayloadBinding> schemas)
    {
      mapped::FileIdentity progressIdentity{};
      require(value(file.size()) == connection_size(options) && connectionIdentity != logIdentity,
              ErrorCode::ConfigurationMismatch, "Recorded connection has an invalid reservation or resource alias");
      ConnectionHeader actual{};
      value(file.read_exact(0, actual));
      require(std::equal(connection_magic.begin(), connection_magic.end(), actual.begin(), [](char expected, std::byte stored)
              {
                return static_cast<unsigned char>(expected) == std::to_integer<unsigned char>(stored);
              }),
              ErrorCode::IoError, "Invalid recorded connection magic");
      require(read_unsigned_le<std::uint16_t>(actual, 8) == connection_format_major &&
                  read_unsigned_le<std::uint16_t>(actual, 10) == connection_format_minor &&
                  read_unsigned_le<std::uint32_t>(actual, 120) == options._log._header._liveAbiProfile &&
                  read_unsigned_le<std::uint16_t>(actual, 124) == log_synchronization_version &&
                  read_unsigned_le<std::uint16_t>(actual, 126) == 8 &&
                  read_unsigned_le<std::uint64_t>(actual, 136) == connection_features(options),
              ErrorCode::UnsupportedPolicy, "Unsupported recorded connection format, native profile or required features");
      {
        auto progress = value(mapped::NativeFile::open_existing(progress_path(options), mapped::FileAccess::ReadOnly));
        progressIdentity = value(progress.identity());
        require(progressIdentity != connectionIdentity && progressIdentity != logIdentity,
                ErrorCode::ConfigurationMismatch, "Acknowledged progress aliases a connection resource");
      }
      require(actual == connection_header(options, logIdentity, schemas, connectionIdentity, progressIdentity),
              ErrorCode::ConfigurationMismatch, "Recorded connection differs from its sealed context or generation");
    }

    std::unique_ptr<Connection> open_connection(const RecordedQueueOptions& options, bool consumer)
    {
      auto connection = std::make_unique<Connection>(options, checked_options(options));
      if (consumer)
      {
        connection->_claim.emplace(value(mapped::NativeClaim::acquire_existing(options._connectionPath)));
      }
      auto log = value(mapped::NativeFile::open_existing(options._producerPaths._log, mapped::FileAccess::ReadOnly,
                                                         options._log._header._fileBytes));
      const auto logIdentity = value(log.identity());
      connection->_file = value(mapped::NativeFile::open_existing(options._connectionPath, mapped::FileAccess::ReadWrite,
                                                                   connection_size(options)));
      const auto connectionIdentity = value(connection->_file.identity());
      require(!connection->_claim || value(connection->_claim->identity()) == connectionIdentity,
              ErrorCode::ConfigurationMismatch, "Claimed connection inode changed while opening");
      validate_connection_file(options, connection->_file, connectionIdentity, logIdentity, *connection->_payloadBindings);
      connection->_mapping = value(connection->_file.map_read_write(0, connection_size(options)));
      const auto bytes = value(connection->_mapping.writable_bytes());
      connection->_credit.emplace(value(mapped::AtomicWord::bind(bytes, credit_offset)));
      connection->_incarnation.emplace(value(mapped::AtomicWord::bind(bytes, consumer_incarnation_offset)));
      if (options._acknowledged)
      {
        connection->_acknowledgedSequence.emplace(value(mapped::AtomicWord::bind(bytes, acknowledged_sequence_offset)));
      }
      if (options._wait == WaitPolicy::EventFd)
      {
        connection->_readiness.emplace(value(mapped::AtomicWord::bind(bytes, readiness_offset)));
        connection->_identity = connectionIdentity;
        connection->_producerLogIdentity = logIdentity;
      }
      if (uses_credit_wake(options))
      {
        connection->_creditWake.emplace(value(mapped::AtomicWord::bind(bytes, credit_wake_offset)));
      }
      connection->_slots.reserve(static_cast<std::size_t>(options._capacity));
      for (std::size_t index = 0; index != options._capacity; ++index)
      {
        const auto offset = connection_prefix_bytes + index * slot_bytes;
        connection->_slots.push_back(Slot{value(mapped::AtomicWord::bind(bytes, offset)),
            value(mapped::AtomicWord::bind(bytes, offset + 8)), value(mapped::AtomicWord::bind(bytes, offset + 16)),
            value(mapped::AtomicWord::bind(bytes, offset + 24))});
      }
      connection->_schemas.reserve(connection->_payloadBindings->size());
      for (const auto& schema : *connection->_payloadBindings)
      {
        MessageHeader header;
        header._schema = schema._schema;
        header._format = schema.format();
        connection->_schemas.push_back({&schema, value(MessageAccess::bind(header, {}, connection->_session, schema))});
      }
      return connection;
    }

    struct OperationScope
    {
      explicit OperationScope(bool& busy) : _busy(busy)
      {
        _busy = true;
      }
      ~OperationScope()
      {
        _busy = false;
      }
      bool& _busy;
    };

    ProducerAppendResult append_result(const PublicationRecordView& record, bool duplicate)
    {
      return {record._reference, record._recordOrdinal, value(record.destination_at(0))._queueSequence, duplicate};
    }

    std::optional<DestinationRecord> publishing_destination(const PublicationRecordView& record, QueueId queue,
        std::size_t first = 0)
    {
      for (std::size_t index = first; index != record.destination_count(); ++index)
      {
        const auto row = value(record.destination_at(index));
        if (row._queue == queue && row._status == DestinationStatus::Accepted)
        {
          return row;
        }
      }
      return std::nullopt;
    }

    bool routes_queue(const PublicationRecordView& record, QueueId queue)
    {
      const auto first = value(record.destination_at(0));
      if (first._queue == queue)
      {
        return first._status == DestinationStatus::Accepted;
      }
      return record._publishingSet != PublishingQueueSetId::Invalid && publishing_destination(record, queue, 1).has_value();
    }

    DestinationRecord selected_destination(const PublicationRecordView& record, QueueId queue)
    {
      const auto first = value(record.destination_at(0));
      if (first._queue == queue || record._publishingSet == PublishingQueueSetId::Invalid)
      {
        require(first._status == DestinationStatus::Accepted, ErrorCode::IoError,
                "Publication rejected the bound Queue");
        return first;
      }
      const auto row = publishing_destination(record, queue, 1);
      require(row.has_value(), ErrorCode::IoError, "Publication has no accepted route for the bound Queue");
      return *row;
    }

    std::optional<LogReference> next_hint(Connection& connection, std::uint64_t sequence)
    {
      if (sequence <= connection._observedCredit)
      {
        return std::nullopt;
      }
      const auto& slot = connection.slot(sequence);
      const auto stamp = slot._stamp.load_acquire();
      require(stamp <= sequence, ErrorCode::IoError, "Recorded descriptor skips the next uncredited sequence");
      if (stamp != sequence)
      {
        return std::nullopt;
      }
      require(slot._generation.load_acquire() == connection._generation,
              ErrorCode::IoError, "Recorded descriptor has a stale connection generation");
      return LogReference{connection._session, connection._producer, slot._offset.load_acquire(), slot._end.load_acquire()};
    }

    MessageView bound_message(Connection& connection, const PublicationRecordView& record, TaskClaim actor,
                                std::uint64_t sequence, UtcTimestamp dequeuedAt,
                                const std::optional<LogReference>& hint = {})
    {
      const auto destination = selected_destination(record, connection._queue);
      const auto& schema = connection.schema(record._header._schema, ErrorCode::IoError);
      // Prefix validation checked Publishing revisions against the sealed set
      // binding. A direct record carries this Queue's own registration revision.
      require(destination._queue == connection._queue && destination._queueSequence == sequence &&
                  record._schemaReference == schema._payload->_reference &&
                  (record._topologyRevision == connection._topologyRevision ||
                   record._publishingSet != PublishingQueueSetId::Invalid) &&
                  (!hint || *hint == record._reference),
              ErrorCode::IoError, "Accepted record differs from the next bound Queue delivery");
      value(schema._payload->validate_stored_payload(record._header._format, record._payload));
      auto message = schema._messageTemplate;
      message._header = record._header;
      message._header._queue = connection._queue;
      message._header._queueSequence = sequence;
      message._header._consumer = actor;
      message._header._enqueuedAt = destination._enqueuedAt;
      message._header._dequeuedAt = dequeuedAt;
      message._payload = record._payload;
      return message;
    }

    RecordedSourceOptions normalized_source(RecordedSourceOptions source)
    {
      require(!source._inputs.empty() && supports_source_selection(source._selection),
              ErrorCode::UnsupportedPolicy, "Source requires inputs and a supported selection policy");
      std::sort(source._inputs.begin(), source._inputs.end(), [](const auto& left, const auto& right)
      {
        return left._queue < right._queue;
      });
      if (source._progressPath.empty())
      {
        source._progressPath = progress_path(source._inputs.front());
      }
      const auto& first = source._inputs.front();
      const auto& declared = selected_snapshot(first._catalog._sources, first._source);
      auto members = declared._members;
      std::sort(members.begin(), members.end());
      require(members.size() == source._inputs.size() &&
                  declared._descriptor._selection.value_or(SelectionPolicy::Strict) == source._selection,
              ErrorCode::ConfigurationMismatch, "Source does not contain its complete frozen membership/policy");
      for (std::size_t index = 0; index != source._inputs.size(); ++index)
      {
        auto& input = source._inputs[index];
        require(input._queue == members[index] && (index == 0 || input._queue != source._inputs[index - 1]._queue) &&
                    input._source == first._source && input._consumer == first._consumer &&
                    input._acknowledged == first._acknowledged && input._wait == first._wait &&
                    input._log._header._session == first._log._header._session &&
                    input._catalog._revision == first._catalog._revision &&
                    (input._progressPath.empty() || input._progressPath == source._progressPath),
                ErrorCode::ConfigurationMismatch, "Source input bindings differ from their common owner");
        input._progressPath = source._progressPath;
        (void)checked_options(input);
      }
      return source;
    }

    ProgressOptions source_progress_options(const RecordedSourceOptions& source)
    {
      const auto& first = source._inputs.front();
      ProgressOptions result;
      result._path = source._progressPath;
      result._session = first._log._header._session;
      result._consumer = first._consumer;
      result._source = first._source;
      result._liveAbiProfile = first._log._header._liveAbiProfile;
      result._selection = source._selection;
      result._acknowledged = first._acknowledged;
      result._effectiveSeed = selected_snapshot(first._catalog._sources, first._source)._descriptor._randomSeed.value_or(0);
      result._topologyRevision = first._catalog._revision;
      result._bindings.reserve(source._inputs.size());
      for (const auto& input : source._inputs)
      {
        auto connection = value(mapped::NativeFile::open_existing(input._connectionPath, mapped::FileAccess::ReadOnly));
        auto producer = value(mapped::NativeFile::open_existing(input._producerPaths._log, mapped::FileAccess::ReadOnly));
        result._bindings.push_back({input._queue, input._log._header._producer, input._generation,
            value(connection.identity()), value(producer.identity()), input._log._header._publicationCapacity,
            input._priority, input._delivery});
      }
      return result;
    }
  } // namespace

  Result<std::uint64_t> recorded_connection_bytes(const RecordedQueueOptions& options)
  {
    return protect<std::uint64_t>([&]
    {
      (void)checked_options(options);
      return connection_size(options);
    });
  }

  Result<QueuePressureStatus> queue_pressure(const RecordedQueueOptions& options, ResourceScanLimits limits)
  {
    return protect<QueuePressureStatus>([&]
    {
      require(limits._maxBytes >= producer_header_bytes && limits._maxRecords != 0,
              ErrorCode::InvalidArgument, "Queue pressure scan limits must permit a producer header and at least one record");
      const auto& header = options._log._header;
      require(disk_limited_log(header) ||
                  (header._fileBytes <= limits._maxBytes && header._publicationCapacity <= limits._maxRecords),
              ErrorCode::CapacityExceeded, "Configured producer reservation exceeds Queue pressure scan limits");
      const auto schemas = checked_options(options);
      auto reader = value(ProducerLogReader::open(options._producerPaths._log, options._log, true,
                                                  ProducerScanBounds{limits._maxBytes, limits._maxRecords}));
      auto file = value(mapped::NativeFile::open_existing(options._connectionPath, mapped::FileAccess::ReadOnly,
                                                          connection_size(options)));
      validate_connection_file(options, file, value(file.identity()), value(reader.file_identity()), *schemas);
      const auto mapping = value(file.map_read_only(0, connection_prefix_bytes));
      const auto credit = value(mapped::AtomicReadWord::bind(value(mapping.bytes()), credit_offset));

      // A stable monotonic credit word on either side of the acquired commit
      // boundary puts the accepted and returned sequences at the same cut.
      for (unsigned attempt = 0; attempt != 4; ++attempt)
      {
        const auto returned = credit.load_acquire();
        (void)value(reader.capture());
        if (returned != credit.load_acquire())
        {
          continue;
        }
        const auto accepted = value(reader.queue_sequence(options._queue));
        require(returned <= accepted, ErrorCode::IoError, "Returned Queue credit exceeds the accepted sequence");
        const auto unreturned = accepted - returned;
        QueuePressureStatus status{options._queue, options._delivery, options._capacity, accepted, returned, unreturned, {}};
        if (options._delivery == DeliveryPolicy::RecoverFromLog)
        {
          require(unreturned <= options._capacity, ErrorCode::IoError, "Reliable Queue exceeds its credit capacity");
          status._availableCredits = options._capacity - unreturned;
        }
        return status;
      }
      codec_fail(ErrorCode::OperationBusy, "queue.pressure", "Queue credit changed while sampling the producer cut");
    });
  }

  OperationResult create_recorded_queue(const RecordedQueueOptions& options)
  {
    return protect<std::monostate>([&]
    {
      (void)checked_options(options);
      value(ProducerLog::create(options._producerPaths, options._log));
      value(create_recorded_connection(options));
      return std::monostate{};
    });
  }

  OperationResult create_recorded_connection(const RecordedQueueOptions& options)
  {
    return protect<std::monostate>([&]
    {
      const auto& declared = selected_snapshot(options._catalog._sources, options._source);
      value(create_recorded_source({{options}, declared._descriptor._selection.value_or(SelectionPolicy::Strict),
                                    progress_path(options)}));
      return std::monostate{};
    });
  }

  OperationResult create_recorded_source(const RecordedSourceOptions& input)
  {
    try
    {
      return create_recorded_source(RecordedSourceOptions{input});
    }
    catch (...)
    {
      return runtime_caught_error();
    }
  }

  OperationResult create_recorded_source(RecordedSourceOptions&& input)
  {
    return protect<std::monostate>([&]
    {
      const auto source = normalized_source(std::move(input));
      // Materialize every actual connection inode before binding the common
      // Source file; no resource is published until the administrative seal.
      std::vector<mapped::NativeFile> files;
      files.reserve(source._inputs.size());
      for (const auto& options : source._inputs)
      {
        auto file = value(mapped::NativeFile::create_exclusive(options._connectionPath, connection_size(options)));
        value(file.reserve(connection_size(options)));
        files.push_back(std::move(file));
      }
      value(ProgressStore::create(source_progress_options(source)));
      auto progress = value(mapped::NativeFile::open_existing(source._progressPath, mapped::FileAccess::ReadOnly));
      const auto progressIdentity = value(progress.identity());
      for (std::size_t index = 0; index != source._inputs.size(); ++index)
      {
        const auto& options = source._inputs[index];
        auto& file = files[index];
        auto log = value(mapped::NativeFile::open_existing(options._producerPaths._log, mapped::FileAccess::ReadOnly));
        const auto schemas = checked_options(options);
        const auto header = connection_header(options, value(log.identity()), *schemas, value(file.identity()), progressIdentity);
        auto mapping = value(file.map_read_write(0, connection_size(options)));
        const auto bytes = value(mapping.writable_bytes());
        std::fill(bytes.begin(), bytes.end(), std::byte{});
        std::copy(header.begin(), header.end(), bytes.begin());
        value(mapped::AtomicWord::bind(bytes, credit_offset)).publish_control(0);
        value(mapped::AtomicWord::bind(bytes, consumer_incarnation_offset)).publish_control(0);
        if (options._wait == WaitPolicy::EventFd)
        {
          value(mapped::AtomicWord::bind(bytes, readiness_offset)).publish_control(0);
        }
        if (uses_credit_wake(options))
        {
          value(mapped::AtomicWord::bind(bytes, credit_wake_offset)).publish_control(0);
        }
        if (options._acknowledged)
        {
          value(mapped::AtomicWord::bind(bytes, acknowledged_sequence_offset)).publish_control(0);
        }
      }
      return std::monostate{};
    });
  }

  struct RecordedProducer::State
  {
    std::shared_ptr<Connection> _connection;
    std::shared_ptr<ProducerLog> _log;
    std::uint64_t _accepted{};
    bool _shared{};
    RecordedQueueObserver* _observer{};
    std::unique_ptr<ProducerNotification> _notification;

    void open_notification()
    {
      const auto& connection = *_connection;
      if (connection._readiness)
      {
        _notification = value(ProducerNotification::open(connection._session,
            {{connection._source, connection._queue, connection._producer, *connection._readiness, connection._identity}}));
      }
    }

    void check(bool allowFailed = false) const
    {
      value(_log->claim()); // Fork-safe actual-inode ownership, without a syscall.
      _connection->check_thread(allowFailed);
    }

  };

  RecordedProducer::RecordedProducer() noexcept = default;
  RecordedProducer::~RecordedProducer() = default;
  RecordedProducer::RecordedProducer(RecordedProducer&&) noexcept = default;
  RecordedProducer& RecordedProducer::operator=(RecordedProducer&&) noexcept = default;
  RecordedProducer::RecordedProducer(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  Result<RecordedProducer> RecordedProducer::open(const RecordedQueueOptions& options, RecordedQueueObserver* observer)
  {
    return protect<RecordedProducer>([&]
    {
      // Private fixtures keep strict thread affinity. Public Tasks instead
      // retain one shared producer owner and serialize their outgoing endpoints.
      auto connection = open_connection(options, false);
      auto log = std::make_shared<ProducerLog>(value(ProducerLog::open_writer(options._producerPaths, options._log, observer)));
      auto state = std::make_unique<State>();
      state->_connection = std::move(connection);
      state->_log = std::move(log);
      state->_accepted = value(state->_log->queue_sequence(options._queue));
      state->_connection->read_credit(state->_accepted);
      state->_observer = observer;
      state->open_notification();
      return RecordedProducer(std::move(state));
    });
  }

  Result<RecordedProducer> RecordedProducer::open_shared(const RecordedQueueOptions& options,
      std::shared_ptr<ProducerLog> log, RecordedQueueObserver* observer)
  {
    return protect<RecordedProducer>([&]
    {
      require(bool(log), ErrorCode::InvalidArgument, "Shared producer owner is absent");
      const auto actor = value(log->claim());
      require(actor._session == options._log._header._session && actor._task == options._log._header._producer,
              ErrorCode::WrongOwner, "Shared producer owner differs from the sealed binding");
      auto state = std::make_unique<State>();
      state->_connection = open_connection(options, false);
      state->_connection->_threadBound = false;
      state->_log = std::move(log);
      state->_shared = true;
      state->_accepted = value(state->_log->queue_sequence(options._queue));
      state->_connection->read_credit(state->_accepted);
      state->_observer = observer;
      state->open_notification();
      return RecordedProducer(std::move(state));
    });
  }

  Result<TaskClaim> RecordedProducer::claim() const
  {
    return protect<TaskClaim>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded producer is empty or moved-from");
      _state->check(true);
      return value(_state->_log->claim());
    });
  }

  Result<PublicationId> RecordedProducer::next_publication_id()
  {
    return protect<PublicationId>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded producer is empty or moved-from");
      _state->check();
      return value(_state->_log->next_publication_id());
    });
  }

  RecordedSendResult RecordedProducer::try_send(PublicationId publication, const MessageView& message)
  {
    return try_direct<false>(publication, message, nullptr);
  }

  RecordedSendResult RecordedProducer::try_wait_send(PublicationId publication, const MessageView& message,
      const SendWaitControl& control)
  {
    return try_direct<true>(publication, message, &control);
  }

  template <bool Waiting>
  RecordedSendResult RecordedProducer::try_direct(PublicationId publication, const MessageView& message,
      const SendWaitControl* control)
  {
    bool accepted{};
    try
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded producer is empty or moved-from");
      _state->check();
      auto& state = *_state;
      auto& connection = *state._connection;
      if constexpr (Waiting)
      {
        require(connection._delivery == DeliveryPolicy::RecoverFromLog, ErrorCode::UnsupportedPolicy,
                "Credit waiting requires a reliable Queue");
      }
      require(message._header._payloadBytes == message._payload.size(), ErrorCode::InvalidArgument,
              "Outgoing payload length is inconsistent");
      if (state._shared)
      {
        // Another QueueWriter for this same Task/Queue may have accepted since
        // this endpoint last ran. The Task's producer mutex serializes access.
        state._accepted = value(state._log->queue_sequence(connection._queue));
      }
      const auto existing = value(state._log->lookup(publication));
      ProducerAppendRequest request{publication, connection._queue, message,
          0, connection._topologyRevision, {}};
      if (existing)
      {
        request._schemaReference = value(state._log->view(*existing))._schemaReference;
      }
      if (!existing)
      {
        // Credit can delay a fresh acceptance, but cannot revive a retired ID
        // or an unaccepted ID issued by a previous producer claim.
        if constexpr (Waiting)
        {
          value(control->check());
          value(state._log->check_waiting_publication(publication));
        }
        else
        {
          value(state._log->check_new_publication(publication));
        }
        const auto& schema = *connection.schema(message._header._schema)._payload;
        request._schemaReference = schema._reference;
        value(MessageAccess::validate_outgoing(message, schema));
        auto credit = state._accepted;
        if (connection._delivery == DeliveryPolicy::RecoverFromLog)
        {
          const auto observed = connection._observedCredit;
          // Valid returned credit is monotonic. A lower bound is enough
          // when it proves admission; only a live read can establish Full.
          // The descriptor path still validates live credit after commit.
          const bool cachedAdmission = !Waiting && !state._observer && observed <= state._accepted &&
              state._accepted != std::numeric_limits<std::uint64_t>::max() &&
              state._accepted - observed < connection._capacity;
          credit = cachedAdmission ? observed : connection.read_credit(state._accepted);
        }
        require(state._accepted < std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
                "Recorded Queue sequence is exhausted");
        if (connection._delivery == DeliveryPolicy::RecoverFromLog && state._accepted + 1 - credit > connection._capacity)
        {
          if constexpr (Waiting)
          {
            value(state._log->check_direct_capacity(request));
          }
          return QueueCreditFull{credit};
        }
        request._publishedAt = UtcTimestamp{std::chrono::nanoseconds{runtime_now_ns()}};
      }
      OperationScope scope(connection._inOperation);
      const auto previousSequence = state._accepted;
      auto appended = Waiting ? state._log->append_wait(request, *control, state._observer) : state._log->append(request);
      const auto* error = std::get_if<Error>(&appended);
      accepted = !error || error->_code == ErrorCode::OutcomeUnknown;
      if (error)
      {
        // An interrupted result can follow a commit. Reconcile from the log
        // before another send.
        state._accepted = value(state._log->queue_sequence(connection._queue));
        return *error;
      }
      const auto result = std::get<ProducerAppendResult>(appended);
      // The log installs this new sequence before a successful append
      // returns. An exact retry may refer to an older accepted sequence.
      if (!result._duplicate)
      {
        state._accepted = result._queueSequence;
      }
      else if constexpr (Waiting)
      {
        return result;
      }
      if (state._observer)
      {
        value(state._observer->checkpoint(RecordedQueueCheckpoint::CommittedBeforeHint));
      }
      publish_hint(connection, result._reference, result._queueSequence, state._accepted, state._observer);
      if (state._notification && state._accepted != previousSequence)
      {
        state._notification->mark(connection._queue);
        state._notification->flush();
      }
      return result;
    }
    catch (const CodecFailure& failure)
    {
      return accepted ? Error{ErrorCode::OutcomeUnknown, "Accepted publication requires outcome lookup", "recorded_queue"}
                      : failure._error;
    }
    catch (...)
    {
      return accepted ? Error{ErrorCode::OutcomeUnknown, "Accepted publication requires outcome lookup", "recorded_queue"}
                      : runtime_caught_error();
    }
  }

  std::uint64_t RecordedProducer::returned_credit() const noexcept
  {
    return _state->_connection->_credit->load_acquire();
  }

  bool RecordedProducer::uses_credit_notification() const noexcept
  {
    return _state->_connection->_creditWake.has_value();
  }

  Result<std::unique_ptr<CreditWaitNotification>> RecordedProducer::open_credit_notification() const
  {
    const auto& connection = _state->_connection;
    if (!connection->_creditWake)
    {
      return Error{ErrorCode::UnsupportedPolicy, "This Queue has no credit notification binding", "writer.wait"};
    }
    return CreditWaitNotification::open(connection->_session, connection->_source, connection->_queue,
        connection->_producer, connection->_identity, *connection->_creditWake, connection);
  }

  RecordedQueueObserver* RecordedProducer::observer() const noexcept
  {
    return _state->_observer;
  }

  void RecordedProducer::set_observer(RecordedQueueObserver* observer) noexcept
  {
    _state->_observer = observer;
  }

  Result<std::optional<ProducerAppendResult>> RecordedProducer::lookup(PublicationId publication) const
  {
    return protect<std::optional<ProducerAppendResult>>([&]() -> std::optional<ProducerAppendResult>
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded producer is empty or moved-from");
      _state->check(true);
      const auto reference = value(_state->_log->lookup(publication));
      if (!reference)
      {
        return std::nullopt;
      }
      const auto record = value(_state->_log->view(*reference));
      if (record._publishingSet == PublishingQueueSetId::Invalid)
      {
        return append_result(record, true);
      }
      const auto row = publishing_destination(record, _state->_connection->_queue);
      return row ? std::optional{ProducerAppendResult{*reference, record._recordOrdinal, row->_queueSequence, true}}
                 : std::nullopt;
    });
  }

  Result<std::uint64_t> RecordedProducer::acknowledged_sequence() const
  {
    return protect<std::uint64_t>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded producer is empty or moved-from");
      _state->check();
      auto& connection = *_state->_connection;
      if (_state->_shared)
      {
        _state->_accepted = value(_state->_log->queue_sequence(connection._queue));
      }
      require(bool(connection._acknowledgedSequence), ErrorCode::UnsupportedPolicy,
              "Unacknowledged delivery has no processing watermark");
      // Acquire acknowledgment before checking its preceding credit repair.
      const auto acknowledged = connection._acknowledgedSequence->load_acquire();
      const auto credit = connection.read_credit(_state->_accepted);
      require(acknowledged >= connection._observedAcknowledged && acknowledged <= credit,
              ErrorCode::IoError, "Acknowledgment hint exceeds accepted monotonic progress");
      connection._observedAcknowledged = acknowledged;
      return acknowledged;
    });
  }

  Result<RecordedRetainedRange> RecordedProducer::recorded_retained_range() const
  {
    return protect<RecordedRetainedRange>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded producer is empty or moved-from");
      _state->check();
      const auto& connection = *_state->_connection;
      require(connection._delivery == DeliveryPolicy::RecoverFromLog && !connection._acknowledgedSequence,
              ErrorCode::UnsupportedPolicy, "Retention requires reliable unacknowledged delivery");
      return value(_state->_log->retained_range());
    });
  }

  Result<RecordedReclamation> RecordedProducer::reclaim_recorded_prefix(std::uint64_t throughQueueSequence)
  {
    return protect<RecordedReclamation>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded producer is empty or moved-from");
      _state->check();
      auto& connection = *_state->_connection;
      require(connection._delivery == DeliveryPolicy::RecoverFromLog && !connection._acknowledgedSequence,
              ErrorCode::UnsupportedPolicy, "Retention requires reliable unacknowledged delivery");
      const auto accepted = value(_state->_log->queue_sequence(connection._queue));
      const auto credit = connection.read_credit(accepted);
      return value(_state->_log->reclaim_recorded_prefix(throughQueueSequence, credit));
    });
  }

  struct RecordedPublishing::State
  {
    std::shared_ptr<const ProducerPublishingBinding> _binding;
    std::shared_ptr<ProducerLog> _log;
    std::vector<std::unique_ptr<Connection>> _connections;
    std::vector<std::uint64_t> _sequences;
    std::vector<DestinationOutcome> _retryOutcomes;
    std::vector<unsigned char> _requested;
    RecordedQueueObserver* _observer{};
    std::unique_ptr<ProducerNotification> _notification;

    void before_hints()
    {
      if (_observer)
      {
        value(_observer->checkpoint(RecordedQueueCheckpoint::CommittedBeforeHint));
      }
    }

    void notify() noexcept
    {
      if (_notification)
      {
        for (std::size_t index = 0; index != _connections.size(); ++index)
        {
          if (_sequences[index] != 0 && _connections[index]->_readiness)
          {
            _notification->mark(_connections[index]->_queue);
          }
        }
        _notification->flush();
      }
    }
  };

  RecordedPublishing::RecordedPublishing() noexcept = default;
  RecordedPublishing::~RecordedPublishing() = default;
  RecordedPublishing::RecordedPublishing(RecordedPublishing&&) noexcept = default;
  RecordedPublishing& RecordedPublishing::operator=(RecordedPublishing&&) noexcept = default;
  RecordedPublishing::RecordedPublishing(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  Result<RecordedPublishing> RecordedPublishing::open_shared(std::shared_ptr<const ProducerPublishingBinding> binding,
      std::span<const RecordedQueueOptions* const> queues, std::shared_ptr<ProducerLog> log,
      RecordedQueueObserver* observer)
  {
    return protect<RecordedPublishing>([&]
    {
      require(binding && log && !queues.empty() && queues.size() == binding->_destinations.size(),
              ErrorCode::InvalidArgument, "Publishing requires a shared producer and its full destination list");
      const auto actor = value(log->claim());
      auto state = std::make_unique<State>();
      state->_log = std::move(log);
      state->_binding = std::move(binding);
      state->_observer = observer;
      state->_connections.reserve(queues.size());
      state->_sequences.resize(queues.size());
      if (state->_binding->_acceptance == AcceptancePolicy::Partial)
      {
        state->_retryOutcomes.resize(queues.size());
        state->_requested.resize(queues.size());
      }
      std::vector<ProducerReadiness> readiness;
      for (std::size_t index = 0; index != queues.size(); ++index)
      {
        const auto& options = *queues[index];
        require(options._queue == state->_binding->_destinations[index] &&
                    options._log._header._session == actor._session && options._log._header._producer == actor._task &&
                    options._log._header._catalogRevision == queues.front()->_log._header._catalogRevision,
                ErrorCode::ConfigurationMismatch, "Publishing connection differs from its frozen producer binding");
        auto connection = open_connection(options, false);
        connection->_threadBound = false;
        connection->read_credit(value(state->_log->queue_sequence(connection->_queue)));
        if (connection->_readiness)
        {
          readiness.push_back({connection->_source, connection->_queue, connection->_producer,
              *connection->_readiness, connection->_identity});
        }
        state->_connections.push_back(std::move(connection));
      }
      if (!readiness.empty())
      {
        state->_notification = value(ProducerNotification::open(actor._session, std::move(readiness)));
      }
      return RecordedPublishing{std::move(state)};
    });
  }

  Result<PublicationStatus> RecordedPublishing::publish(PublicationId publication, const MessageView& message,
                                                         std::span<DestinationOutcome> outcomes)
  {
    bool committed{};
    try
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded Publishing set is empty or moved-from");
      auto& state = *_state;
      const auto& binding = *state._binding;
      require(outcomes.size() >= binding._destinations.size(), ErrorCode::OutputBufferTooSmall,
              "Publishing requires space for all destinations");
      require(message._header._payloadBytes == message._payload.size(), ErrorCode::InvalidArgument,
              "Outgoing payload length is inconsistent");
      ProducerPublishingAppendRequest request{publication, binding._id, binding._destinations, message,
          0, binding._topologyRevision, {}};
      if (const auto reference = value(state._log->lookup(publication)))
      {
        const auto record = value(state._log->view(*reference));
        request._schemaReference = record._schemaReference;
        value(state._log->append(request)); // The log compares the exact retained request.
        return value(state._log->publication_outcomes(record, outcomes));
      }

      value(state._log->check_new_publication(publication));
      // All connections bind the same exact schema catalog at open.
      const auto& schema = *state._connections.front()->schema(message._header._schema)._payload;
      request._schemaReference = schema._reference;
      value(MessageAccess::validate_outgoing(message, schema));

      std::size_t eligible{};
      for (std::size_t index = 0; index != state._connections.size(); ++index)
      {
        auto& connection = *state._connections[index];
        connection.check_thread();
        const auto accepted = value(state._log->queue_sequence(connection._queue));
        require(accepted < std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
                "Recorded Queue sequence is exhausted");
        const auto full = connection._delivery == DeliveryPolicy::RecoverFromLog &&
            accepted + 1 - connection.read_credit(accepted) > connection._capacity;
        state._sequences[index] = full ? 0 : accepted + 1;
        eligible += !full;
      }
      const auto allEligible = eligible == state._connections.size();
      if (eligible == 0 || (!allEligible && binding._acceptance == AcceptancePolicy::AllDestinations))
      {
        for (std::size_t index = 0; index != state._connections.size(); ++index)
        {
          outcomes[index] = {binding._destinations[index], DestinationStatus::Rejected,
              state._sequences[index] == 0 ? ErrorCode::QueueFull : ErrorCode::AcceptanceAborted, {}};
        }
        return PublicationStatus::Rejected;
      }

      if (!allEligible)
      {
        request._eligibleSequences = state._sequences;
      }
      request._publishedAt = UtcTimestamp{std::chrono::nanoseconds{runtime_now_ns()}};
      const auto accepted = value(state._log->append(request));
      committed = true;
      state.before_hints();
      for (std::size_t index = 0; index != state._connections.size(); ++index)
      {
        // Per-Queue hints follow the sole commit. Log catch-up handles any
        // consumer that observes acceptance first or misses these hints.
        const auto sequence = state._sequences[index];
        if (sequence != 0)
        {
          publish_hint(*state._connections[index], accepted._reference, sequence, sequence, state._observer);
        }
      }
      state.notify();
      for (std::size_t index = 0; index != state._connections.size(); ++index)
      {
        const auto sequence = state._sequences[index];
        outcomes[index] = sequence != 0
            ? DestinationOutcome{binding._destinations[index], DestinationStatus::Accepted, ErrorCode::None, sequence}
            : DestinationOutcome{binding._destinations[index], DestinationStatus::Rejected, ErrorCode::QueueFull, {}};
      }
      return allEligible ? PublicationStatus::Accepted : PublicationStatus::Partial;
    }
    catch (const CodecFailure& failure)
    {
      return committed ? Error{ErrorCode::OutcomeUnknown, "Accepted publication requires outcome lookup", "recorded_queue"}
                       : failure._error;
    }
    catch (...)
    {
      return committed ? Error{ErrorCode::OutcomeUnknown, "Accepted publication requires outcome lookup", "recorded_queue"}
                       : runtime_caught_error();
    }
  }

  Result<PublicationStatus> RecordedPublishing::retry(PublicationId publication,
      std::span<const QueueId> destinations, std::span<DestinationOutcome> outcomes)
  {
    bool committed{};
    try
    {
      require(bool(_state), ErrorCode::InvalidState, "Recorded Publishing set is empty or moved-from");
      auto& state = *_state;
      const auto& binding = *state._binding;
      require(outcomes.size() >= binding._destinations.size(), ErrorCode::OutputBufferTooSmall,
              "Publishing requires space for all destinations");
      const auto reference = value(state._log->lookup(publication));
      require(reference.has_value(), ErrorCode::NotFound, "Publication ID has no retained acceptance");
      const auto original = value(state._log->view(*reference));
      require(original._publishingSet == binding._id, ErrorCode::Conflict,
              "Publication ID was accepted on a different endpoint");
      require(original._acceptance == AcceptancePolicy::Partial, ErrorCode::UnsupportedPolicy,
              "Explicit retry requires Partial acceptance");
      require(!destinations.empty() && destinations.size() <= binding._destinations.size(),
              ErrorCode::InvalidArgument, "Retry requires a nonempty subset of the original Queues");
      std::ranges::fill(state._requested, 0);
      for (const auto queue : destinations)
      {
        const auto found = std::ranges::find(binding._destinations, queue);
        require(found != binding._destinations.end(), ErrorCode::InvalidArgument, "Retry Queue is absent from the original set");
        auto& requested = state._requested[static_cast<std::size_t>(found - binding._destinations.begin())];
        require(requested == 0, ErrorCode::InvalidArgument, "Retry Queue must occur exactly once");
        requested = 1;
      }

      auto status = value(state._log->publication_outcomes(original, state._retryOutcomes));
      std::ranges::fill(state._sequences, 0);
      bool eligible{};
      for (std::size_t index = 0; index != state._connections.size(); ++index)
      {
        if (!state._requested[index] || state._retryOutcomes[index]._status == DestinationStatus::Accepted)
        {
          continue;
        }
        auto& connection = *state._connections[index];
        connection.check_thread();
        const auto accepted = value(state._log->queue_sequence(connection._queue));
        require(accepted < std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
                "Recorded Queue sequence is exhausted");
        if (connection._delivery == DeliveryPolicy::AllowLoss ||
            accepted + 1 - connection.read_credit(accepted) <= connection._capacity)
        {
          state._sequences[index] = accepted + 1;
          eligible = true;
        }
      }
      if (eligible)
      {
        const auto enqueuedAt = UtcTimestamp{std::chrono::nanoseconds{runtime_now_ns()}};
        const auto record = value(state._log->append_retry(original, state._sequences, enqueuedAt));
        committed = true;
        state.before_hints();
        for (std::size_t index = 0; index != state._connections.size(); ++index)
        {
          const auto sequence = state._sequences[index];
          if (sequence != 0)
          {
            publish_hint(*state._connections[index], record._reference, sequence, sequence, state._observer);
            state._retryOutcomes[index] = {binding._destinations[index], DestinationStatus::Accepted, ErrorCode::None, sequence};
          }
        }
        state.notify();
        status = std::ranges::all_of(state._retryOutcomes, [](const auto& row)
        {
          return row._status == DestinationStatus::Accepted;
        }) ? PublicationStatus::Accepted : PublicationStatus::Partial;
      }
      std::ranges::copy(state._retryOutcomes, outcomes.begin());
      return status;
    }
    catch (const CodecFailure& failure)
    {
      return committed ? Error{ErrorCode::OutcomeUnknown, "Accepted retry requires outcome lookup", "recorded_queue"} : failure._error;
    }
    catch (...)
    {
      return committed ? Error{ErrorCode::OutcomeUnknown, "Accepted retry requires outcome lookup", "recorded_queue"}
                       : runtime_caught_error();
    }
  }

  struct RecordedSource::State
  {
    struct Reader
    {
      ProducerLogReader _log;
      TaskId _producer{};
      bool _shared{};
      std::uint64_t _cut{};
    };
    struct LossInput
    {
      ProducerReplayCursor _tailCursor;
      std::uint64_t _acceptedAtCut{};
      std::uint64_t _protectedSequence{};
      std::uint64_t _targetSequence{1};
      std::uint64_t _gapFirst{};
      std::uint64_t _gapLast{};
      bool _freshnessKnown{};
    };
    struct Input
    {
      std::unique_ptr<Connection> _connection;
      std::size_t _reader{};
      ProducerReplayCursor _cursor;
      ProducerReplayCursor _candidateStart;
      std::optional<PublicationRecordView> _candidate;
      std::optional<LogReference> _hint;
      std::uint64_t _nextSequence{1};
      std::uint64_t _budgetRound{};
      std::size_t _group{};
      std::uint8_t _remainingBudget{};
      std::uint8_t _priority{};
      bool _known{};
      bool _empty{};
      std::unique_ptr<LossInput> _loss;
    };
    struct Group
    {
      std::uint8_t _priority{};
      ProgressGroupState _state;
      std::vector<std::size_t> _members;
    };
    struct SelectionAdvance
    {
      bool _replenishFair{};
      std::optional<std::uint64_t> _randomAfterState;
    };

    struct PendingNone
    {
      std::size_t _input{};
      MessageView _message;
      SelectionAdvance _advance;
      std::uint64_t _generation{};
      std::shared_ptr<const void> _storage;
    };

    // The common owner is released last, after connection claims/mappings.
    ProgressStore _progress;
    std::vector<Reader> _readers;
    std::vector<Input> _inputs;
    std::vector<Group> _groups;
    TaskClaim _actor;
    SelectionPolicy _selection{SelectionPolicy::Strict};
    bool _acknowledged{};
    std::uint64_t _roundRobinCursor{progress_no_index};
    std::uint64_t _fairRound{fair_initial_round};
    std::uint64_t _randomState{};
    std::optional<Delivery> _pinned;
    ProducerReplayCursor _pinStart;
    RecordedQueueObserver* _observer{};
    bool _needsSettle{};
    bool _decisionActive{};
    bool _inOperation{};
    bool _failed{};
    std::size_t _nextScan{};
    std::size_t _unresolvedInputs{};
    bool _hasLoss{};
    std::uint64_t _returnedGapInput{progress_no_index};
    std::uint64_t _returnedGapEntry{};
    std::optional<PendingNone> _pendingNone;
    // Credit can recycle the transport slot immediately. The current public
    // borrow still keeps its disk-limited mapping until the next receive.
    std::shared_ptr<const void> _receivedStorage;
    std::unique_ptr<SourceNotification> _notification;
    std::unique_ptr<ProducerNotification> _creditNotifier;

    static void check_receive_stop(const ReceiveControl* control)
    {
      require(!control || !control->_stop.stop_requested(), ErrorCode::Cancelled, "Receive was cancelled");
    }

    bool receive_expired(const ReceiveControl* control) const
    {
      if (_observer)
      {
        value(_observer->checkpoint(RecordedQueueCheckpoint::ReceiveBeforeMutation));
      }
      check_receive_stop(control);
      using Clock = std::chrono::steady_clock;
      return control && control->_deadline != Clock::time_point::max() && Clock::now() >= control->_deadline;
    }

    void check(bool allowFailed = false) const
    {
      _inputs.front()._connection->check_thread(allowFailed);
      require(!_inOperation, ErrorCode::InvalidState, "Source cannot reenter an operation");
      require(allowFailed || !_failed, ErrorCode::IoError, "Source requires reopening after validation failure");
    }

    DeliveryToken token(const ProgressState& source) const
    {
      require(source._pinInput < _inputs.size(), ErrorCode::IoError, "Source pin has no input");
      const auto& connection = *_inputs[static_cast<std::size_t>(source._pinInput)]._connection;
      return {{connection._session, connection._consumer, source._actorIncarnation},
              connection._source, connection._queue, source._pinSequence, source._pinIssuance};
    }

    static ProgressImage next_image(const ProgressSnapshot& current)
    {
      require(current._generation != std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
              "Source progress generation is exhausted");
      ProgressImage image;
      image._generation = current._generation + 1;
      image._source = current._source;
      return image;
    }

    ProgressReceipt checked_receipt(std::size_t input, std::uint64_t sequence)
    {
      auto result = _progress.receipt(input, sequence);
      if (const auto* error = std::get_if<Error>(&result); error && error->_code == ErrorCode::IoError)
      {
        _failed = true;
      }
      return value(std::move(result));
    }

    void finish_commit(const OperationResult& result)
    {
      if (const auto* error = std::get_if<Error>(&result))
      {
        _needsSettle = error->_code == ErrorCode::OutcomeUnknown;
        throw CodecFailure{*error};
      }
      _needsSettle = true; // Installation is not dependent-hint publication.
    }

    void commit(const ProgressImage& image)
    {
      finish_commit(_progress.commit(image));
    }

    const ProgressImage& finish_update(const ProgressUpdate& update)
    {
      if (const auto* error = std::get_if<Error>(&update._outcome);
          error && error->_code == ErrorCode::IoError && !update._image)
      {
        // A bounded update rejected corrupt authoritative state before image
        // preparation. A publication-boundary failure still has its image and
        // keeps the preexisting borrow usable, or requires settlement.
        _failed = true;
      }
      finish_commit(update._outcome);
      require(bool(update._image), ErrorCode::InvalidState, "Successful Source update has no after-image");
      return *update._image;
    }

    void publish_credit(Connection& connection, std::uint64_t credit)
    {
      connection._credit->store_release(credit);
      if (_creditNotifier && connection._delivery == DeliveryPolicy::RecoverFromLog)
      {
        if (_observer)
        {
          value(_observer->checkpoint(RecordedQueueCheckpoint::CreditBeforeNotify));
        }
        _creditNotifier->mark(connection._queue);
        _creditNotifier->flush();
      }
    }

    void repair_input(std::size_t index, const ProgressInputState& progress)
    {
      auto& input = _inputs[index];
      auto& connection = *input._connection;
      const auto accepted = value(_readers[input._reader]._log.queue_sequence(connection._queue));
      require(progress._credit <= accepted && progress._acknowledged <= progress._credit,
              ErrorCode::IoError, "Source input progress exceeds accepted records");
      const auto credit = connection._credit->load_acquire();
      const auto acknowledged = connection._acknowledgedSequence->load_acquire();
      require(credit >= connection._observedCredit && credit <= progress._credit &&
                  acknowledged >= connection._observedAcknowledged && acknowledged <= progress._acknowledged,
              ErrorCode::IoError, "Connection hints exceed committed Source input progress");
      if (credit != progress._credit)
      {
        publish_credit(connection, progress._credit);
      }
      connection._observedCredit = progress._credit;
      if (acknowledged != progress._acknowledged)
      {
        connection._acknowledgedSequence->store_release(progress._acknowledged);
      }
      connection._observedAcknowledged = progress._acknowledged;
      input._nextSequence = progress._resolved + 1;
      if (input._loss)
      {
        input._loss->_protectedSequence = progress._protectedSequence;
        if (progress._protectedSequence != 0)
        {
          input._loss->_gapFirst = 0;
        }
      }
    }

    void repair_input(std::size_t index)
    {
      if (_acknowledged)
      {
        // Cold attachment/settlement fetches the authoritative selected row.
        // Ordinary successful commits already have that exact after-state.
        repair_input(index, value(_progress.input(index)));
      }
      else
      {
        auto& input = _inputs[index];
        auto& connection = *input._connection;
        const auto accepted = value(_readers[input._reader]._log.queue_sequence(connection._queue));
        const auto credit = connection.read_credit(accepted);
        if (input._loss)
        {
          const auto progress = value(_progress.input(index));
          require(progress._credit <= accepted, ErrorCode::IoError, "Loss credit exceeds accepted records");
          if (progress._credit > credit)
          {
            connection._credit->store_release(progress._credit);
            connection._observedCredit = progress._credit;
          }
          input._nextSequence = std::max(input._nextSequence, std::max(std::uint64_t{1}, progress._restartFloor));
          input._loss->_protectedSequence = progress._protectedSequence;
          if (progress._protectedSequence != 0)
          {
            input._loss->_gapFirst = 0;
          }
        }
      }
    }

    void repair_all()
    {
      for (std::size_t index = 0; index != _inputs.size(); ++index)
      {
        repair_input(index);
      }
    }

    void settle()
    {
      if (!_needsSettle)
      {
        return;
      }
      value(_progress.recover());
      for (auto& input : _inputs)
      {
        input._empty = false;
      }
      repair_all();
      const auto source = value(_progress.snapshot())._source;
      if (_pinned)
      {
        const auto index = static_cast<std::size_t>(std::find_if(_inputs.begin(), _inputs.end(), [&](const auto& input)
        {
          return input._connection->_queue == _pinned->_token._queue;
        }) - _inputs.begin());
        require(index < _inputs.size(), ErrorCode::IoError, "Prepared pin has no Source membership");
        auto& input = _inputs[index];
        if (source._pinSequence == 0)
        {
          if (value(_progress.input(index))._resolved < _pinned->_token._sequence)
          {
            input._cursor = _pinStart;
          }
          input._candidate.reset();
          _pinned.reset();
        }
        else
        {
          require(token(source) == _pinned->_token && source._dequeuedAt == _pinned->_message._header._dequeuedAt,
                  ErrorCode::IoError, "Recovered Source pin differs from its prepared delivery");
          input._candidate.reset();
        }
      }
      _decisionActive = false;
      _needsSettle = false;
    }

    template <typename T, typename Function>
    Result<T> run(Function&& operation)
    {
      bool entered{};
      try
      {
        check();
        OperationScope scope(_inOperation);
        entered = true;
        settle();
        return operation();
      }
      catch (const CodecFailure& failure)
      {
        return entered && _needsSettle ? Error{ErrorCode::OutcomeUnknown,
            "Source progress requires settlement before reusing its borrow", "recorded_queue"} : failure._error;
      }
      catch (...)
      {
        return entered && _needsSettle ? Error{ErrorCode::OutcomeUnknown,
            "Source progress requires settlement before reusing its borrow", "recorded_queue"} : runtime_caught_error();
      }
    }

    static void clear_pin(ProgressState& source)
    {
      source._pinInput = progress_no_index;
      source._pinSequence = 0;
      source._pinIssuance = 0;
      source._dequeuedAt.reset();
    }

    void release_pin(DeliveryToken supplied)
    {
      const auto update = _progress.release(supplied);
      const auto& image = finish_update(update);
      const auto index = static_cast<std::size_t>(image._inputIndex);
      repair_input(index, image._input);
      _needsSettle = false;
      _inputs[index]._empty = false;
      _inputs[index]._cursor = _pinStart;
      _inputs[index]._candidate.reset();
      _pinned.reset();
      _decisionActive = false;
    }

    RecordedReceive complete_none(std::size_t index, MessageView&& message, const SelectionAdvance& advance)
    {
      auto& input = _inputs[index];
      auto& connection = *input._connection;
      const auto sequence = input._nextSequence;
      require(sequence != std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
              "Source delivery sequence is exhausted");
      if (_observer)
      {
        value(_observer->checkpoint(RecordedQueueCheckpoint::DeliveryBeforeCredit));
      }
      // This Source is the sole credit writer. Binding and uncertain/gap
      // repair refresh this cache; ordinary delivery needs no new atomic read.
      const auto credit = connection._observedCredit;
      if (sequence > credit)
      {
        require(sequence == credit + 1, ErrorCode::IoError, "Returned credit skips an input delivery");
        publish_credit(connection, sequence);
        connection._observedCredit = sequence;
      }
      if (_observer)
      {
        value(_observer->checkpoint(RecordedQueueCheckpoint::DeliveryAfterCredit));
      }
      ++input._nextSequence;
      if (_selection == SelectionPolicy::RoundRobin)
      {
        _roundRobinCursor = index;
      }
      else if (uses_ranked_source_selection(_selection))
      {
        _groups[input._group]._state._lastSelectedInput = index;
        if (_selection == SelectionPolicy::Fair)
        {
          _fairRound += advance._replenishFair;
          input._remainingBudget = static_cast<std::uint8_t>(allowance(index, _fairRound) - 1);
          input._budgetRound = _fairRound;
        }
      }
      else if (advance._randomAfterState)
      {
        _randomState = *advance._randomAfterState;
      }
      if (_pendingNone)
      {
        _receivedStorage = std::move(_pendingNone->_storage);
      }
      else if (input._candidate)
      {
        _receivedStorage = std::move(input._candidate->_storagePin);
      }
      input._candidate.reset();
      if (_hasLoss)
      {
        _pendingNone.reset();
      }
      _needsSettle = false;
      return RecordedReceive{std::move(message)};
    }

    void begin_decision()
    {
      if (_decisionActive)
      {
        return;
      }
      // Descriptor stamps precede the acquired cuts: a valid later hint must
      // not be misdiagnosed against a previously acquired older boundary.
      for (auto& input : _inputs)
      {
        input._hint = input._loss ? std::nullopt : next_hint(*input._connection, input._nextSequence);
        if (input._loss)
        {
          auto& loss = *input._loss;
          loss._freshnessKnown = loss._protectedSequence == input._nextSequence;
          loss._targetSequence = input._nextSequence;
          loss._gapFirst = 0;
          if (!loss._freshnessKnown && input._candidate)
          {
            input._cursor = input._candidateStart;
            input._candidate.reset();
          }
        }
      }
      for (auto& reader : _readers)
      {
        reader._cut = value(reader._log.committed_end());
      }
      _unresolvedInputs = 0;
      for (auto& input : _inputs)
      {
        // A successful empty poll proved this cursor reached the cut. Retain
        // that proof only at the same acquired tail and without a fresh hint.
        input._empty = input._empty && !input._loss && !input._hint &&
            input._cursor.committed_end() == _readers[input._reader]._cut;
        input._known = input._candidate.has_value() || input._empty;
        _unresolvedInputs += !input._known;
      }
      _decisionActive = true;
    }

    // One step consumes at most one immutable record. Loss first discovers
    // the Queue tail at this decision's fixed cut, then positions its delivery
    // cursor. Both passes share the Source's 32-record probe allowance.
    bool scan_input(Input& input)
    {
      ANGARIA_DIAGNOSTIC_COUNT(SourceInputPolls, 1);
      auto& reader = _readers[input._reader];
      if (input._loss)
      {
        auto& loss = *input._loss;
        if (!loss._freshnessKnown)
        {
          const auto route = value(reader._log.poll_route(loss._tailCursor, reader._cut, input._connection->_queue));
          if (route)
          {
            if (route->_queue == input._connection->_queue)
            {
              loss._acceptedAtCut = route->_queueSequence;
            }
            return true;
          }
          const auto capacity = input._connection->_capacity;
          const auto floor = loss._acceptedAtCut >= capacity ? loss._acceptedAtCut - capacity + 1 : 1;
          loss._targetSequence = std::max(input._nextSequence, floor);
          if (input._nextSequence < floor)
          {
            loss._gapFirst = input._nextSequence;
            loss._gapLast = floor - 1;
          }
          loss._freshnessKnown = true;
          return false;
        }
        const auto before = input._cursor;
        const auto route = value(reader._log.poll_route(input._cursor, reader._cut, input._connection->_queue));
        if (!route)
        {
          input._known = true;
          input._empty = true;
          --_unresolvedInputs;
          return false;
        }
        if (route->_queue == input._connection->_queue && route->_queueSequence >= loss._targetSequence)
        {
          require(route->_queueSequence == loss._targetSequence, ErrorCode::IoError,
                  "Loss cursor skips its accepted resume sequence");
          // Routes refer only to validated committed boundaries. Decode the
          // selected immutable record fully before exposing a message or gap.
          input._candidate = value(reader._log.view(route->_reference));
          input._candidateStart = before;
          input._known = true;
          input._empty = false;
          --_unresolvedInputs;
        }
        return true;
      }
      const auto before = input._cursor;
      bool skipped{};
      const auto record = reader._shared
          ? value(reader._log.poll_queue(input._cursor, reader._cut, input._connection->_queue, skipped))
          : value(reader._log.poll_next(input._cursor, reader._cut));
      if (skipped)
      {
        return true;
      }
      if (!record)
      {
        require(!input._hint, ErrorCode::IoError, "Recorded descriptor has no accepted record at its acquired cut");
        input._known = true;
        input._empty = true;
        --_unresolvedInputs;
        return false;
      }
      if (routes_queue(*record, input._connection->_queue))
      {
        input._candidate = *record;
        input._candidateStart = before;
        input._known = true;
        input._empty = false;
        --_unresolvedInputs;
      }
      return true;
    }

    std::optional<std::size_t> choose_single()
    {
      auto& input = _inputs.front();
      auto& reader = _readers[input._reader];
      if (!_decisionActive)
      {
        // Keep the same finite cut across budget yields. The hint still has
        // to precede its acquired cut, even without another input to compare.
        input._hint = next_hint(*input._connection, input._nextSequence);
        reader._cut = value(reader._log.committed_end());
        _decisionActive = true;
      }
      if (input._candidate)
      {
        _decisionActive = false;
        return 0;
      }
      for (std::size_t examined = 0; examined != 32; ++examined)
      {
        const auto before = input._cursor;
        const auto record = value(reader._log.poll_next(input._cursor, reader._cut));
        if (!record)
        {
          require(!input._hint, ErrorCode::IoError, "Recorded descriptor has no accepted record at its acquired cut");
          _decisionActive = false;
          return std::nullopt;
        }
        if (routes_queue(*record, input._connection->_queue))
        {
          input._candidate = *record;
          input._candidateStart = before;
          _decisionActive = false;
          return 0;
        }
      }
      return std::nullopt;
    }

    std::uint64_t allowance(std::size_t index, std::uint64_t round) const
    {
      const auto& input = _inputs[index];
      const auto priority = _groups[input._group]._priority;
      if (_acknowledged)
      {
        const auto progress = value(_progress.input(index));
        return fair_allowance(round, progress._budgetRound, progress._remainingBudget, priority);
      }
      return fair_allowance(round, input._budgetRound, input._remainingBudget, priority);
    }

    static std::size_t first_after(const Group& group, std::uint64_t previous)
    {
      if (previous == progress_no_index || previous == group._members.back())
      {
        return 0;
      }
      return static_cast<std::size_t>(std::upper_bound(group._members.begin(), group._members.end(),
          static_cast<std::size_t>(previous)) - group._members.begin());
    }

    std::optional<std::size_t> fair_choice(std::uint64_t round, bool& replenish) const
    {
      std::optional<std::size_t> firstReady;
      for (std::size_t group = 0; group != _groups.size(); ++group)
      {
        const auto& ranked = _groups[group];
        const auto previous = _acknowledged ? value(_progress.group(group))._lastSelectedInput
                                             : ranked._state._lastSelectedInput;
        auto turn = first_after(ranked, previous);
        for (std::size_t step = 0; step != ranked._members.size(); ++step)
        {
          const auto index = ranked._members[turn];
          if (++turn == ranked._members.size())
          {
            turn = 0;
          }
          if (_inputs[index]._empty)
          {
            continue;
          }
          if (allowance(index, round) != 0)
          {
            return index;
          }
          if (!firstReady)
          {
            firstReady = index;
          }
        }
      }
      // If every ready input spent its allowance, the first ready input in
      // ranked cyclic order wins the next round. No input rows change here.
      replenish = firstReady.has_value();
      return firstReady;
    }

    std::optional<std::size_t> random_choice(std::uint64_t proposedState, SelectionAdvance& advance) const
    {
      std::uint64_t totalWeight{};
      std::size_t readyCount{};
      std::size_t lastReady{};
      // The frozen membership and positive 8-bit weights bound the sum.
      for (std::size_t index = 0; index != _inputs.size(); ++index)
      {
        if (!_inputs[index]._empty)
        {
          totalWeight += _inputs[index]._priority;
          ++readyCount;
          lastReady = index;
        }
      }
      if (readyCount < 2)
      {
        return readyCount == 0 ? std::nullopt : std::optional{lastReady};
      }
      auto bucket = weighted_random_bucket(proposedState, totalWeight);
      advance._randomAfterState = proposedState;
      // Inputs are in ascending Queue ID order. The second pass assigns
      // consecutive intervals over the same fixed ready set as the sum.
      for (std::size_t index = 0; index != lastReady; ++index)
      {
        const auto& input = _inputs[index];
        if (!input._empty)
        {
          if (bucket < input._priority)
          {
            return index;
          }
          bucket -= input._priority;
        }
      }
      return lastReady;
    }

    // Unknown means a budget yield, never an empty input. Selection is resolved
    // only through the finite cut acquired once for this decision.
    std::optional<std::size_t> ready_choice(const ProgressState& source, bool& resolved, SelectionAdvance& advance) const
    {
      resolved = false;
      if (_selection == SelectionPolicy::Fair)
      {
        resolved = _unresolvedInputs == 0;
        return resolved ? fair_choice(_acknowledged ? source._fairRound : _fairRound, advance._replenishFair) : std::nullopt;
      }
      if (_selection == SelectionPolicy::WeightedRandom)
      {
        resolved = _unresolvedInputs == 0;
        return resolved ? random_choice(_acknowledged ? source._randomState : _randomState, advance) : std::nullopt;
      }
      if (_selection == SelectionPolicy::RoundRobin)
      {
        const auto previous = _acknowledged ? source._roundRobinCursor : _roundRobinCursor;
        const auto first = previous == progress_no_index ? 0 : (static_cast<std::size_t>(previous) + 1) % _inputs.size();
        for (std::size_t step = 0; step != _inputs.size(); ++step)
        {
          const auto index = (first + step) % _inputs.size();
          if (!_inputs[index]._known)
          {
            return std::nullopt;
          }
          if (!_inputs[index]._empty)
          {
            resolved = true;
            return index;
          }
        }
        resolved = true;
        return std::nullopt;
      }
      for (std::size_t group = 0; group != _groups.size(); ++group)
      {
        const auto previous = _acknowledged ? value(_progress.group(group))._lastSelectedInput
                                             : _groups[group]._state._lastSelectedInput;
        bool any{};
        const auto& members = _groups[group]._members;
        // Membership is precomputed once; a complete policy check visits each
        // input at most once rather than searching all N inputs for every group.
        for (const auto index : members)
        {
          if (!_inputs[index]._known)
          {
            return std::nullopt;
          }
          any = any || !_inputs[index]._empty;
        }
        if (!any)
        {
          continue;
        }
        const auto first = first_after(_groups[group], previous);
        for (std::size_t step = 0; step != members.size(); ++step)
        {
          const auto index = members[(first + step) % members.size()];
          if (!_inputs[index]._empty)
          {
            resolved = true;
            return index;
          }
        }
      }
      resolved = true;
      return std::nullopt;
    }

    std::optional<std::size_t> choose(const ProgressState& source, SelectionAdvance& advance)
    {
      if (_inputs.size() == 1 && !_inputs.front()._loss)
      {
        const auto chosen = choose_single();
        if (chosen && _selection == SelectionPolicy::Fair)
        {
          advance._replenishFair = allowance(*chosen, _acknowledged ? source._fairRound : _fairRound) == 0;
        }
        return chosen;
      }
      begin_decision();
      bool resolved{};
      auto choice = ready_choice(source, resolved, advance);
      std::size_t examined{};
      std::size_t idleChecks{};
      while (!resolved && examined != 32)
      {
        const auto index = _nextScan;
        _nextScan = (_nextScan + 1) % _inputs.size();
        auto& input = _inputs[index];
        if (input._known)
        {
          if (++idleChecks >= _inputs.size())
          {
            break;
          }
          continue;
        }
        idleChecks = 0;
        examined += scan_input(input) ? 1 : 0;
        choice = ready_choice(source, resolved, advance);
      }
      if (resolved)
      {
        _decisionActive = false;
      }
      return choice;
    }
  };

  RecordedSource::RecordedSource() noexcept = default;
  RecordedSource::RecordedSource(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }
  RecordedSource::~RecordedSource()
  {
    (void)close();
  }
  RecordedSource::RecordedSource(RecordedSource&&) noexcept = default;
  RecordedSource& RecordedSource::operator=(RecordedSource&& other) noexcept
  {
    if (this != &other)
    {
      (void)close();
      _state = std::move(other._state);
    }
    return *this;
  }

  Result<RecordedSource> RecordedSource::open(const RecordedSourceOptions& input, RecordedQueueObserver* observer,
      ProgressObserver* progressObserver, std::optional<TaskClaim> actor)
  {
    try
    {
      return open(RecordedSourceOptions{input}, observer, progressObserver, actor);
    }
    catch (...)
    {
      return runtime_caught_error();
    }
  }

  Result<RecordedSource> RecordedSource::open(RecordedSourceOptions&& input, RecordedQueueObserver* observer,
      ProgressObserver* progressObserver, std::optional<TaskClaim> actor)
  {
    return protect<RecordedSource>([&]
    {
      const auto options = normalized_source(std::move(input));
      if (actor)
      {
        const auto& first = options._inputs.front();
        require(actor->_session == first._log._header._session && actor->_task == first._consumer &&
                    actor->_incarnation != 0,
                ErrorCode::WrongOwner, "Consumer claim differs from the Source owner");
      }
      const auto progressOptions = source_progress_options(options);
      auto commonClaim = value(mapped::NativeClaim::acquire_existing(options._progressPath));
      auto state = std::make_unique<State>();
      state->_selection = options._selection;
      state->_acknowledged = options._inputs.front()._acknowledged;
      state->_randomState = progressOptions._effectiveSeed;
      state->_observer = observer;
      state->_inputs.reserve(options._inputs.size());
      state->_readers.reserve(options._inputs.size());
      std::uint64_t previous{};
      for (const auto& binding : options._inputs)
      {
        State::Input selected;
        selected._priority = binding._priority;
        selected._connection = open_connection(binding, true);
        selected._connection->_threadBound = !actor.has_value();
        const auto found = std::find_if(state->_readers.begin(), state->_readers.end(), [&](const auto& reader)
        {
          return reader._producer == binding._log._header._producer;
        });
        if (found == state->_readers.end())
        {
          State::Reader reader;
          reader._producer = binding._log._header._producer;
          reader._log = value(ProducerLogReader::open(binding._producerPaths._log, binding._log, !actor.has_value()));
          selected._cursor = value(reader._log.capture());
          state->_readers.push_back(std::move(reader));
          selected._reader = state->_readers.size() - 1;
        }
        else
        {
          found->_shared = true;
          selected._reader = static_cast<std::size_t>(found - state->_readers.begin());
          selected._cursor = value(found->_log.capture());
        }
        selected._nextSequence = selected._cursor.first_ordinal();
        if (binding._delivery == DeliveryPolicy::AllowLoss)
        {
          selected._loss = std::make_unique<State::LossInput>();
          selected._loss->_tailCursor = selected._cursor;
          state->_hasLoss = true;
        }
        previous = std::max(previous, selected._connection->_incarnation->load_acquire());
        state->_inputs.push_back(std::move(selected));
      }
      require(!actor || actor->_incarnation >= previous, ErrorCode::WrongOwner,
              "Consumer claim precedes an input incarnation");
      state->_progress = value(ProgressStore::open_claimed(progressOptions, std::move(commonClaim),
                                                          progressObserver, !actor.has_value(), actor));
      const auto snapshot = value(state->_progress.snapshot());
      require(actor || previous != std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
              "Source consumer incarnation is exhausted");
      const auto& first = *state->_inputs.front()._connection;
      if (actor)
      {
        require(actor->_session == first._session && actor->_task == first._consumer &&
                    actor->_incarnation != 0 && actor->_incarnation >= previous,
                ErrorCode::WrongOwner, "Consumer claim differs from its Source binding or incarnation");
      }
      state->_actor = actor ? *actor : TaskClaim{first._session, first._consumer, previous + 1};
      require(snapshot._source._actorIncarnation == previous ||
                  (snapshot._source._actorIncarnation > previous &&
                   snapshot._source._actorIncarnation <= state->_actor._incarnation &&
                   snapshot._source._issuance == 0 && snapshot._source._pinSequence == 0),
              ErrorCode::IoError, "Source owner differs from its published input incarnation");
      if (first._readiness)
      {
        std::vector<ProducerReadiness> creditRoutes;
        for (const auto& input : state->_inputs)
        {
          const auto& connection = *input._connection;
          if (connection._creditWake)
          {
            if (creditRoutes.empty())
            {
              creditRoutes.reserve(state->_inputs.size());
            }
            creditRoutes.push_back({connection._source, connection._queue, connection._producer,
                *connection._creditWake, connection._producerLogIdentity});
          }
        }
        if (!creditRoutes.empty())
        {
          state->_creditNotifier = value(ProducerNotification::open_credit(first._session, std::move(creditRoutes)));
        }
      }
      // A selected attachment whose incarnation never reached any connection
      // hint exposed no handle. Reuse that exact candidate rather than spending
      // another incarnation/generation on every interrupted cold attachment.
      state->repair_all();
      if (snapshot._source._actorIncarnation != state->_actor._incarnation ||
          (state->_acknowledged && snapshot._source._pinSequence != 0))
      {
        auto image = State::next_image(snapshot);
        if (image._source._pinSequence != 0)
        {
          const auto index = static_cast<std::size_t>(image._source._pinInput);
          image._inputIndex = index;
          image._input = value(state->_progress.input(index));
          image._receiptSequence = image._source._pinSequence;
          image._receipt = state->checked_receipt(index, image._receiptSequence);
          image._receipt._state = ProgressReceiptState::Pending;
          State::clear_pin(image._source);
          if (state->_hasLoss)
          {
            require(image._source._reservedGenerations != 0, ErrorCode::IoError, "Source pin has no reserved terminal generation");
            --image._source._reservedGenerations;
          }
        }
        if (image._source._actorIncarnation != state->_actor._incarnation)
        {
          image._source._issuance = 0;
        }
        if (state->_acknowledged && state->_selection == SelectionPolicy::Fair && image._source._actorIncarnation == 0)
        {
          image._source._fairRound = fair_initial_round;
        }
        if (state->_acknowledged && state->_selection == SelectionPolicy::WeightedRandom &&
            image._source._actorIncarnation == 0)
        {
          image._source._randomState = progressOptions._effectiveSeed;
        }
        image._source._actorIncarnation = state->_actor._incarnation;
        state->commit(image);
        state->repair_all();
        state->_needsSettle = false;
      }
      if (uses_ranked_source_selection(state->_selection))
      {
        const auto count = value(state->_progress.group_count());
        state->_groups.reserve(count);
        for (const auto& binding : options._inputs)
        {
          if (std::find_if(state->_groups.begin(), state->_groups.end(), [&](const auto& group)
              { return group._priority == binding._priority; }) == state->_groups.end())
          {
            state->_groups.push_back({binding._priority, {}, {}});
          }
        }
        std::sort(state->_groups.begin(), state->_groups.end(), [](const auto& left, const auto& right)
        {
          return left._priority > right._priority;
        });
        require(state->_groups.size() == count, ErrorCode::ConfigurationMismatch, "Source priority groups differ");
      }
      for (std::size_t index = 0; index != state->_inputs.size(); ++index)
      {
        auto& selected = state->_inputs[index];
        auto& connection = *selected._connection;
        if (uses_ranked_source_selection(state->_selection))
        {
          selected._group = static_cast<std::size_t>(std::find_if(state->_groups.begin(), state->_groups.end(), [&](const auto& group)
          {
            return group._priority == options._inputs[index]._priority;
          }) - state->_groups.begin());
          state->_groups[selected._group]._members.push_back(index);
        }
        if (state->_acknowledged || selected._loss)
        {
          const auto progress = value(state->_progress.input(index));
          const auto skip = state->_acknowledged ? progress._resolved :
              (progress._restartFloor == 0 ? 0 : progress._restartFloor - 1);
          for (std::uint64_t sequence = 1; sequence <= skip; ++sequence)
          {
            auto record = value(state->_readers[selected._reader]._log.next(selected._cursor));
            while (record && !routes_queue(*record, connection._queue))
            {
              record = value(state->_readers[selected._reader]._log.next(selected._cursor));
            }
            require(record && selected_destination(*record, connection._queue)._queueSequence == sequence,
                    ErrorCode::IoError, "Acknowledged input prefix is absent from its producer log");
          }
        }
        connection._incarnation->publish_control(state->_actor._incarnation);
      }
      if (first._readiness)
      {
        std::vector<ReadinessInput> inputs;
        inputs.reserve(state->_inputs.size());
        for (const auto& input : state->_inputs)
        {
          const auto& connection = *input._connection;
          inputs.push_back({connection._queue, connection._producer, connection._producerLogIdentity,
                            *connection._readiness});
        }
        state->_notification = value(SourceNotification::open(first._session, first._source, std::move(inputs)));
      }
      return RecordedSource(std::move(state));
    });
  }

  Result<TaskClaim> RecordedSource::claim() const
  {
    return protect<TaskClaim>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source is empty or closed");
      _state->check();
      return _state->_actor;
    });
  }

  Result<std::optional<RecordedReceive>> RecordedSource::try_receive(std::optional<UtcTimestamp> dequeuedAt)
  {
    auto result = probe(nullptr, dequeuedAt);
    if (auto* probe = std::get_if<RecordedProbe>(&result))
    {
      if (auto* received = std::get_if<RecordedReceive>(probe))
      {
        return std::move(*received);
      }
      return std::nullopt;
    }
    return std::get<Error>(std::move(result));
  }

  SourceNotification* RecordedSource::notification() const noexcept
  {
    return _state->_notification.get();
  }

  RecordedQueueObserver* RecordedSource::observer() const noexcept
  {
    return _state->_observer;
  }

  Result<RecordedProbe> RecordedSource::probe(const ReceiveControl* control, std::optional<UtcTimestamp> dequeuedAt)
  {
    if (!_state)
    {
      return Error{ErrorCode::InvalidState, "Source is empty or closed", "recorded_queue"};
    }
    auto& state = *_state;
    bool prepared{}, validating{};
    auto result = state.run<RecordedProbe>([&]() -> RecordedProbe
    {
      state._receivedStorage.reset();
      // None has no durable pin/scheduler operation after binding. Its retained
      // actual-inode claim and endpoint ownership check suffice on this path.
      const auto snapshot = state._acknowledged || state._hasLoss ? value(state._progress.snapshot()) : ProgressSnapshot{};
      if (state._hasLoss && state._pendingNone)
      {
        auto pending = *state._pendingNone;
        if (snapshot._generation >= pending._generation)
        {
          prepared = true;
          state._needsSettle = true;
          return state.complete_none(pending._input, std::move(pending._message), pending._advance);
        }
        state._pendingNone.reset();
      }
      if (state._acknowledged && snapshot._source._pinSequence)
      {
        State::check_receive_stop(control);
        require(state._pinned && state._pinned->_token == state.token(snapshot._source),
                ErrorCode::IoError, "Current Source pin has no bound delivery");
        return RecordedReceive{*state._pinned};
      }
      if (state._hasLoss && snapshot._source._pendingGapInput != progress_no_index &&
          (state._returnedGapInput != snapshot._source._pendingGapInput ||
           state._returnedGapEntry != snapshot._source._pendingGapEntry))
      {
        const auto index = static_cast<std::size_t>(snapshot._source._pendingGapInput);
        const auto gap = value(state._progress.gap(index, snapshot._source._pendingGapEntry));
        if (state.receive_expired(control))
        {
          return ReceiveProbeState::TimedOut;
        }
        state._returnedGapInput = index;
        state._returnedGapEntry = snapshot._source._pendingGapEntry;
        return RecordedReceive{DeliveryGap{state._inputs[index]._connection->_queue, gap._first, gap._last}};
      }
      validating = true;
      State::SelectionAdvance advance;
      const auto chosen = state.choose(snapshot._source, advance);
      if (!chosen)
      {
        return state._decisionActive ? ReceiveProbeState::ScanContinuation : ReceiveProbeState::Empty;
      }
      auto& input = state._inputs[*chosen];
      auto& connection = *input._connection;
      const auto& record = *input._candidate;
      if (input._loss && input._loss->_gapFirst != 0)
      {
        const auto first = input._loss->_gapFirst;
        const auto last = input._loss->_gapLast;
        // Validate the immutable resume anchor before making any loss visible.
        (void)bound_message(connection, record, state._actor, last + 1, UtcTimestamp{});
        validating = false;
        if (state.receive_expired(control))
        {
          return ReceiveProbeState::TimedOut;
        }
        const auto update = state._progress.commit_gap(state._actor, *chosen, first, last, record._reference._offset);
        const auto& image = state.finish_update(update);
        state.repair_input(*chosen);
        state._decisionActive = false;
        state._needsSettle = false;
        state._returnedGapInput = *chosen;
        state._returnedGapEntry = image._gapEntry;
        return RecordedReceive{DeliveryGap{connection._queue, first, last}};
      }
      const auto sequence = input._nextSequence;
      const auto when = dequeuedAt ? *dequeuedAt : UtcTimestamp{std::chrono::nanoseconds{runtime_now_ns()}};
      auto message = bound_message(connection, record, state._actor, sequence, when, input._hint);
      validating = false;
      if (state.receive_expired(control))
      {
        return ReceiveProbeState::TimedOut;
      }
      if (!state._acknowledged)
      {
        if (advance._replenishFair)
        {
          require(state._fairRound != std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
                  "Fair Source round is exhausted");
        }
        prepared = true;
        if (state._hasLoss && (snapshot._source._pendingGapInput != progress_no_index ||
            (input._loss && input._loss->_protectedSequence == sequence)))
        {
          const auto update = state._progress.settle_none(state._actor, *chosen, sequence);
          const auto* error = std::get_if<Error>(&update._outcome);
          if (update._image && (!error || error->_code == ErrorCode::OutcomeUnknown))
          {
            state._pendingNone = State::PendingNone{*chosen, message, advance, update._image->_generation,
                record._storagePin};
          }
          const auto& image = state.finish_update(update);
          if (input._loss && image._inputIndex == *chosen)
          {
            input._loss->_protectedSequence = image._input._protectedSequence;
          }
        }
        return state.complete_none(*chosen, std::move(message), advance);
      }
      prepared = true;
      state._pinStart = input._candidateStart;
      const auto update = state._progress.issue(state._actor, *chosen, sequence, record._reference._offset, when,
                                               advance._replenishFair, advance._randomAfterState);
      const auto* updateError = std::get_if<Error>(&update._outcome);
      if (update._image && (!updateError || updateError->_code == ErrorCode::OutcomeUnknown))
      {
        // Retain the exact prepared pin before propagating an uncertain result.
        // A known precommit rejection cannot expose or retain a new delivery.
        state._pinned = Delivery{std::move(message), state.token(update._image->_source)};
      }
      const auto& image = state.finish_update(update);
      input._candidate.reset();
      if (state._observer)
      {
        value(state._observer->checkpoint(RecordedQueueCheckpoint::DeliveryBeforeCredit));
      }
      state.repair_input(*chosen, image._input);
      if (state._observer)
      {
        value(state._observer->checkpoint(RecordedQueueCheckpoint::DeliveryAfterCredit));
      }
      state._needsSettle = false;
      return RecordedReceive{*state._pinned};
    });
    if (std::holds_alternative<Error>(result))
    {
      if (validating)
      {
        state._failed = true;
      }
      if (prepared && !state._needsSettle)
      {
        if (state._acknowledged)
        {
          state._pinned.reset();
        }
        else
        {
          state._failed = true;
        }
      }
    }
    return result;
  }

  OperationResult RecordedSource::acknowledge(DeliveryToken supplied, std::optional<UtcTimestamp> acknowledgedAt)
  {
    if (!_state)
    {
      return Error{ErrorCode::InvalidState, "Source is empty or closed", "recorded_queue"};
    }
    auto& state = *_state;
    return state.run<std::monostate>([&]
    {
      require(state._acknowledged, ErrorCode::UnsupportedPolicy, "Source has no processing acknowledgment obligation");
      const auto when = acknowledgedAt ? *acknowledgedAt : UtcTimestamp{std::chrono::nanoseconds{runtime_now_ns()}};
      const auto update = state._progress.acknowledge(supplied, when);
      const auto& image = state.finish_update(update);
      const auto index = static_cast<std::size_t>(image._inputIndex);
      if (state._observer)
      {
        value(state._observer->checkpoint(RecordedQueueCheckpoint::AcknowledgmentBeforeHint));
      }
      state.repair_input(index, image._input);
      if (state._observer)
      {
        value(state._observer->checkpoint(RecordedQueueCheckpoint::AcknowledgmentAfterHint));
      }
      state._needsSettle = false;
      state._pinned.reset();
      return std::monostate{};
    });
  }

  OperationResult RecordedSource::release(DeliveryToken supplied)
  {
    if (!_state)
    {
      return Error{ErrorCode::InvalidState, "Source is empty or closed", "recorded_queue"};
    }
    return _state->run<std::monostate>([&]
    {
      require(_state->_acknowledged, ErrorCode::UnsupportedPolicy, "Source has no processing token to release");
      _state->release_pin(supplied);
      return std::monostate{};
    });
  }

  OperationResult RecordedSource::close()
  {
    if (!_state)
    {
      return std::monostate{};
    }
    auto result = _state->run<std::monostate>([&]
    {
      const auto snapshot = value(_state->_progress.snapshot());
      if (_state->_acknowledged && snapshot._source._pinSequence)
      {
        _state->release_pin(_state->token(snapshot._source));
      }
      return std::monostate{};
    });
    if (std::holds_alternative<std::monostate>(result))
    {
      _state.reset();
    }
    return result;
  }

  Result<ProgressSnapshot> RecordedSource::progress() const
  {
    return protect<ProgressSnapshot>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source is empty or closed");
      _state->check();
      require(!_state->_needsSettle, ErrorCode::OutcomeUnknown, "Source progress requires settlement");
      return value(_state->_progress.snapshot());
    });
  }

  Result<ProgressInputState> RecordedSource::input_progress(std::size_t input) const
  {
    return protect<ProgressInputState>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Source is empty or closed");
      _state->check();
      require(!_state->_needsSettle, ErrorCode::OutcomeUnknown, "Source progress requires settlement");
      return value(_state->_progress.input(input));
    });
  }

  Result<ProgressReceipt> RecordedSource::receipt(std::size_t input, std::uint64_t sequence)
  {
    if (!_state)
    {
      return Error{ErrorCode::InvalidState, "Source is empty or closed", "recorded_queue"};
    }
    return _state->run<ProgressReceipt>([&]
    {
      require(_state->_acknowledged && input < _state->_inputs.size(), ErrorCode::NotFound, "No Source receipt input");
      auto& selected = _state->_inputs[input];
      auto& reader = _state->_readers[selected._reader]._log;
      if (sequence > value(reader.queue_sequence(selected._connection->_queue)))
      {
        (void)value(reader.capture());
      }
      require(sequence != 0 && sequence <= value(reader.queue_sequence(selected._connection->_queue)),
              ErrorCode::NotFound, "Queue sequence is not accepted");
      return _state->checked_receipt(input, sequence);
    });
  }

  // Private one-input fixtures use these facades over the same coordinator.
  // They do not retain a second transport or old-format progress reader.
  struct RecordedConsumer::State
  {
    RecordedSource _source;
  };
  RecordedConsumer::RecordedConsumer() noexcept = default;
  RecordedConsumer::~RecordedConsumer() = default;
  RecordedConsumer::RecordedConsumer(RecordedConsumer&&) noexcept = default;
  RecordedConsumer& RecordedConsumer::operator=(RecordedConsumer&&) noexcept = default;
  RecordedConsumer::RecordedConsumer(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }
  Result<RecordedConsumer> RecordedConsumer::open(const RecordedQueueOptions& options, RecordedQueueObserver* observer,
                                                std::optional<TaskClaim> actor)
  {
    return protect<RecordedConsumer>([&]
    {
      require(options._delivery == DeliveryPolicy::RecoverFromLog, ErrorCode::UnsupportedPolicy,
              "Loss notifications require the complete RecordedSource receive result");
      require(!options._acknowledged, ErrorCode::UnsupportedPolicy, "Binding requires acknowledged reception");
      auto state = std::make_unique<State>();
      const auto& declared = selected_snapshot(options._catalog._sources, options._source);
      state->_source = value(RecordedSource::open({{options}, declared._descriptor._selection.value_or(SelectionPolicy::Strict),
                                                 progress_path(options)}, observer, nullptr, actor));
      return RecordedConsumer(std::move(state));
    });
  }
  Result<TaskClaim> RecordedConsumer::claim() const
  {
    return _state ? _state->_source.claim() : Result<TaskClaim>{Error{ErrorCode::InvalidState, "Consumer is empty", "recorded_queue"}};
  }
  Result<std::optional<MessageView>> RecordedConsumer::try_receive()
  {
    if (!_state)
    {
      return Error{ErrorCode::InvalidState, "Consumer is empty", "recorded_queue"};
    }
    auto result = _state->_source.try_receive();
    if (const auto* error = std::get_if<Error>(&result))
    {
      return *error;
    }
    const auto& message = std::get<std::optional<RecordedReceive>>(result);
    return message ? std::optional{std::get<MessageView>(*message)} : std::nullopt;
  }

  struct RecordedAcknowledgedConsumer::State
  {
    RecordedSource _source;
  };
  RecordedAcknowledgedConsumer::RecordedAcknowledgedConsumer() noexcept = default;
  RecordedAcknowledgedConsumer::~RecordedAcknowledgedConsumer() = default;
  RecordedAcknowledgedConsumer::RecordedAcknowledgedConsumer(RecordedAcknowledgedConsumer&&) noexcept = default;
  RecordedAcknowledgedConsumer& RecordedAcknowledgedConsumer::operator=(RecordedAcknowledgedConsumer&&) noexcept = default;
  RecordedAcknowledgedConsumer::RecordedAcknowledgedConsumer(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }
  Result<RecordedAcknowledgedConsumer> RecordedAcknowledgedConsumer::open(const RecordedQueueOptions& options,
      RecordedQueueObserver* observer, ProgressObserver* progressObserver, std::optional<TaskClaim> actor)
  {
    return protect<RecordedAcknowledgedConsumer>([&]
    {
      require(options._delivery == DeliveryPolicy::RecoverFromLog, ErrorCode::UnsupportedPolicy,
              "Loss notifications require the complete RecordedSource receive result");
      require(options._acknowledged, ErrorCode::UnsupportedPolicy, "Binding has no acknowledged progress");
      auto state = std::make_unique<State>();
      const auto& declared = selected_snapshot(options._catalog._sources, options._source);
      state->_source = value(RecordedSource::open({{options}, declared._descriptor._selection.value_or(SelectionPolicy::Strict),
                                                 progress_path(options)}, observer, progressObserver, actor));
      return RecordedAcknowledgedConsumer(std::move(state));
    });
  }
  Result<TaskClaim> RecordedAcknowledgedConsumer::claim() const
  {
    return _state ? _state->_source.claim() : Result<TaskClaim>{Error{ErrorCode::InvalidState, "Consumer is empty", "recorded_queue"}};
  }
  Result<std::optional<Delivery>> RecordedAcknowledgedConsumer::try_receive(std::optional<UtcTimestamp> dequeuedAt)
  {
    if (!_state)
    {
      return Error{ErrorCode::InvalidState, "Consumer is empty", "recorded_queue"};
    }
    auto result = _state->_source.try_receive(dequeuedAt);
    if (const auto* error = std::get_if<Error>(&result))
    {
      return *error;
    }
    const auto& delivery = std::get<std::optional<RecordedReceive>>(result);
    return delivery ? std::optional{std::get<Delivery>(*delivery)} : std::nullopt;
  }
  OperationResult RecordedAcknowledgedConsumer::acknowledge(DeliveryToken token, std::optional<UtcTimestamp> acknowledgedAt)
  {
    return _state ? _state->_source.acknowledge(token, acknowledgedAt)
                   : OperationResult{Error{ErrorCode::InvalidState, "Consumer is empty", "recorded_queue"}};
  }
  OperationResult RecordedAcknowledgedConsumer::release(DeliveryToken token)
  {
    return _state ? _state->_source.release(token)
                   : OperationResult{Error{ErrorCode::InvalidState, "Consumer is empty", "recorded_queue"}};
  }
  OperationResult RecordedAcknowledgedConsumer::close()
  {
    return _state ? _state->_source.close() : OperationResult{std::monostate{}};
  }
  Result<RecordedConsumerProgress> RecordedAcknowledgedConsumer::progress() const
  {
    return protect<RecordedConsumerProgress>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Consumer is empty");
      const auto snapshot = value(_state->_source.progress());
      return RecordedConsumerProgress{snapshot._generation, snapshot._source, value(_state->_source.input_progress(0))};
    });
  }
  Result<ProgressReceipt> RecordedAcknowledgedConsumer::receipt(std::uint64_t sequence)
  {
    return _state ? _state->_source.receipt(0, sequence)
                   : Result<ProgressReceipt>{Error{ErrorCode::InvalidState, "Consumer is empty", "recorded_queue"}};
  }
} // namespace angaria::detail::recorded
