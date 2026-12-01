// The pipes coordinate exact kill points; every message and gap is produced by
// the real mapped Source. SIGKILL bypasses normal Source/claim destruction.
#include "recorded_loss_fixture.h"
#include "recorded_progress_checkpoints.h"
#include "process_support.h"

#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <variant>

#include <unistd.h>

namespace
{
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;

  class PausedLoss final : public recorded::ProgressObserver
  {
  public:
    explicit PausedLoss(recorded::ProgressCheckpoint point) : _point(point)
    {
    }

    angaria::OperationResult checkpoint(recorded::ProgressCheckpoint point) override
    {
      if (_armed && point == _point)
      {
        _armed = false;
        support::report('R');
        support::wait_for_parent();
      }
      return std::monostate{};
    }

    bool _armed{};

  private:
    recorded::ProgressCheckpoint _point;
  };
}

int main(int argc, char** argv)
{
  using namespace angaria;
  using support::require_value;
  try
  {
    if (argc != 6)
    {
      throw std::runtime_error("usage: recorded_loss_worker directory acknowledgment layout operation checkpoint");
    }
    ::alarm(20);
    const bool acknowledged = std::string{argv[2]} == "required";
    const bool shared = std::string{argv[3]} == "shared";
    const std::string operation{argv[4]};
    const auto options = support::loss_source_options(argv[1], acknowledged, shared, operation == "marker");
    PausedLoss observer{support::progress_point(argv[5])};
    observer._armed = operation == "recover";
    auto source = require_value(recorded::RecordedSource::open(options, nullptr, &observer));
    if (operation == "recover")
    {
      throw std::runtime_error("Recovery did not visit the requested kill point");
    }
    support::report('O');
    support::report(require_value(source.claim())._incarnation);
    std::optional<DeliveryToken> token;
    if (operation != "gap")
    {
      const auto gap = std::get<DeliveryGap>(support::loss_result(source));
      support::report('G');
      support::report(&gap, sizeof(gap));
      if (operation == "ack" || operation == "release")
      {
        const auto delivery = std::get<Delivery>(support::loss_result(source));
        token = delivery._token;
        support::report('D');
        support::report(&*token, sizeof(*token));
      }
    }
    support::report('P');
    support::report(require_value(source.progress())._generation);
    support::wait_for_parent();
    observer._armed = true;
    if (operation == "ack")
    {
      require_value(source.acknowledge(*token, support::recorded_test_time(-17)));
    }
    else if (operation == "release")
    {
      require_value(source.release(*token));
    }
    else if (operation == "gap" || operation == "anchor" || operation == "marker")
    {
      (void)support::loss_result(source, support::recorded_test_time(-47));
    }
    else
    {
      throw std::runtime_error("Unknown loss-profile worker operation");
    }
    throw std::runtime_error("Operation did not visit the requested kill point");
  }
  catch (const std::exception& error)
  {
    std::cerr << "loss recovery worker: " << error.what() << '\n';
    return 1;
  }
}
