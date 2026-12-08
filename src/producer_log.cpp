#include "producer_log.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/error_support.h"
#include "angaria/detail/identity_helpers.h"
#include "coordination_descriptor.h"
#include "native_atomic.h"
#include "native_claim.h"
#include "native_file.h"
#include "payload_binding.h"
#include "performance_diagnostics.h"
#include "producer_log_segments.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <limits>
#include <new>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <tuple>
#include <type_traits>
#include <utility>
#include <variant>

namespace angaria::detail::recorded
{
  namespace
  {
    namespace mapped = angaria::detail::mapped;
    constexpr std::size_t owner_file_bytes = 4096;
    constexpr std::size_t owner_incarnation_offset = 256;
    constexpr std::string_view owner_magic = "ANGAOWNR";
    constexpr std::uint64_t segment_padding_magic = 0x4441504745534e41; // ANSEGPAD
    constexpr std::size_t segment_prefix_bytes = 16;

    template <typename T>
    T value(Result<T> result)
    {
      return value_or_throw<CodecFailure>(std::move(result));
    }

    void require(bool condition, ErrorCode code, std::string_view message)
    {
      codec_require(condition, code, "producer_log", message);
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
      catch (const std::bad_alloc&)
      {
        return Error{ErrorCode::CapacityExceeded, "Cannot allocate producer log state", "producer_log"};
      }
      catch (const std::length_error&)
      {
        return Error{ErrorCode::CapacityExceeded, "Producer log state exceeds host capacity", "producer_log"};
      }
    }

    template <typename Append>
    Result<ProducerAppendResult> append_operation(Append&& append)
    {
      bool committed{};
      try
      {
        return append(committed);
      }
      catch (const CodecFailure& failure)
      {
        if (committed)
        {
          return Error{ErrorCode::OutcomeUnknown, "Append committed before its result was observed; resolve the ID", "producer_log"};
        }
        return failure._error;
      }
      catch (const std::exception&)
      {
        return Error{committed ? ErrorCode::OutcomeUnknown : ErrorCode::IoError,
                     "Producer append did not return normally; resolve the ID", "producer_log"};
      }
    }

    struct QueueProgress
    {
      QueueId _queue{};
      std::uint64_t _sequence{};
    };

    struct IndexEntry
    {
      PublicationId _publication;
      LogReference _reference;
      std::uint64_t _ordinal{};
      std::uint64_t _queueSequence{};
    };
    static_assert(std::is_nothrow_copy_constructible_v<IndexEntry>);

    auto publication_key(PublicationId publication)
    {
      return std::pair{publication._producer._incarnation, publication._sequence};
    }

    struct LogData
    {
      mapped::NativeFile _file;
      mapped::MappedRegion _mapping;
      std::span<const std::byte> _bytes;
      std::unique_ptr<ProducerLogSegments> _segments;
      std::optional<mapped::AtomicReadWord> _tail;
      ProducerLogHeader _header;
      mapped::FileIdentity _identity;
      std::vector<QueueProgress> _queues;
      std::vector<ProducerPublishingBinding> _publishingSets;
      std::vector<IndexEntry> _records;
      // A disk-limited log keeps only its last validated ordinal and key in
      // memory. Its validated prefix can be searched by ordinal on disk.
      IndexEntry _lastDiskRecord;
      std::size_t _retiredRecords{};
      std::uint64_t _retainedBase{producer_header_bytes};
      PublicationId _firstRetained;
      // Retry profiles retain an ordered identity index and one link per
      // physical record. An original links to its latest retry, which links
      // to the preceding retry. Zero ends the chain. Each retry adds a route,
      // so the chain is bounded by the original destination count.
      std::vector<std::size_t> _initialRecords;
      std::vector<std::size_t> _retryLinks;
      std::vector<DestinationRecord> _retryRows;
      std::uint64_t _lastIncarnation{};
      std::uint64_t _end{producer_header_bytes};
      std::uint64_t _acquiredEnd{producer_header_bytes};
      bool _failed{};
      std::shared_ptr<const std::vector<PayloadBinding>> _payloadBindings;
    };

    std::span<const std::byte> record_bytes(const LogData& data, std::uint64_t offset, std::uint64_t bytes,
                                           std::shared_ptr<const void>* pin = nullptr)
    {
      if (data._segments)
      {
        return data._segments->read(offset, bytes, pin);
      }
      return data._bytes.subspan(static_cast<std::size_t>(offset), static_cast<std::size_t>(bytes));
    }

    std::uint64_t control_file_bytes(const ProducerLogHeader& header)
    {
      return header._segmentBytes == 0 ? header._fileBytes : producer_header_bytes;
    }

    bool supports_retention(const ProducerLogHeader& header, std::size_t queues)
    {
      return disk_limited_log(header) && queues == 1;
    }

    std::filesystem::path retention_gate(std::filesystem::path logPath)
    {
      logPath += ".retention";
      return logPath;
    }

    struct SegmentRange
    {
      std::uint64_t _begin;
      std::uint64_t _end;
    };

    SegmentRange segment_at(const ProducerLogHeader& header, std::uint64_t position)
    {
      const auto displacement = (position - producer_header_bytes) % header._segmentBytes;
      const auto base = position - displacement;
      return {base, base + std::min(header._segmentBytes, header._fileBytes - base)};
    }

    struct SegmentPlacement
    {
      std::uint64_t _offset;
      std::uint64_t _bytes;
      std::uint64_t _paddingEnd; // Zero when no marker is needed at the old tail.
    };

    SegmentPlacement place_segment_record(const LogData& data, std::uint64_t recordBytes)
    {
      const auto& header = data._header;
      require(recordBytes <= header._segmentBytes - producer_segment_header_bytes,
              disk_limited_log(header) ? ErrorCode::PayloadTooLarge : ErrorCode::LogFull,
              "Publication cannot fit in a producer segment");
      const auto current = segment_at(header, data._end);
      const auto start = std::max(data._end, current._begin + producer_segment_header_bytes);
      if (contains_range(current._end, start, recordBytes))
      {
        return {start, recordBytes, 0};
      }
      const auto first = current._end + producer_segment_header_bytes;
      require(contains_range(header._fileBytes, first, recordBytes),
              ErrorCode::LogFull, "Producer has no segment with room for the next publication");
      return {first, recordBytes, current._end};
    }

    std::uint64_t next_segment_record(const LogData& data, std::uint64_t cut)
    {
      const auto segment = segment_at(data._header, data._end);
      if (data._end == segment._begin)
      {
        return data._end + producer_segment_header_bytes;
      }
      require(contains_range(std::min(cut, segment._end), data._end, segment_prefix_bytes),
              ErrorCode::IoError, "Committed producer tail splits a segment record prefix");
      const auto prefix = record_bytes(data, data._end, segment_prefix_bytes);
      if (read_unsigned_le<std::uint64_t>(prefix, 0) != segment_padding_magic)
      {
        return data._end;
      }
      const auto next = segment._end + producer_segment_header_bytes;
      require(read_unsigned_le<std::uint64_t>(prefix, 8) == segment._end &&
                  contains_range(cut, next, minimum_publication_bytes),
              ErrorCode::IoError, "Invalid padding before the next committed producer segment");
      return next;
    }

    bool supports_retry(const LogData& data)
    {
      return (data._header._requiredFeatures & publishing_retry_log_feature) != 0;
    }

    std::size_t indexed_count(const LogData& data)
    {
      return disk_limited_log(data._header) ? static_cast<std::size_t>(data._lastDiskRecord._ordinal)
                                          : data._records.size();
    }

    ProducerDiskIndexEntry disk_entry(const IndexEntry& entry)
    {
      return {entry._publication._producer._incarnation, entry._publication._sequence,
              entry._reference._offset, entry._reference._end, entry._queueSequence};
    }

    IndexEntry indexed_entry(const LogData& data, std::size_t index)
    {
      if (!disk_limited_log(data._header))
      {
        return data._records[index];
      }
      const auto ordinal = static_cast<std::uint64_t>(index) + 1;
      if (ordinal == data._lastDiskRecord._ordinal)
      {
        return data._lastDiskRecord;
      }
      const auto& header = data._header;
      const auto entry = data._segments->read_index(ordinal);
      return {{{header._session, header._producer, entry._incarnation}, entry._sequence},
              {header._session, header._producer, entry._offset, entry._end}, ordinal, entry._queueSequence};
    }

    RecordedRetainedRange retained_snapshot(const LogData& data)
    {
      auto result = RecordedRetainedRange{};
      const auto last = indexed_count(data);
      if (last != 0)
      {
        result._firstPublication = indexed_entry(data, data._retiredRecords)._publication;
        result._lastPublication = data._lastDiskRecord._publication;
        result._firstQueueSequence = data._retiredRecords + 1;
        result._lastQueueSequence = last;
        result._hasExpiredHistory = data._retiredRecords != 0;
      }
      return result;
    }

    std::pair<std::uint64_t, std::uint64_t> removable_extents(const LogData& data)
    {
      return {data._segments->payload_segment(data._retainedBase),
              data._segments->index_segment(data._retiredRecords + 1)};
    }

    std::pair<std::uint64_t, std::uint64_t> removed_extents(const LogData& data)
    {
      const auto payload = value(mapped::AtomicReadWord::bind(data._bytes, removed_payload_offset)).load_acquire();
      const auto index = value(mapped::AtomicReadWord::bind(data._bytes, removed_index_offset)).load_acquire();
      const auto [payloadLimit, indexLimit] = removable_extents(data);
      require(payload <= payloadLimit && index <= indexLimit, ErrorCode::IoError,
              "Producer reclamation progress exceeds the retained boundary");
      return {payload, index};
    }

