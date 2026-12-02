#pragma once

#include "public_runtime_storage.h"

namespace angaria::detail
{
  // Called while this Task's producer mutex is held. Initial binding performs
  // administrative validation once; established messaging never opens a gate.
  std::shared_ptr<recorded::ProducerLog> runtime_producer_log(const std::shared_ptr<TaskState>& task, bool admit = true);
  std::shared_ptr<const RecordedSessionResources> runtime_task_resources(const std::shared_ptr<TaskState>& task,
      std::optional<QueueId> queue = {}, std::optional<SourceQueueSetId> source = {},
      std::optional<PublishingQueueSetId> publishing = {}, bool admit = true);
  std::optional<recorded::PublicationRecordView> runtime_recorded_publication(const std::shared_ptr<TaskState>& task,
      PublicationId publication);
} // namespace angaria::detail
