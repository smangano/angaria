#include "producer_log_segments.h"

#include "angaria/detail/byte_operations.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/error_support.h"
#include "performance_diagnostics.h"
#include "producer_log.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstddef>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#if defined(__APPLE__)
#include <sys/stdio.h>
#elif defined(__linux__)
#include <linux/fs.h>
#include <sys/syscall.h>
#endif

namespace angaria::detail::recorded
{
  namespace
  {
    namespace fs = std::filesystem;

    constexpr std::string_view segment_magic = "ANGASEGM";
    constexpr std::string_view index_magic = "ANGAINDX";
    constexpr std::string_view index_suffix = ".index-";
    constexpr std::uint16_t segment_version = 1;
    constexpr std::uint64_t index_row_bytes = 40;
    using SegmentHeader = std::array<std::byte, producer_segment_header_bytes>;

    template <typename T>
    T value(Result<T> result)
    {
      return value_or_throw<CodecFailure>(std::move(result));
    }

    [[noreturn]] void fail_io(const fs::path& path, std::string_view operation, int error,
                              mapped::StorageExhaustion exhaustion = mapped::StorageExhaustion::IoError)
    {
      const auto code = exhaustion == mapped::StorageExhaustion::LogFull && mapped::is_native_storage_exhaustion(error)
          ? ErrorCode::LogFull : ErrorCode::IoError;
      codec_fail(code, path.string(),
                 std::string{operation} + ": " + std::error_code(error, std::generic_category()).message());
    }

    SegmentHeader segment_header(std::string_view magic, const ProducerLogHeader& header, mapped::FileIdentity control,
                                 std::uint64_t index, std::uint64_t start, std::uint64_t length)
    {
      SegmentHeader bytes{};
      for (std::size_t position = 0; position != magic.size(); ++position)
      {
        bytes[position] = static_cast<std::byte>(magic[position]);
      }
      write_unsigned_le<std::uint16_t>(bytes, 8, segment_version);
      write_unsigned_le<std::uint32_t>(bytes, 12, producer_segment_header_bytes);
      write_unsigned_le<std::uint64_t>(bytes, 16, header._session._high);
      write_unsigned_le<std::uint64_t>(bytes, 24, header._session._low);
      write_unsigned_le<std::uint16_t>(bytes, 32, static_cast<std::uint16_t>(header._producer));
      write_unsigned_le<std::uint64_t>(bytes, 40, header._catalogRevision);
      write_unsigned_le<std::uint64_t>(bytes, 48, control._device);
      write_unsigned_le<std::uint64_t>(bytes, 56, control._inode);
      write_unsigned_le<std::uint64_t>(bytes, 64, index);
      write_unsigned_le<std::uint64_t>(bytes, 72, start);
      write_unsigned_le<std::uint64_t>(bytes, 80, length);
      write_unsigned_le<std::uint64_t>(bytes, 88, header._segmentBytes);
      write_unsigned_le<std::uint64_t>(bytes, 96, header._fileBytes);
      return bytes;
    }

    std::optional<std::uint64_t> regular_file_size(const fs::path& path)
    {
      ANGARIA_DIAGNOSTIC_SCOPE(NativeStat);
      struct stat state{};
      int result;
      do
      {
        ANGARIA_DIAGNOSTIC_COUNT(FileStatCalls, 1);
        result = ::lstat(path.c_str(), &state);
      } while (result == -1 && errno == EINTR);
      if (result == -1)
      {
        const auto error = errno;
        if (error == ENOENT)
        {
          return std::nullopt;
        }
        fail_io(path, "Inspect producer segment path", error);
      }
      codec_require(S_ISREG(state.st_mode) && state.st_nlink == 1 && state.st_size >= 0,
                    ErrorCode::IoError, path.string(),
                    "Producer segment requires a singly linked regular file");
      return static_cast<std::uint64_t>(state.st_size);
    }

    std::uint64_t reserved_extent_bytes(const fs::path& path, std::uint64_t expected)
    {
      const auto length = regular_file_size(path);
      codec_require(!length || *length == expected, ErrorCode::IoError, path.string(),
                    "Producer segment size differs from its reserved extent");
      return length.value_or(0);
    }

    bool unlink_if_present(const fs::path& path, std::string_view operation)
    {
      int result;
      do
      {
        result = ::unlink(path.c_str());
      } while (result == -1 && errno == EINTR);
      if (result == -1 && errno != ENOENT)
      {
        fail_io(path, operation, errno);
      }
      return result == 0;
    }

