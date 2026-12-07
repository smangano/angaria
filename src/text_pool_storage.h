#pragma once

#include "angaria/descriptors.h"
#include "angaria/text_pools.h"

#include <cstdint>
#include <filesystem>
#include <string_view>

namespace angaria::detail
{
  struct TextPoolAccess
  {
    static OperationResult create(const std::filesystem::path& directory, SessionId session,
                                  const CapacityLimits& limits);
    static Result<TextPools> open(const std::filesystem::path& directory, SessionId session,
                                  const CapacityLimits& limits, bool writable = true);
    static std::uint32_t require_symbol_ordinal(const TextPools& pools, std::string_view text);
    static std::uint64_t require_string_ordinal(const TextPools& pools, std::string_view text);
    static void require_valid_symbol_ordinal(const TextPools& pools, std::uint32_t ordinal, std::uint32_t maxCharacters);
    static void require_valid_string_ordinal(const TextPools& pools, std::uint64_t ordinal, std::uint32_t maxBytes);
    // Returned views borrow immutable mapped text for the handle's lifetime.
    static std::string_view symbol_text(const TextPools& pools, std::uint32_t ordinal, std::uint32_t maxCharacters);
    static std::string_view string_text(const TextPools& pools, std::uint64_t ordinal, std::uint32_t maxBytes);
  };
}
