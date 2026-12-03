#pragma once

#include "source_runtime_state.h"

namespace angaria::detail
{
  // Test-only access to the admitted Source for synchronization and fault
  // injection. Application code uses the public SourceQueueSet handle.
  struct SourceAccess
  {
    static const std::shared_ptr<SourceQueueSetState>& state(const SourceQueueSet& source)
    {
      return source._state;
    }
  };
}
