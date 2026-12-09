#pragma once

#include "recorded_multi_source_recovery_fixture.h"

namespace angaria::test_support
{
  // Private admission lets the exec worker stop the real append at an exact
  // transport checkpoint in the commit-before-notify crash case.
  inline detail::recorded::RecordedSourceOptions wait_crash_options(
      const std::filesystem::path& directory, SessionId session)
  {
    auto options = recovery_source_options(directory, SelectionPolicy::RoundRobin, false, session);
    for (auto& input : options._inputs)
    {
      input._wait = WaitPolicy::EventFd;
      edit_recorded_catalog(input)._sources.front()._descriptor._wait = WaitPolicy::EventFd;
    }
    return options;
  }
}