    ProducerCapacity capacity_snapshot(const LogData& data, std::uint64_t committedEnd, bool includeAllocations)
    {
      const auto usedBytes = committedEnd - data._retainedBase;
      const auto usedRecords = static_cast<std::uint64_t>(indexed_count(data));
      if (disk_limited_log(data._header))
      {
        ProducerCapacity result{};
        result._usedBytes = usedBytes;
        result._usedRecords = usedRecords - data._retiredRecords;
        result._diskLimited = true;
        if (includeAllocations)
        {
          const auto [payload, index] = data._queues.size() == 1
              ? removed_extents(data) : std::pair<std::uint64_t, std::uint64_t>{};
          result._allocatedBytes = data._segments->allocated_bytes(committedEnd, usedRecords, payload, index);
        }
        result._filesystemAvailableBytes = data._segments->filesystem_available_bytes();
        return result;
      }
      const auto reservedBytes = data._header._fileBytes - producer_header_bytes;
      const auto reservedRecords = data._header._publicationCapacity;
      return ProducerCapacity{usedBytes, reservedBytes, reservedBytes - usedBytes,
          usedRecords, reservedRecords, reservedRecords - usedRecords, false, {}, {}};
    }

    template <typename Key, typename Projection>
    std::optional<IndexEntry> find_disk_entry(const LogData& data, const Key& key, Projection project)
    {
      auto first = data._retiredRecords;
      auto last = indexed_count(data);
      while (first != last)
      {
        const auto middle = first + (last - first) / 2;
        if (project(indexed_entry(data, middle)) < key)
        {
          first = middle + 1;
        }
        else
        {
          last = middle;
        }
      }
      if (first == indexed_count(data))
      {
        return std::nullopt;
      }
      auto entry = indexed_entry(data, first);
      return project(entry) == key ? std::optional{entry} : std::nullopt;
    }

    const IndexEntry* last_original(const LogData& data)
    {
      if (disk_limited_log(data._header))
      {
        return data._lastDiskRecord._ordinal <= data._retiredRecords ? nullptr : &data._lastDiskRecord;
      }
      if (supports_retry(data))
      {
        return data._initialRecords.empty() ? nullptr : &data._records[data._initialRecords.back()];
      }
      return data._records.empty() ? nullptr : &data._records.back();
    }

    void install_index(LogData& data, IndexEntry entry, std::uint64_t incarnation,
                       std::optional<std::size_t> retryOriginal)
    {
      const auto index = data._records.size();
      if (supports_retry(data))
      {
        if (retryOriginal)
        {
          const auto prior = data._retryLinks[*retryOriginal];
          data._retryLinks.push_back(prior);
          data._retryLinks[*retryOriginal] = index + 1;
        }
        else
        {
          data._retryLinks.push_back(0);
          data._initialRecords.push_back(index);
        }
      }
      if (disk_limited_log(data._header))
      {
        data._lastDiskRecord = entry;
      }
      else
      {
        data._records.push_back(entry);
      }
      data._lastIncarnation = incarnation;
      data._end = entry._reference._end;
    }

    std::vector<QueueProgress> checked_queues(const ProducerLogOptions& options)
    {
      value(encode_producer_header(options._header));
      require(options._queues.size() <= std::numeric_limits<std::uint16_t>::max(),
              ErrorCode::InvalidArgument, "Producer requires a bounded outgoing Queue list");
      std::vector<QueueProgress> queues;
      queues.reserve(options._queues.size());
      for (const auto queue : options._queues)
      {
        require(queue != QueueId::Invalid, ErrorCode::InvalidArgument, "Invalid outgoing Queue identity");
        queues.push_back(QueueProgress{queue, 0});
      }
      std::sort(queues.begin(), queues.end(), [](const auto& left, const auto& right)
      {
        return left._queue < right._queue;
      });
      require(std::adjacent_find(queues.begin(), queues.end(), [](const auto& left, const auto& right)
      {
        return left._queue == right._queue;
      }) == queues.end(), ErrorCode::InvalidArgument, "Duplicate outgoing Queue identity");
      return queues;
    }

    QueueProgress& queue_progress(LogData& data, QueueId queue, ErrorCode code)
    {
      const auto found = std::lower_bound(data._queues.begin(), data._queues.end(), queue,
          [](const auto& entry, QueueId id)
          {
            return entry._queue < id;
          });
      require(found != data._queues.end() && found->_queue == queue, code, "Queue is not owned by this producer");
      return *found;
    }

    void check_publishing_bindings(LogData& data, const ProducerLogOptions& options)
    {
      const auto bindings = options.publishing_sets();
      require(((options._header._requiredFeatures & publishing_log_feature) != 0) == !bindings.empty(),
              ErrorCode::InvalidArgument, "Producer Publishing feature requires frozen set bindings");
      if (bindings.empty())
      {
        return;
      }
      data._publishingSets.assign(bindings.begin(), bindings.end());
      std::sort(data._publishingSets.begin(), data._publishingSets.end(), [](const auto& left, const auto& right)
      {
        return left._id < right._id;
      });
      PublishingQueueSetId previous{};
      bool hasPartial{};
      for (auto& binding : data._publishingSets)
      {
        require(binding._id != PublishingQueueSetId::Invalid && binding._id != previous &&
                    binding._topologyRevision != 0 && !binding._destinations.empty() &&
                    binding._destinations.size() <= data._queues.size() &&
                    (binding._acceptance == AcceptancePolicy::AllDestinations || binding._acceptance == AcceptancePolicy::Partial),
                ErrorCode::InvalidArgument, "Invalid or duplicate producer Publishing binding");
        std::bitset<65536> seen;
        for (const auto queue : binding._destinations)
        {
          (void)queue_progress(data, queue, ErrorCode::InvalidArgument);
          const auto index = static_cast<std::uint16_t>(queue);
          require(!seen.test(index), ErrorCode::InvalidArgument, "Duplicate destination in producer Publishing binding");
          seen.set(index);
        }
        hasPartial |= binding._acceptance == AcceptancePolicy::Partial;
        if (supports_retry(data) && binding._acceptance == AcceptancePolicy::Partial)
        {
          auto& order = binding._retryDestinationOrder;
          order.resize(binding._destinations.size());
          std::iota(order.begin(), order.end(), std::size_t{0});
          std::ranges::sort(order, {}, [&](std::size_t index)
          {
            return binding._destinations[index];
          });
        }
        previous = binding._id;
      }
      require(((options._header._requiredFeatures & partial_publishing_log_feature) != 0) == hasPartial,
              ErrorCode::InvalidArgument, "Producer Partial feature requires a frozen Partial set binding");
    }

    void check_payload_bindings(const ProducerLogOptions& options)
    {
      bool hasBoundedBytes{};
      if (options._payloadBindings)
      {
        require(!options._payloadBindings->empty(), ErrorCode::InvalidArgument,
                "Producer payload binding list must contain an admitted schema");
        std::uint64_t previous{};
        for (const auto& binding : *options._payloadBindings)
        {
          const auto key = schema_key(binding._schema);
          require(key > previous && binding._reference >= producer_header_bytes && binding._reference % 8 == 0 &&
                      fits_host_size(binding._reference),
                  ErrorCode::InvalidArgument, "Invalid or unordered producer payload binding");
          previous = key;
          hasBoundedBytes |= binding._profile == PayloadProfile::BoundedBytes;
        }
      }
      require(((options._header._requiredFeatures & bounded_bytes_log_feature) != 0) == hasBoundedBytes,
              ErrorCode::ConfigurationMismatch, "Producer bounded-byte feature differs from the sealed schema bindings");
    }

    const ProducerPublishingBinding& publishing_binding(const LogData& data, PublishingQueueSetId id, ErrorCode code)
    {
      const auto found = std::lower_bound(data._publishingSets.begin(), data._publishingSets.end(), id,
          [](const auto& binding, PublishingQueueSetId set)
          {
            return binding._id < set;
          });
      require(found != data._publishingSets.end() && found->_id == id, code,
              "Publishing set is not bound to this producer");
      return *found;
    }

    bool matches_destinations(const PublicationRecordView& record, std::span<const QueueId> destinations)
    {
      if (record.destination_count() != destinations.size())
      {
        return false;
      }
      for (std::size_t index = 0; index != destinations.size(); ++index)
      {
        if (value(record.destination_at(index))._queue != destinations[index])
        {
          return false;
        }
      }
      return true;
    }

    void rebuild_publishing_progress(LogData& data, const PublicationRecordView& record)
    {
      require(!data._publishingSets.empty(), ErrorCode::UnsupportedPolicy, "Producer log has no Publishing profile");
      const auto& binding = publishing_binding(data, record._publishingSet, ErrorCode::IoError);
      require(record._topologyRevision == binding._topologyRevision && record.destination_count() == binding._destinations.size() &&
                  record._acceptance == binding._acceptance,
              ErrorCode::IoError, "Committed Publishing snapshot differs from its bound revision, size or policy");
      for (std::size_t index = 0; index != binding._destinations.size(); ++index)
      {
        const auto destination = value(record.destination_at(index));
        require(destination._queue == binding._destinations[index] &&
                    (destination._status == DestinationStatus::Rejected ||
                     destination._queueSequence == queue_progress(data, destination._queue, ErrorCode::IoError)._sequence + 1),
                ErrorCode::IoError, "Committed Publishing destination or Queue sequence is invalid");
      }
      // Install progress only after the complete record has passed validation.
      if (binding._acceptance == AcceptancePolicy::AllDestinations)
      {
        for (const auto queue : binding._destinations)
        {
          ++queue_progress(data, queue, ErrorCode::IoError)._sequence;
        }
        return;
      }
      for (std::size_t index = 0; index != binding._destinations.size(); ++index)
      {
        const auto destination = value(record.destination_at(index));
        if (destination._status == DestinationStatus::Accepted)
        {
          ++queue_progress(data, destination._queue, ErrorCode::IoError)._sequence;
        }
      }
    }

