#pragma once

#include "angaria/descriptors.h"

#include <cstdint>

namespace angaria::detail
{
  namespace mapped
  {
    struct SourceDefinition;
  }

  struct TopologySnapshot;

  struct QueuePolicy
  {
    std::uint64_t _capacity{};
    DeliveryPolicy _delivery{};
  };

  struct SourcePolicy
  {
    SelectionPolicy _selection{};
    WaitPolicy _wait{};
    AcknowledgmentMode _acknowledgment{AcknowledgmentMode::Required};
  };

  inline bool supports_ephemeral_source(const SourceQueueSetDescriptor& descriptor) noexcept
  {
    return descriptor._selection == SelectionPolicy::Strict && descriptor._wait == WaitPolicy::Spin &&
           descriptor._acknowledgment == AcknowledgmentMode::None;
  }

  constexpr bool supports_source_wait(WaitPolicy policy) noexcept
  {
#if defined(__linux__)
    return policy == WaitPolicy::Spin || policy == WaitPolicy::EventFd;
#else
    return policy == WaitPolicy::Spin;
#endif
  }

  // Registration and file preflight share effective policy resolution and the
  // native support boundary. These functions throw the private RuntimeFailure.
  QueuePolicy resolve_queue(const QueueDescriptor& descriptor, const SessionOptions& options,
                              bool allowLoss);
  SourcePolicy resolve_source(const SourceQueueSetDescriptor& descriptor, const SessionOptions& options);
  void require_source_accepts_new_queue(const mapped::SourceDefinition& source, const TopologySnapshot& topology,
                                        DeliveryPolicy delivery);
  AcceptancePolicy resolve_publishing(const PublishingQueueSetDescriptor& descriptor,
                                        const SessionOptions& options);
} // namespace angaria::detail
