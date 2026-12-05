#pragma once

#include "angaria/detail/checked_arithmetic.h"

namespace angaria::detail
{
  inline constexpr std::uint64_t ephemeral_header_bytes = 256;
  inline constexpr std::uint64_t ephemeral_slot_header_bytes = 64;
  inline constexpr std::uint64_t ephemeral_alignment = 64;
  inline constexpr std::uint64_t max_ephemeral_region_bytes = 64 * 1024 * 1024;

  constexpr std::optional<std::uint64_t> ephemeral_slot_bytes(std::uint64_t payload) noexcept
  {
    const auto bytes = checked_add(ephemeral_slot_header_bytes, payload);
    return bytes ? checked_align(*bytes, ephemeral_alignment) : std::nullopt;
  }

  constexpr std::optional<std::uint64_t> ephemeral_region_bytes(
      std::uint64_t capacity, std::uint64_t payload) noexcept
  {
    if (capacity == 0 || capacity > 65536 || payload == 0)
    {
      return std::nullopt;
    }
    const auto stride = ephemeral_slot_bytes(payload);
    const auto body = stride ? checked_multiply(capacity, *stride) : std::nullopt;
    const auto bytes = body ? checked_add(ephemeral_header_bytes, *body) : std::nullopt;
    return bytes && *bytes <= max_ephemeral_region_bytes ? bytes : std::nullopt;
  }
}
