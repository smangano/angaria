#pragma once

#include "angaria/runtime.h"

#include <filesystem>
#include <string_view>

namespace trading
{
  angaria::OperationResult run_role(angaria::Session& session, std::string_view role,
                                    const std::filesystem::path& auditPath);
}
