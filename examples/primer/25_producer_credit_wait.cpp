// Fill a one-credit Queue, then keep the same ID through timeout and shutdown.
#include "angaria/runtime.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <latch>
#include <stop_token>
#include <thread>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;
  using namespace std::chrono_literals;

  OperationResult run_lesson(const std::filesystem::path& settings)
  {
    auto created = Session::create_from_file(settings, "Feed");
    if (const auto* error = std::get_if<Error>(&created))
    {
      return *error;
    }
    auto setup = std::get<CreatedSession>(std::move(created));
    auto schema = setup._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&schema))
    {
      return *error;
    }
    auto opened = setup._creator.open_writer("Frames");
    if (const auto* error = std::get_if<Error>(&opened))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(opened));
    auto attached = setup._session.attach_task("Receiver");
    if (const auto* error = std::get_if<Error>(&attached))
    {
      return *error;
    }
    auto receiver = std::get<Task>(std::move(attached));
    auto openedSource = receiver.open_source_set("Inputs");
    if (const auto* error = std::get_if<Error>(&openedSource))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(openedSource));

    const std::array first{std::byte{1}};
    const std::array second{std::byte{2}};
    MessageHeader header;
    header._schema = std::get<SchemaId>(schema);
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = first.size();
    auto firstID = setup._creator.next_publication_id();
    if (const auto* error = std::get_if<Error>(&firstID))
    {
      return *error;
    }
    auto accepted = writer.send(std::get<PublicationId>(firstID), MessageView{header, first});
    if (const auto* error = std::get_if<Error>(&accepted))
    {
      return *error;
    }
    if (std::get<PublicationOutcome>(accepted)._status != AcceptanceStatus::Accepted)
    {
      return Error{ErrorCode::InvalidState, "Expected the first publication to fill the Queue", "Frames"};
    }

    // The caller owns this ID and these bytes. Save the ID before sending if
    // a replacement process needs to look up the result after a restart.
    auto secondID = setup._creator.next_publication_id();
    if (const auto* error = std::get_if<Error>(&secondID))
    {
      return *error;
    }
    const auto id = std::get<PublicationId>(secondID);
    const MessageView message{header, second};
    const auto timedOut = writer.send_wait(id, message, 2ms);
    const auto* timeout = std::get_if<Error>(&timedOut);
    if (!timeout || timeout->_code != ErrorCode::SendTimeout)
    {
      return Error{ErrorCode::InvalidState, "Expected the full Queue wait to expire", "Frames"};
    }
    std::cout << "The full Queue wait returned SendTimeout.\n";

    std::stop_source shutdown;
    shutdown.request_stop();
    const auto cancelled = writer.send_wait(id, message, 1s, shutdown.get_token());
    const auto* cancellation = std::get_if<Error>(&cancelled);
    if (!cancellation || cancellation->_code != ErrorCode::Cancelled)
    {
      return Error{ErrorCode::InvalidState, "Expected the stop token to cancel the send", "Frames"};
    }
    std::cout << "The stop token returned Cancelled.\n";

    std::latch starting{1};
    // Feed is a Process Task, so a worker can wait on its writer while the
    // receiver returns credit. The original message bytes stay alive here.
    Result<PublicationOutcome> sent = Error{ErrorCode::InvalidState, "Send did not run", "Frames"};
    std::thread sending([&]
    {
      starting.count_down();
      sent = writer.send_wait(id, message, 1s);
    });
    starting.wait();
    const auto prior = source.receive(1s);
    sending.join();
    if (const auto* error = std::get_if<Error>(&prior))
    {
      return *error;
    }
    const auto* priorView = std::get_if<MessageView>(&prior);
    if (!priorView || priorView->_payload.size() != 1 || priorView->_payload.front() != first.front())
    {
      return Error{ErrorCode::InvalidState, "Expected to receive the frame that filled the Queue", "Inputs"};
    }
    if (const auto* error = std::get_if<Error>(&sent); error && error->_code == ErrorCode::OutcomeUnknown)
    {
      sent = setup._creator.publication_status(id);
    }
    if (const auto* error = std::get_if<Error>(&sent))
    {
      return *error;
    }
    if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
    {
      return Error{ErrorCode::InvalidState, "Expected the saved ID to succeed after credit returned", "Frames"};
    }
    const auto delivered = source.receive(1s);
    if (const auto* error = std::get_if<Error>(&delivered))
    {
      return *error;
    }
    const auto* next = std::get_if<MessageView>(&delivered);
    if (!next || next->_header._publication != id || next->_payload.size() != 1 || next->_payload.front() != second.front())
    {
      return Error{ErrorCode::InvalidState, "Expected the frame with the saved ID", "Inputs"};
    }
    std::cout << "After receive returned credit, the same ID delivered frame 2.\n";
    return std::monostate{};
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_25_producer_credit_wait SETTINGS.toml\n";
    return 2;
  }
  const auto result = run_lesson(argv[1]);
  if (const auto* error = std::get_if<angaria::Error>(&result))
  {
    std::cerr << error->_message << '\n';
    return 1;
  }
  return 0;
}
