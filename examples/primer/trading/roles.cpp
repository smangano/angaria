#include "roles.h"

#include "angaria/payload.h"
#include "angaria/runtime.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <atomic>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace trading
{
  namespace
  {
    using namespace angaria;

    constexpr std::uint64_t maximumBusinessId = 1000;
    constexpr std::uint64_t basePrice = 100;
    constexpr std::uint64_t riskLimit = 102;
    constexpr std::size_t eventBytes = 24;

    // These numbers belong to the example's TradingEvent schema. The same
    // BusinessId identifies an order and its later decision and execution.
    enum class EventKind : std::uint64_t
    {
      Quote = 1,
      Order = 2,
      Decision = 3,
      Approved = 4,
      Execution = 5
    };

    constexpr std::array eventNames{"Quote", "Order", "Decision", "Approved", "Execution"};

    struct Event
    {
      EventKind _kind{};
      std::uint64_t _id{};
      std::uint64_t _value{};
    };

    struct Pending
    {
      DeliveryToken _token;
      Event _event;
    };

    struct OrderAttempt
    {
      PublicationId _publication;
      Event _event;
    };

    std::string_view name(EventKind kind)
    {
      return eventNames[static_cast<std::size_t>(kind) - 1];
    }

    bool valid_event(Event event)
    {
      const auto kind = static_cast<std::uint64_t>(event._kind);
      return kind >= 1 && kind <= eventNames.size() && event._id >= 1 && event._id <= maximumBusinessId &&
             (event._kind == EventKind::Decision ? event._value <= 1 : event._value == basePrice + event._id);
    }

    bool belongs_in_audit(EventKind kind)
    {
      return kind == EventKind::Order || kind == EventKind::Decision || kind == EventKind::Execution;
    }

    std::string_view status_name(PublicationStatus status)
    {
      switch (status)
      {
      case PublicationStatus::Accepted: return "Accepted";
      case PublicationStatus::Partial: return "Partial";
      case PublicationStatus::Rejected: return "Rejected";
      case PublicationStatus::OutcomeUnknown: return "OutcomeUnknown";
      }
      return "OutcomeUnknown";
    }

    std::string_view reason_name(ErrorCode reason)
    {
      switch (reason)
      {
      case ErrorCode::None: return "None";
      case ErrorCode::QueueFull: return "QueueFull";
      case ErrorCode::AcceptanceAborted: return "AcceptanceAborted";
      default: return "Unexpected";
      }
    }

    OperationResult report_outcome(const PublicationReport& report, PublicationId id)
    {
      if (report._error == ErrorCode::LogFull)
      {
        std::cout << "LOG_FULL " << id._producer._incarnation << ' ' << id._sequence << std::endl;
        return std::monostate{};
      }
      if (report._error != ErrorCode::None)
      {
        std::cerr << "Retain publication " << id._producer._incarnation << ' ' << id._sequence << '\n';
        return Error{report._error, "Trading publication operation failed", "trading.outcome"};
      }
      if (report._publication != id || report._status == PublicationStatus::OutcomeUnknown)
      {
        return Error{ErrorCode::InvalidState, "Expected the outcome of this publication", "trading.outcome"};
      }
      std::cout << "OUTCOME " << status_name(report._status) << ' ' << id._producer._incarnation << ' ' << id._sequence;
      for (const auto& route : report._destinations)
      {
        std::cout << ' ' << static_cast<unsigned>(route._queue) << ' ' << route._queueSequence.value_or(0)
                  << ' ' << reason_name(route._reason);
      }
      std::cout << std::endl;
      return std::monostate{};
    }

    bool end_of_command(std::istringstream& input)
    {
      return (input >> std::ws).eof();
    }

    class Role
    {
    public:
      Role(Session& session, Task& task, std::string_view role, const std::filesystem::path& auditPath,
           SchemaId schema, const BinaryPayloadCodec& codec)
          : _session(session), _task(task), _role(role), _auditPath(auditPath), _schema(schema), _codec(codec)
      {
      }

      ~Role()
      {
        if (_receiver.joinable())
        {
          // An error or control-pipe EOF still has to stop the worker before
          // its Source and result storage go out of scope.
          _shutdown.request_stop();
          _receiver.join();
        }
      }

      OperationResult serve()
      {
        if (_role != "MarketData")
        {
          _sourceName = std::string{_role} + "Inputs";
          auto opened = _task.open_source_set(_sourceName);
          if (const auto* error = std::get_if<Error>(&opened))
          {
            return *error;
          }
          _source.emplace(std::get<SourceQueueSet>(std::move(opened)));
        }
        std::string_view set;
        if (_role == "MarketData")
        {
          set = "Quotes";
        }
        else if (_role == "Strategy")
        {
          set = "Orders";
        }
        else if (_role == "Exchange")
        {
          set = "Executions";
        }
        if (!set.empty())
        {
          auto opened = _task.open_publishing_set(set);
          if (const auto* error = std::get_if<Error>(&opened))
          {
            return *error;
          }
          _publisher.emplace(std::get<PublishingQueueSet>(std::move(opened)));
        }
        if (_role == "Audit")
        {
          auto restored = restore_audit();
          if (const auto* error = std::get_if<Error>(&restored))
          {
            return *error;
          }
        }
        std::cout << "READY " << _role << ' ' << _task.claim()._incarnation << std::endl;
        for (std::string line; std::getline(std::cin, line);)
        {
          if (line == "shutdown")
          {
            return shutdown();
          }
          if (_receiver.joinable())
          {
            return Error{ErrorCode::OperationBusy, "Send shutdown to stop the waiting receive", "trading.commands"};
          }
          auto result = command(line);
          if (const auto* error = std::get_if<Error>(&result))
          {
            return *error;
          }
        }
        if (!std::cin.eof())
        {
          return Error{ErrorCode::IoError, "Could not read the next role command", "trading.commands"};
        }
        return std::monostate{};
      }

    private:
      OperationResult command(const std::string& line)
      {
        std::istringstream input{line};
        std::string action;
        input >> action;
        if (action == "receive")
        {
          std::string source;
          if (input >> source && end_of_command(input) && source == _sourceName && _source)
          {
            return receive();
          }
        }
        else if (action == "quote" && _role == "MarketData")
        {
          std::uint64_t id{};
          if (input >> id && end_of_command(input) && id >= 1 && id <= maximumBusinessId)
          {
            return send({EventKind::Quote, id, basePrice + id});
          }
        }
        else if (action == "telemetry-send" && _role == "MarketData")
        {
          std::uint64_t sample{};
          if (input >> sample && end_of_command(input) && sample >= 1 && sample <= maximumBusinessId)
          {
            return send_telemetry(sample);
          }
        }
        else if (action == "retry-order" || action == "status")
        {
          // A replacement has a new incarnation. Lookup and retry still take
          // the complete original publication ID from the saved result.
          auto original = _task.claim();
          std::uint64_t sequence{};
          if (input >> original._incarnation >> sequence && original._incarnation != 0 && sequence != 0)
          {
            const PublicationId id{original, sequence};
            std::array<DestinationOutcome, 2> outcomes;
            if (action == "status" && end_of_command(input))
            {
              return report_outcome(_task.publication_status(id, outcomes), id);
            }
            std::uint64_t queue{};
            if (action == "retry-order" && _role == "Strategy" && _publisher &&
                input >> queue && end_of_command(input) && queue >= 1 && queue <= std::numeric_limits<std::uint16_t>::max())
            {
              const std::array destinations{static_cast<QueueId>(queue)};
              return report_outcome(_publisher->retry(id, destinations, outcomes), id);
            }
          }
        }
        else if (end_of_command(input))
        {
          if (action == "begin-wait")
          {
            return begin_wait();
          }
          if (_role == "Audit" && action == "telemetry-receive")
          {
            return receive_telemetry();
          }
          if (action == "ack")
          {
            return acknowledge();
          }
          if (_role == "Strategy" && action == "order" && _quote)
          {
            return send({EventKind::Order, _quote->_id, _quote->_value});
          }
          if (_role == "Strategy" && action == "repeat-order" && _lastOrder)
          {
            return send(_lastOrder->_event, _lastOrder->_publication);
          }
          if (_role == "Risk" && (action == "decide" || action == "approve"))
          {
            return respond_to_order(action == "approve");
          }
          if (_role == "Exchange" && action == "execute" && _pending && _pending->_event._kind == EventKind::Approved)
          {
            const auto& order = _pending->_event;
            return send({EventKind::Execution, order._id, order._value});
          }
          if (_role == "Audit" && action == "record")
          {
            return record_audit();
          }
        }
        return Error{ErrorCode::InvalidArgument, "Command does not fit this role or its current work", "trading.commands"};
      }

      OperationResult send_telemetry(std::uint64_t sample)
      {
        if (!_telemetryWriter)
        {
          auto attached = _session.attach_task("MarketTelemetry");
          if (const auto* error = std::get_if<Error>(&attached))
          {
            return *error;
          }
          auto telemetry = std::get<Task>(std::move(attached));
          auto opened = telemetry.open_ephemeral_writer("TelemetryFeed");
          if (const auto* error = std::get_if<Error>(&opened))
          {
            return *error;
          }
          // The writer keeps the separate telemetry Task's claim alive.
          _telemetryWriter.emplace(std::get<EphemeralQueueWriter>(std::move(opened)));
        }
        const auto issued = _telemetryWriter->next_publication_id();
        if (const auto* error = std::get_if<Error>(&issued))
        {
          return *error;
        }
        const std::array<PayloadValue, 3> values{static_cast<std::uint64_t>(EventKind::Quote), sample,
                                                basePrice + sample};
        std::array<std::byte, eventBytes> payload{};
        const auto encoded = _codec.encode_into(values, payload);
        if (const auto* error = std::get_if<Error>(&encoded))
        {
          return *error;
        }
        MessageHeader header;
        header._schema = _schema;
        header._payloadBytes = payload.size();
        const auto sent = _telemetryWriter->send(std::get<PublicationId>(issued), MessageView{header, payload});
        if (const auto* error = std::get_if<Error>(&sent))
        {
          if (error->_code != ErrorCode::QueueFull)
          {
            return *error;
          }
          // This sample never committed. The walkthrough drops it rather
          // than waiting for space on the telemetry path.
          std::cout << "TELEMETRY_FULL" << std::endl;
          return std::monostate{};
        }
        std::cout << "TELEMETRY_ACCEPTED " << std::get<std::uint64_t>(sent) << std::endl;
        return std::monostate{};
      }

      OperationResult receive_telemetry()
      {
        if (!_telemetrySource)
        {
          auto opened = _task.open_ephemeral_source("AuditTelemetry");
          if (const auto* error = std::get_if<Error>(&opened))
          {
            return *error;
          }
          _telemetrySource.emplace(std::get<EphemeralSource>(std::move(opened)));
        }
        // Beginning the next receive returns the slot held by the prior view.
        auto received = _telemetrySource->receive();
        if (const auto* error = std::get_if<Error>(&received))
        {
          return *error;
        }
        if (std::holds_alternative<ReceiveTimeout>(received))
        {
          std::cout << "TELEMETRY_EMPTY" << std::endl;
          return std::monostate{};
        }
        const auto claim = _task.claim();
        const auto* message = std::get_if<MessageView>(&received);
        if (!message || !message->_header._queueSequence || message->_header._consumer != claim)
        {
          return Error{ErrorCode::InvalidState, "Expected an unacknowledged telemetry view", "trading.telemetry"};
        }
        // Read the exact values while the view still holds its slot.
        const auto decoded = decode_event(*message, claim._session, "trading.telemetry");
        if (const auto* error = std::get_if<Error>(&decoded))
        {
          return *error;
        }
        const auto& event = std::get<Event>(decoded);
        if (event._kind != EventKind::Quote)
        {
          return Error{ErrorCode::InvalidState, "Expected a telemetry quote sample", "trading.telemetry"};
        }
        std::cout << "TELEMETRY " << *message->_header._queueSequence << ' ' << event._id << ' '
                  << event._value << std::endl;
        return std::monostate{};
      }

      OperationResult begin_wait()
      {
        if (!_source || _pending)
        {
          return Error{ErrorCode::InvalidState, "Settle recorded deliveries before waiting for shutdown",
                       "trading.shutdown"};
        }
        // This role owns a Process Task, so its receiving thread can use the
        // Source while the command thread receives the stop instruction.
        _shutdown = std::stop_source{};
        _receiver = std::thread([this, stop = _shutdown.get_token()]
        {
          _waitResult = _source->receive(std::chrono::seconds{10}, stop);
          _waitFinished.store(true, std::memory_order_release);
        });
        // An empty token cannot release a delivery. A busy result proves that
        // the receive has acquired the operation slot before we report WAITING.
        while (!_waitFinished.load(std::memory_order_acquire))
        {
          const auto probe = _source->release(DeliveryToken{});
          if (const auto* error = std::get_if<Error>(&probe); error && error->_code == ErrorCode::OperationBusy)
          {
            std::cout << "WAITING" << std::endl;
            return std::monostate{};
          }
          std::this_thread::yield();
        }
        return Error{ErrorCode::InvalidState, "Receive completed before entering the idle wait", "trading.shutdown"};
      }

      OperationResult shutdown()
      {
        if (_pending)
        {
          return Error{ErrorCode::InvalidState, "Settle the outstanding recorded delivery before shutdown",
                       "trading.shutdown"};
        }
        std::string_view waitOutcome;
        if (_receiver.joinable())
        {
          _shutdown.request_stop();
          _receiver.join();
          if (std::holds_alternative<ReceiveTimeout>(_waitResult))
          {
            waitOutcome = " TIMED_OUT";
          }
          else if (const auto* result = std::get_if<Error>(&_waitResult))
          {
            if (result->_code != ErrorCode::Cancelled)
            {
              return *result;
            }
            waitOutcome = " CANCELLED";
          }
          else
          {
            return Error{ErrorCode::InvalidState, "Unexpected recorded delivery during idle shutdown",
                         "trading.shutdown"};
          }
        }
        if (_source)
        {
          const auto closed = _source->close();
          if (const auto* error = std::get_if<Error>(&closed))
          {
            return *error;
          }
          _source.reset();
        }
        if (_telemetrySource)
        {
          const auto closed = _telemetrySource->close();
          if (const auto* error = std::get_if<Error>(&closed))
          {
            return *error;
          }
          _telemetrySource.reset();
        }
        if (_telemetryWriter)
        {
          const auto closed = _telemetryWriter->close();
          if (const auto* error = std::get_if<Error>(&closed))
          {
            return *error;
          }
          _telemetryWriter.reset();
        }
        _publisher.reset();
        _decisions.reset();
        _approvals.reset();
        std::cout << "SHUTDOWN " << _role << waitOutcome << std::endl;
        return std::monostate{};
      }

      OperationResult send(Event event, std::optional<PublicationId> original = {})
      {
        PublicationId id;
        if (original)
        {
          id = *original;
        }
        else
        {
          auto issued = _task.next_publication_id();
          if (const auto* error = std::get_if<Error>(&issued))
          {
            return *error;
          }
          id = std::get<PublicationId>(issued);
        }
        const std::array<PayloadValue, 3> values{static_cast<std::uint64_t>(event._kind), event._id, event._value};
        std::array<std::byte, eventBytes> bytes{};
        auto encoded = _codec.encode_into(values, bytes);
        if (const auto* error = std::get_if<Error>(&encoded))
        {
          return *error;
        }
        MessageHeader header;
        header._schema = _schema;
        header._payloadBytes = bytes.size();
        const MessageView message{header, bytes};
        std::array<DestinationOutcome, 2> outcomes;
        if (_publisher)
        {
          if (event._kind == EventKind::Order)
          {
            _lastOrder = OrderAttempt{id, event};
          }
          return report_outcome(_publisher->publish(id, message, outcomes), id);
        }

        // Decisions and approved orders have one destination each. Keep each
        // writer open after its first use and check the public result.
        const bool decision = event._kind == EventKind::Decision;
        auto& writer = decision ? _decisions : _approvals;
        if (!writer)
        {
          auto opened = _task.open_writer(decision ? "RiskToAudit" : "RiskToExchange");
          if (const auto* error = std::get_if<Error>(&opened))
          {
            return *error;
          }
          writer.emplace(std::get<QueueWriter>(std::move(opened)));
        }
        return report_outcome(writer->send(id, message, outcomes), id);
      }

      OperationResult respond_to_order(bool forward)
      {
        if (!_pending || _pending->_event._kind != EventKind::Order || !_quote ||
            _quote->_id != _pending->_event._id || _quote->_value != _pending->_event._value)
        {
          return Error{ErrorCode::InvalidState, "Risk needs the matching quote and a held order", "trading.risk"};
        }
        const auto& order = _pending->_event;
        const bool accepted = order._value <= riskLimit;
        if (forward && !accepted)
        {
          std::cout << "DECLINED" << std::endl;
          return std::monostate{};
        }
        return forward ? send({EventKind::Approved, order._id, order._value})
                       : send({EventKind::Decision, order._id, accepted ? 1u : 0u});
      }

      OperationResult receive()
      {
        if (_pending)
        {
          return Error{ErrorCode::InvalidState, "Acknowledge the held delivery before receiving again", "trading.receive"};
        }
        auto received = _source->receive(std::chrono::milliseconds{100});
        if (const auto* error = std::get_if<Error>(&received))
        {
          return *error;
        }
        if (const auto* gap = std::get_if<DeliveryGap>(&received))
        {
          std::cout << "GAP " << static_cast<unsigned>(gap->_queue) << ' ' << gap->_firstSequence
                    << ' ' << gap->_lastSequence << std::endl;
          return std::monostate{};
        }
        if (std::holds_alternative<ReceiveTimeout>(received))
        {
          std::cout << "EMPTY" << std::endl;
          return std::monostate{};
        }
        const auto* delivery = std::get_if<Delivery>(&received);
        const auto claim = _task.claim();
        if (!delivery || !delivery->_message._header._queue || !delivery->_message._header._queueSequence ||
            delivery->_message._header._consumer != claim || delivery->_token._consumer != claim ||
            delivery->_token._sourceSet != _source->id() || delivery->_token._queue != *delivery->_message._header._queue ||
            delivery->_token._sequence != *delivery->_message._header._queueSequence)
        {
          return Error{ErrorCode::InvalidState, "Expected a delivery owned by this Source", "trading.receive"};
        }
        const auto& message = delivery->_message;
        const auto decoded = decode_event(message, claim._session, "trading.receive");
        if (const auto* error = std::get_if<Error>(&decoded))
        {
          return *error;
        }
        const auto& event = std::get<Event>(decoded);
        if (!expects(event._kind))
        {
          return Error{ErrorCode::InvalidState, "Unexpected trading event for this role", "trading.receive"};
        }
        if (event._kind == EventKind::Quote)
        {
          _quote = event;
        }
        // Keep the business fields and this Source's token. The borrowed
        // MessageView itself remains inside this receive operation.
        _pending = Pending{delivery->_token, event};
        const auto& id = message._header._publication;
        std::cout << "DELIVERY " << static_cast<unsigned>(*message._header._queue) << ' '
                  << *message._header._queueSequence << ' ' << name(event._kind) << ' '
                  << event._id << ' ' << event._value << ' ' << id._producer._incarnation << ' '
                  << id._sequence << std::endl;
        return std::monostate{};
      }

      Result<Event> decode_event(const MessageView& message, SessionId session, const char* path) const
      {
        const auto& id = message._header._publication;
        if (message._header._schema != _schema || message._header._format != PayloadFormat::Binary ||
            id._producer._session != session || id._producer._incarnation == 0 || id._sequence == 0 ||
            message._header._payloadBytes != eventBytes || message._payload.size() != eventBytes)
        {
          return Error{ErrorCode::InvalidState, "Unexpected trading delivery header or schema", path};
        }
        auto decoded = _codec.decode(message._payload);
        if (const auto* error = std::get_if<Error>(&decoded))
        {
          return *error;
        }
        const auto& fields = std::get<std::vector<PayloadValue>>(decoded);
        if (fields.size() != 3 || !std::holds_alternative<std::uint64_t>(fields[0]) ||
            !std::holds_alternative<std::uint64_t>(fields[1]) || !std::holds_alternative<std::uint64_t>(fields[2]))
        {
          return Error{ErrorCode::SchemaConflict, "Expected three unsigned trading fields", path};
        }
        const Event event{static_cast<EventKind>(std::get<std::uint64_t>(fields[0])),
                          std::get<std::uint64_t>(fields[1]), std::get<std::uint64_t>(fields[2])};
        if (!valid_event(event))
        {
          return Error{ErrorCode::InvalidState, "Unexpected trading event values", path};
        }
        return event;
      }

      bool expects(EventKind kind) const
      {
        if (_role == "Strategy")
        {
          return kind == EventKind::Quote || kind == EventKind::Execution;
        }
        if (_role == "Risk")
        {
          return kind == EventKind::Quote || kind == EventKind::Order;
        }
        if (_role == "Exchange")
        {
          return kind == EventKind::Approved;
        }
        return _role == "Audit" && belongs_in_audit(kind);
      }

      OperationResult acknowledge()
      {
        if (!_source || !_pending)
        {
          return Error{ErrorCode::InvalidState, "No delivery to acknowledge", "trading.ack"};
        }
        const auto& event = _pending->_event;
        if (_role == "Audit")
        {
          const auto stored = _audit.find({event._kind, event._id});
          if (stored == _audit.end() || stored->second != event._value)
          {
            return Error{ErrorCode::InvalidState, "Record the exact audit event before acknowledging it", "trading.audit"};
          }
        }
        auto result = _source->acknowledge(_pending->_token);
        if (const auto* error = std::get_if<Error>(&result))
        {
          return *error;
        }
        _pending.reset();
        std::cout << "ACK" << std::endl;
        return std::monostate{};
      }

      OperationResult restore_audit()
      {
        std::error_code error;
        const auto exists = std::filesystem::exists(_auditPath, error);
        if (error)
        {
          return Error{ErrorCode::IoError, "Could not inspect the audit trace", "trading.audit"};
        }
        if (!exists)
        {
          return std::monostate{};
        }
        std::ifstream trace{_auditPath};
        for (std::string line; std::getline(trace, line);)
        {
          std::istringstream row{line};
          std::string kind;
          Event event;
          if (!(row >> kind >> event._id >> event._value) || !end_of_command(row))
          {
            return Error{ErrorCode::IoError, "Incomplete audit trace row", "trading.audit"};
          }
          for (std::size_t index = 0; index < eventNames.size(); ++index)
          {
            if (kind == eventNames[index])
            {
              event._kind = static_cast<EventKind>(index + 1);
              break;
            }
          }
          const auto key = std::pair{event._kind, event._id};
          if (!valid_event(event) || !belongs_in_audit(event._kind) || !_audit.emplace(key, event._value).second)
          {
            return Error{ErrorCode::InvalidState, "Audit trace contains an invalid or repeated effect", "trading.audit"};
          }
        }
        if (!trace.eof())
        {
          return Error{ErrorCode::IoError, "Could not read the audit trace", "trading.audit"};
        }
        return std::monostate{};
      }

      OperationResult record_audit()
      {
        if (!_pending)
        {
          return Error{ErrorCode::InvalidState, "No delivery to record", "trading.audit"};
        }
        const auto& event = _pending->_event;
        const auto key = std::pair{event._kind, event._id};
        if (const auto found = _audit.find(key); found != _audit.end())
        {
          if (found->second != event._value)
          {
            return Error{ErrorCode::Conflict, "A repeated business ID changed an audit value", "trading.audit"};
          }
          std::cout << "DUPLICATE" << std::endl;
          return std::monostate{};
        }
        // The trace is this simulation's application effect. Flush and close
        // before reporting completion, then acknowledge in a separate action.
        // A replacement loads the trace before checking a redelivered token.
        std::ofstream trace{_auditPath, std::ios::app};
        trace << name(event._kind) << ' ' << event._id << ' ' << event._value << '\n';
        trace.close();
        if (!trace)
        {
          return Error{ErrorCode::IoError, "Could not write the audit trace", "trading.audit"};
        }
        _audit.emplace(key, event._value);
        std::cout << "APPLIED" << std::endl;
        return std::monostate{};
      }

      Session& _session;
      Task& _task;
      std::string_view _role;
      const std::filesystem::path& _auditPath;
      SchemaId _schema;
      const BinaryPayloadCodec& _codec;
      std::string _sourceName;
      std::optional<SourceQueueSet> _source;
      std::optional<PublishingQueueSet> _publisher;
      std::optional<QueueWriter> _decisions;
      std::optional<QueueWriter> _approvals;
      std::optional<Pending> _pending;
      std::optional<Event> _quote;
      std::optional<OrderAttempt> _lastOrder;
      std::map<std::pair<EventKind, std::uint64_t>, std::uint64_t> _audit;
      std::optional<EphemeralQueueWriter> _telemetryWriter;
      std::optional<EphemeralSource> _telemetrySource;
      std::stop_source _shutdown{std::nostopstate};
      std::atomic<bool> _waitFinished{};
      ReceiveResult _waitResult{ReceiveTimeout{}};
      std::thread _receiver;
    };
  } // namespace

  angaria::OperationResult run_role(angaria::Session& session, std::string_view role,
                                  const std::filesystem::path& auditPath)
  {
    if (role != "MarketData" && role != "Strategy" && role != "Risk" && role != "Exchange" && role != "Audit")
    {
      return Error{ErrorCode::InvalidArgument, "Unknown simulation role", "trading.role"};
    }
    auto attached = session.attach_task(role);
    if (const auto* error = std::get_if<Error>(&attached))
    {
      return *error;
    }
    auto task = std::get<Task>(std::move(attached));
    auto registry = task.registry();
    auto schemaResult = registry.find_message("TradingEvent", 1);
    if (const auto* error = std::get_if<Error>(&schemaResult))
    {
      return *error;
    }
    const auto schema = std::get<SchemaId>(schemaResult);
    auto codecResult = BinaryPayloadCodec::from_registry(registry, schema, eventBytes);
    if (const auto* error = std::get_if<Error>(&codecResult))
    {
      return *error;
    }
    const auto& codec = std::get<BinaryPayloadCodec>(codecResult);
    if (codec.payload_size() != eventBytes)
    {
      return Error{ErrorCode::SchemaConflict, "Expected the 24-byte TradingEvent schema", "trading.schema"};
    }
    Role worker{session, task, role, auditPath, schema, codec};
    return worker.serve();
  }
} // namespace trading
