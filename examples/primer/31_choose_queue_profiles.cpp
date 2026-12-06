// Keep orders for replay and give live telemetry its own bounded Queue.
#include "angaria/log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <utility>
#include <variant>

namespace
{
  using namespace angaria;

  constexpr std::array order_bytes{std::byte{42}};

  Result<PublicationId> deliver_order(Task& orders, Task& consumer, const MessageHeader& header)
  {
    auto opened = orders.open_writer("Orders");
    if (const auto* error = std::get_if<Error>(&opened))
    {
      return *error;
    }
    auto writer = std::get<QueueWriter>(std::move(opened));
    auto listening = consumer.open_source_set("OrderInput");
    if (const auto* error = std::get_if<Error>(&listening))
    {
      return *error;
    }
    auto source = std::get<SourceQueueSet>(std::move(listening));

    const auto issued = orders.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const auto id = std::get<PublicationId>(issued);
    const auto sent = writer.send(id, MessageView{header, order_bytes});
    if (const auto* error = std::get_if<Error>(&sent))
    {
      return *error;
    }
    if (std::get<PublicationOutcome>(sent)._status != AcceptanceStatus::Accepted)
    {
      return Error{ErrorCode::InvalidState, "The order was not accepted", "Orders"};
    }
    const auto received = source.receive();
    if (const auto* error = std::get_if<Error>(&received))
    {
      return *error;
    }
    const auto* order = std::get_if<MessageView>(&received);
    if (!order || order->_header._publication != id || !std::ranges::equal(order->_payload, order_bytes))
    {
      return Error{ErrorCode::InvalidState, "Expected the order just sent", "OrderInput"};
    }
    return id;
  }

  Result<PublicationId> exchange_frames(CreatedSession& created, const MessageHeader& header)
  {
    auto telemetryAttached = created._session.attach_task("TelemetryFeed");
    if (const auto* error = std::get_if<Error>(&telemetryAttached))
    {
      return *error;
    }
    auto telemetry = std::get<Task>(std::move(telemetryAttached));
    auto telemetryConsumerAttached = created._session.attach_task("TelemetryConsumer");
    if (const auto* error = std::get_if<Error>(&telemetryConsumerAttached))
    {
      return *error;
    }
    auto telemetryConsumer = std::get<Task>(std::move(telemetryConsumerAttached));
    auto orderConsumerAttached = created._session.attach_task("OrderConsumer");
    if (const auto* error = std::get_if<Error>(&orderConsumerAttached))
    {
      return *error;
    }
    auto orderConsumer = std::get<Task>(std::move(orderConsumerAttached));

    auto opened = telemetry.open_ephemeral_writer("Telemetry");
    if (const auto* error = std::get_if<Error>(&opened))
    {
      return *error;
    }
    auto writer = std::get<EphemeralQueueWriter>(std::move(opened));
    auto listening = telemetryConsumer.open_ephemeral_source("TelemetryInput");
    if (const auto* error = std::get_if<Error>(&listening))
    {
      return *error;
    }
    auto source = std::get<EphemeralSource>(std::move(listening));

    const std::array firstBytes{std::byte{1}};
    const std::array nextBytes{std::byte{2}};
    const auto issued = writer.next_publication_id();
    if (const auto* error = std::get_if<Error>(&issued))
    {
      return *error;
    }
    const auto first = std::get<PublicationId>(issued);
    const auto sent = writer.send(first, MessageView{header, firstBytes});
    if (const auto* error = std::get_if<Error>(&sent))
    {
      return *error;
    }
    const auto next = writer.next_publication_id();
    if (const auto* error = std::get_if<Error>(&next))
    {
      return *error;
    }
    const auto rejected = writer.send(std::get<PublicationId>(next), MessageView{header, nextBytes});
    const auto* full = std::get_if<Error>(&rejected);
    if (!full || full->_code != ErrorCode::QueueFull)
    {
      return Error{ErrorCode::InvalidState, "Expected live telemetry to fill its only slot", "Telemetry"};
    }
    std::cout << "Telemetry returned QueueFull while its consumer was stalled.\n";

    // The order has its own producer and Source. It can arrive before the
    // telemetry consumer frees any space.
    const auto order = deliver_order(created._creator, orderConsumer, header);
    if (const auto* error = std::get_if<Error>(&order))
    {
      return *error;
    }
    std::cout << "The recorded order arrived while telemetry was full.\n";

    const auto received = source.receive();
    if (const auto* error = std::get_if<Error>(&received))
    {
      return *error;
    }
    const auto* sample = std::get_if<MessageView>(&received);
    if (!sample || sample->_header._publication != first || !std::ranges::equal(sample->_payload, firstBytes))
    {
      return Error{ErrorCode::InvalidState, "Expected the first telemetry sample to remain intact", "TelemetryInput"};
    }
    return std::get<PublicationId>(order);
  }

  OperationResult replay_order(Session& session, PublicationId expected)
  {
    auto captured = LogArchive::capture_live(session);
    if (const auto* error = std::get_if<Error>(&captured))
    {
      return *error;
    }
    auto archive = std::get<LogArchive>(std::move(captured));
    auto publications = archive.publications();
    if (const auto* error = std::get_if<Error>(&publications))
    {
      return *error;
    }
    auto cursor = std::get<LogCursor>(std::move(publications));
    const auto next = cursor.read_next();
    if (const auto* error = std::get_if<Error>(&next))
    {
      return *error;
    }
    const auto& record = std::get<std::optional<LogRecord>>(next);
    if (archive.publication_count() != 1 || !record || record->_message._header._publication != expected ||
        !std::ranges::equal(record->_message._payload, order_bytes))
    {
      return Error{ErrorCode::InvalidState, "Expected the archive to contain only the recorded order", "archive"};
    }
    std::cout << "After the endpoints closed, the archive replayed the order as its only record.\n";
    return std::monostate{};
  }

  OperationResult run_lesson(const std::filesystem::path& settings)
  {
    auto creating = Session::create_from_file(settings, "OrderFeed");
    if (const auto* error = std::get_if<Error>(&creating))
    {
      return *error;
    }
    auto created = std::get<CreatedSession>(std::move(creating));
    const auto schema = created._session.registry().find_message("Frame", 1);
    if (const auto* error = std::get_if<Error>(&schema))
    {
      return *error;
    }
    MessageHeader header;
    header._schema = std::get<SchemaId>(schema);
    header._format = PayloadFormat::OpaqueBytes;
    header._payloadBytes = 1;

    // The helpers own their endpoints. Every borrowed view has ended by the
    // time we read the separate, owning record from the archive.
    const auto order = exchange_frames(created, header);
    if (const auto* error = std::get_if<Error>(&order))
    {
      return *error;
    }
    return replay_order(created._session, std::get<PublicationId>(order));
  }
}

int main(int argc, char** argv)
{
  if (argc != 2)
  {
    std::cerr << "Usage: angaria_primer_31_choose_queue_profiles SETTINGS.toml\n";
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