    std::optional<IndexEntry> find_publication(const LogData& data, PublicationId publication)
    {
      const auto key = publication_key(publication);
      // New issued IDs increase monotonically. Their ordinary append path need
      // not search the historical index; retries still use bounded lookup.
      const auto* last = last_original(data);
      if (!last || publication_key(last->_publication) < key)
      {
        return std::nullopt;
      }
      if (disk_limited_log(data._header))
      {
        require(data._retiredRecords == 0 || key >= publication_key(data._firstRetained),
                ErrorCode::HistoryUnavailable, "Publication precedes the retained producer range");
        return find_disk_entry(data, key, [](const IndexEntry& entry)
        {
          return publication_key(entry._publication);
        });
      }
      if (supports_retry(data))
      {
        const auto found = std::lower_bound(data._initialRecords.begin(), data._initialRecords.end(), key,
            [&](std::size_t index, const auto& wanted)
            {
              return publication_key(data._records[index]._publication) < wanted;
            });
        if (found == data._initialRecords.end())
        {
          return std::nullopt;
        }
        const auto& entry = data._records[*found];
        return publication_key(entry._publication) == key ? std::optional{entry} : std::nullopt;
      }
      const auto found = std::lower_bound(data._records.begin(), data._records.end(), key,
          [](const auto& entry, const auto& wanted)
          {
            return publication_key(entry._publication) < wanted;
          });
      return found != data._records.end() && publication_key(found->_publication) == key ? std::optional{*found} : std::nullopt;
    }

    void check_publication_identity(const LogData& data, PublicationId publication)
    {
      require(publication_belongs_to(publication, data._header._session, data._header._producer),
              ErrorCode::InvalidArgument, "Publication belongs to another producer or is unissued");
    }

    PublicationRecordView decode_reference(const LogData& data, const LogReference& reference)
    {
      ANGARIA_DIAGNOSTIC_COUNT(ProducerRecordDecodes, 1);
      std::shared_ptr<const void> pin;
      const auto bytes = record_bytes(data, reference._offset, reference._end - reference._offset, &pin);
      auto result = value(decode_publication_record(bytes, data._header, reference));
      result._storagePin = std::move(pin);
      return result;
    }

    void check_bound_payload(const LogData& data, const PublicationRecordView& record)
    {
      if (data._payloadBindings)
      {
        const auto& bindings = *data._payloadBindings;
        const auto schema = record._header._schema;
        const auto found = bindings.front()._schema == schema ? bindings.begin() :
            std::ranges::lower_bound(bindings, schema_key(schema), {}, [](const auto& binding)
            {
              return schema_key(binding._schema);
            });
        require(found != bindings.end() && found->_schema == schema && found->_reference == record._schemaReference &&
                    found->matches_shape(record._header._format, record._header._payloadBytes),
                ErrorCode::IoError, "Committed publication differs from its sealed payload binding");
      }
    }

    std::optional<IndexEntry> find_offset(const LogData& data, std::uint64_t offset)
    {
      if (disk_limited_log(data._header))
      {
        return find_disk_entry(data, offset, [](const IndexEntry& entry) { return entry._reference._offset; });
      }
      const auto found = std::lower_bound(data._records.begin(), data._records.end(), offset,
          [](const auto& entry, std::uint64_t start)
          {
            return entry._reference._offset < start;
          });
      return found != data._records.end() && found->_reference._offset == offset ? std::optional{*found} : std::nullopt;
    }

    PublicationRecordView retry_original(const LogData& data, const PublicationRecordView& retry)
    {
      const auto entry = find_offset(data, retry._originalOffset);
      require(entry && entry->_reference._end <= retry._reference._offset && entry->_publication == retry._header._publication,
              ErrorCode::IoError, "Retry does not reference its committed original publication");
      auto original = decode_reference(data, entry->_reference);
      require(original._originalOffset == 0 && original._acceptance == AcceptancePolicy::Partial &&
                  original._publishingSet == retry._publishingSet && original._topologyRevision == retry._topologyRevision &&
                  original._schemaReference == retry._schemaReference && original._header._schema == retry._header._schema &&
                  original._header._format == retry._header._format && original._header._flags == retry._header._flags,
              ErrorCode::IoError, "Retry metadata differs from its original publication");
      // The original supplies the live payload for each retry. A retry's
      // empty physical span is not a second schema-bound message.
      check_bound_payload(data, original);
      return original;
    }

    PublicationRecordView decode_resolved_reference(const LogData& data, const LogReference& reference)
    {
      auto record = decode_reference(data, reference);
      if (record._originalOffset != 0)
      {
        const auto original = retry_original(data, record);
        record._header = original._header;
        record._payload = original._payload;
      }
      return record;
    }

    void cumulative_rows(const LogData& data, const PublicationRecordView& original, std::span<DestinationRecord> rows)
    {
      for (std::size_t index = 0; index != rows.size(); ++index)
      {
        rows[index] = value(original.destination_at(index));
      }
      if (original._acceptance != AcceptancePolicy::Partial || !supports_retry(data))
      {
        return;
      }
      auto link = data._retryLinks[original._recordOrdinal - 1];
      if (link == 0)
      {
        return;
      }
      const auto& binding = publishing_binding(data, original._publishingSet, ErrorCode::IoError);
      const auto& order = binding._retryDestinationOrder;
      for (; link != 0; link = data._retryLinks[link - 1])
      {
        const auto retry = decode_reference(data, data._records[link - 1]._reference);
        for (std::size_t row = 0; row != retry.destination_count(); ++row)
        {
          const auto accepted = value(retry.destination_at(row));
          const auto found = std::ranges::lower_bound(order, accepted._queue, {}, [&](std::size_t index)
          {
            return binding._destinations[index];
          });
          require(found != order.end() && rows[*found]._queue == accepted._queue &&
                      rows[*found]._status == DestinationStatus::Rejected,
                  ErrorCode::IoError, "Retry route is absent or already accepted");
          rows[*found] = accepted;
        }
      }
    }

    PublicationRecordView indexed_view(const LogData& data, const LogReference& reference)
    {
      require(!data._failed, ErrorCode::IoError, "Producer log requires reopening after validation failure");
      const auto found = find_offset(data, reference._offset);
      require(found && found->_reference == reference,
              ErrorCode::NotFound, "Reference is not an indexed committed record boundary");
      return decode_resolved_reference(data, reference);
    }

    std::uint64_t acquired_end(LogData& data)
    {
      require(!data._failed, ErrorCode::IoError, "Producer log requires reopening after validation failure");
      ANGARIA_DIAGNOSTIC_COUNT(ProducerTailAcquisitions, 1);
      const auto end = data._tail->load_acquire();
      // open_data validated the immutable header against the catalog. Only
      // the acquired atomic tail can change here.
      require(valid_committed_tail_geometry(data._header._fileBytes, end),
              ErrorCode::IoError, "Invalid acquired producer committed tail");
      require(end >= data._end && end >= data._acquiredEnd,
              ErrorCode::IoError, "Producer committed tail moved backward");
      data._acquiredEnd = end;
      return end;
    }

    PublicationRecordView index_next(LogData& data, std::uint64_t cut)
    {
      const auto offset = data._segments ? next_segment_record(data, cut) : data._end;
      require(indexed_count(data) < data._header._publicationCapacity &&
                  contains_range(cut, offset, publication_fixed_bytes),
              ErrorCode::IoError, "Committed prefix exceeds its count or record bounds");
      const auto bytes = read_unsigned_le<std::uint64_t>(record_bytes(data, offset + 8, 8), 0);
      require(bytes >= minimum_publication_bytes && bytes % publication_alignment == 0 &&
                  contains_range(cut, offset, bytes),
              ErrorCode::IoError, "Malformed record in the committed prefix");
      const LogReference reference{data._header._session, data._header._producer, offset, offset + bytes};
      auto record = decode_reference(data, reference);
      require(record._recordOrdinal == indexed_count(data) + 1,
              ErrorCode::IoError, "Committed record ordinals are not contiguous");
      const bool retry = record._originalOffset != 0;
      if (!retry)
      {
        // Both cold replay and incremental Source scans take this path before
        // publishing any accepted progress to their local index.
        check_bound_payload(data, record);
      }
      const auto incarnation = retry ? record._retryIncarnation : record._header._publication._producer._incarnation;
      require(incarnation >= data._lastIncarnation, ErrorCode::IoError, "Committed producer claim went backward");
      const auto* last = last_original(data);
      if (!retry && last)
      {
        require(publication_key(last->_publication) < publication_key(record._header._publication),
                ErrorCode::IoError, "Committed publication identities are not ordered and unique");
      }
      std::uint64_t queueSequence{};
      std::optional<std::size_t> retryIndex;
      if (retry)
      {
        const auto original = retry_original(data, record);
        retryIndex = static_cast<std::size_t>(original._recordOrdinal - 1);
        auto rows = std::span{data._retryRows}.first(original.destination_count());
        cumulative_rows(data, original, rows);
        std::size_t nextRow{};
        for (std::size_t index = 0; index != record.destination_count(); ++index)
        {
          const auto accepted = value(record.destination_at(index));
          while (nextRow < rows.size() && rows[nextRow]._queue != accepted._queue)
          {
            ++nextRow;
          }
          require(nextRow < rows.size() && rows[nextRow]._status == DestinationStatus::Rejected &&
                      queue_progress(data, accepted._queue, ErrorCode::IoError)._sequence + 1 == accepted._queueSequence,
                  ErrorCode::IoError, "Retry routes do not extend the original rejected routes in order");
          ++nextRow;
        }
        for (std::size_t index = 0; index != record.destination_count(); ++index)
        {
          const auto accepted = value(record.destination_at(index));
          queue_progress(data, accepted._queue, ErrorCode::IoError)._sequence = accepted._queueSequence;
        }
        record._header = original._header;
        record._payload = original._payload;
      }
      else if (record._publishingSet == PublishingQueueSetId::Invalid)
      {
        const auto destination = value(record.destination_at(0));
        auto& queue = queue_progress(data, destination._queue, ErrorCode::IoError);
        require(destination._status == DestinationStatus::Accepted &&
                    destination._queueSequence == queue._sequence + 1,
                ErrorCode::IoError, "Committed Queue sequences are not contiguous");
        queueSequence = queue._sequence = destination._queueSequence;
      }
      else
      {
        rebuild_publishing_progress(data, record);
      }
      const IndexEntry entry{record._header._publication, reference, record._recordOrdinal, queueSequence};
      if (disk_limited_log(data._header))
      {
        require(data._segments->read_index(entry._ordinal) == disk_entry(entry),
                ErrorCode::IoError, "Disk index differs from its committed publication");
      }
      install_index(data, entry, incarnation, retryIndex);
      return record;
    }

