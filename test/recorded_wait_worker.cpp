#include "angaria/runtime.h"
#include "native_process.h"
#include "recorded_wait_fixture.h"

#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace
{
  using namespace angaria;
  namespace support = angaria::test_support;
  namespace recorded = angaria::detail::recorded;

  class PauseAfterCommit final : public recorded::RecordedQueueObserver
  {
  public:
    OperationResult checkpoint(recorded::RecordedQueueCheckpoint point) override
    {
      if (point == recorded::RecordedQueueCheckpoint::CommittedBeforeHint)
      {
        support::stop_for_kill();
      }
      return std::monostate{};
    }
  };

  void publish(Session& session, std::string_view name, std::uint64_t count)
  {
    auto task = support::require_value(session.attach_task("Producer" + std::string{name}));
    auto writer = support::require_value(task.open_writer("Queue" + std::string{name}));
    const auto schema = support::require_value(session.registry().find_message("Sample", 1));
    auto codec = support::require_value(BinaryPayloadCodec::from_registry(session.registry(), schema, 64));
    support::report('O');
    for (std::uint64_t sequence = 1; sequence <= count; ++sequence)
    {
      support::wait_for_parent();
      const auto payload = support::require_value(codec.encode({static_cast<std::int64_t>(sequence)}));
      const auto id = support::require_value(task.next_publication_id());
      MessageHeader header;
      header._schema = schema;
      header._payloadBytes = payload.size();
      const auto sent = support::require_value(writer.send(id, MessageView{header, payload}));
      if (sent._status != AcceptanceStatus::Accepted)
      {
        throw std::runtime_error("Independent producer did not accept the test publication");
      }
      support::report('S');
    }
  }
}

int main(int argc, char** argv)
{
  try
  {
    if (argc == 5 && std::string_view{argv[1]} == "crash-publisher")
    {
      const SessionId session{std::stoull(argv[3]), std::stoull(argv[4])};
      const auto options = support::wait_crash_options(argv[2], session);
      PauseAfterCommit observer;
      auto producer = support::require_value(recorded::RecordedProducer::open(options._inputs[1], &observer));
      support::report('O');
      support::wait_for_parent();
      support::send_recovery_value(producer, options._inputs[1], 42);
      throw std::runtime_error("Real append did not pause before notification");
    }
    if (argc < 3)
    {
      return 2;
    }
    auto session = support::require_value(Session::attach(argv[2]));
    if (argc == 5 && std::string_view{argv[1]} == "producer")
    {
      publish(session, argv[3], std::stoull(argv[4]));
      return 0;
    }
    if (argc == 3 && std::string_view{argv[1]} == "consumer")
    {
      auto task = support::require_value(session.attach_task("Receiver"));
      auto source = support::require_value(task.open_source_set("Inputs"));
      support::report('O');
      support::report(task.claim()._incarnation);
      support::wait_for_parent();
      return 0;
    }
    return 2;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
