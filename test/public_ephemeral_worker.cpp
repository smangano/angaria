// Independently attach through public endpoints, then pause at a known point
// so the test can kill this process without running the endpoint destructor.
#include "angaria/runtime.h"
#include "process_support.h"
#include "result_helpers.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <variant>

namespace
{
  using namespace angaria;
  namespace support = angaria::test_support;

  void produce(Session& session)
  {
    auto task = support::require_value(session.attach_task("Producer"));
    auto writer = support::require_value(task.open_ephemeral_writer("Feed"));
    MessageHeader header;
    header._schema = support::require_value(session.registry().find_message("Frame", 1));
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = 1;
    support::report('O');
    support::report(task.claim()._incarnation);
    support::wait_for_parent();
    const std::array firstBytes{std::byte{1}};
    const std::array secondBytes{std::byte{2}};
    const auto first = support::require_value(writer.next_publication_id());
    const auto firstSequence = support::require_value(writer.send(first, {header, firstBytes}));
    const auto second = support::require_value(writer.next_publication_id());
    const auto secondSequence = support::require_value(writer.send(second, {header, secondBytes}));
    if (firstSequence != 1 || secondSequence != 2)
    {
      throw std::runtime_error("Producer did not fill the two-credit generation");
    }
    support::report('S');
    support::report(second._producer._incarnation);
    support::report(second._sequence);
    support::stop_for_kill();
  }

  void consume(Session& session)
  {
    auto task = support::require_value(session.attach_task("Consumer"));
    auto source = support::require_value(task.open_ephemeral_source("Input"));
    support::report('O');
    support::report(task.claim()._incarnation);
    support::wait_for_parent();
    const auto received = source.receive(std::chrono::seconds{1});
    const auto* message = std::get_if<MessageView>(&received);
    if (!message || message->_header._queueSequence != 1 || message->_payload.size() != 1 ||
        message->_payload.front() != std::byte{1})
    {
      throw std::runtime_error("Consumer did not borrow the first frame");
    }
    support::stop_for_kill();
  }
}

int main(int argc, char** argv)
{
  try
  {
    if (argc != 3)
    {
      throw std::runtime_error("Expected a Session directory and test role");
    }
    auto session = support::require_value(Session::attach(argv[1]));
    const std::string_view role = argv[2];
    if (role == "producer")
    {
      produce(session);
    }
    else if (role == "consumer")
    {
      consume(session);
    }
    else
    {
      throw std::runtime_error("Invalid ephemeral test role");
    }
  }
  catch (const std::exception& error)
  {
    std::cerr << "Ephemeral test peer: " << error.what() << '\n';
    return 1;
  }
}
