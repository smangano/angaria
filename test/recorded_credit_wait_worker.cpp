// Independent IPC roles for producer credit qualification. The test pipes
// coordinate execution and save an ID before a producer can accept it.
#include "angaria/runtime.h"
#include "native_process.h"
#include "public_wait_frame_fixture.h"
#include "result_helpers.h"
#include "source_access.h"
#include "writer_access.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  using namespace std::chrono_literals;
  namespace support = angaria::test_support;
  namespace recorded = angaria::detail::recorded;
  using support::require_value;

  class KillBoundary final : public recorded::RecordedQueueObserver
  {
  public:
    explicit KillBoundary(recorded::ProducerLogCheckpoint point) : _publication(point)
    {
    }

    explicit KillBoundary(std::optional<recorded::RecordedQueueCheckpoint> point) : _credit(point)
    {
    }

    OperationResult checkpoint(recorded::ProducerLogCheckpoint point) override
    {
      if (_publication == point)
      {
        support::stop_for_kill();
      }
      return std::monostate{};
    }

    OperationResult checkpoint(recorded::RecordedQueueCheckpoint point) override
    {
      if (_credit == point)
      {
        support::stop_for_kill();
      }
      return std::monostate{};
    }

  private:
    std::optional<recorded::ProducerLogCheckpoint> _publication;
    std::optional<recorded::RecordedQueueCheckpoint> _credit;
  };

  void produce_until_killed(Session& session, recorded::ProducerLogCheckpoint point)
  {
    KillBoundary observer{point};
    auto producer = require_value(session.attach_task("Producer1"));
    auto writer = require_value(producer.open_writer("Queue1"));
    const auto schema = require_value(session.registry().find_message("Sample", 1));
    auto codec = require_value(BinaryPayloadCodec::from_registry(session.registry(), schema, 64));
    auto bytes = require_value(codec.encode({std::int64_t{31}}));
    MessageHeader header;
    header._schema = schema;
    header._payloadBytes = bytes.size();
    const auto id = require_value(producer.next_publication_id());
    detail::WriterAccess::state(writer)->_producer.set_observer(&observer);
    support::report('O');
    support::report(&id, sizeof(id));
    support::wait_for_parent();
    (void)require_value(writer.send_wait(id, MessageView{header, bytes}, 2s));
    throw std::runtime_error("Bounded append did not pause at its commit checkpoint");
  }

  void consume(Session& session, std::uint64_t count, bool deferAcknowledgment,
               std::optional<recorded::RecordedQueueCheckpoint> point = {})
  {
    KillBoundary observer{point};
    auto receiver = require_value(session.attach_task("Receiver"));
    auto source = require_value(receiver.open_source_set("Inputs"));
    if (point)
    {
      auto& state = *detail::SourceAccess::state(source);
      const auto resources = detail::runtime_task_resources(state._task, {}, source.id());
      require_value(state._consumer.close());
      state._consumer = require_value(recorded::RecordedSource::open(resources->_sources.at(source.id()),
          &observer, nullptr, state._reservation->_claim));
    }
    support::report('O');
    for (std::uint64_t index = 0; index != count; ++index)
    {
      support::wait_for_parent();
      const auto received = source.receive(2s);
      if (const auto* delivery = std::get_if<Delivery>(&received))
      {
        if (deferAcknowledgment)
        {
          support::report('D');
          support::wait_for_parent();
        }
        require_value(source.acknowledge(delivery->_token));
        support::report(deferAcknowledgment ? 'A' : 'D');
      }
      else if (std::holds_alternative<MessageView>(received) && !deferAcknowledgment)
      {
        support::report('D');
      }
      else
      {
        throw std::runtime_error("Credit test consumer did not receive the expected delivery");
      }
    }
    if (point)
    {
      throw std::runtime_error("Consumer did not pause at its returned-credit checkpoint");
    }
  }

  void report_frame(SourceQueueSet& source, const ReceiveResult& received, bool required,
                    std::uint64_t sequence, std::size_t size, bool finish)
  {
    const auto* delivery = std::get_if<Delivery>(&received);
    const auto* view = required ? (delivery ? &delivery->_message : nullptr) : std::get_if<MessageView>(&received);
    if (!view || view->_header._queueSequence != sequence ||
        view->_header._schema != support::wait_frame_schema || view->_header._format != PayloadFormat::OpaqueBytes ||
        view->_header._flags != support::wait_frame_flags || view->_header._payloadBytes != size ||
        !std::ranges::equal(view->_payload, std::span{support::wait_frame_bytes}.first(size)))
    {
      throw std::runtime_error("The receiver did not get the expected opaque frame");
    }
    const auto id = view->_header._publication;
    if (delivery && finish)
    {
      require_value(source.acknowledge(delivery->_token));
    }
    support::report('D');
    support::report(&id, sizeof(id));
  }

  ReceiveResult wait_on_empty_source(SourceQueueSet& source, bool cancel)
  {
    using Clock = std::chrono::steady_clock;
    ReceiveResult result;
    std::jthread waiting([&](std::stop_token stop) { result = source.receive(2s, stop); });
    // The public Process Task permits a receiver thread. Observe the private
    // reservation only to order the test stimulus after receive admission on
    // either backend, without sleeping for an assumed scheduling interval.
    const auto& operation = detail::SourceAccess::state(source)->_operation;
    const auto deadline = Clock::now() + 1s;
    while (operation.load(std::memory_order_acquire) != detail::SourceOperation::Receive)
    {
      if (Clock::now() >= deadline)
      {
        throw std::runtime_error("The replacement receiver did not enter its wait");
      }
      std::this_thread::yield();
    }
    support::report(cancel ? 'C' : 'W');
    if (cancel)
    {
      support::wait_for_parent();
      waiting.request_stop();
    }
    waiting.join();
    return result;
  }

  void consume_composed(Session& session, bool replacement, bool required)
  {
    auto receiver = require_value(session.attach_task("Receiver"));
    auto source = require_value(receiver.open_source_set("Inputs"));
    support::report('O');
    if (!replacement)
    {
      support::wait_for_parent();
      report_frame(source, source.receive(2s), required, 1, 32, false);
      support::stop_for_kill();
    }
    // The replacement reissues the unresolved pin in Required mode and
    // replays retained history from the beginning in None mode. The first
    // frame has already returned credit in both cases.
    report_frame(source, source.receive(2s), required, 1, 32, true);
    report_frame(source, source.receive(2s), required, 2, support::wait_frame_max, true);
    if (!std::holds_alternative<ReceiveTimeout>(source.receive(2ms)))
    {
      throw std::runtime_error("The replacement Source was not empty after draining the backlog");
    }
    const auto stopped = wait_on_empty_source(source, true);
    const auto* error = std::get_if<Error>(&stopped);
    if (!error || error->_code != ErrorCode::Cancelled)
    {
      throw std::runtime_error("The replacement receiver did not report cancellation");
    }
    report_frame(source, wait_on_empty_source(source, false), required, 3, 0, true);
  }
}

