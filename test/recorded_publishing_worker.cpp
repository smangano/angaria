// This exec peer sends through the real sealed Publishing endpoint. Pipes
// report the fault boundary and outcome; message bytes use the mapped log.
#include "process_support.h"
#include "recorded_publishing_fixture.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <variant>

#include <unistd.h>

namespace
{
  using namespace angaria;
  namespace recorded = angaria::detail::recorded;
  namespace support = angaria::test_support;

  using Stop = std::variant<recorded::ProducerLogCheckpoint, recorded::RecordedQueueCheckpoint>;

  Stop checkpoint_named(std::string_view name)
  {
    using Log = recorded::ProducerLogCheckpoint;
    using Queue = recorded::RecordedQueueCheckpoint;
    if (name == "partial")
    {
      return Log::PartialMaterialization;
    }
    if (name == "before-commit")
    {
      return Log::BeforeCommit;
    }
    if (name == "after-commit")
    {
      return Log::AfterCommit;
    }
    if (name == "before-hint")
    {
      return Queue::CommittedBeforeHint;
    }
    if (name == "before-stamp")
    {
      return Queue::DescriptorBeforeStamp;
    }
    if (name == "first-hint")
    {
      return Queue::DescriptorPublished;
    }
    if (name == "before-scan")
    {
      return Log::RecoveryBeforeScan;
    }
    throw std::invalid_argument("Unknown Publishing worker checkpoint");
  }

  class PausedPublishing final : public recorded::RecordedQueueObserver
  {
  public:
    explicit PausedPublishing(Stop point) : _point(point)
    {
    }

    OperationResult checkpoint(recorded::ProducerLogCheckpoint point) override
    {
      return pause_at(point);
    }

    OperationResult checkpoint(recorded::RecordedQueueCheckpoint point) override
    {
      return pause_at(point);
    }

  private:
    OperationResult pause_at(Stop point)
    {
      if (!_paused && _point == point)
      {
        _paused = true;
        support::report('R');
        support::wait_for_parent();
      }
      return std::monostate{};
    }

    Stop _point;
    bool _paused{};
  };

  void run(int argc, char** argv)
  {
    if (argc != 5 && argc != 7)
    {
      throw std::invalid_argument("usage: recorded_publishing_worker directory policy operation stop [original-incarnation original-sequence]");
    }
    const std::string_view policy{argv[2]};
    const std::string_view operation{argv[3]};
    const std::string_view stop{argv[4]};
    const bool opaque = policy == "all-opaque";
    if ((policy != "all" && policy != "all-loss" && policy != "partial" && policy != "partial-loss" && !opaque) ||
        (operation != "publish" && operation != "retry" && operation != "recover") ||
        (operation == "retry") != (argc == 7) ||
        (operation == "recover") != (stop == "before-scan"))
    {
      throw std::invalid_argument("Invalid Publishing worker policy, operation or stop");
    }
    const auto acceptance = policy.starts_with("all") ? AcceptancePolicy::AllDestinations : AcceptancePolicy::Partial;
    const auto delivery = policy.ends_with("-loss") ? DeliveryPolicy::AllowLoss : DeliveryPolicy::RecoverFromLog;
    const auto profile = opaque ? PayloadProfile::BoundedBytes : PayloadProfile::FixedBinary;
    const support::RecordedPublishingFixture fixture(std::filesystem::path{argv[1]}, acceptance, 1, delivery, profile);
    PausedPublishing observer(checkpoint_named(stop));
    const auto log = fixture.open_writer(&observer);
    const auto claim = support::require_value(log->claim());
    if (operation == "recover")
    {
      support::report('O');
      support::report(claim._incarnation);
      support::report(std::uint64_t{0});
      return;
    }

    auto publisher = fixture.open_publisher(log, &observer);
    const auto publication = operation == "retry" ?
        PublicationId{{claim._session, claim._task, std::stoull(argv[5])}, std::stoull(argv[6])} :
        support::require_value(log->next_publication_id());
    support::report('O');
    support::report(claim._incarnation);
    support::report(publication._sequence);
    std::array<DestinationOutcome, support::recorded_publishing_routes.size()> rows;
    PublicationStatus status;
    if (operation == "retry")
    {
      // Request the rejected subset in the opposite order of the snapshot.
      const std::array subset{support::recorded_publishing_routes[2], support::recorded_publishing_routes[1]};
      status = support::require_value(publisher.retry(publication, subset, rows));
    }
    else if (opaque)
    {
      status = support::require_value(publisher.publish(publication,
          support::recorded_publishing_opaque_message(fixture.queue(0)), rows));
    }
    else
    {
      const auto& route = fixture.queue(0);
      const auto codec = support::recorded_queue_codec(route);
      const auto bytes = support::recorded_queue_payload(codec, support::recorded_publishing_test_value);
      status = support::require_value(publisher.publish(publication, support::recorded_queue_message(route, bytes), rows));
    }
    support::report('A');
    support::report(static_cast<std::uint64_t>(status));
    for (const auto& row : rows)
    {
      support::report(row._queueSequence.value_or(0));
    }
  }
} // namespace

int main(int argc, char** argv)
{
  try
  {
    ::alarm(15);
    run(argc, argv);
  }
  catch (const std::exception& error)
  {
    std::cerr << "recorded Publishing worker: " << error.what() << '\n';
    return 1;
  }
}
