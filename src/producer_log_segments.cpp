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
    constexpr std::uint16_t segment_version = 1;
    using SegmentHeader = std::array<std::byte, producer_segment_header_bytes>;

    template <typename T>
    T value(Result<T> result)
    {
      return value_or_throw<CodecFailure>(std::move(result));
    }

    [[noreturn]] void fail_io(const fs::path& path, std::string_view operation, int error)
    {
      codec_fail(ErrorCode::IoError, path.string(),
                 std::string{operation} + ": " + std::error_code(error, std::generic_category()).message());
    }

    SegmentHeader segment_header(const ProducerLogHeader& header, mapped::FileIdentity control,
                                 std::uint64_t index, std::uint64_t start, std::uint64_t length)
    {
      SegmentHeader bytes{};
      for (std::size_t position = 0; position != segment_magic.size(); ++position)
      {
        bytes[position] = static_cast<std::byte>(segment_magic[position]);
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

    bool regular_file_exists(const fs::path& path)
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
          return false;
        }
        fail_io(path, "Inspect producer segment path", error);
      }
      codec_require(S_ISREG(state.st_mode) && state.st_nlink == 1, ErrorCode::IoError, path.string(),
                    "Producer segment requires a singly linked regular file");
      return true;
    }

    void remove_unpublished(const fs::path& path)
    {
      // Only the exclusive producer owner may restart creation of this
      // deterministic provisional file. Final names are never removed here.
      if (!regular_file_exists(path))
      {
        return;
      }
      int result;
      do
      {
        result = ::unlink(path.c_str());
      } while (result == -1 && errno == EINTR);
      if (result == -1 && errno != ENOENT)
      {
        fail_io(path, "Remove unpublished producer segment", errno);
      }
    }

    void publish_segment(const fs::path& pending, const fs::path& final)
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
        fail_io(final, "Publish producer segment", error);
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
  }

  std::filesystem::path producer_segment_path(const std::filesystem::path& logPath, std::uint64_t index)
  {
    auto path = logPath;
    path += ".segment-" + std::to_string(index);
    return path;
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
      std::uint64_t index, std::uint64_t start, std::uint64_t length,
      bool create, ProducerLogObserver* observer) const
  {
    const auto final = producer_segment_path(_logPath, index);
    const auto expected = segment_header(_header, _controlIdentity, index, start, length);
    if (!create || regular_file_exists(final))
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
    auto file = value(mapped::NativeFile::create_exclusive(pending, length));
    cleanup._active = true;
    value(file.reserve(length));
    value(file.write_exact(0, expected));
    auto extent = map_extent(file, pending, length, true);
    if (observer)
    {
      value(observer->checkpoint(ProducerLogCheckpoint::SegmentBeforePublish));
    }
    publish_segment(pending, final);
    cleanup._active = false;
    return extent;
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
    codec_require(index < max_producer_segments && offset - start >= producer_segment_header_bytes &&
                      contains_range(extentLength, offset - start, length),
                  ErrorCode::IoError, "producer_log.segment", "Producer range crosses a segment boundary");
    if (index >= _extents.size())
    {
      _extents.resize(static_cast<std::size_t>(index + 1));
    }
    auto& extent = _extents[static_cast<std::size_t>(index)];
    if (extent._bytes.empty())
    {
      extent = open_extent(index, start, extentLength, create, observer);
    }
    _cachedStart = start + producer_segment_header_bytes;
    _cachedData = extent._bytes.subspan(producer_segment_header_bytes);
    return _cachedData.subspan(static_cast<std::size_t>(offset - _cachedStart),
                              static_cast<std::size_t>(length));
  }

  std::span<const std::byte> ProducerLogSegments::read(std::uint64_t offset, std::uint64_t length) const
  {
    return range(offset, length, false, nullptr);
  }

  std::span<std::byte> ProducerLogSegments::write(std::uint64_t offset, std::uint64_t length,
                                                  ProducerLogObserver* observer)
  {
    codec_require(_writable, ErrorCode::InvalidState, "producer_log.segment", "Producer segments are read-only");
    return range(offset, length, true, observer);
  }
}
