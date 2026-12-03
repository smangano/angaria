#pragma once

#include "angaria/detail/mapped_format.h"
#include "angaria/results.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace angaria::detail::mapped
{
  inline constexpr std::uint16_t synchronization_version = 2;
  inline constexpr std::uint64_t journal_feature = 1;
  inline constexpr std::uint64_t basic_fields_feature = 2;
  inline constexpr std::uint64_t native_delivery_feature = 4;
  // Source-coordinated progress is required by every format-5 messaging Session.
  inline constexpr std::uint64_t source_progress_feature = 8;
  // Gap ledgers and loss-aware immutable bindings are part of the current runtime.
  inline constexpr std::uint64_t allow_loss_feature = 16;
  // Schema bodies carry an explicit payload profile and a bounded-byte maximum.
  inline constexpr std::uint64_t bounded_bytes_feature = 32;
  // The current format reserves a readiness word in each Queue connection.
  inline constexpr std::uint64_t source_readiness_feature = 64;
  // Reliable EventFd connections can register a reverse credit notification.
  inline constexpr std::uint64_t queue_credit_wait_feature = 128;
  // Public Sessions select recorded delivery; portable framing fixtures may
  // describe administrative metadata without admitting a messaging runtime.
  inline constexpr auto metadata_features = journal_feature | basic_fields_feature | bounded_bytes_feature;
  inline constexpr auto recorded_delivery_features = metadata_features | native_delivery_feature |
      source_progress_feature | allow_loss_feature | source_readiness_feature | queue_credit_wait_feature;

  // The superblock is the 4096-byte session control area at offset zero of
  // session.ang: metadata, section directory, mutable roots, and operation journal.
  // See docs/mapped-format.md#superblock and docs/glossary.md.
  using SuperblockBytes = std::array<std::byte, superblock_bytes>;

  // Process-local immutable configuration values only; mutable roots and journal
  // state are excluded. This type is not a native on-disk struct.
  struct SuperblockConfiguration
  {
    SessionId _session{};
    std::uint64_t _maxLogBytes{};
    StorageMapping _storage{StorageMapping::TwoPlane};
    std::uint16_t _synchronizationVersion{synchronization_version};
    std::uint32_t _liveAbiProfile{};
    std::uint64_t _requiredFeatures{metadata_features};
    std::uint64_t _optionalFeatures{};
    CapacityLimits _limits{};
    std::uint64_t _segmentBytes{};
    std::uint16_t _formatMinor{format_minor};
  };

  // The native adapter supplies its checked host profile via qualify_native_profile().
  struct LiveCompatibility
  {
    std::uint32_t _liveAbiProfile{};
    std::uint16_t _synchronizationVersion{synchronization_version};
    std::uint64_t _supportedRequiredFeatures{recorded_delivery_features};
    bool _segmentedStorage{};
    std::optional<CapacityLimits> _capacityCeilings{};
    std::uint16_t _maxFormatMinor{format_minor};
  };

  // Creates a provisional prefix; it does not create or publish a usable session.
  Result<SuperblockBytes> encode_initial_superblock(const SuperblockConfiguration& configuration);

  // Validates immutable header/directory bytes only. Mutable roots and the journal
  // must be recovered and validated before a runtime can expose session handles.
  Result<SuperblockConfiguration> decode_superblock(std::span<const std::byte> bytes);

  OperationResult check_live_compatibility(const SuperblockConfiguration& configuration,
                                           const LiveCompatibility& supported);
} // namespace angaria::detail::mapped