    void refresh(LogData& data, const std::optional<ProducerScanBounds>& bounds = {})
    {
      try
      {
        const auto cut = acquired_end(data);
        require(!bounds || producer_header_bytes + cut - data._retainedBase <= bounds->_bytes,
                ErrorCode::CapacityExceeded,
                "Committed disk history exceeds the archive byte limit");
        while (data._end != cut)
        {
          require(!bounds || indexed_count(data) - data._retiredRecords < bounds->_records,
                  ErrorCode::CapacityExceeded,
                  "Committed disk history exceeds the archive record limit");
          (void)index_next(data, cut);
        }
      }
      catch (...)
      {
        // Never salvage a malformed accepted prefix by truncating its tail.
        data._failed = true;
        throw;
      }
    }

    void recover_retained_base(LogData& data)
    {
      const auto first = value(mapped::AtomicReadWord::bind(data._bytes, retained_ordinal_offset)).load_acquire();
      require(first != 0 && first <= data._header._publicationCapacity,
              ErrorCode::IoError, "Invalid producer retained ordinal");
      if (first == 1)
      {
        return;
      }

      // Reclaim keeps the index file and payload extent that contain the
      // first retained record. Its index row is enough to restart the scan.
      const auto row = data._segments->read_index(first);
      const auto tail = acquired_end(data);
      require(row._offset >= producer_header_bytes + producer_segment_header_bytes &&
                  row._offset % publication_alignment == 0 && row._end > row._offset && row._end <= tail &&
                  row._queueSequence == first && row._incarnation != 0 && row._sequence != 0,
              ErrorCode::IoError, "Retained ordinal does not name a committed producer record");
      const auto base = segment_at(data._header, row._offset)._begin;
      require(base > producer_header_bytes && row._offset == base + producer_segment_header_bytes,
              ErrorCode::IoError, "Retained producer record is not at an extent boundary");
      data._retiredRecords = static_cast<std::size_t>(first - 1);
      data._retainedBase = base;
      data._end = base;
      data._lastDiskRecord._ordinal = first - 1;
      data._queues.front()._sequence = first - 1;
      data._firstRetained = {{data._header._session, data._header._producer, row._incarnation}, row._sequence};
    }

    std::optional<PublicationRecordView> refresh_one(LogData& data, std::optional<std::uint64_t> acquiredCut = {})
    {
      try
      {
        // A Source has already acquired and checked its immutable boundary.
        // Reuse it across routing slices instead of widening it with a later
        // live tail. Polling without a supplied cut acquires a new tail here.
        const auto cut = acquiredCut ? *acquiredCut : acquired_end(data);
        require(cut >= data._end, ErrorCode::IoError, "Live cut precedes the validated producer prefix");
        if (data._end == cut)
        {
          return std::nullopt;
        }
        return index_next(data, cut);
      }
      catch (...)
      {
        data._failed = true;
        throw;
      }
    }

    LogData open_data(const std::filesystem::path& path, const ProducerLogOptions& options, bool writable,
                      const std::optional<ProducerScanBounds>& bounds = {})
    {
      LogData data;
      data._header = options._header;
      data._queues = checked_queues(options);
      check_publishing_bindings(data, options);
      check_payload_bindings(options);
      data._payloadBindings = options._payloadBindings;
      const auto profile = value(mapped::qualify_native_profile());
      value(live_profile_compatibility(data._header, profile._liveAbiProfile));
      data._file = value(mapped::NativeFile::open_existing(path,
          writable ? mapped::FileAccess::ReadWrite : mapped::FileAccess::ReadOnly, data._header._fileBytes));
      const auto controlBytes = control_file_bytes(data._header);
      require(value(data._file.size()) == controlBytes, ErrorCode::ConfigurationMismatch,
              "Producer file size differs from its control file reservation");
      ProducerLogHeaderBytes bytes{};
      value(data._file.read_exact(0, bytes));
      require(value(decode_producer_header(bytes)) == data._header, ErrorCode::ConfigurationMismatch,
              "Producer header differs from the checked catalog context");
      data._identity = value(data._file.identity());
      data._mapping = writable ? value(data._file.map_read_write(0, controlBytes))
                               : value(data._file.map_read_only(0, controlBytes));
      data._bytes = value(data._mapping.bytes());
      data._tail.emplace(value(mapped::AtomicReadWord::bind(data._bytes, committed_tail_offset)));
      if (data._header._segmentBytes != 0)
      {
        data._segments = std::make_unique<ProducerLogSegments>(path, data._header, data._identity, writable);
      }
      if (supports_retention(data._header, data._queues.size()))
      {
        recover_retained_base(data);
      }
      if (!disk_limited_log(data._header))
      {
        data._records.reserve(static_cast<std::size_t>(data._header._publicationCapacity));
      }
      if (supports_retry(data))
      {
        const auto capacity = static_cast<std::size_t>(data._header._publicationCapacity);
        data._initialRecords.reserve(capacity);
        data._retryLinks.reserve(capacity);
        for (const auto& binding : data._publishingSets)
        {
          if (binding._acceptance == AcceptancePolicy::Partial && binding._destinations.size() > data._retryRows.size())
          {
            data._retryRows.resize(binding._destinations.size());
          }
        }
      }
      refresh(data, bounds);
      return data;
    }

    std::array<std::byte, producer_immutable_bytes> owner_header(const ProducerLogHeader& header,
                                                               mapped::FileIdentity dataIdentity)
    {
      std::array<std::byte, producer_immutable_bytes> bytes{};
      for (std::size_t index = 0; index != owner_magic.size(); ++index)
      {
        bytes[index] = static_cast<std::byte>(static_cast<unsigned char>(owner_magic[index]));
      }
      write_unsigned_le<std::uint16_t>(bytes, 8, log_format_major);
      write_unsigned_le<std::uint16_t>(bytes, 10, log_format_minor);
      write_unsigned_le<std::uint32_t>(bytes, 12, owner_file_bytes);
      write_unsigned_le<std::uint64_t>(bytes, 16, header._session._high);
      write_unsigned_le<std::uint64_t>(bytes, 24, header._session._low);
      write_unsigned_le<std::uint16_t>(bytes, 32, static_cast<std::uint16_t>(header._producer));
      write_unsigned_le<std::uint32_t>(bytes, 40, header._liveAbiProfile);
      write_unsigned_le<std::uint16_t>(bytes, 44, log_synchronization_version);
      write_unsigned_le<std::uint16_t>(bytes, 46, 8);
      write_unsigned_le<std::uint64_t>(bytes, 48, dataIdentity._device);
      write_unsigned_le<std::uint64_t>(bytes, 56, dataIdentity._inode);
      return bytes;
    }

    void check_paths(const ProducerLogPaths& paths)
    {
      require(!paths._log.empty() && !paths._owner.empty() && paths._log != paths._owner,
              ErrorCode::InvalidArgument, "Producer storage paths must be distinct and nonempty");
    }

    OwnedPublicationRecord copy_view(const PublicationRecordView& view, const ProducerLogHeader& header,
                                     std::uint64_t limit)
    {
      require(view._payload.size() <= limit, ErrorCode::CapacityExceeded, "Owning replay exceeds its payload budget");
      OwnedPublicationRecord result;
      result._header = view._header;
      result._reference = view._reference;
      result._recordOrdinal = view._recordOrdinal;
      result._catalogRevision = header._catalogRevision;
      result._schemaReference = view._schemaReference;
      result._topologyRevision = view._topologyRevision;
      result._publishingSet = view._publishingSet;
      result._acceptance = view._acceptance;
      result._destinations.reserve(view.destination_count());
      for (std::size_t index = 0; index != view.destination_count(); ++index)
      {
        result._destinations.push_back(value(view.destination_at(index)));
      }
      result._payload.assign(view._payload.begin(), view._payload.end());
      return result;
    }

    template <typename Request>
    bool same_message(const PublicationRecordView& record, const Request& request)
    {
      const auto& message = request._message;
      return record._header._schema == message._header._schema && record._header._format == message._header._format &&
             record._header._flags == message._header._flags && record._payload.size() == message._payload.size() &&
             record._schemaReference == request._schemaReference && record._topologyRevision == request._topologyRevision &&
             std::equal(record._payload.begin(), record._payload.end(), message._payload.begin());
    }

    template <typename Request>
    PublicationRecordInput record_input(const Request& request, std::uint64_t ordinal,
                                        std::span<const DestinationRecord> destinations)
    {
      PublicationRecordInput input;
      input._header._schema = request._message._header._schema;
      input._header._format = request._message._header._format;
      input._header._flags = request._message._header._flags;
      input._header._payloadBytes = request._message._payload.size();
      input._header._publication = request._publication;
      input._header._publishedAt = request._publishedAt;
      input._recordOrdinal = ordinal;
      input._schemaReference = request._schemaReference;
      input._topologyRevision = request._topologyRevision;
      input._destinations = destinations;
      input._payload = request._message._payload;
      return input;
    }
  } // namespace

  OperationResult SendWaitControl::check() const
  {
    using Clock = std::chrono::steady_clock;
    if (_stop.stop_requested())
    {
      return Error{ErrorCode::Cancelled, "The send wait was cancelled", "writer.wait"};
    }
    if (_deadline != Clock::time_point::max() && Clock::now() >= _deadline)
    {
      return Error{ErrorCode::SendTimeout, "The send wait reached its deadline", "writer.wait"};
    }
    return std::monostate{};
  }

  struct ProducerLog::State
  {
    // Lifetime claim is destroyed last, after both writable mappings close.
    mapped::NativeClaim _claim;
    std::filesystem::path _retentionPath;
    mapped::NativeFile _ownerFile;
    mapped::MappedRegion _ownerMapping;
    LogData _data;
    std::span<std::byte> _bytes;
    std::optional<mapped::AtomicWord> _tail;
    std::vector<DestinationRecord> _publishingRows;
    std::vector<QueueProgress*> _publishingProgress;
    TaskClaim _actor;
    std::thread::id _thread{std::this_thread::get_id()};
    bool _threadBound{true};
    std::uint64_t _issued{};
    ProducerLogObserver* _observer{};
    bool _inAppend{};

