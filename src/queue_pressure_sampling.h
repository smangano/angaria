#pragma once

#include <cstdint>

namespace angaria::detail
{
  enum class CreditSampleState
  {
    Stable,
    Busy,
    Retired
  };

  struct CreditSample
  {
    CreditSampleState _state;
    std::uint64_t _returned{};
  };

  // Bracket the accepted cut with two reads of the same monotonic credit
  // word. Capture returns false when the live generation has retired.
  template <typename ReadCredit, typename CaptureAccepted>
  CreditSample sample_credit(ReadCredit&& read, CaptureAccepted&& capture)
  {
    for (unsigned attempt = 0; attempt != 4; ++attempt)
    {
      const auto returned = read();
      if (!capture())
      {
        return {CreditSampleState::Retired};
      }
      if (returned == read())
      {
        return {CreditSampleState::Stable, returned};
      }
    }
    return {CreditSampleState::Busy};
  }
}
