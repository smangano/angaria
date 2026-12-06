#pragma once

#include "angaria/results.h"

#include <cstddef>
#include <memory>
#include <string_view>

namespace re2
{
  class RE2;
}

namespace angaria::detail
{
  inline constexpr std::size_t max_field_pattern_bytes = 1024;

  bool matches_field_pattern(const re2::RE2& pattern, std::string_view text);
  std::shared_ptr<const re2::RE2> compile_field_pattern(std::string_view pattern, ErrorCode code);
  void validate_field_pattern(std::string_view pattern, ErrorCode code);
}