    void check() const
    {
      value(_claim.check_owner());
      require(!_threadBound || _thread == std::this_thread::get_id(), ErrorCode::WrongOwner, "Producer log belongs to another thread");
      require(!_inAppend, ErrorCode::InvalidState, "Producer log operation cannot reenter append");
      require(!_data._failed, ErrorCode::IoError, "Producer log requires reopening after validation failure");
    }

    std::uint64_t committed_end()
    {
      const auto end = acquired_end(_data);
      require(end == _data._end, ErrorCode::IoError, "Producer tail changed outside its owner");
      return end;
    }

    template <bool Waiting = false>
    void check_new_publication(PublicationId publication) const
    {
      const auto* last = last_original(_data);
      const auto issued = publication._producer == _actor && publication._sequence != 0 && publication._sequence <= _issued;
      if constexpr (Waiting)
      {
        require(issued, ErrorCode::InvalidArgument, "Publication was not issued by this claim");
        require(!last || publication_key(last->_publication) < publication_key(publication),
                ErrorCode::PublicationSuperseded, "A later original publication committed on this Task");
      }
      else
      {
        require(issued && (!last || publication_key(last->_publication) < publication_key(publication)),
                ErrorCode::InvalidArgument, "Publication was not issued by this claim or is retired");
      }
    }

    template <bool Waiting = false, typename Install>
    ProducerAppendResult commit_record(const PublicationRecordInput& input, std::uint64_t directSequence,
                                       bool& committed, Install install, std::optional<std::size_t> retryOriginal = {},
                                       const SendWaitControl* wait = nullptr, ProducerLogObserver* operationObserver = nullptr)
    {
      struct AppendScope
      {
        explicit AppendScope(bool& busy) : _busy(busy)
        {
          _busy = true;
        }
        ~AppendScope()
        {
          _busy = false;
        }
        bool& _busy;
      } scope(_inAppend);
      auto* const observer = Waiting && operationObserver ? operationObserver : _observer;
      auto offset = _data._end;
      std::span<std::byte> output;
      if (_data._segments)
      {
        const auto layout = value(plan_publication_record(input, _data._header, offset));
        const auto placement = place_segment_record(_data, layout._bytes);
        offset = placement._offset;
        output = _data._segments->write(offset, placement._bytes, observer);
        if (placement._paddingEnd != 0)
        {
          // The old tail still hides the padding marker and the new record.
          // They become observable together through the one tail store.
          const auto padding = _data._segments->write(_data._end, segment_prefix_bytes);
          write_unsigned_le<std::uint64_t>(padding, 0, segment_padding_magic);
          write_unsigned_le<std::uint64_t>(padding, 8, placement._paddingEnd);
        }
      }
      else
      {
        if (observer)
        {
          value(plan_publication_record(input, _data._header, offset));
        }
        output = _bytes.subspan(static_cast<std::size_t>(offset));
      }
      if (observer)
      {
        // Only the qualification path writes this provisional prefix. It
        // has passed validation and is still outside the committed boundary.
        write_unsigned_le<std::uint64_t>(output, 0, 1);
        value(observer->checkpoint(ProducerLogCheckpoint::PartialMaterialization));
      }
      const auto reference = value(encode_publication_record(input, _data._header, offset, output));
      const IndexEntry entry{input._header._publication, reference, input._recordOrdinal, directSequence};
      if (disk_limited_log(_data._header))
      {
        // The tail publishes the record and its deterministic, ordinal-keyed
        // index row together. A replacement ignores any prepared suffix.
        _data._segments->write_index(entry._ordinal, disk_entry(entry));
      }
      if (observer)
      {
        value(observer->checkpoint(ProducerLogCheckpoint::BeforeCommit));
      }
      if constexpr (Waiting)
      {
        // Provisional bytes are outside the released tail until this check
        // passes. A stopped or expired call leaves every accepted index intact.
        value(wait->check());
      }
      _tail->store_release(reference._end);
      committed = true;
      // Capacity was reserved at open. All postcommit installation is
      // nonthrowing; a replacement can rebuild it from the committed prefix.
      install_index(_data, entry, _actor._incarnation, retryOriginal);
      install();
      if (observer)
      {
        value(observer->checkpoint(ProducerLogCheckpoint::AfterCommit));
      }
      return {reference, input._recordOrdinal, directSequence, false};
    }
  };

  struct ProducerLogReader::State
  {
    // Destroy mappings before dropping the cross-process retention guard.
    mapped::NativeClaim _retentionGuard;
    LogData _data;
    std::optional<ProducerScanBounds> _bounds;
    mapped::ProcessToken _process;
    std::thread::id _thread{std::this_thread::get_id()};
    bool _threadBound{true};

    void check() const
    {
      require(mapped::owns_process(_process) && (!_threadBound || _thread == std::this_thread::get_id()),
              ErrorCode::WrongOwner, "Producer log reader belongs to another process or thread");
      require(!_data._failed, ErrorCode::IoError, "Producer log reader requires reopening after validation failure");
    }
  };