int main(int argc, char** argv)
{
  try
  {
    if (argc < 3)
    {
      return 2;
    }
    auto session = require_value(angaria::Session::attach(argv[2]));
    const std::string_view role{argv[1]};
    if (argc == 4 && (role == "consume" || role == "consume-hold-ack"))
    {
      consume(session, std::stoull(argv[3]), role == "consume-hold-ack");
    }
    else if (argc == 3 && (role == "producer-before-commit" || role == "producer-after-commit"))
    {
      produce_until_killed(session, role == "producer-before-commit" ? recorded::ProducerLogCheckpoint::BeforeCommit :
          recorded::ProducerLogCheckpoint::AfterCommit);
    }
    else if (argc == 3 && role == "consumer-before-credit")
    {
      consume(session, 1, false, recorded::RecordedQueueCheckpoint::DeliveryBeforeCredit);
    }
    else if (argc == 3 && role == "consumer-after-credit")
    {
      consume(session, 1, false, recorded::RecordedQueueCheckpoint::DeliveryAfterCredit);
    }
    else if (argc == 3 && role == "consumer-before-notify")
    {
      consume(session, 1, false, recorded::RecordedQueueCheckpoint::CreditBeforeNotify);
    }
    else if (argc == 5 && role == "consume-composed")
    {
      consume_composed(session, std::string_view{argv[3]} == "replacement", std::string_view{argv[4]} == "required");
    }
    else
    {
      return 2;
    }
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
