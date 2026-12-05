// Receive from two Queues through one Source, then cancel an empty receive.
#include "angaria/runtime.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <latch>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  using namespace std::chrono_literals;

  OperationResult send_frame(Task& feed, std::string_view queue, SchemaId schema, std::byte value)
  {
    auto opened = feed.open_writer(queue);
    if (const auto* error = std::get_if<Error>(&opened))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(opened));
    auto issued = feed.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const std::array payload{value};
    MessageHeader header;
    header._schema = schema;
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = payload.size();
    auto sent = writer.send(std::get<PublicationId>(issued), MessageView{header, payload});
    if (const auto* error = std::get_if<Error>(&sent))
    {
      return *error;
    }
    if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
    {
      return Error{ErrorCode::InvalidState, "Expected the frame to be accepted", std::string{queue}};
    }
    return std::monostate{};
  }

  OperationResult run_lesson(const std::filesystem::path& settings)
  {
    auto startup = Session::create_from_file(settings, "Feed");
    if (const auto* error = std::get_if<Error>(&startup))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(startup));
    auto lookup = created._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&lookup))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(lookup);

    auto attached = created._session.attach_task("Consumer");
    if (const auto* error = std::get_if<Error>(&attached))
    {
      return *error;
    }
    auto consumer = std::get<Task>(std::move(attached));
    auto opened = consumer.open_source_set("Inputs");
    if (const auto* error = std::get_if<Error>(&opened))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(opened));

    const auto prices = send_frame(created._creator, "Prices", schema, std::byte{1});
    if (const auto* error = std::get_if<Error>(&prices))
    {
      return *error;
    }
    const auto status = send_frame(created._creator, "Status", schema, std::byte{2});
    if (const auto* error = std::get_if<Error>(&status))
    {
      return *error;
    }
    unsigned observed{};
    for (unsigned message = 0; message != 2; ++message)
    {
      auto received = source.receive(1s);
      if (const auto* error = std::get_if<Error>(&received))
      {
        return *error;
      }
      const auto* frame = std::get_if<MessageView>(&received);
      if (!frame || frame->_payload.size() != 1)
      {
        return Error{ErrorCode::InvalidState, "Expected a one-byte frame before the deadline", "Inputs"};
      }
      // Use the borrowed value before the next receive begins.
      observed |= std::to_integer<unsigned>(frame->_payload.front());
    }
    if (observed != 3)
    {
      return Error{ErrorCode::InvalidState, "Expected a frame from each input", "Inputs"};
    }
    std::cout << "One Source received frames from both Queues.\n";

    std::stop_source shutdown;
    std::latch entering_receive{1};
    ReceiveResult stopped = ReceiveTimeout{};
    // A Process Task allows this worker to use the Source. The main thread
    // requests stop through the token and joins before touching the handle.
    std::thread receiving([&]
    {
      entering_receive.count_down();
      stopped = source.receive(2s, shutdown.get_token());
    });
    entering_receive.wait();
    shutdown.request_stop();
    receiving.join();

    const auto* cancellation = std::get_if<Error>(&stopped);
    if (!cancellation || cancellation->_code != ErrorCode::Cancelled)
    {
      return Error{ErrorCode::InvalidState, "Expected shutdown to cancel the empty receive", "Inputs"};
    }
    std::cout << "Shutdown cancelled the receive.\n";
    auto closed = source.close();
    if (const auto* error = std::get_if<Error>(&closed))
    {
      return *error;
    }
    std::cout << "Joined the worker and closed the Source.\n";
    return std::monostate{};
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_24_cancelable_receive SETTINGS.toml\n";
    return 2;
  }
  auto result = run_lesson(argv[1]);
  if (const auto* error = std::get_if<angaria::Error>(&result))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  return 0;
}
