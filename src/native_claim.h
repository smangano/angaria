#pragma once

#include "native_file.h"

#include <filesystem>
#include <memory>

namespace angaria::detail::mapped
{
  struct NativeClaimState;

  // Process-owned, crash-released lifetime claim on a stable inode.
  // A producer locks its actual data inode through a separate registered file
  // description, so inherited data mappings do not retain the lifetime lock.
  // No raw descriptor escapes this owner.
  class NativeClaim
  {
  public:
    NativeClaim() noexcept;
    ~NativeClaim();
    NativeClaim(NativeClaim&&) noexcept;
    NativeClaim& operator=(NativeClaim&&) noexcept;
    NativeClaim(const NativeClaim&) = delete;
    NativeClaim& operator=(const NativeClaim&) = delete;

    static Result<NativeClaim> create_exclusive(const std::filesystem::path& path);
    static Result<NativeClaim> acquire_existing(const std::filesystem::path& path);
    static Result<NativeClaim> open_shared(const std::filesystem::path& path);
    OperationResult check_owner() const;
    // The identity captured from the claimed file description, never a later
    // pathname lookup. Source attachment verifies this against its mapping.
    Result<FileIdentity> identity() const;

  private:
    explicit NativeClaim(std::unique_ptr<NativeClaimState> state) noexcept;
    static Result<NativeClaim> acquire(const std::filesystem::path& path, bool create, bool shared = false);
    std::unique_ptr<NativeClaimState> _state;
  };
} // namespace angaria::detail::mapped
