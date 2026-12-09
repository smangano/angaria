#pragma once

#include "recorded_queue.h"
#include "runtime_state.h"

#include <map>
#include <memory>
#include <optional>

namespace angaria::detail
{
  struct RecordedProducerResources
  {
    recorded::ProducerLogPaths _paths;
    recorded::ProducerLogOptions _options;
  };

  struct EphemeralQueueResources
  {
    QueueId _queue{};
    SourceQueueSetId _source{};
    TaskId _producer{};
    TaskId _consumer{};
    std::uint64_t _capacity{};
    std::uint64_t _payloadBytes{};
  };

  Result<QueuePressureStatus> ephemeral_queue_pressure(const EphemeralQueueResources& options, SessionId session);

  // Built from the authoritative, validated Registry under its administrative
  // gate. Established endpoints retain this immutable catalog independently.
  struct RecordedSessionResources
  {
    std::shared_ptr<const RegistrySnapshot> _catalog;
    std::optional<TextPools> _textPools;
    std::shared_ptr<const std::vector<PayloadBinding>> _payloadBindings;
    std::map<TaskId, RecordedProducerResources> _producers;
    std::map<QueueId, recorded::RecordedQueueOptions> _queues;
    std::map<SourceQueueSetId, recorded::RecordedSourceOptions> _sources;
    std::map<QueueId, EphemeralQueueResources> _ephemeralQueues;
    std::map<SourceQueueSetId, QueueId> _ephemeralSources;
  };

  std::shared_ptr<const RecordedSessionResources> runtime_recorded_resources(RuntimeAccess& access, TaskClaim actor);
  void runtime_require_unsealed(RuntimeAccess& access);
} // namespace angaria::detail