    void remove_unpublished(const fs::path& path)
    {
      // Only the exclusive producer owner may restart creation of this
      // deterministic provisional file. Final names are never removed here.
      if (regular_file_size(path))
      {
        (void)unlink_if_present(path, "Remove unpublished producer segment");
      }
    }

    void publish_segment(const fs::path& pending, const fs::path& final, mapped::StorageExhaustion exhaustion)
    {
      int result;
      do
      {
#if defined(__APPLE__)
        result = ::renameatx_np(AT_FDCWD, pending.c_str(), AT_FDCWD, final.c_str(), RENAME_EXCL);
#elif defined(__linux__)
        result = static_cast<int>(::syscall(SYS_renameat2, AT_FDCWD, pending.c_str(),
                                            AT_FDCWD, final.c_str(), RENAME_NOREPLACE));
#else
        codec_fail(ErrorCode::UnsupportedPolicy, final.string(), "Exclusive segment publication is unsupported");
#endif
      } while (result == -1 && errno == EINTR);
      if (result == -1)
      {
        const auto error = errno;
        if (error == EEXIST || error == ENOTEMPTY)
        {
          codec_fail(ErrorCode::Conflict, final.string(), "A producer segment already occupies the final path");
        }
        fail_io(final, "Publish producer segment", error, exhaustion);
      }
    }

    struct UnpublishedSegment
    {
      const fs::path& _path;
      bool _active{};

      ~UnpublishedSegment()
      {
        if (_active)
        {
          ::unlink(_path.c_str());
        }
      }
    };

    fs::path extent_path(const fs::path& logPath, std::string_view suffix, std::uint64_t index)
    {
      auto path = logPath;
      path += suffix;
      path += std::to_string(index);
      return path;
    }
  }

  std::filesystem::path producer_segment_path(const std::filesystem::path& logPath, std::uint64_t index)
  {
    return extent_path(logPath, ".segment-", index);
  }

  ProducerLogSegments::Extent::Extent(std::span<std::byte> bytes) noexcept : _bytes(bytes)
  {
  }

  ProducerLogSegments::Extent::~Extent()
  {
    if (!_bytes.empty())
    {
      ANGARIA_DIAGNOSTIC_SCOPE(NativeUnmap);
      ANGARIA_DIAGNOSTIC_COUNT(NativeUnmapCalls, 1);
      ::munmap(_bytes.data(), _bytes.size());
    }
  }

  ProducerLogSegments::Extent::Extent(Extent&& other) noexcept : _bytes(std::exchange(other._bytes, {}))
  {
  }

  ProducerLogSegments::Extent& ProducerLogSegments::Extent::operator=(Extent&& other) noexcept
  {
    std::swap(_bytes, other._bytes);
    return *this;
  }

  ProducerLogSegments::ProducerLogSegments(const fs::path& logPath, const ProducerLogHeader& header,
                                           mapped::FileIdentity controlIdentity, bool writable)
      : _logPath(logPath), _header(header), _controlIdentity(controlIdentity), _writable(writable)
  {
  }

  ProducerLogSegments::Extent ProducerLogSegments::map_extent(
      const mapped::NativeFile& file, const fs::path& path, std::uint64_t length, bool writable)
  {
    ANGARIA_DIAGNOSTIC_SCOPE(NativeMap);
    codec_require(value(file.size()) == length, ErrorCode::IoError, path.string(),
                  "Producer segment size differs from its reserved extent");
    const auto bytes = static_cast<std::size_t>(length);
    const auto fd = value(file.native_handle());
    const int protection = PROT_READ | (writable ? PROT_WRITE : 0);
    ANGARIA_DIAGNOSTIC_COUNT(NativeMapCalls, 1);
    void* const address = ::mmap(nullptr, bytes, protection, MAP_SHARED, fd, 0);
    if (address == MAP_FAILED)
    {
      fail_io(path, "Map producer segment", errno);
    }
    ANGARIA_DIAGNOSTIC_COUNT(NativeMappedBytes, bytes);
    if (address == nullptr)
    {
      ANGARIA_DIAGNOSTIC_COUNT(NativeUnmapCalls, 1);
      ::munmap(address, bytes);
      codec_fail(ErrorCode::IoError, path.string(), "Producer segment mapping returned a null address");
    }
    return Extent{{static_cast<std::byte*>(address), bytes}};
  }

