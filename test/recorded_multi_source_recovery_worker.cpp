// Pipes report only checkpoint barriers and tokens; all messages use the real
// mapped Source. SIGKILL deliberately bypasses its destructor and close path.
#include "recorded_multi_source_recovery_fixture.h"
#include "process_support.h"
#include "recorded_progress_checkpoints.h"

#include <iostream>
#include <string>
#include <unistd.h>

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;
  using support::require_value;

  using support::progress_point;

  class PausedProgress final : public recorded::ProgressObserver
  {
  public:
    explicit PausedProgress(recorded::ProgressCheckpoint point) : _point(point)
    {
    }

    OperationResult checkpoint(recorded::ProgressCheckpoint point) override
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

  class PausedHint final : public recorded::RecordedQueueObserver
  {
  public:
    explicit PausedHint(recorded::RecordedQueueCheckpoint point) : _point(point)
    {
    }

    OperationResult checkpoint(recorded::RecordedQueueCheckpoint point) override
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
    recorded::RecordedQueueCheckpoint _point;
  };
}

int main(int argc, char** argv)
{
  try
  {
    if (argc != 6 && argc != 8)
    {
      throw std::runtime_error("usage: multi_source_worker directory selection layout operation checkpoint [sessionHigh sessionLow]");
    }
    ::alarm(20);
    const std::string policy{argv[2]};
    const auto selection = policy == "strict" ? SelectionPolicy::Strict :
        policy == "fair" ? SelectionPolicy::Fair :
        policy == "weighted_random" ? SelectionPolicy::WeightedRandom : SelectionPolicy::RoundRobin;
    const bool shared = std::string{argv[3]} == "shared";
    const std::string operation{argv[4]};
    const bool none = operation == "none-before-credit" || operation == "none-after-credit";
    auto options = support::recovery_source_options(argv[1], selection, shared,
        SessionId{0x0102030405060708, 0x1112131415161718}, !none);
    if (argc == 8)
    {
      const SessionId session{std::stoull(argv[6]), std::stoull(argv[7])};
      options = support::recovery_source_options(argv[1], selection, shared, session, !none);
    }
    const bool hint = operation == "credit" || operation == "credit-after" ||
        operation == "ack-hint" || operation == "ack-hint-after" || none;
    PausedProgress progress{hint ? recorded::ProgressCheckpoint::PartialImage : progress_point(argv[5])};
    PausedHint queue{operation == "ack-hint" ? recorded::RecordedQueueCheckpoint::AcknowledgmentBeforeHint :
        operation == "ack-hint-after" ? recorded::RecordedQueueCheckpoint::AcknowledgmentAfterHint :
        operation == "credit-after" || operation == "none-after-credit" ? recorded::RecordedQueueCheckpoint::DeliveryAfterCredit :
        recorded::RecordedQueueCheckpoint::DeliveryBeforeCredit};
    progress._armed = operation == "recover" || operation == "attach";
    auto source = require_value(recorded::RecordedSource::open(options, &queue, &progress));
    if (progress._armed || operation == "recover" || operation == "attach")
    {
      throw std::runtime_error("Recovery did not visit its requested checkpoint");
    }
    support::report('O');
    support::report(require_value(source.claim())._incarnation);
    if (none)
    {
      support::report('P');
      support::report(require_value(source.progress())._generation);
      support::wait_for_parent();
      queue._armed = true;
      (void)require_value(source.try_receive(support::recorded_test_time(-23)));
      throw std::runtime_error("Unacknowledged receive did not visit its requested credit checkpoint");
    }
    const auto first = support::recovery_delivery(source, support::recorded_test_time(-31));
    require_value(source.acknowledge(first._token, support::recorded_test_time(-29)));
    support::report('D');
    support::report(&first._token, sizeof(first._token));
    std::optional<Delivery> existing;
    if (operation != "issue" && operation != "credit" && operation != "credit-after")
    {
      existing = support::recovery_delivery(source);
      support::report('D');
      support::report(&existing->_token, sizeof(existing->_token));
      if (operation == "fair-reset")
      {
        // Both inputs have a one-message quota and a second message ready.
        // Complete both first-round turns, then stop during the reset issuance.
        require_value(source.acknowledge(existing->_token, support::recorded_test_time(-29)));
      }
    }
    support::report('P');
    support::report(require_value(source.progress())._generation);
    support::wait_for_parent();
    progress._armed = !hint;
    queue._armed = hint;
    if (operation == "issue" || operation == "credit" || operation == "credit-after" || operation == "fair-reset")
    {
      (void)support::recovery_delivery(source);
    }
    else if (operation == "ack" || operation == "ack-hint" || operation == "ack-hint-after")
    {
      require_value(source.acknowledge(existing->_token, support::recorded_test_time(-17)));
    }
    else if (operation == "release")
    {
      require_value(source.release(existing->_token));
    }
    else if (operation == "close")
    {
      require_value(source.close());
    }
    else
    {
      throw std::runtime_error("Unknown multi-input worker operation");
    }
    throw std::runtime_error("Operation did not visit its requested checkpoint");
  }
  catch (const std::exception& error)
  {
    std::cerr << "multi-input recovery worker: " << error.what() << '\n';
    return 1;
  }
}
