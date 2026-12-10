#pragma once

#include "coordination_descriptor.h"

#include <filesystem>
#include <memory>

namespace angaria::detail
{
  // The listener owns a fork-managed duplicate of the shared-memory descriptor.
  // The caller serializes publication and stale-node reclamation for this broker
  // identity with the Session gate and owns the private socket directory.
  class EphemeralBroker
  {
  public:
    ~EphemeralBroker();

    EphemeralBroker(const EphemeralBroker&) = delete;
    EphemeralBroker& operator=(const EphemeralBroker&) = delete;

  private:
    struct State;
    friend Result<std::unique_ptr<EphemeralBroker>> open_ephemeral_broker(
        const std::filesystem::path& path, int sharedMemoryFd);
    explicit EphemeralBroker(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> _state;
  };

  // The pathname must be absolute and fit one native Unix socket address.
  Result<std::unique_ptr<EphemeralBroker>> open_ephemeral_broker(
      const std::filesystem::path& path, int sharedMemoryFd);

  // A successful empty result means the endpoint was missing, refused the
  // connection, or closed before sending a descriptor. The caller authenticates
  // the Queue identity and geometry before interpreting any shared state.
  Result<std::unique_ptr<mapped::CoordinationDescriptor>> import_ephemeral_descriptor(
      const std::filesystem::path& path);
}