  ProducerLogSegments::Extent ProducerLogSegments::open_extent(
      ExtentKind kind, std::uint64_t index, std::uint64_t start, std::uint64_t length,
      bool create, ProducerLogObserver* observer) const
  {
    const bool isIndex = kind == ExtentKind::Index;
    const auto final = isIndex ? extent_path(_logPath, index_suffix, index) : producer_segment_path(_logPath, index);
    const auto expected = segment_header(isIndex ? index_magic : segment_magic,
                                         _header, _controlIdentity, index, start, length);
    if (!create || regular_file_size(final))
    {
      auto file = value(mapped::NativeFile::open_existing(final,
          _writable ? mapped::FileAccess::ReadWrite : mapped::FileAccess::ReadOnly, length));
      auto extent = map_extent(file, final, length, _writable);
      codec_require(std::ranges::equal(extent._bytes.first(producer_segment_header_bytes), expected),
                    ErrorCode::IoError, final.string(), "Producer segment header disagrees with the control file");
      return extent;
    }

    auto pending = final;
    pending += ".pending";
    remove_unpublished(pending);
    UnpublishedSegment cleanup{pending};
    const auto exhaustion = disk_limited_log(_header) ? mapped::StorageExhaustion::LogFull
                                                     : mapped::StorageExhaustion::IoError;
    auto file = value(mapped::NativeFile::create_exclusive(pending, length, exhaustion));
    cleanup._active = true;
    value(file.reserve(length));
    value(file.write_exact(0, expected));
    auto extent = map_extent(file, pending, length, true);
    if (observer)
    {
      value(observer->checkpoint(ProducerLogCheckpoint::SegmentBeforePublish));
    }
    publish_segment(pending, final, exhaustion);
    cleanup._active = false;
    return extent;
  }

  const ProducerLogSegments::Extent& ProducerLogSegments::cached_extent(
      ExtentKind kind, std::uint64_t index, std::uint64_t start, std::uint64_t length,
      bool create, ProducerLogObserver* observer) const
  {
    auto& windows = kind == ExtentKind::Payload ? _payloadWindows : _indexWindows;
    auto& current = windows.front();
    auto& previous = windows.back();
    if (!current._extent || current._index != index)
    {
      if (previous._extent && previous._index == index)
      {
        std::swap(current, previous);
      }
      else
      {
        auto extent = std::make_shared<Extent>(open_extent(kind, index, start, length, create, observer));
        previous = std::move(current);
        current = {index, std::move(extent)};
      }
    }
    return *current._extent;
  }

  std::span<std::byte> ProducerLogSegments::range(std::uint64_t offset, std::uint64_t length,
                                                   bool create, ProducerLogObserver* observer) const
  {
    if (offset >= _cachedStart && contains_range(_cachedData.size(), offset - _cachedStart, length) && length != 0)
    {
      return _cachedData.subspan(static_cast<std::size_t>(offset - _cachedStart),
                                static_cast<std::size_t>(length));
    }

    codec_require(_header._segmentBytes != 0 && offset >= producer_header_bytes && length != 0 &&
                      contains_range(_header._fileBytes, offset, length),
                  ErrorCode::IoError, "producer_log.segment", "Invalid producer segment range");
    const auto index = (offset - producer_header_bytes) / _header._segmentBytes;
    const auto start = producer_header_bytes + index * _header._segmentBytes;
    const auto extentLength = std::min(_header._segmentBytes, _header._fileBytes - start);
    const auto diskLimited = disk_limited_log(_header);
    codec_require((diskLimited || index < max_producer_segments) && offset - start >= producer_segment_header_bytes &&
                      contains_range(extentLength, offset - start, length),
                  ErrorCode::IoError, "producer_log.segment", "Producer range crosses a segment boundary");
    if (diskLimited)
    {
      // Two payload windows retain both the new segment and the old segment's
      // padding span throughout a writer's rotation. Readers can lease either.
      _cachedData = cached_extent(ExtentKind::Payload, index, start, extentLength, create, observer)
          ._bytes.subspan(producer_segment_header_bytes);
    }
    else
    {
      if (index >= _extents.size())
      {
        _extents.resize(static_cast<std::size_t>(index + 1));
      }
      auto& extent = _extents[static_cast<std::size_t>(index)];
      if (extent._bytes.empty())
      {
        extent = open_extent(ExtentKind::Payload, index, start, extentLength, create, observer);
      }
      _cachedData = extent._bytes.subspan(producer_segment_header_bytes);
    }
    _cachedStart = start + producer_segment_header_bytes;
    return _cachedData.subspan(static_cast<std::size_t>(offset - _cachedStart),
                              static_cast<std::size_t>(length));
  }

