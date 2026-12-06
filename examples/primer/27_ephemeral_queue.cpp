// A one-slot shared-memory Queue carries live telemetry. The consumer's
// MessageView keeps that slot in use until the following receive or close.
#include "angaria/runtime.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;

  OperationResult exchange_frames(Task& producer, Task& consumer, SchemaId schema)
  {
    auto opening = producer.open_ephemeral_writer("Frames");
    if (const auto* error = std::get_if<Error>(&opening))
    {
      return *error;
    }
    auto writer = std::get<EphemeralQueueWriter>(std::move(opening));
    auto input = consumer.open_ephemeral_source("Telemetry");
    if (const auto* error = std::get_if<Error>(&input))
    {
      return *error;
    }
    auto source = std::get<EphemeralSource>(std::move(input));

    const std::array firstBytes{std::byte{1}};
    const std::array secondBytes{std::byte{2}};
    MessageHeader header;
    header._schema = schema;
    header._payloadBytes = 1;
    header._format = PayloadFormat::OpaqueBytes;
    auto issuedFirst = writer.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issuedFirst))
    {
      return *error;
    }
    const auto first = std::get<PublicationId>(issuedFirst);
    const auto sentFirst = writer.send(first, MessageView{header, firstBytes});
    if (const auto* error = std::get_if<Error>(&sentFirst))
    {
      return *error;
    }
    auto issuedSecond = writer.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issuedSecond))
    {
      return *error;
    }
    const auto second = std::get<PublicationId>(issuedSecond);
    const auto blocked = writer.send(second, MessageView{header, secondBytes});
    const auto* rejection = std::get_if<Error>(&blocked);
    if (!rejection || rejection->_code != ErrorCode::QueueFull)
    {
      return Error{ErrorCode::InvalidState, "Expected frame 1 to occupy the only slot", "lesson.send"};
    }
    std::cout << "QueueFull left frame 2 unaccepted.\n";

    const auto received = source.receive();
    if (const auto* error = std::get_if<Error>(&received))
    {
      return *error;
    }
    const auto* borrowed = std::get_if<MessageView>(&received);
    if (!borrowed || borrowed->_header._publication != first || !std::ranges::equal(borrowed->_payload, firstBytes))
    {
      return Error{ErrorCode::InvalidState, "Expected the first borrowed frame", "lesson.receive"};
    }
    auto copying = borrowed->copy_message(8);
    if (const auto* error = std::get_if<Error>(&copying))
    {
      return *error;
    }
    const auto saved = std::get<Message>(std::move(copying));
    const auto stillFull = writer.send(second, MessageView{header, secondBytes});
    const auto* fullWhileBorrowed = std::get_if<Error>(&stillFull);
    if (!fullWhileBorrowed || fullWhileBorrowed->_code != ErrorCode::QueueFull)
    {
      return Error{ErrorCode::InvalidState, "Expected the active borrow to keep the slot occupied", "lesson.send"};
    }
    std::cout << "Borrowing frame 1 kept the Queue full.\n";

    const auto empty = source.receive();
    if (const auto* error = std::get_if<Error>(&empty))
    {
      return *error;
    }
    if (!std::holds_alternative<ReceiveTimeout>(empty))
    {
      return Error{ErrorCode::InvalidState, "Expected the empty receive to end the borrow", "lesson.receive"};
    }
    const auto retried = writer.send(second, MessageView{header, secondBytes});
    if (const auto* error = std::get_if<Error>(&retried))
    {
      return *error;
    }
    const auto delivered = source.receive();
    if (const auto* error = std::get_if<Error>(&delivered))
    {
      return *error;
    }
    const auto* message = std::get_if<MessageView>(&delivered);
    if (!message || message->_header._publication != second || message->_header._queueSequence != 2 ||
        std::get<std::uint64_t>(retried) != 2 || !std::ranges::equal(message->_payload, secondBytes))
    {
      return Error{ErrorCode::InvalidState, "Expected frame 2 at the next Queue sequence", "lesson.receive"};
    }
    std::cout << "The next receive returned the credit. Retrying delivered frame 2.\n";

    const auto sourceClosed = source.close();
    if (const auto* error = std::get_if<Error>(&sourceClosed))
    {
      return *error;
    }
    const auto writerClosed = writer.close();
    if (const auto* error = std::get_if<Error>(&writerClosed))
    {
      return *error;
    }
    if (saved._header._publication != first || !std::ranges::equal(saved._payload, firstBytes))
    {
      return Error{ErrorCode::InvalidState, "Expected the owning copy to outlive the endpoints", "lesson.copy"};
    }
    std::cout << "An owning copy still held frame 1 after both endpoints closed.\n";
    return std::monostate{};
  }

  OperationResult run_lesson(const std::filesystem::path& configuration)
  {
    auto created = Session::create_from_file(configuration, "Feed");
    if (const auto* error = std::get_if<Error>(&created))
    {
      return *error;
    }
    auto session = std::get<CreatedSession>(std::move(created));
    const auto schema = session._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&schema))
    {
      return *error;
    }
    auto attachment = session._session.attach_task("Consumer");
    if (const auto* error = std::get_if<Error>(&attachment))
    {
      return *error;
    }
    auto consumer = std::get<Task>(std::move(attachment));
    return exchange_frames(session._creator, consumer, std::get<SchemaId>(schema));
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: " << argv[0] << " <ephemeral-queue.toml>\n";
    return 1;
  }
  try
  {
    const auto result = run_lesson(argv[1]);
    if (const auto* error = std::get_if<angaria::Error>(&result))
    {
      std::cerr << error->_path << ": " << error->_message << '\n';
      return 1;
    }
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << argv[1] << ": " << error.what() << '\n';
    return 1;
  }
}
