#pragma once

// Private process-fault fixture. It supplies the frozen bindings directly;
// application setup and TOML admission are covered by the public API suites.
#include "recorded_multi_source_recovery_fixture.h"

#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <vector>

namespace angaria::test_support
{
  inline detail::recorded::RecordedSourceOptions loss_source_options(
      const std::filesystem::path& directory, bool acknowledged, bool sharedProducer, bool markerOnly = false)
  {
    auto source = recovery_source_options(directory,
        markerOnly ? SelectionPolicy::Strict : SelectionPolicy::RoundRobin, sharedProducer,
        {0x0102030405060708, 0x1112131415161718}, acknowledged);
    auto catalog = *source._inputs.front()._catalog;
    catalog._queues[0]._descriptor._delivery = DeliveryPolicy::AllowLoss;
    if (markerOnly)
    {
      // Input 1 starts empty, then becomes ready after input 0 reports its gap.
      // Strict priority forces notification settlement on a different input.
      catalog._queues[1]._descriptor._priority = 2;
    }
    for (std::size_t input = 0; input < source._inputs.size(); ++input)
    {
      source._inputs[input]._catalog = std::make_shared<const RegistrySnapshot>(catalog);
      source._inputs[input]._delivery = input == 0 ? DeliveryPolicy::AllowLoss : DeliveryPolicy::RecoverFromLog;
      source._inputs[input]._priority = catalog._queues[input]._descriptor._priority;
    }
    return source;
  }

  inline detail::recorded::ProgressOptions loss_progress_options(
      const detail::recorded::RecordedSourceOptions& source)
  {
    auto progress = recovery_progress_options(source);
    for (std::size_t input = 0; input < source._inputs.size(); ++input)
    {
      progress._bindings[input]._delivery = source._inputs[input]._delivery;
    }
    return progress;
  }

  inline detail::recorded::RecordedReceive loss_result(detail::recorded::RecordedSource& source,
      UtcTimestamp when = recorded_test_time(-23))
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{2};
    do
    {
      auto received = require_value(source.try_receive(when));
      if (received)
      {
        return std::move(*received);
      }
    } while (std::chrono::steady_clock::now() < deadline);
    throw std::runtime_error("Expected a ready loss-profile result within the probe deadline");
  }

  inline std::vector<std::byte> loss_descriptor_bytes(const detail::recorded::RecordedQueueOptions& input)
  {
    auto file = require_value(detail::mapped::NativeFile::open_existing(
        input._connectionPath, detail::mapped::FileAccess::ReadOnly));
    // The descriptor reservation starts after the 4096-byte control prefix.
    // Native control words are observed separately with the atomic helpers.
    std::vector<std::byte> bytes(static_cast<std::size_t>(input._capacity * 64));
    require_value(file.read_exact(4096, bytes));
    return bytes;
  }
}