  std::span<const std::byte> ProducerLogSegments::read(std::uint64_t offset, std::uint64_t length,
                                                      std::shared_ptr<const void>* pin) const
  {
    const auto bytes = range(offset, length, false, nullptr);
    if (pin)
    {
      // Non-disk-limited mappings already live as long as the log handle.
      *pin = _payloadWindows.front()._extent;
    }
    return bytes;
  }

  std::span<std::byte> ProducerLogSegments::write(std::uint64_t offset, std::uint64_t length,
                                                  ProducerLogObserver* observer)
  {
    codec_require(_writable, ErrorCode::InvalidState, "producer_log.segment", "Producer segments are read-only");
    return range(offset, length, true, observer);
  }

  std::uint64_t ProducerLogSegments::index_rows_per_extent() const
  {
    codec_require(_header._segmentBytes >= producer_segment_header_bytes + index_row_bytes,
                  ErrorCode::IoError, "producer_log.index", "Producer segment lacks room for a disk index row");
    return (_header._segmentBytes - producer_segment_header_bytes) / index_row_bytes;
  }

  std::uint64_t ProducerLogSegments::payload_segment(std::uint64_t logicalOffset) const
  {
    codec_require(_header._segmentBytes != 0 && logicalOffset >= producer_header_bytes &&
                      logicalOffset < _header._fileBytes,
                  ErrorCode::IoError, "producer_log.segment", "Producer offset is outside its segment range");
    return (logicalOffset - producer_header_bytes) / _header._segmentBytes;
  }

  std::uint64_t ProducerLogSegments::index_segment(std::uint64_t ordinal) const
  {
    codec_require(disk_limited_log(_header) && ordinal != 0 && ordinal <= _header._publicationCapacity,
                  ErrorCode::IoError, "producer_log.index", "Producer disk index ordinal is outside its format range");
    return (ordinal - 1) / index_rows_per_extent();
  }

  std::span<std::byte> ProducerLogSegments::index_row(std::uint64_t ordinal, bool create) const
  {
    codec_require(disk_limited_log(_header) && ordinal != 0 && ordinal <= _header._publicationCapacity,
                  ErrorCode::IoError, "producer_log.index", "Producer disk index ordinal is outside its format range");
    const auto rowsPerExtent = index_rows_per_extent();
    const auto number = (ordinal - 1) / rowsPerExtent;
    const auto first = number * rowsPerExtent + 1;
    const auto offset = producer_segment_header_bytes + (ordinal - first) * index_row_bytes;
    return cached_extent(ExtentKind::Index, number, first, _header._segmentBytes, create, nullptr)
        ._bytes.subspan(static_cast<std::size_t>(offset), index_row_bytes);
  }

  ProducerDiskIndexEntry ProducerLogSegments::read_index(std::uint64_t ordinal) const
  {
    const auto bytes = index_row(ordinal, false);
    return {read_unsigned_le<std::uint64_t>(bytes, 0), read_unsigned_le<std::uint64_t>(bytes, 8),
        read_unsigned_le<std::uint64_t>(bytes, 16), read_unsigned_le<std::uint64_t>(bytes, 24),
        read_unsigned_le<std::uint64_t>(bytes, 32)};
  }

  void ProducerLogSegments::write_index(std::uint64_t ordinal, const ProducerDiskIndexEntry& entry)
  {
    codec_require(_writable, ErrorCode::InvalidState, "producer_log.index", "Producer disk index is read-only");
    const auto bytes = index_row(ordinal, true);
    write_unsigned_le<std::uint64_t>(bytes, 0, entry._incarnation);
    write_unsigned_le<std::uint64_t>(bytes, 8, entry._sequence);
    write_unsigned_le<std::uint64_t>(bytes, 16, entry._offset);
    write_unsigned_le<std::uint64_t>(bytes, 24, entry._end);
    write_unsigned_le<std::uint64_t>(bytes, 32, entry._queueSequence);
  }

