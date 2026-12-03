#pragma once

#include "mapped_superblock.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace angaria::detail::mapped
{
  // Qualifies compiler/OS/CPU prerequisites, not a particular filesystem.
  Result<LiveCompatibility> qualify_native_profile();

  // Load-only binding for a shared read-only mapping. The caller retains its
  // mapping and obeys native atomic access exclusively for this live word.
  class AtomicReadWord
  {
  public:
    static Result<AtomicReadWord> bind(std::span<const std::byte> bytes, std::size_t offset);
    std::uint64_t load_acquire() const noexcept;

  private:
    explicit AtomicReadWord(const std::uint64_t* address) noexcept;
    const std::uint64_t* _address;
  };

  // A borrowed, naturally aligned eight-byte word in coherent mapped storage.
  // The caller retains the mapping and uses atomic access exclusively for this
  // word. These native compiler operations implement the qualified ABI contract,
  // rather than portable ISO C++ serialization or power-loss durability.
  class AtomicWord
  {
  public:
    static Result<AtomicWord> bind(std::span<std::byte> bytes, std::size_t offset);

    std::uint64_t load_acquire() const noexcept;
    void store_release(std::uint64_t value) noexcept;
    // Acquire-release on success, acquire on failure. Failure updates expected.
    bool compare_exchange(std::uint64_t& expected, std::uint64_t desired) noexcept;
    // Orders both the preceding body and effects following control publication.
    void publish_control(std::uint64_t value) noexcept;

  private:
    explicit AtomicWord(std::uint64_t* address) noexcept;
    std::uint64_t* _address;
  };

  // Full compiler/hardware ordering at mutation-gate acquisition and release.
  void native_gate_fence() noexcept;
} // namespace angaria::detail::mapped
