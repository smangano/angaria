#pragma once

#include <cstdint>

namespace angaria::detail
{
  inline constexpr std::uint64_t fair_initial_round = 1;

  // Older rows carry no allowance into a new round. Only the chosen row is
  // tagged with the current round when its first message spends one turn.
  inline constexpr std::uint64_t fair_allowance(std::uint64_t round, std::uint64_t budgetRound,
                                                std::uint64_t remainingBudget, std::uint8_t priority)
  {
    return budgetRound == round ? remainingBudget : priority;
  }
} // namespace angaria::detail
