// Keep order traffic moving using a producer Task with its own recorded log.
#include "angaria/runtime.h"

#include <array>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;

  Result<PublicationId> send_frame(Task& producer, QueueWriter& writer, SchemaId schema, std::byte value)
  {
    const std::array payload{value};
    MessageHeader header;
    header._schema = schema;
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = payload.size();
    const auto issued = producer.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const auto id = std::get<PublicationId>(issued);
    const auto sent = writer.send(id, MessageView{header, payload});
    if (const auto* error = std::get_if<Error>(&sent))
    {
      return *error;
    }
    if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
    {
      return Error{ErrorCode::InvalidState, "Expected frame acceptance", "frame"};
    }
    return id;
  }

  OperationResult receive_frame(SourceQueueSet& source, PublicationId id, std::byte value)
  {
    const auto received = source.receive();
    if (const auto* error = std::get_if<Error>(&received))
    {
      return *error;
    }
    const auto* view = std::get_if<MessageView>(&received);
    if (!view || view->_header._publication != id || view->_payload.size() != 1 || view->_payload.front() != value)
    {
      return Error{ErrorCode::InvalidState, "Expected the accepted frame", "frame"};
    }
    return std::monostate{};
  }

  OperationResult run_lesson(const std::filesystem::path& settings)
  {
    auto created = Session::create_from_file(settings, "Orders");
    if (const auto* error = std::get_if<Error>(&created))
    {
      return *error;
    }
    auto setup = std::get<CreatedSession>(std::move(created));
    auto& orders = setup._creator;
    auto telemetryTask = setup._session.attach_task("Telemetry");
    if (const auto* error = std::get_if<Error>(&telemetryTask))
    {
      return *error;
    }
    auto telemetry = std::get<Task>(std::move(telemetryTask));
    auto receiverTask = setup._session.attach_task("Receiver");
    if (const auto* error = std::get_if<Error>(&receiverTask))
    {
      return *error;
    }
    auto receiver = std::get<Task>(std::move(receiverTask));
    const auto found = setup._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&found))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(found);

    auto ordersOpened = orders.open_writer("OrderFrames");
    if (const auto* error = std::get_if<Error>(&ordersOpened))
    {
      return *error;
    }
    auto orderWriter = std::get<QueueWriter>(std::move(ordersOpened));
    auto telemetryOpened = telemetry.open_writer("TelemetryFrames");
    if (const auto* error = std::get_if<Error>(&telemetryOpened))
    {
      return *error;
    }
    auto telemetryWriter = std::get<QueueWriter>(std::move(telemetryOpened));
    auto ordersSourceOpened = receiver.open_source_set("OrderInputs");
    if (const auto* error = std::get_if<Error>(&ordersSourceOpened))
    {
      return *error;
    }
    auto orderSource = std::get<SourceQueueSet>(std::move(ordersSourceOpened));
    auto telemetrySourceOpened = receiver.open_source_set("TelemetryInputs");
    if (const auto* error = std::get_if<Error>(&telemetrySourceOpened))
    {
      return *error;
    }
    auto telemetrySource = std::get<SourceQueueSet>(std::move(telemetrySourceOpened));

    const auto first = send_frame(telemetry, telemetryWriter, schema, std::byte{1});
    if (const auto* error = std::get_if<Error>(&first))
    {
      return *error;
    }
    const auto tracked = telemetry.producer_capacity();
    if (const auto* error = std::get_if<Error>(&tracked))
    {
      return *error;
    }
    const auto capacity = std::get<ProducerCapacity>(tracked);
    if (capacity._usedRecords != 1 || capacity._reservedRecords != 2 || capacity._remainingRecords != 1)
    {
      return Error{ErrorCode::InvalidState, "Expected one free telemetry record", "Telemetry"};
    }
    std::cout << "Telemetry has " << capacity._remainingRecords << " of " << capacity._reservedRecords
              << " records and " << capacity._remainingBytes << " bytes remaining.\n";

    // The first frame has filled the only telemetry credit. Read an order
    // from its separate Source before returning any telemetry credit.
    const auto order = send_frame(orders, orderWriter, schema, std::byte{3});
    if (const auto* error = std::get_if<Error>(&order))
    {
      return *error;
    }
    const auto orderReceived = receive_frame(orderSource, std::get<PublicationId>(order), std::byte{3});
    if (const auto* error = std::get_if<Error>(&orderReceived))
    {
      return *error;
    }

    const auto firstReceived = receive_frame(telemetrySource, std::get<PublicationId>(first), std::byte{1});
    if (const auto* error = std::get_if<Error>(&firstReceived))
    {
      return *error;
    }
    const auto second = send_frame(telemetry, telemetryWriter, schema, std::byte{2});
    if (const auto* error = std::get_if<Error>(&second))
    {
      return *error;
    }
    const auto secondReceived = receive_frame(telemetrySource, std::get<PublicationId>(second), std::byte{2});
    if (const auto* error = std::get_if<Error>(&secondReceived))
    {
      return *error;
    }
    const auto rejected = send_frame(telemetry, telemetryWriter, schema, std::byte{4});
    const auto* full = std::get_if<Error>(&rejected);
    if (!full || full->_code != ErrorCode::LogFull)
    {
      return Error{ErrorCode::InvalidState, "Expected telemetry to exhaust its recorded log", "Telemetry"};
    }

    const auto nextOrder = send_frame(orders, orderWriter, schema, std::byte{5});
    if (const auto* error = std::get_if<Error>(&nextOrder))
    {
      return *error;
    }
    const auto nextReceived = receive_frame(orderSource, std::get<PublicationId>(nextOrder), std::byte{5});
    if (const auto* error = std::get_if<Error>(&nextReceived))
    {
      return *error;
    }
    std::cout << "Orders were delivered while the telemetry Queue was full and after telemetry returned LogFull.\n";
    return std::monostate{};
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_26_producer_capacity SETTINGS.toml\n";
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