  ProducerLog::ProducerLog() noexcept = default;
  ProducerLog::~ProducerLog() = default;
  ProducerLog::ProducerLog(ProducerLog&&) noexcept = default;
  ProducerLog& ProducerLog::operator=(ProducerLog&&) noexcept = default;
  ProducerLog::ProducerLog(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  OperationResult ProducerLog::create(const ProducerLogPaths& paths, const ProducerLogOptions& options)
  {
    return protect<std::monostate>([&]
    {
      check_paths(paths);
      LogData context;
      context._queues = checked_queues(options);
      check_publishing_bindings(context, options);
      check_payload_bindings(options);
      const auto profile = value(mapped::qualify_native_profile());
      value(live_profile_compatibility(options._header, profile._liveAbiProfile));
      auto file = value(mapped::NativeFile::create_exclusive(paths._log, options._header._fileBytes));
      const auto controlBytes = control_file_bytes(options._header);
      value(file.reserve(controlBytes));
      auto owner = value(mapped::NativeFile::create_exclusive(paths._owner, owner_file_bytes));
      value(owner.reserve(owner_file_bytes));
      auto dataMapping = value(file.map_read_write(0, controlBytes));
      auto ownerMapping = value(owner.map_read_write(0, owner_file_bytes));
      auto dataBytes = value(dataMapping.writable_bytes());
      auto ownerBytes = value(ownerMapping.writable_bytes());
      std::fill_n(dataBytes.begin(), producer_header_bytes, std::byte{});
      std::fill(ownerBytes.begin(), ownerBytes.end(), std::byte{});
      const auto header = value(encode_producer_header(options._header));
      std::copy(header.begin(), header.end(), dataBytes.begin());
      const auto ownerHeader = owner_header(options._header, value(file.identity()));
      std::copy(ownerHeader.begin(), ownerHeader.end(), ownerBytes.begin());
      value(mapped::AtomicWord::bind(ownerBytes, owner_incarnation_offset)).publish_control(0);
      value(mapped::AtomicWord::bind(dataBytes, committed_tail_offset)).publish_control(producer_header_bytes);
      if (supports_retention(options._header, options._queues.size()))
      {
        value(mapped::AtomicWord::bind(dataBytes, retained_ordinal_offset)).publish_control(1);
        value(mapped::AtomicWord::bind(dataBytes, removed_payload_offset)).publish_control(0);
        value(mapped::AtomicWord::bind(dataBytes, removed_index_offset)).publish_control(0);
        (void)value(mapped::NativeClaim::create_exclusive(retention_gate(paths._log)));
      }
      return std::monostate{};
    });
  }

  Result<ProducerLog> ProducerLog::open_writer(const ProducerLogPaths& paths, const ProducerLogOptions& options,
                                              ProducerLogObserver* observer, std::optional<TaskClaim> actor)
  {
    return protect<ProducerLog>([&]
    {
      check_paths(paths);
      checked_queues(options);
      auto state = std::make_unique<State>();
      state->_claim = value(mapped::NativeClaim::acquire_existing(paths._log));
      if (observer)
      {
        value(observer->checkpoint(ProducerLogCheckpoint::RecoveryBeforeScan));
      }
      state->_data = open_data(paths._log, options, true);
      if (supports_retention(options._header, options._queues.size()))
      {
        state->_retentionPath = retention_gate(paths._log);
        (void)removed_extents(state->_data);
      }
      std::size_t largestSet{};
      for (const auto& binding : state->_data._publishingSets)
      {
        largestSet = std::max(largestSet, binding._destinations.size());
      }
      state->_publishingRows.reserve(largestSet);
      state->_publishingProgress.reserve(largestSet);
      state->_ownerFile = value(mapped::NativeFile::open_existing(paths._owner, mapped::FileAccess::ReadWrite, owner_file_bytes));
      require(value(state->_ownerFile.size()) == owner_file_bytes &&
                  value(state->_ownerFile.identity()) != state->_data._identity,
              ErrorCode::IoError, "Invalid producer owner file reservation or alias");
      std::array<std::byte, producer_immutable_bytes> actual{};
      value(state->_ownerFile.read_exact(0, actual));
      require(actual == owner_header(options._header, state->_data._identity),
              ErrorCode::ConfigurationMismatch, "Producer owner header or log identity mismatch");
      state->_ownerMapping = value(state->_ownerFile.map_read_write(0, owner_file_bytes));
      auto ownerBytes = value(state->_ownerMapping.writable_bytes());
      auto incarnation = value(mapped::AtomicWord::bind(ownerBytes, owner_incarnation_offset));
      const auto previous = incarnation.load_acquire();
      require(state->_data._lastIncarnation <= previous,
              ErrorCode::IoError, "Committed publication claim exceeds persisted ownership");
      require(actor || previous != std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded, "Producer incarnation is exhausted");
      if (actor)
      {
        require(actor->_session == options._header._session && actor->_task == options._header._producer &&
                    actor->_incarnation != 0 && actor->_incarnation >= previous,
                ErrorCode::WrongOwner, "Authoritative Task claim differs from this producer or precedes its incarnation");
      }
      state->_bytes = value(state->_data._mapping.writable_bytes());
      state->_tail.emplace(value(mapped::AtomicWord::bind(state->_bytes, committed_tail_offset)));
      state->_actor = actor ? *actor : TaskClaim{options._header._session, options._header._producer, previous + 1};
      state->_threadBound = !actor.has_value();
      if (const auto* last = last_original(state->_data); last && last->_publication._producer == state->_actor)
      {
        state->_issued = last->_publication._sequence;
      }
      state->_observer = observer;
      // One authoritative word needs no multiword owner journal. Publish before
      // exposing IDs or performing any operation of this new incarnation.
      incarnation.publish_control(state->_actor._incarnation);
      return ProducerLog(std::move(state));
    });
  }

  Result<TaskClaim> ProducerLog::claim() const
  {
    return protect<TaskClaim>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      return _state->_actor;
    });
  }

  Result<PublicationId> ProducerLog::next_publication_id()
  {
    return protect<PublicationId>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      require(_state->_issued != std::numeric_limits<std::uint64_t>::max(), ErrorCode::CapacityExceeded,
              "Producer publication sequence is exhausted");
      return PublicationId{_state->_actor, ++_state->_issued};
    });
  }

  OperationResult ProducerLog::check_new_publication(PublicationId publication) const
  {
    return protect<std::monostate>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      _state->check_new_publication(publication);
      return std::monostate{};
    });
  }

  OperationResult ProducerLog::check_waiting_publication(PublicationId publication) const
  {
    return protect<std::monostate>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      _state->check_new_publication<true>(publication);
      return std::monostate{};
    });
  }

  OperationResult ProducerLog::check_direct_capacity(const ProducerAppendRequest& request) const
  {
    return protect<std::monostate>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      auto& data = _state->_data;
      const auto& queue = queue_progress(data, request._queue, ErrorCode::InvalidArgument);
      require(indexed_count(data) < data._header._publicationCapacity, ErrorCode::LogFull, "Producer record capacity is exhausted");
      const std::array destinations{DestinationRecord{request._queue, DestinationStatus::Accepted,
          ErrorCode::None, queue._sequence + 1, request._publishedAt}};
      const auto input = record_input(request, indexed_count(data) + 1, destinations);
      const auto layout = value(plan_publication_record(input, data._header, data._end));
      if (data._segments)
      {
        (void)place_segment_record(data, layout._bytes);
      }
      return std::monostate{};
    });
  }

  Result<ProducerAppendResult> ProducerLog::append(const ProducerAppendRequest& request)
  {
    return append_direct<false>(request, nullptr, nullptr);
  }

  Result<ProducerAppendResult> ProducerLog::append_wait(const ProducerAppendRequest& request, const SendWaitControl& wait,
      ProducerLogObserver* observer)
  {
    return append_direct<true>(request, &wait, observer);
  }

  template <bool Waiting>
  Result<ProducerAppendResult> ProducerLog::append_direct(const ProducerAppendRequest& request, const SendWaitControl* wait,
      ProducerLogObserver* observer)
  {
    return append_operation([&](bool& committed) -> ProducerAppendResult
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      auto& data = _state->_data;
      check_publication_identity(data, request._publication);
      require(request._message._header._payloadBytes == request._message._payload.size(),
              ErrorCode::InvalidArgument, "Prepared message payload size is inconsistent");
      if (const auto existing = find_publication(data, request._publication))
      {
        const auto accepted = decode_reference(data, existing->_reference);
        check_bound_payload(data, accepted);
        require(accepted._publishingSet == PublishingQueueSetId::Invalid &&
                    value(accepted.destination_at(0))._queue == request._queue && same_message(accepted, request), ErrorCode::Conflict,
                "Publication ID was accepted with different request content");
        return ProducerAppendResult{existing->_reference, existing->_ordinal, existing->_queueSequence, true};
      }
      auto& queue = queue_progress(data, request._queue, ErrorCode::InvalidArgument);
      _state->check_new_publication<Waiting>(request._publication);
      require(indexed_count(data) < data._header._publicationCapacity, ErrorCode::LogFull, "Producer record capacity is exhausted");
      const std::array destinations{DestinationRecord{request._queue, DestinationStatus::Accepted,
          ErrorCode::None, queue._sequence + 1, request._publishedAt}};
      const auto input = record_input(request, indexed_count(data) + 1, destinations);
      return _state->commit_record<Waiting>(input, destinations[0]._queueSequence, committed, [&]() noexcept
      {
        queue._sequence = destinations[0]._queueSequence;
      }, {}, wait, observer);
    });
  }

  Result<ProducerAppendResult> ProducerLog::append(const ProducerPublishingAppendRequest& request)
  {
    return append_operation([&](bool& committed) -> ProducerAppendResult
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      auto& data = _state->_data;
      check_publication_identity(data, request._publication);
      require(request._message._header._payloadBytes == request._message._payload.size(),
              ErrorCode::InvalidArgument, "Prepared message payload size is inconsistent");
      require(!data._publishingSets.empty(), ErrorCode::UnsupportedPolicy, "Producer log has no private Publishing profile");
      if (const auto existing = find_publication(data, request._publication))
      {
        const auto accepted = decode_reference(data, existing->_reference);
        check_bound_payload(data, accepted);
        require(accepted._publishingSet != PublishingQueueSetId::Invalid && accepted._publishingSet == request._publishingSet &&
                    matches_destinations(accepted, request._destinations) && same_message(accepted, request),
                ErrorCode::Conflict, "Publication ID was accepted with different request content");
        return {existing->_reference, existing->_ordinal, 0, true};
      }
      const auto& binding = publishing_binding(data, request._publishingSet, ErrorCode::InvalidArgument);
      require(request._topologyRevision == binding._topologyRevision &&
                  std::ranges::equal(request._destinations, binding._destinations),
              ErrorCode::InvalidArgument, "Prepared Publishing snapshot differs from its binding");
      const auto sequences = request._eligibleSequences;
      require(sequences.empty() || sequences.size() == binding._destinations.size(),
              ErrorCode::InvalidArgument, "Prepared Publishing eligibility differs from the destination count");
      _state->check_new_publication(request._publication);
      require(indexed_count(data) < data._header._publicationCapacity,
              ErrorCode::LogFull, "Producer record capacity is exhausted");
      auto& rows = _state->_publishingRows;
      auto& progress = _state->_publishingProgress;
      rows.clear();
      progress.clear();
      for (std::size_t index = 0; index != binding._destinations.size(); ++index)
      {
        const auto destination = binding._destinations[index];
        if (!sequences.empty() && sequences[index] == 0)
        {
          require(binding._acceptance == AcceptancePolicy::Partial, ErrorCode::InvalidArgument,
                  "An all-destination append requires every Queue to be eligible");
          rows.push_back(DestinationRecord{destination, DestinationStatus::Rejected, ErrorCode::QueueFull, 0, {}});
          continue;
        }
        auto& queue = queue_progress(data, destination, ErrorCode::InvalidArgument);
        require(sequences.empty() || sequences[index] == queue._sequence + 1, ErrorCode::InvalidArgument,
                "Prepared Publishing Queue sequence differs from the next sequence");
        rows.push_back(DestinationRecord{destination, DestinationStatus::Accepted, ErrorCode::None,
                                         queue._sequence + 1, request._publishedAt});
        progress.push_back(&queue);
      }
      require(!progress.empty(), ErrorCode::InvalidArgument, "A Publishing append requires at least one eligible Queue");
      auto input = record_input(request, indexed_count(data) + 1, rows);
      input._publishingSet = binding._id;
      input._acceptance = binding._acceptance;
      return _state->commit_record(input, 0, committed, [&]() noexcept
      {
        for (auto* queue : progress)
        {
          ++queue->_sequence;
        }
      });
    });
  }

  Result<ProducerAppendResult> ProducerLog::append_retry(const PublicationRecordView& target,
      std::span<const std::uint64_t> sequences, UtcTimestamp enqueuedAt)
  {
    return append_operation([&](bool& committed) -> ProducerAppendResult
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      auto& data = _state->_data;
      require(supports_retry(data), ErrorCode::UnsupportedPolicy, "Producer does not support retry records");
      const auto original = indexed_view(data, target._reference);
      require(original._originalOffset == 0 && original._acceptance == AcceptancePolicy::Partial &&
                  original.destination_count() == sequences.size(),
              ErrorCode::InvalidArgument, "Retry does not match the original Partial snapshot");
      check_bound_payload(data, original);
      require(indexed_count(data) < data._header._publicationCapacity,
              ErrorCode::LogFull, "Producer record capacity is exhausted");
      auto prior = std::span{data._retryRows}.first(sequences.size());
      cumulative_rows(data, original, prior);
      auto& rows = _state->_publishingRows;
      auto& progress = _state->_publishingProgress;
      rows.clear();
      progress.clear();
      for (std::size_t index = 0; index != sequences.size(); ++index)
      {
        if (sequences[index] == 0)
        {
          continue;
        }
        auto& queue = queue_progress(data, prior[index]._queue, ErrorCode::InvalidArgument);
        require(prior[index]._status == DestinationStatus::Rejected && sequences[index] == queue._sequence + 1,
                ErrorCode::InvalidArgument, "Retry route was already accepted or its sequence is invalid");
        rows.push_back({queue._queue, DestinationStatus::Accepted, ErrorCode::None, sequences[index], enqueuedAt});
        progress.push_back(&queue);
      }
      require(!rows.empty(), ErrorCode::InvalidArgument, "A retry record requires a newly accepted route");
      PublicationRecordInput input;
      input._header = original._header;
      input._header._payloadBytes = 0;
      input._recordOrdinal = indexed_count(data) + 1;
      input._schemaReference = original._schemaReference;
      input._topologyRevision = original._topologyRevision;
      input._publishingSet = original._publishingSet;
      input._acceptance = original._acceptance;
      input._destinations = rows;
      input._originalOffset = original._reference._offset;
      input._retryIncarnation = _state->_actor._incarnation;
      return _state->commit_record(input, 0, committed, [&]() noexcept
      {
        for (auto* queue : progress)
        {
          ++queue->_sequence;
        }
      }, static_cast<std::size_t>(original._recordOrdinal - 1));
    });
  }

  Result<PublicationStatus> ProducerLog::publication_outcomes(const PublicationRecordView& original,
      std::span<DestinationOutcome> outcomes) const
  {
    return protect<PublicationStatus>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      const auto count = original.destination_count();
      require(original._originalOffset == 0 && outcomes.size() >= count,
              ErrorCode::OutputBufferTooSmall, "Publication outcomes require space for the complete original snapshot");
      auto& data = _state->_data;
      std::span<DestinationRecord> resolved;
      if (original._acceptance == AcceptancePolicy::Partial && supports_retry(data))
      {
        resolved = std::span{data._retryRows}.first(count);
        cumulative_rows(data, original, resolved);
      }
      bool allAccepted = true;
      for (std::size_t index = 0; index != count; ++index)
      {
        const auto destination = resolved.empty() ? value(original.destination_at(index)) : resolved[index];
        const auto accepted = destination._status == DestinationStatus::Accepted;
        allAccepted &= accepted;
        outcomes[index] = {destination._queue, destination._status, destination._reason,
                            accepted ? std::optional{destination._queueSequence} : std::nullopt};
      }
      return allAccepted ? PublicationStatus::Accepted : PublicationStatus::Partial;
    });
  }

  Result<std::optional<LogReference>> ProducerLog::lookup(PublicationId publication) const
  {
    return protect<std::optional<LogReference>>([&]() -> std::optional<LogReference>
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      check_publication_identity(_state->_data, publication);
      require(publication._producer._incarnation <= _state->_actor._incarnation &&
                  (publication._producer._incarnation != _state->_actor._incarnation || publication._sequence <= _state->_issued),
              ErrorCode::InvalidArgument, "Publication identity has not been issued by this producer");
      const auto found = find_publication(_state->_data, publication);
      return found ? std::optional{found->_reference} : std::nullopt;
    });
  }

  Result<PublicationRecordView> ProducerLog::view(const LogReference& reference) const
  {
    return protect<PublicationRecordView>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      auto record = indexed_view(_state->_data, reference);
      check_bound_payload(_state->_data, record);
      return record;
    });
  }

  Result<std::uint64_t> ProducerLog::committed_end() const
  {
    return protect<std::uint64_t>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      return _state->committed_end();
    });
  }

  Result<std::size_t> ProducerLog::record_count() const
  {
    return protect<std::size_t>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      return indexed_count(_state->_data) - _state->_data._retiredRecords;
    });
  }

  Result<ProducerCapacity> ProducerLog::capacity() const
  {
    return protect<ProducerCapacity>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      const auto& data = _state->_data;
      require(!data._queues.empty(), ErrorCode::NotActive, "Task has no outgoing recorded Queue");
      return capacity_snapshot(data, _state->committed_end(), true);
    });
  }

  Result<RecordedRetainedRange> ProducerLog::retained_range() const
  {
    return protect<RecordedRetainedRange>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      require(!_state->_retentionPath.empty(), ErrorCode::UnsupportedPolicy,
              "Retention requires a disk-limited producer with one direct Queue");
      return retained_snapshot(_state->_data);
    });
  }

  Result<RecordedReclamation> ProducerLog::reclaim_recorded_prefix(std::uint64_t through, std::uint64_t returnedCredit)
  {
    return protect<RecordedReclamation>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      auto& state = *_state;
      state.check();
      require(!state._retentionPath.empty(), ErrorCode::UnsupportedPolicy,
              "Retention requires a disk-limited producer with one direct Queue");
      auto& data = state._data;
      const auto last = indexed_count(data);
      require(returnedCredit <= last && through <= returnedCredit, ErrorCode::InvalidArgument,
              "Reclamation cutoff exceeds returned Queue credit");

      // Sources and captured archives keep shared claims for their full
      // lifetime. Acquire nonblocking before publishing any new floor.
      const auto guard = value(mapped::NativeClaim::acquire_existing(state._retentionPath));
      const auto [payloadRemoved, indexRemoved] = removed_extents(data);
      auto& segments = *data._segments;
      if (last != 0 && through > data._retiredRecords)
      {
        // Keep the extent containing the first ineligible record, or the
        // newest record when the caller has received the entire Queue.
        auto first = data._retiredRecords;
        auto pivot = static_cast<std::size_t>(std::min<std::uint64_t>(through, last - 1));
        const auto keptSegment = segments.payload_segment(indexed_entry(data, pivot)._reference._offset);
        while (first != pivot)
        {
          const auto middle = first + (pivot - first) / 2;
          if (segments.payload_segment(indexed_entry(data, middle)._reference._offset) < keptSegment)
          {
            first = middle + 1;
          }
          else
          {
            pivot = middle;
          }
        }
        if (first > data._retiredRecords)
        {
          const auto next = indexed_entry(data, first);
          const auto base = segment_at(data._header, next._reference._offset)._begin;
          require(next._ordinal == first + 1 && next._queueSequence == next._ordinal &&
                      next._reference._offset == base + producer_segment_header_bytes,
                  ErrorCode::IoError, "Reclamation cutoff does not name the start of a payload extent");
          auto floor = value(mapped::AtomicWord::bind(state._bytes, retained_ordinal_offset));
          if (state._observer)
          {
            value(state._observer->checkpoint(ProducerLogCheckpoint::RetentionBeforePublish));
          }
          floor.publish_control(next._ordinal);
          data._retiredRecords = first;
          data._retainedBase = base;
          data._firstRetained = next._publication;
          if (state._observer)
          {
            value(state._observer->checkpoint(ProducerLogCheckpoint::RetentionAfterPublish));
          }
        }
      }

      const auto [payloadLimit, indexLimit] = removable_extents(data);
      std::uint64_t reclaimed{};
      const auto remove = [&](std::uint64_t removed, std::uint64_t limit, std::size_t offset, auto unlink)
      {
        auto cursor = value(mapped::AtomicWord::bind(state._bytes, offset));
        for (; removed < limit; ++removed)
        {
          const auto bytes = (segments.*unlink)(removed);
          if (state._observer && bytes != 0)
          {
            value(state._observer->checkpoint(ProducerLogCheckpoint::RetentionAfterUnlink));
          }
          cursor.publish_control(removed + 1);
          const auto total = checked_add(reclaimed, bytes);
          require(total.has_value(), ErrorCode::CapacityExceeded, "Reclaimed bytes exceed the reporting range");
          reclaimed = *total;
        }
      };
      remove(payloadRemoved, payloadLimit, removed_payload_offset, &ProducerLogSegments::remove_payload);
      remove(indexRemoved, indexLimit, removed_index_offset, &ProducerLogSegments::remove_index);
      return RecordedReclamation{retained_snapshot(data), reclaimed};
    });
  }

  Result<std::uint64_t> ProducerLog::queue_sequence(QueueId queue) const
  {
    return protect<std::uint64_t>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log is empty or moved-from");
      _state->check();
      return queue_progress(_state->_data, queue, ErrorCode::InvalidArgument)._sequence;
    });
  }

  ProducerLogReader::ProducerLogReader() noexcept = default;
  ProducerLogReader::~ProducerLogReader() = default;
  ProducerLogReader::ProducerLogReader(ProducerLogReader&&) noexcept = default;
  ProducerLogReader& ProducerLogReader::operator=(ProducerLogReader&&) noexcept = default;
  ProducerLogReader::ProducerLogReader(std::unique_ptr<State> state) noexcept : _state(std::move(state))
  {
  }

  Result<ProducerLogReader> ProducerLogReader::open(const std::filesystem::path& logPath, const ProducerLogOptions& options,
                                                  bool threadBound, std::optional<ProducerScanBounds> bounds)
  {
    return protect<ProducerLogReader>([&]
    {
      // A bounded profile reserves its in-memory index at open, regardless
      // of how much data has been written. Apply caller limits first.
      require(!bounds || disk_limited_log(options._header) ||
                  (options._header._fileBytes <= bounds->_bytes && options._header._publicationCapacity <= bounds->_records),
              ErrorCode::CapacityExceeded, "Producer reservations exceed the read-only scan limits");
      auto state = std::make_unique<State>();
      state->_process = value(mapped::bind_process_token(logPath));
      state->_threadBound = threadBound;
      state->_bounds = bounds;
      if (supports_retention(options._header, options._queues.size()))
      {
        state->_retentionGuard = value(mapped::NativeClaim::open_shared(retention_gate(logPath)));
      }
      state->_data = open_data(logPath, options, false, bounds);
      return ProducerLogReader(std::move(state));
    });
  }

  Result<ProducerReplayCursor> ProducerLogReader::capture()
  {
    return protect<ProducerReplayCursor>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      refresh(_state->_data, _state->_bounds);
      ProducerReplayCursor cursor;
      cursor._session = _state->_data._header._session;
      cursor._producer = _state->_data._header._producer;
      cursor._device = _state->_data._identity._device;
      cursor._inode = _state->_data._identity._inode;
      cursor._end = _state->_data._end;
      cursor._start = _state->_data._retainedBase;
      cursor._base = _state->_data._retiredRecords;
      cursor._index = cursor._base;
      cursor._limit = indexed_count(_state->_data);
      return cursor;
    });
  }

  void ProducerLogReader::check_cursor(const ProducerReplayCursor& cursor) const
  {
    require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
    _state->check();
    const auto& data = _state->_data;
    require(cursor._session == data._header._session && cursor._producer == data._header._producer &&
                cursor._device == data._identity._device && cursor._inode == data._identity._inode &&
                cursor._start == data._retainedBase && cursor._base == data._retiredRecords &&
                cursor._base <= cursor._index && cursor._index <= cursor._limit && cursor._limit <= indexed_count(data) &&
                cursor._end == (cursor._limit == 0 ? producer_header_bytes : indexed_entry(data, cursor._limit - 1)._reference._end),
            ErrorCode::InvalidArgument, "Replay cursor does not describe this validated producer-log cut");
  }

  OperationResult ProducerLogReader::seek_ordinal(ProducerReplayCursor& cursor, std::uint64_t ordinal) const
  {
    return protect<std::monostate>([&]
    {
      check_cursor(cursor);
      require(ordinal != 0 && ordinal - 1 >= cursor._base && ordinal - 1 <= cursor._limit,
              ErrorCode::InvalidArgument, "Replay ordinal is outside this validated producer-log cut");
      cursor._index = static_cast<std::size_t>(ordinal - 1);
      return std::monostate{};
    });
  }

  Result<std::optional<PublicationRecordView>> ProducerLogReader::next(ProducerReplayCursor& cursor) const
  {
    return protect<std::optional<PublicationRecordView>>([&]() -> std::optional<PublicationRecordView>
    {
      check_cursor(cursor);
      const auto& data = _state->_data;
      if (cursor._index == cursor._limit)
      {
        return std::nullopt;
      }
      auto record = decode_resolved_reference(data, indexed_entry(data, cursor._index)._reference);
      check_bound_payload(data, record);
      ++cursor._index;
      return record;
    });
  }

  Result<PublicationRecordView> ProducerLogReader::original(const PublicationRecordView& retry) const
  {
    return protect<PublicationRecordView>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      const auto& data = _state->_data;
      const auto entry = find_offset(data, retry._reference._offset);
      require(entry && entry->_reference == retry._reference, ErrorCode::NotFound,
              "Retry is not an indexed committed record boundary");
      const auto record = decode_reference(data, retry._reference);
      require(record._originalOffset != 0, ErrorCode::InvalidArgument, "Publication record is not a retry");
      return retry_original(data, record);
    });
  }

  Result<std::optional<PublicationRecordView>> ProducerLogReader::poll_next(ProducerReplayCursor& cursor)
  {
    return protect<std::optional<PublicationRecordView>>([&]() -> std::optional<PublicationRecordView>
    {
      check_cursor(cursor);
      auto& data = _state->_data;
      const bool extend = cursor._index == cursor._limit;
      std::optional<PublicationRecordView> fresh;
      if (extend && cursor._limit == indexed_count(data))
      {
        // Recovery/capture deliberately validate a full prefix. Live delivery
        // instead does bounded work, independent of the pending suffix length.
        fresh = refresh_one(data);
      }
      if (extend && cursor._limit == indexed_count(data))
      {
        return std::nullopt;
      }
      auto record = fresh ? std::move(*fresh) : decode_resolved_reference(data, indexed_entry(data, cursor._index)._reference);
      if (extend)
      {
        ++cursor._limit;
        cursor._end = record._reference._end;
      }
      ++cursor._index;
      return record;
    });
  }

  template <bool Decode, bool Filter>
  Result<std::optional<std::conditional_t<Decode, PublicationRecordView, ProducerRoute>>> ProducerLogReader::poll_at(
      ProducerReplayCursor& cursor, std::uint64_t committedCut, QueueId requestedQueue, bool* skipped)
  {
    using Record = std::conditional_t<Decode, PublicationRecordView, ProducerRoute>;
    return protect<std::optional<Record>>([&]() -> std::optional<Record>
    {
      check_cursor(cursor);
      auto& data = _state->_data;
      require(committedCut >= producer_header_bytes && committedCut <= data._header._fileBytes &&
                  committedCut % 8 == 0 && committedCut <= data._acquiredEnd,
              ErrorCode::InvalidArgument, "Live Source cut is outside its acquired producer boundary");
      const bool extend = cursor._index == cursor._limit;
      if (extend && cursor._end >= committedCut)
      {
        require(cursor._end == committedCut, ErrorCode::InvalidArgument,
                "Live Source cut precedes this cursor's validated position");
        return std::nullopt;
      }
      std::optional<PublicationRecordView> fresh;
      if (extend && cursor._limit == indexed_count(data))
      {
        if constexpr (Decode)
        {
          fresh = refresh_one(data, committedCut);
        }
        else
        {
          (void)refresh_one(data, committedCut);
        }
      }
      require(cursor._index < indexed_count(data), ErrorCode::IoError,
              "Acquired Source cut has no next accepted record");
      const auto entry = indexed_entry(data, cursor._index);
      const auto& reference = entry._reference;
      require(reference._end <= committedCut, ErrorCode::IoError,
              "Acquired Source cut splits an accepted record");
      if constexpr (Filter)
      {
        if (!fresh && entry._queueSequence != 0)
        {
          ANGARIA_DIAGNOSTIC_COUNT(ProducerRouteProbes, 1);
          const auto word = record_bytes(data, reference._offset + publication_fixed_bytes, sizeof(std::uint16_t));
          if (QueueId{read_unsigned_le<std::uint16_t>(word, 0)} != requestedQueue)
          {
            if (extend)
            {
              ++cursor._limit;
              cursor._end = reference._end;
            }
            ++cursor._index;
            *skipped = true;
            return std::nullopt;
          }
        }
      }
      auto record = [&]() -> Record
      {
        if constexpr (Decode)
        {
          return fresh ? std::move(*fresh) : decode_resolved_reference(data, reference);
        }
        else
        {
          ANGARIA_DIAGNOSTIC_COUNT(ProducerRouteProbes, 1);
          // Indexing validated the complete record. Use only accepted immutable
          // route words from the held mapping without decoding payload again.
          if (entry._queueSequence == 0)
          {
            const auto [queue, sequence] = indexed_publication_route(
                record_bytes(data, reference._offset, reference._end - reference._offset), requestedQueue);
            return {reference, queue, sequence};
          }
          const auto route = record_bytes(data, reference._offset + publication_fixed_bytes, sizeof(std::uint16_t));
          const auto queue = QueueId{read_unsigned_le<std::uint16_t>(route, 0)};
          if (requestedQueue != QueueId::Invalid && requestedQueue != queue)
          {
            return {reference, QueueId::Invalid, 0};
          }
          return {reference, queue, entry._queueSequence};
        }
      }();
      if (extend)
      {
        ++cursor._limit;
        cursor._end = reference._end;
      }
      ++cursor._index;
      return record;
    });
  }

  Result<std::optional<PublicationRecordView>> ProducerLogReader::poll_next(ProducerReplayCursor& cursor,
                                                                            std::uint64_t committedCut)
  {
    return poll_at<true>(cursor, committedCut);
  }

  Result<std::optional<PublicationRecordView>> ProducerLogReader::poll_queue(ProducerReplayCursor& cursor,
      std::uint64_t committedCut, QueueId queue, bool& skipped)
  {
    skipped = false;
    return poll_at<true, true>(cursor, committedCut, queue, &skipped);
  }

  Result<std::optional<ProducerRoute>> ProducerLogReader::poll_route(ProducerReplayCursor& cursor,
                                                                    std::uint64_t committedCut)
  {
    return poll_at<false>(cursor, committedCut);
  }

  Result<std::optional<ProducerRoute>> ProducerLogReader::poll_route(ProducerReplayCursor& cursor,
                                                                    std::uint64_t committedCut, QueueId queue)
  {
    return poll_at<false>(cursor, committedCut, queue);
  }

  Result<PublicationRecordView> ProducerLogReader::view(const LogReference& reference) const
  {
    return protect<PublicationRecordView>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      // The immutable index admitted the record's shape. At handoff, recorded
      // receive and archive use their already selected schema to check it.
      return indexed_view(_state->_data, reference);
    });
  }

  Result<OwnedPublicationRecord> ProducerLogReader::copy_record(const LogReference& reference, std::uint64_t maxPayloadBytes) const
  {
    return protect<OwnedPublicationRecord>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      const auto record = indexed_view(_state->_data, reference);
      check_bound_payload(_state->_data, record);
      return copy_view(record, _state->_data._header, maxPayloadBytes);
    });
  }

  Result<std::uint64_t> ProducerLogReader::committed_end() const
  {
    return protect<std::uint64_t>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      return acquired_end(_state->_data);
    });
  }

  Result<mapped::FileIdentity> ProducerLogReader::file_identity() const
  {
    return protect<mapped::FileIdentity>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      return _state->_data._identity;
    });
  }

  Result<std::uint64_t> ProducerLogReader::queue_sequence(QueueId queue) const
  {
    return protect<std::uint64_t>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      return queue_progress(_state->_data, queue, ErrorCode::InvalidArgument)._sequence;
    });
  }

  Result<RecordedProducerStatus> ProducerLogReader::resource_status() const
  {
    return protect<RecordedProducerStatus>([&]
    {
      require(bool(_state), ErrorCode::InvalidState, "Producer log reader is empty or moved-from");
      _state->check();
      const auto& data = _state->_data;
      RecordedProducerStatus status;
      status._capacity = capacity_snapshot(data, data._end, false);
      if (const auto* last = last_original(data))
      {
        status._firstPublication = data._retiredRecords != 0
            ? data._firstRetained : indexed_entry(data, 0)._publication;
        status._lastPublication = last->_publication;
      }
      status._queues.reserve(data._queues.size());
      for (const auto& queue : data._queues)
      {
        // Reclamation is only admitted on a disk-limited direct Queue,
        // where the physical ordinal equals the accepted Queue sequence.
        const auto first = queue._sequence == 0 ? 0 : data._retiredRecords + 1;
        status._queues.push_back({queue._queue, first, queue._sequence, data._retiredRecords != 0});
      }
      return status;
    });
  }

  std::uint64_t ProducerReplayCursor::committed_end() const noexcept
  {
    return _end;
  }

  std::size_t ProducerReplayCursor::record_count() const noexcept
  {
    return _limit - _base;
  }

  std::uint64_t ProducerReplayCursor::retained_bytes() const noexcept
  {
    return _end == 0 ? 0 : producer_header_bytes + _end - _start;
  }

  std::uint64_t ProducerReplayCursor::first_ordinal() const noexcept
  {
    return _base + 1;
  }
} // namespace angaria::detail::recorded
