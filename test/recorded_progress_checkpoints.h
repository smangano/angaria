#pragma once

// Shared checkpoint vocabulary for private process-fault workers. Each worker
// still owns when to arm, stop or kill a particular operation.
#include "recorded_progress.h"

#include <array>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace angaria::test_support
{
  inline detail::recorded::ProgressCheckpoint progress_point(std::string_view name)
  {
    using Point = detail::recorded::ProgressCheckpoint;
    constexpr std::array values{
        std::pair{"partial-image", Point::PartialImage}, std::pair{"image", Point::ImageWritten},
        std::pair{"before-selector", Point::BeforeSelector}, std::pair{"selector", Point::SelectorPublished},
        std::pair{"partial-receipt", Point::PartialReceipt}, std::pair{"receipt", Point::ReceiptInstalled},
        std::pair{"partial-input", Point::PartialInput}, std::pair{"input", Point::InputInstalled},
        std::pair{"partial-group", Point::PartialGroup}, std::pair{"group", Point::GroupInstalled},
        std::pair{"partial-source", Point::PartialSource}, std::pair{"source", Point::SourceInstalled},
        std::pair{"partial-gap", Point::PartialGap}, std::pair{"gap", Point::GapInstalled},
        std::pair{"before-applied", Point::BeforeApplied}, std::pair{"applied", Point::AppliedPublished}};
    for (const auto& [text, point] : values)
    {
      if (name == text)
      {
        return point;
      }
    }
    throw std::runtime_error("Unknown progress stop boundary");
  }
}
