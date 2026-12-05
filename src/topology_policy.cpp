#include "topology_policy.h"

#include "ephemeral_geometry.h"
#include "runtime_state.h"
#include "source_selection_policy.h"
#include "topology_state.h"

#include <algorithm>

namespace angaria::detail
{
  QueuePolicy resolve_queue(const QueueDescriptor& descriptor, const SessionOptions& options,
                              bool allowLoss)
  {
    const auto capacity = descriptor._ringCapacity.value_or(options._defaults._ringCapacity);
    const auto delivery = descriptor._delivery.value_or(options._defaults._delivery);
    if (delivery == DeliveryPolicy::Ephemeral && descriptor._delivery == DeliveryPolicy::Ephemeral)
    {
      if (capacity == 0 || capacity > 65536)
      {
        runtime_fail(ErrorCode::InvalidArgument, "queue.ring_capacity", "An ephemeral Queue requires 1 through 65,536 slots");
      }
      if (!descriptor._ephemeralPayloadBytes || !ephemeral_region_bytes(capacity, *descriptor._ephemeralPayloadBytes))
      {
        runtime_fail(ErrorCode::InvalidArgument, "queue.ephemeral_payload_bytes",
                     "Ephemeral Queue payload and slot geometry must fit its shared-memory bound");
      }
      return QueuePolicy{capacity, delivery};
    }
    if (!mapped::ring_storage_bytes(capacity))
    {
      runtime_fail(ErrorCode::InvalidArgument, "queue.ring_capacity", "Queue ring geometry exceeds format bounds");
    }
    if (delivery != DeliveryPolicy::RecoverFromLog &&
        (delivery != DeliveryPolicy::AllowLoss || !allowLoss))
    {
      runtime_fail(ErrorCode::UnsupportedPolicy, "queue.delivery", "Queue delivery policy is not implemented by this native profile");
    }
    return QueuePolicy{capacity, delivery};
  }

  SourcePolicy resolve_source(const SourceQueueSetDescriptor& descriptor, const SessionOptions& options)
  {
    const auto selection = descriptor._selection.value_or(options._defaults._selection);
    const auto wait = descriptor._wait.value_or(options._defaults._wait);
    const auto acknowledgment = descriptor._acknowledgment.value_or(options._defaults._acknowledgment);
    if (acknowledgment != AcknowledgmentMode::Required && acknowledgment != AcknowledgmentMode::None)
    {
      runtime_fail(ErrorCode::InvalidArgument, "source_set.acknowledgment", "Unknown acknowledgment mode");
    }
    if (selection != SelectionPolicy::WeightedRandom && descriptor._randomSeed)
    {
      runtime_fail(ErrorCode::InvalidArgument, "source_set.random_seed", "A random seed requires weighted-random selection");
    }
    if (!supports_source_selection(selection) || !supports_source_wait(wait))
    {
      runtime_fail(ErrorCode::UnsupportedPolicy, "source_set.policy", "Source policy is not implemented by this native profile");
    }
    return SourcePolicy{selection, wait, acknowledgment};
  }

  void require_source_accepts_new_queue(const mapped::SourceDefinition& source, const TopologySnapshot& topology,
                                        DeliveryPolicy delivery)
  {
    if (source._state == EntityState::Active && (delivery == DeliveryPolicy::Ephemeral ||
        std::ranges::any_of(topology._queues, [&](const auto& queue)
        {
          const auto& descriptor = queue._definition._descriptor;
          return descriptor._sourceSet == source._id && descriptor._delivery == DeliveryPolicy::Ephemeral;
        })))
    {
      runtime_fail(ErrorCode::UnsupportedPolicy, "queue.source_set", "An active ephemeral Source has exactly one input");
    }
  }

  AcceptancePolicy resolve_publishing(const PublishingQueueSetDescriptor& descriptor, const SessionOptions& options)
  {
    const auto acceptance = descriptor._acceptance.value_or(options._defaults._acceptance);
    if (acceptance != AcceptancePolicy::AllDestinations && acceptance != AcceptancePolicy::Partial)
    {
      runtime_fail(ErrorCode::UnsupportedPolicy, "publishing_set.acceptance", "Publishing acceptance policy is not implemented by this native profile");
    }
    return acceptance;
  }
} // namespace angaria::detail
