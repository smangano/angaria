#pragma once

#include "native_file.h"
#include "producer_log_format.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace angaria::detail::recorded
{
  class ProducerLogObserver;

  // The main log remains the stream's ownership and commitment authority.
  // Numbered extent files cover stable logical offsets after its control page.
  std::filesystem::path producer_segment_path(const std::filesystem::path& logPath, std::uint64_t index);

  struct ProducerDiskIndexEntry
  {
    std::uint64_t _incarnation{};
    std::uint64_t _sequence{};
    std::uint64_t _offset{};
    std::uint64_t _end{};
    std::uint64_t _queueSequence{};

    bool operator==(const ProducerDiskIndexEntry&) const = default;
  };

  // Numbered files never shrink or move once published. The producer log
  // checks its owner and committed cut before use. Disk-limited readers pin
  // each returned borrow as needed while the cache retains recent extents.
  class ProducerLogSegments
  {
  public:
    ProducerLogSegments(const std::filesystem::path& logPath, const ProducerLogHeader& header,
                        mapped::FileIdentity controlIdentity, bool writable);
    ProducerLogSegments(ProducerLogSegments&&) noexcept = default;
    ProducerLogSegments& operator=(ProducerLogSegments&&) noexcept = default;
    ProducerLogSegments(const ProducerLogSegments&) = delete;
    ProducerLogSegments& operator=(const ProducerLogSegments&) = delete;

    // Fails with CodecFailure on an invalid range or inaccessible extent.
    std::span<const std::byte> read(std::uint64_t offset, std::uint64_t length,
                                   std::shared_ptr<const void>* pin = nullptr) const;
    std::span<std::byte> write(std::uint64_t offset, std::uint64_t length,
                               ProducerLogObserver* observer = nullptr);

    // Access begins at ordinal one. The owner writes a row before releasing
    // the log tail. Readers may read only rows covered by their acquired cut.
    ProducerDiskIndexEntry read_index(std::uint64_t ordinal) const;
    void write_index(std::uint64_t ordinal, const ProducerDiskIndexEntry& entry);

    std::uint64_t payload_segment(std::uint64_t logicalOffset) const;
    std::uint64_t index_segment(std::uint64_t ordinal) const;
    // The caller must publish retention and fence its readers before unlink.
    // Returns the file's reserved length, or zero if already absent.
    std::uint64_t remove_payload(std::uint64_t index);
    std::uint64_t remove_index(std::uint64_t index);

    // Counts reserved named files, including any finalized next extent and
    // retired extents whose deletion has not yet taken place.
    // Disk availability is a shared filesystem estimate and may race a write.
    std::uint64_t allocated_bytes(std::uint64_t committedEnd, std::uint64_t recordCount,
                                  std::uint64_t removedPayload = 0, std::uint64_t removedIndex = 0) const;
    std::optional<std::uint64_t> filesystem_available_bytes() const;

  private:
    enum class ExtentKind
    {
      Payload,
      Index
    };

    struct Extent
    {
      Extent() noexcept = default;
      explicit Extent(std::span<std::byte> bytes) noexcept;
      ~Extent();
      Extent(Extent&& other) noexcept;
      Extent& operator=(Extent&& other) noexcept;
      Extent(const Extent&) = delete;
      Extent& operator=(const Extent&) = delete;

      std::span<std::byte> _bytes;
    };

    struct Window
    {
      std::uint64_t _index{};
      std::shared_ptr<Extent> _extent;
    };

    static Extent map_extent(const mapped::NativeFile& file, const std::filesystem::path& path,
                              std::uint64_t length, bool writable);
    Extent open_extent(ExtentKind kind, std::uint64_t index, std::uint64_t start, std::uint64_t length,
                       bool create, ProducerLogObserver* observer) const;
    const Extent& cached_extent(ExtentKind kind, std::uint64_t index, std::uint64_t start,
                                std::uint64_t length, bool create, ProducerLogObserver* observer) const;
    std::span<std::byte> range(std::uint64_t offset, std::uint64_t length, bool create,
                               ProducerLogObserver* observer) const;
    std::uint64_t index_rows_per_extent() const;
    std::span<std::byte> index_row(std::uint64_t ordinal, bool create) const;
    std::uint64_t remove_extent(ExtentKind kind, std::uint64_t index);

    std::filesystem::path _logPath;
    ProducerLogHeader _header;
    mapped::FileIdentity _controlIdentity;
    bool _writable;
    mutable std::vector<Extent> _extents;
    mutable std::array<Window, 2> _payloadWindows;
    mutable std::array<Window, 2> _indexWindows;
    mutable std::uint64_t _cachedStart{};
    mutable std::span<std::byte> _cachedData;
  };
}
