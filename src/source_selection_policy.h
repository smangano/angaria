#pragma once

#include "angaria/descriptors.h"

#include <cstdint>

namespace angaria::detail
{
  constexpr bool uses_ranked_source_selection(SelectionPolicy selection)
  {
    return selection == SelectionPolicy::Strict || selection == SelectionPolicy::Fair;
  }

  constexpr bool supports_source_selection(SelectionPolicy selection)
  {
    return uses_ranked_source_selection(selection) || selection == SelectionPolicy::RoundRobin ||
           selection == SelectionPolicy::WeightedRandom;
  }

  constexpr bool valid_source_priority(SelectionPolicy selection, std::uint8_t priority)
  {
    return priority != 0 || selection == SelectionPolicy::Strict || selection == SelectionPolicy::RoundRobin;
  }
}
