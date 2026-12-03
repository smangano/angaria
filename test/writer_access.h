#pragma once

#include "public_runtime.h"

namespace angaria::detail
{
  // Test-only access to deliberately pause writer operations and real appends.
  struct WriterAccess
  {
    static const std::shared_ptr<QueueWriterState>& state(const QueueWriter& writer)
    {
      return writer._state;
    }
  };
}
