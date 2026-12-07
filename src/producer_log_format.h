#pragma once

#include "angaria/descriptors.h"
#include "angaria/message.h"
#include "angaria/results.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

namespace angaria::detail::recorded
{
  // Private format-3 codecs for local byte snapshots. They never read live
  // atomic words, open files, establish ownership, or prove record commitment.
  inline constexpr std::uint16_t log_format_major = 3;
  inline constexpr std::uint16_t log_format_minor = 3;
  inline constexpr std::uint16_t log_synchronization_version = 2;
  inline constexpr std::uint64_t owned_log_feature = 1;
  inline constexpr std::uint64_t publishing_log_feature = 2;
  inline constexpr std::uint64_t partial_publishing_log_feature = 4;
  inline constexpr std::uint64_t publishing_retry_log_feature = 8;
  inline constexpr std::uint64_t bounded_bytes_log_feature = 16;
  inline constexpr std::uint64_t segmented_log_feature = 32;
  inline constexpr std::uint64_t disk_limited_log_feature = 64;
  inline constexpr std::size_t producer_header_bytes = 4096;
  inline constexpr std::size_t producer_segment_header_bytes = 4096;
  inline constexpr std::size_t producer_immutable_bytes = 256;
  inline constexpr std::size_t committed_tail_offset = 256;
  inline constexpr std::size_t retained_ordinal_offset = 512;
  inline constexpr std::size_t removed_payload_offset = 768;
  inline constexpr std::size_t removed_index_offset = 1024;
  inline constexpr std::size_t control_alignment = 256;
  inline constexpr std::size_t log_reference_bytes = 48;
  inline constexpr std::size_t publication_fixed_bytes = 128;
  inline constexpr std::size_t destination_bytes = 32;
  inline constexpr std::size_t publication_alignment = 64;
  inline constexpr std::size_t minimum_publication_bytes = 192;
  inline constexpr std::uint64_t max_producer_segments = 65536;
  // A wire/address bound for signed 64-bit native offsets. The disk-limited
  // profile never reserves a file, cache, or index of either theoretical size.
  inline constexpr std::uint64_t disk_log_file_bytes = (std::uint64_t{1} << 63) - publication_alignment;
  inline constexpr std::uint64_t disk_log_publication_capacity =
      (disk_log_file_bytes - producer_header_bytes) / minimum_publication_bytes;

  constexpr bool valid_log_segment_quantum(std::uint64_t segmentBytes) noexcept
  {
    return segmentBytes >= producer_segment_header_bytes + minimum_publication_bytes &&
           segmentBytes % publication_alignment == 0;
  }

  constexpr bool valid_segmented_log_geometry(std::uint64_t fileBytes,
                                               std::uint64_t segmentBytes,
                                               bool diskLimited = false) noexcept
  {
    return fileBytes > producer_header_bytes && valid_log_segment_quantum(segmentBytes) &&
           segmentBytes <= fileBytes - producer_header_bytes &&
           (diskLimited || (fileBytes - producer_header_bytes - 1) / segmentBytes < max_producer_segments);
  }

  struct ProducerLogHeader
  {
    SessionId _session{};
    TaskId _producer{};
    std::uint64_t _catalogRevision{};
    std::uint64_t _fileBytes{};
    std::uint64_t _publicationCapacity{};
    std::uint32_t _liveAbiProfile{};
    std::uint64_t _requiredFeatures{owned_log_feature};
    std::uint64_t _segmentBytes{};

    bool operator==(const ProducerLogHeader&) const = default;
  };

  constexpr bool disk_limited_log(const ProducerLogHeader& header) noexcept
  {
    return (header._requiredFeatures & disk_limited_log_feature) != 0;
  }

  struct LogReference
  {
    SessionId _session{};
    TaskId _producer{};
    std::uint64_t _offset{};
    std::uint64_t _end{};

    bool operator==(const LogReference&) const = default;
  };

  struct DestinationRecord
  {
    QueueId _queue{};
    DestinationStatus _status{DestinationStatus::Accepted};
    ErrorCode _reason{ErrorCode::None};
    std::uint64_t _queueSequence{};
    UtcTimestamp _enqueuedAt{};

    bool operator==(const DestinationRecord&) const = default;
  };

  struct PublicationRecordInput
  {
    // Authoritative publication fields only; destination/consumer fields are
    // supplied by the destination rows and later receive/progress operations.
    MessageHeader _header;
    std::uint64_t _recordOrdinal{};
    std::uint64_t _schemaReference{};
    std::uint64_t _topologyRevision{};
    PublishingQueueSetId _publishingSet{};
    AcceptancePolicy _acceptance{AcceptancePolicy::AllDestinations};
    std::span<const DestinationRecord> _destinations;
    std::span<const std::byte> _payload;
    // Zero for an initial publication. A retry stores no payload and uses a
    // backward reference to an initial record in this same producer log.
    std::uint64_t _originalOffset{};
    std::uint64_t _retryIncarnation{};
  };

