#pragma once

#include "angaria/descriptors.h"
#include "angaria/results.h"

#include <cstddef>
#include <cstdint>
#include <span>

namespace angaria::detail
{
  constexpr bool compound_kind(FieldLogicalKind kind) noexcept
  {
    return kind == FieldLogicalKind::Array || kind == FieldLogicalKind::Tuple ||
           kind == FieldLogicalKind::RepeatingGroup;
  }

  inline constexpr unsigned max_compound_depth = 16;
  inline constexpr std::size_t repeating_group_count_bytes = sizeof(std::uint32_t);

  // Callers resolve the ordered references and validate local metadata before
  // computing the full byte width. Each supplied child already has an exact size.
  std::uint32_t compound_field_width(const FieldDescriptor& field,
                                     std::span<const FieldDescriptor* const> children, ErrorCode code);
  unsigned compound_field_depth(std::span<const unsigned> childDepths, ErrorCode code);
} // namespace angaria::detail
