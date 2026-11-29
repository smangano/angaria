#pragma once

#include <cstdint>

namespace angaria::detail
{
  // SplitMix64 intentionally wraps state and products modulo 2^64.
  constexpr std::uint64_t splitmix64_next(std::uint64_t& state)
  {
    state += 0x9e3779b97f4a7c15ULL;
    auto mixed = state;
    mixed = (mixed ^ (mixed >> 30)) * 0xbf58476d1ce4e5b9ULL;
    mixed = (mixed ^ (mixed >> 27)) * 0x94d049bb133111ebULL;
    return mixed ^ (mixed >> 31);
  }

  // A caller supplies the positive total weight of a fixed ready set. Keep
  // every rejected draw in the proposed state, even when a later draw wins.
  constexpr std::uint64_t weighted_random_bucket(std::uint64_t& proposedState, std::uint64_t totalWeight)
  {
    // Unsigned subtraction gives (2^64 - totalWeight), whose remainder
    // equals 2^64 mod totalWeight without representing 2^64.
    const auto threshold = (std::uint64_t{0} - totalWeight) % totalWeight;
    for (;;)
    {
      const auto output = splitmix64_next(proposedState);
      if (output >= threshold)
      {
        return output % totalWeight;
      }
    }
  }
}