  struct PublicationRecordLayout
  {
    std::uint64_t _bytes{};
    std::uint64_t _end{};
    // Offset relative to the start of the record, including an empty payload.
    std::size_t _payloadOffset{};

    bool operator==(const PublicationRecordLayout&) const = default;
  };

  class PublicationRecordView
  {
  public:
    MessageHeader _header;
    LogReference _reference;
    std::uint64_t _recordOrdinal{};
    std::uint64_t _schemaReference{};
    std::uint64_t _topologyRevision{};
    PublishingQueueSetId _publishingSet{};

  private:
    // Uses the alignment space before _acceptance. An Invalid Queue means
    // the storage below holds a borrowed span instead of a direct route.
    QueueId _directQueue{};

  public:
    AcceptancePolicy _acceptance{AcceptancePolicy::AllDestinations};
    std::span<const std::byte> _payload;
    std::uint64_t _originalOffset{};
    std::uint64_t _retryIncarnation{};
    // Runtime-only lease for disk-limited segment windows. The byte codec
    // itself only borrows its input and leaves this empty.
    std::shared_ptr<const void> _storagePin;

    std::size_t destination_count() const noexcept;
    Result<DestinationRecord> destination_at(std::size_t index) const;

  private:
    friend Result<PublicationRecordView> decode_publication_record(
        std::span<const std::byte>, const ProducerLogHeader&, const LogReference&);

    struct DirectDestination
    {
      std::uint64_t _sequence;
      UtcTimestamp _enqueuedAt;
    };

    union DestinationStorage
    {
      std::span<const std::byte> _rows{};
      DirectDestination _direct;
    };

    static_assert(sizeof(PublishingQueueSetId) + sizeof(QueueId) == alignof(AcceptancePolicy));
    static_assert(sizeof(DestinationStorage) == sizeof(std::span<const std::byte>));
    static_assert(alignof(DestinationStorage) == alignof(std::span<const std::byte>));
    DestinationStorage _destinations;
  };

  using ProducerLogHeaderBytes = std::array<std::byte, producer_immutable_bytes>;
  using LogReferenceBytes = std::array<std::byte, log_reference_bytes>;

  // Header serialization excludes the separately accessed live committed tail.
  // Structural decoding permits a foreign nonzero ABI for offline inspection;
  // live_profile_compatibility is the separate native admission check.
  Result<ProducerLogHeaderBytes> encode_producer_header(const ProducerLogHeader& header);
  Result<ProducerLogHeader> decode_producer_header(std::span<const std::byte> bytes);
  OperationResult live_profile_compatibility(const ProducerLogHeader& header,
                                            std::uint32_t qualifiedProfile);
  OperationResult validate_committed_tail(const ProducerLogHeader& header, std::uint64_t tail);
  Result<LogReferenceBytes> encode_log_reference(const LogReference& reference,
                                               const ProducerLogHeader& header);
  Result<LogReference> decode_log_reference(std::span<const std::byte> bytes,
                                          const ProducerLogHeader& header);
  Result<PublicationRecordLayout> plan_publication_record(const PublicationRecordInput& publication,
                                                          const ProducerLogHeader& header,
                                                          std::uint64_t recordOffset);

  // Inputs and output must be disjoint. A too-small output or invalid request
  // leaves output unchanged; success touches only the planned record extent.
  // No successful encode/decode allocates. Payload copying occurs only here;
  // decode returns views borrowing the caller's complete local/committed bytes.
  Result<LogReference> encode_publication_record(const PublicationRecordInput& publication,
                                                const ProducerLogHeader& header,
                                                std::uint64_t recordOffset,
                                                std::span<std::byte> output);
  // bytes must cover exactly reference.end-reference.offset, not later records.
  // The runtime must separately acquire the stream's committed boundary and
  // establish that this reference names an accepted record before exposing it.
  Result<PublicationRecordView> decode_publication_record(std::span<const std::byte> bytes,
                                                         const ProducerLogHeader& header,
                                                         const LogReference& reference);

  // Routing-only read of a complete, already validated, immutable record. An
  // invalid Queue requests the first accepted route. A missing or rejected
  // Queue returns an invalid identity and sequence zero.
  std::pair<QueueId, std::uint64_t> indexed_publication_route(std::span<const std::byte> bytes, QueueId queue);
} // namespace angaria::detail::recorded
