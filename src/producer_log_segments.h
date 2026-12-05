#pragma once

#include "native_file.h"
#include "producer_log_format.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <vector>

namespace angaria::detail::recorded
{
  class ProducerLogObserver;

  // The main log remains the stream's ownership and commitment authority.
  // Numbered extent files cover stable logical offsets after its control page.
  std::filesystem::path producer_segment_path(const std::filesystem::path& logPath, std::uint64_t index);

  // Retains mappings for the lifetime of borrowed records without retaining
  // their native file descriptors. Numbered files never shrink or move once
  // published. The producer log checks its owner and committed cut before use.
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
    std::span<const std::byte> read(std::uint64_t offset, std::uint64_t length) const;
    std::span<std::byte> write(std::uint64_t offset, std::uint64_t length,
                               ProducerLogObserver* observer = nullptr);

  private:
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

    static Extent map_extent(const mapped::NativeFile& file, const std::filesystem::path& path,
                              std::uint64_t length, bool writable);
    Extent open_extent(std::uint64_t index, std::uint64_t start, std::uint64_t length,
                       bool create, ProducerLogObserver* observer) const;
    std::span<std::byte> range(std::uint64_t offset, std::uint64_t length, bool create,
                               ProducerLogObserver* observer) const;

    std::filesystem::path _logPath;
    ProducerLogHeader _header;
    mapped::FileIdentity _controlIdentity;
    bool _writable;
    mutable std::vector<Extent> _extents;
    mutable std::uint64_t _cachedStart{};
    mutable std::span<std::byte> _cachedData;
  };
}
