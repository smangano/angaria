#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace angaria::benchmarks
{
  // 1-based message/cycle positions select actual transmitted lengths.
  inline constexpr std::array<std::size_t, 4> bounded_payload_lengths{64, 129, 511, 1024};

  inline constexpr std::size_t bounded_payload_length(std::uint64_t position) noexcept
  {
    return bounded_payload_lengths[(position - 1) % bounded_payload_lengths.size()];
  }
}
