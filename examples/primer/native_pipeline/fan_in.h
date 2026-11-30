#pragma once

#include "angaria/results.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <string_view>

namespace native_pipeline
{
  inline constexpr std::array<std::string_view, 3> feed_names{"FeedA", "FeedB", "FeedC"};
  inline constexpr std::array<std::string_view, 3> tick_queues{"TicksA", "TicksB", "TicksC"};

  angaria::OperationResult initialize_fan_in(const std::filesystem::path& configuration);
  angaria::OperationResult publish_fan_in(const std::filesystem::path& configuration,
      std::uint32_t input, std::uint32_t first, std::uint32_t count, bool hold);
  angaria::OperationResult consume_fan_in(const std::filesystem::path& configuration,
      std::uint32_t count, std::string_view hold);
  angaria::OperationResult inspect_fan_in_progress(const std::filesystem::path& configuration,
      std::uint32_t input);
  angaria::OperationResult replay_fan_in(const std::filesystem::path& configuration);
}
