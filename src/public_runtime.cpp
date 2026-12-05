#include "public_runtime.h"
#include "registry_access.h"
#include "topology_state.h"

#include <mutex>
#include <optional>
#include <utility>

namespace angaria::detail
{
  std::shared_ptr<const RecordedSessionResources> runtime_task_resources(const std::shared_ptr<TaskState>& task,
      std::optional<QueueId> queue, std::optional<SourceQueueSetId> source,
      std::optional<PublishingQueueSetId> publishing, bool admit, bool ephemeral)
  {
    runtime_check_messaging_owner(task);
    std::lock_guard lock(task->_endpointMutex);
    if (!task->_recordedResources)
    {
      RuntimeAccess access(task->_session);
      runtime_check_task(access, task);
      if (queue || source || publishing)
      {
        const auto topology = runtime_topology(access);
        if (queue)
        {
          const auto& selected = require_registered_entity(topology._queues, *queue, "writer.queue");
          if (selected._definition._descriptor._producer != task->_claim._task)
          {
            runtime_fail(ErrorCode::WrongOwner, "writer.queue", "Task does not own this Queue");
          }
          if (selected._definition._state != EntityState::Active)
          {
            runtime_fail(ErrorCode::NotActive, "writer.queue", "Queue is not Active");
          }
          if ((selected._definition._descriptor._delivery == DeliveryPolicy::Ephemeral) != ephemeral)
          {
            runtime_fail(ephemeral ? ErrorCode::UnsupportedPolicy : ErrorCode::NotActive,
                         "writer.queue", "Use the writer for the configured Queue transport profile");
          }
        }
        if (source)
        {
          const auto& selected = require_registered_entity(topology._sources, *source, "source.id");
          if (selected._definition._descriptor._owner != task->_claim._task)
          {
            runtime_fail(ErrorCode::WrongOwner, "source.owner", "Task does not own this Source");
          }
          if (selected._definition._state != EntityState::Active)
          {
            runtime_fail(ErrorCode::NotActive, "source.state", "Source is not Active");
          }
          if (selected._definition._members.empty())
          {
            runtime_fail(ErrorCode::NotActive, "source.members", "Source requires at least one Active input");
          }
          const auto& first = require_registered_entity(topology._queues, selected._definition._members.front(),
                                                        "source.members");
          if ((first._definition._descriptor._delivery == DeliveryPolicy::Ephemeral) != ephemeral)
          {
            runtime_fail(ephemeral ? ErrorCode::UnsupportedPolicy : ErrorCode::NotActive,
                         "source.members", "Use the Source endpoint for the configured Queue transport profile");
          }
        }
        if (publishing)
        {
          const auto& selected = require_registered_entity(topology._publishing, *publishing, "publishing.id");
          const auto& definition = selected._definition;
          if (definition._descriptor._owner != task->_claim._task)
          {
            runtime_fail(ErrorCode::WrongOwner, "publishing.owner", "Task does not own this Publishing set");
          }
          if (definition._state != EntityState::Active)
          {
            runtime_fail(ErrorCode::NotActive, "publishing.state", "Publishing set is not Active");
          }
        }
      }
      task->_recordedResources = runtime_recorded_resources(access, admit ? task->_claim : TaskClaim{});
    }
    return task->_recordedResources;
  }

  std::shared_ptr<recorded::ProducerLog> runtime_producer_log(const std::shared_ptr<TaskState>& task, bool admit)
  {
    // Callers have checked ownership before taking this Task's producer mutex.
    // Their retained Task keeps its lease alive throughout the operation.
    if (!task->_producerLog)
    {
      const auto resources = runtime_task_resources(task, {}, {}, {}, admit);
      const auto found = resources->_producers.find(task->_claim._task);
      if (found == resources->_producers.end())
      {
        runtime_fail(ErrorCode::NotActive, "task.producer", "Configure an outgoing Queue before issuing publications");
      }
      task->_producerLog = std::make_shared<recorded::ProducerLog>(runtime_value(
          recorded::ProducerLog::open_writer(found->second._paths, found->second._options, nullptr, task->_claim)));
    }
    return task->_producerLog;
  }

  std::optional<recorded::PublicationRecordView> runtime_recorded_publication(const std::shared_ptr<TaskState>& task,
      PublicationId publication)
  {
    const auto log = runtime_producer_log(task, false);
    const auto reference = runtime_value(log->lookup(publication));
    return reference ? std::optional{runtime_value(log->view(*reference))} : std::nullopt;
  }
} // namespace angaria::detail
