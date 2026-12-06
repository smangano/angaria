#pragma once

#include "angaria/descriptors.h"
#include "angaria/text_pools.h"

#include <filesystem>

namespace angaria::detail
{
  struct TextPoolAccess
  {
    static OperationResult create(const std::filesystem::path& directory, SessionId session,
                                  const CapacityLimits& limits);
    static Result<TextPools> open(const std::filesystem::path& directory, SessionId session,
                                  const CapacityLimits& limits, bool writable = true);
  };
}