  std::uint64_t ProducerLogSegments::remove_extent(ExtentKind kind, std::uint64_t index)
  {
    codec_require(_writable && disk_limited_log(_header), ErrorCode::InvalidState, "producer_log.retention",
                  "Extent removal requires a writable disk-limited producer");
    const bool payload = kind == ExtentKind::Payload;
    const auto last = payload ? payload_segment(_header._fileBytes - 1) : index_segment(_header._publicationCapacity);
    codec_require(index <= last, ErrorCode::IoError, "producer_log.retention", "Producer extent index is out of range");

    const auto path = payload ? producer_segment_path(_logPath, index) : extent_path(_logPath, index_suffix, index);
    const auto length = payload ? std::min(_header._segmentBytes,
        _header._fileBytes - producer_header_bytes - index * _header._segmentBytes) : _header._segmentBytes;
    const auto reserved = reserved_extent_bytes(path, length);

    auto& windows = payload ? _payloadWindows : _indexWindows;
    for (auto& window : windows)
    {
      if (window._extent && window._index == index)
      {
        if (payload && !_cachedData.empty() && payload_segment(_cachedStart) == index)
        {
          _cachedData = {};
        }
        window = {};
      }
    }
    return reserved && unlink_if_present(path, "Remove retired producer extent") ? reserved : 0;
  }

  std::uint64_t ProducerLogSegments::remove_payload(std::uint64_t index)
  {
    return remove_extent(ExtentKind::Payload, index);
  }

  std::uint64_t ProducerLogSegments::remove_index(std::uint64_t index)
  {
    return remove_extent(ExtentKind::Index, index);
  }

  std::uint64_t ProducerLogSegments::allocated_bytes(std::uint64_t committedEnd, std::uint64_t recordCount,
                                                    std::uint64_t removedPayload, std::uint64_t removedIndex) const
  {
    codec_require(disk_limited_log(_header) && committedEnd >= producer_header_bytes &&
                      committedEnd <= _header._fileBytes && recordCount <= _header._publicationCapacity,
                  ErrorCode::IoError, "producer_log.capacity", "Producer usage is outside its format range");
    const auto segmentBytes = _header._segmentBytes;
    const auto dataLimit = _header._fileBytes - producer_header_bytes;
    const auto committedBytes = committedEnd - producer_header_bytes;
    const auto rowsPerExtent = index_rows_per_extent();
    const auto dataExtents = committedBytes == 0 ? 0 : (committedBytes - 1) / segmentBytes + 1;
    const auto indexExtents = recordCount == 0 ? 0 : (recordCount - 1) / rowsPerExtent + 1;
    codec_require(removedPayload <= dataExtents && removedIndex <= indexExtents,
                  ErrorCode::IoError, "producer_log.capacity", "Extent cleanup is beyond the committed prefix");
    // A failed process may have unlinked one extent before advancing its
    // removal counter. All earlier indices are already accounted for.
    if (removedPayload < dataExtents && !reserved_extent_bytes(producer_segment_path(_logPath, removedPayload),
        std::min(segmentBytes, dataLimit - removedPayload * segmentBytes)))
    {
      ++removedPayload;
    }
    if (removedIndex < indexExtents &&
        !reserved_extent_bytes(extent_path(_logPath, index_suffix, removedIndex), segmentBytes))
    {
      ++removedIndex;
    }
    // Only one append can be in preparation. The committed prefix therefore
    // tells us all allocated extents except each stream's possible next file.
    const auto committedPayloadBytes = std::min(dataLimit, dataExtents * segmentBytes);
    auto payloadBytes = committedPayloadBytes - std::min(dataLimit, removedPayload * segmentBytes);
    if (committedPayloadBytes < dataLimit)
    {
      payloadBytes += reserved_extent_bytes(producer_segment_path(_logPath, dataExtents),
                                             std::min(segmentBytes, dataLimit - committedPayloadBytes));
    }
    const auto indexBytes = checked_multiply(indexExtents - removedIndex, segmentBytes);
    const auto prefix = indexBytes ? checked_add(producer_header_bytes + payloadBytes, *indexBytes) : std::nullopt;
    const auto nextIndex = reserved_extent_bytes(extent_path(_logPath, index_suffix, indexExtents), segmentBytes);
    const auto total = prefix ? checked_add(*prefix, nextIndex) : std::nullopt;
    codec_require(total.has_value(), ErrorCode::CapacityExceeded, "producer_log.capacity",
                  "Producer physical reservation exceeds its reporting range");
    return *total;
  }

  std::optional<std::uint64_t> ProducerLogSegments::filesystem_available_bytes() const
  {
    struct statvfs space{};
    int result;
    do
    {
      result = ::statvfs(_logPath.c_str(), &space);
    } while (result == -1 && errno == EINTR);
    if (result == -1 || space.f_frsize == 0)
    {
      return std::nullopt;
    }
    return checked_multiply(static_cast<std::uint64_t>(space.f_bavail), static_cast<std::uint64_t>(space.f_frsize));
  }
}
