#include "angaria/capture.h"
#include "angaria/detail/checked_arithmetic.h"
#include "angaria/detail/error_support.h"
#include "angaria/detail/text_escaping.h"
#include "angaria/inspection.h"
#include "angaria/log.h"
#include "angaria/runtime.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <new>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace
{
  using namespace angaria;
  using angaria::detail::error_name;

  struct ToolFailure
  {
    Error _error;
  };

  using angaria::detail::write_diagnostic_text;

  [[noreturn]] void fail(ErrorCode code, std::string path, std::string message)
  {
    throw ToolFailure{Error{code, std::move(message), std::move(path)}};
  }

  void usage(std::ostream& output)
  {
    output << "Usage: angaria_inspect <session-directory> <capture-file> [limits]\n"
           << "       angaria_inspect --session <session-directory>\n"
           << "       angaria_inspect --producer-status <session-directory> <task-name> [scan limits]\n"
           << "       angaria_inspect --queue-pressure <session-directory> <queue-name> [scan limits]\n"
           << "       angaria_inspect --replay <session-directory> <queue-name> <first-sequence> [last-sequence] [scan limits]\n"
           << "  --max-scan-bytes N    Producer reservation or retained bytes (default 1073741824)\n"
           << "  --max-records N       Reserved or retained records (default 1048576)\n"
           << "Replay also accepts --max-record-bytes and --max-text-bytes.\n"
           << "  --max-record-bytes N   Header plus payload per record (default 1048576)\n"
           << "  --max-capture-bytes N  Total capture bytes (default 67108864)\n"
           << "  --max-text-bytes N     Rendered bytes per record (default 4194304)\n"
           << "  --max-catalog-bytes N  Retained/expanded definition bytes (default 16777216)\n"
           << "  --max-output-bytes N   Total rendered output (default 16777216)\n"
           << "Reads a completed capture through retained native Registry definitions.\n"
           << "Session attachment requires its qualified native ABI and may recover/write\n"
           << "Session state. The capture itself is opened read-only; live tailing and\n"
           << "foreign or physically read-only Session-file inspection are later work.\n"
           << "--session reports configured topology, replay profiles and sampled Task\n"
           << "ownership. It does not open endpoints, measure Queue occupancy or read\n"
           << "retained messages. Topology and ownership are separate observations.\n"
           << "--producer-status samples committed occupancy and retained ranges.\n"
           << "--queue-pressure samples accepted sequences and returned credit.\n"
           << "--replay prints accepted records in Queue sequence order from a frozen\n"
           << "producer cut. The requested endpoints are inclusive. Omit the last\n"
           << "sequence to read through that cut. Replay opens no messaging endpoint.\n";
  }

  struct Options
  {
    std::filesystem::path _session;
    std::filesystem::path _capture;
    InspectionLimits _inspection;
    std::uint64_t _captureBytes{67108864};
    std::uint64_t _outputBytes{16777216};
  };

  std::uint64_t unsigned_value(std::string_view text, std::string_view option)
  {
    std::uint64_t result{};
    const auto parsed = std::from_chars(text.data(), text.data() + text.size(), result);
    if (text.empty() || parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size())
    {
      fail(ErrorCode::InvalidArgument, "cli." + std::string{option}, "Expected an unsigned decimal integer");
    }
    return result;
  }

  Options parse_options(int argc, char** argv)
  {
    if (argc < 3)
    {
      fail(ErrorCode::InvalidArgument, "cli", "Expected a Session directory and capture file; use --help");
    }
    Options result;
    result._session = argv[1];
    result._capture = argv[2];
    std::set<std::string_view> seen;
    for (int index = 3; index < argc; index += 2)
    {
      const std::string_view option{argv[index]};
      if (!seen.insert(option).second || index + 1 == argc)
      {
        fail(ErrorCode::InvalidArgument, "cli." + std::string{option}, "A limit needs one value and may be supplied only once");
      }
      const auto limit = unsigned_value(argv[index + 1], option);
      if (option == "--max-record-bytes")
      {
        result._inspection._maxRecordBytes = limit;
      }
      else if (option == "--max-capture-bytes")
      {
        result._captureBytes = limit;
      }
      else if (option == "--max-text-bytes")
      {
        result._inspection._maxTextBytes = limit;
      }
      else if (option == "--max-catalog-bytes")
      {
        result._inspection._maxCatalogBytes = limit;
      }
      else if (option == "--max-output-bytes")
      {
        result._outputBytes = limit;
      }
      else
      {
        fail(ErrorCode::InvalidArgument, "cli." + std::string{option}, "Unknown option");
      }
    }
    return result;
  }

  MessageInspector open_inspector(const Options& options)
  {
    auto session = angaria::detail::value_or_throw<ToolFailure>(Session::attach(options._session));
    return angaria::detail::value_or_throw<ToolFailure>(MessageInspector::from_session(session, options._inspection));
    // The inspector owns its Field/schema definitions. Session attachment and
    // any required recovery finish before capture reading begins.
  }

  std::string_view selection_name(SelectionPolicy policy)
  {
    switch (policy)
    {
      case SelectionPolicy::Strict: return "strict";
      case SelectionPolicy::Fair: return "fair";
      case SelectionPolicy::WeightedRandom: return "weighted_random";
      case SelectionPolicy::RoundRobin: return "round_robin";
    }
    return "unknown";
  }

  std::string_view delivery_name(DeliveryPolicy policy)
  {
    switch (policy)
    {
      case DeliveryPolicy::RecoverFromLog: return "recover_from_log";
      case DeliveryPolicy::AllowLoss: return "allow_loss";
      case DeliveryPolicy::Ephemeral: return "ephemeral";
    }
    return "unknown";
  }

  std::string_view payload_name(PayloadFormat format)
  {
    switch (format)
    {
      case PayloadFormat::Binary: return "binary";
      case PayloadFormat::Json: return "json";
      case PayloadFormat::Xml: return "xml";
      case PayloadFormat::Csv: return "csv";
      case PayloadFormat::Text: return "text";
      case PayloadFormat::OpaqueBytes: return "opaque_bytes";
      case PayloadFormat::FixTagValue: return "fix_tag_value";
      case PayloadFormat::Sbe: return "sbe";
    }
    return "unknown";
  }

  std::string_view state_name(EntityState state)
  {
    return state == EntityState::Active ? "active" : "draft";
  }

  template<typename Number>
  void write_optional(std::ostream& output, std::optional<Number> value)
  {
    if (value)
    {
      output << *value;
    }
    else
    {
      output << "n/a";
    }
  }

  template<typename Id>
  void write_ids(std::ostream& output, const std::vector<Id>& ids)
  {
    const char* separator = "";
    for (const auto id : ids)
    {
      output << separator << static_cast<std::uint64_t>(id);
      separator = ",";
    }
  }

  void write_session_header(std::ostream& output, const SessionMetadata& metadata, const SessionOptions& options,
                             const RegistrySnapshot& snapshot)
  {
    output << "SESSION\tid=" << std::hex << std::setfill('0') << std::setw(16) << metadata._session._high
           << std::setw(16) << metadata._session._low << std::dec << std::setfill(' ') << "\tname=";
    write_diagnostic_text(output, options._name);
    output << "\tregistry_revision=" << snapshot._revision << "\tangaria_version=";
    write_diagnostic_text(output, metadata._angariaVersion);
    output << "\tapplication_version=";
    write_diagnostic_text(output, metadata._applicationVersion);
    output << "\tstorage=" << (options._storage == StorageMapping::TwoPlane ? "two_plane" : "segmented")
           << "\tsegment_bytes=";
    write_optional(output, options._segmentBytes);
    const auto& limits = options._limits;
    output << "\nLIMITS\ttasks=" << limits._tasks << "\tqueues=" << limits._queues
           << "\tsource_sets=" << limits._sourceSets << "\tpublishing_sets=" << limits._publishingSets
           << "\tmemberships_per_set=" << limits._membershipsPerSet << "\tfields=" << limits._fields
           << "\tmessage_schemas=" << limits._messageSchemas << "\tsymbols=" << limits._symbols
           << "\tstring_pool_bytes=" << limits._stringPoolBytes << "\tregistry_log_bytes=" << options._maxLogBytes
           << "\tdefault_producer_log_bytes=" << options._producerLogBytes
           << "\tdefault_producer_log_publications=" << options._producerLogPublications << '\n';
  }

  void write_tasks(std::ostream& output, const RegistrySnapshot& snapshot, const SessionOptions& options,
                   const std::vector<TaskRuntimeInfo>& ownership)
  {
    std::set<TaskId> recorded;
    std::set<TaskId> ephemeral;
    for (const auto& entry : snapshot._queues)
    {
      const auto& queue = entry._descriptor;
      auto& producers = queue._delivery.value_or(options._defaults._delivery) == DeliveryPolicy::Ephemeral
          ? ephemeral : recorded;
      producers.insert(queue._producer);
    }
    for (const auto& entry : snapshot._tasks)
    {
      const auto& task = entry._descriptor;
      const bool records = recorded.contains(entry._id);
      const bool sendsEphemeral = ephemeral.contains(entry._id);
      const bool hasRecordedLog = records && !sendsEphemeral;
      std::string_view profile = "id_only";
      if (sendsEphemeral)
      {
        profile = records ? "unsupported_mixed" : "none";
      }
      else if (records)
      {
        profile = task._producerLogDiskLimited ? "disk_limited" : "bounded";
      }
      output << "TASK\tid=" << static_cast<std::uint64_t>(entry._id) << "\tname=";
      write_diagnostic_text(output, task._name);
      output << "\tkind=" << (task._kind == TaskKind::Process ? "process" : "thread") << "\tparent_task_id=";
      if (task._process)
      {
        output << static_cast<std::uint64_t>(*task._process);
      }
      else
      {
        output << "n/a";
      }
      output << "\tproducer_log=" << profile << "\tproducer_log_bytes=";
      const bool bounded = hasRecordedLog && !task._producerLogDiskLimited;
      write_optional(output, bounded ? std::optional{task._producerLogBytes.value_or(options._producerLogBytes)} :
          std::nullopt);
      output << "\tproducer_log_publications=";
      write_optional(output, bounded ?
          std::optional{task._producerLogPublications.value_or(options._producerLogPublications)} : std::nullopt);
      output << "\tproducer_log_segment_bytes=";
      write_optional(output, hasRecordedLog ? task._producerLogSegmentBytes : std::nullopt);
      output << '\n';
    }

    // The ownership sample can include Tasks registered after the topology cut.
    // Join on identity so it cannot associate those samples with another Task.
    for (const auto& info : ownership)
    {
      const auto entry = std::lower_bound(snapshot._tasks.begin(), snapshot._tasks.end(), info._task,
          [](const TaskSnapshot& candidate, TaskId id)
      {
        return candidate._id < id;
      });
      if (entry == snapshot._tasks.end() || entry->_id != info._task)
      {
        continue;
      }
      output << "OWNERSHIP\ttask_id=" << static_cast<std::uint64_t>(info._task)
             << "\tattached=" << (info._attached ? "yes" : "no")
             << "\tprocess_id=" << info._processId << "\tthread_id=" << info._threadId
             << "\tincarnation=" << info._incarnation << "\trestart_count=" << info._restartCount
             << "\tlast_attached_ns=";
      if (info._lastAttachedAt)
      {
        output << info._lastAttachedAt->time_since_epoch().count();
      }
      else
      {
        output << "n/a";
      }
      output << '\n';
    }
  }

  void write_topology(std::ostream& output, const RegistrySnapshot& snapshot, const PolicyDefaults& defaults)
  {
    for (const auto& entry : snapshot._queues)
    {
      const auto& queue = entry._descriptor;
      const auto delivery = queue._delivery.value_or(defaults._delivery);
      const auto ring = queue._ringCapacity.value_or(defaults._ringCapacity);
      output << "QUEUE\tid=" << static_cast<std::uint64_t>(entry._id) << "\tname=";
      write_diagnostic_text(output, queue._name);
      output << "\tstate=" << state_name(entry._state)
             << "\tproducer_task_id=" << static_cast<std::uint64_t>(queue._producer)
             << "\tsource_id=" << static_cast<std::uint64_t>(queue._sourceSet)
             << "\tpriority=" << static_cast<unsigned>(queue._priority)
             << "\tdelivery=" << delivery_name(delivery) << "\tring_capacity=" << ring << "\tcredit_limit=";
      write_optional(output, delivery == DeliveryPolicy::AllowLoss ? std::nullopt : std::optional{ring});
      output << "\treplay=" << (delivery == DeliveryPolicy::Ephemeral ? "none" : "recorded")
             << "\tephemeral_payload_bytes=";
      write_optional(output, queue._ephemeralPayloadBytes);
      output << '\n';
    }
    for (const auto& entry : snapshot._sources)
    {
      const auto& source = entry._descriptor;
      output << "SOURCE\tid=" << static_cast<std::uint64_t>(entry._id) << "\tname=";
      write_diagnostic_text(output, source._name);
      output << "\tstate=" << state_name(entry._state) << "\towner_task_id=" << static_cast<std::uint64_t>(source._owner)
             << "\tselection=" << selection_name(source._selection.value_or(defaults._selection))
             << "\twait=" << (source._wait.value_or(defaults._wait) == WaitPolicy::Spin ? "spin" : "eventfd")
             << "\tacknowledgment="
             << (source._acknowledgment.value_or(defaults._acknowledgment) == AcknowledgmentMode::None ? "none" : "required")
             << "\tmembers=";
      write_ids(output, entry._members);
      output << '\n';
    }
    for (const auto& entry : snapshot._publishing)
    {
      const auto& publishing = entry._descriptor;
      output << "PUBLISHING\tid=" << static_cast<std::uint64_t>(entry._id) << "\tname=";
      write_diagnostic_text(output, publishing._name);
      output << "\tstate=" << state_name(entry._state)
             << "\towner_task_id=" << static_cast<std::uint64_t>(publishing._owner)
             << "\tacceptance="
             << (publishing._acceptance.value_or(defaults._acceptance) == AcceptancePolicy::Partial ? "partial" : "all_destinations")
             << "\ttopology_revision=" << entry._topologyRevision << "\tdestinations=";
      write_ids(output, publishing._destinations);
      output << '\n';
    }
  }

  std::uint64_t fixed_payload_bytes(const MessageDescriptor& schema, const std::vector<FieldSnapshot>& fields)
  {
    std::uint64_t bytes{};
    for (const auto id : schema._fields)
    {
      const auto field = std::lower_bound(fields.begin(), fields.end(), id, [](const FieldSnapshot& entry, FieldId key)
      {
        return entry._descriptor._id < key;
      });
      const auto end = field == fields.end() || field->_descriptor._id != id ? std::nullopt :
          angaria::detail::checked_add(bytes, field->_descriptor._size);
      if (!end)
      {
        fail(ErrorCode::IoError, "registry.schema.fields", "Invalid Field width in the captured schema");
      }
      // A registered Field's width already includes any nested layout.
      bytes = *end;
    }
    return bytes;
  }

  void write_schemas(std::ostream& output, const RegistrySnapshot& snapshot)
  {
    for (const auto& entry : snapshot._fields)
    {
      const auto& field = entry._descriptor;
      output << "FIELD\tid=" << static_cast<std::uint64_t>(field._id) << "\tname=";
      write_diagnostic_text(output, field._name);
      output << "\tbytes=" << field._size << '\n';
    }
    for (const auto& entry : snapshot._messages)
    {
      const auto& schema = entry._descriptor;
      const bool fixed = schema._payloadProfile == PayloadProfile::FixedBinary;
      output << "SCHEMA\ttype=" << static_cast<std::uint64_t>(schema._schema._type)
             << "\tversion=" << schema._schema._version << "\tname=";
      write_diagnostic_text(output, schema._name);
      output << "\tpayload_profile=" << (fixed ? "fixed_binary" : "bounded_bytes")
             << "\tpayload_format=" << payload_name(schema.payload_format()) << "\tmax_payload_bytes=";
      write_optional(output, schema._maxPayloadBytes);
      output << "\tfixed_payload_bytes=";
      write_optional(output, fixed ? std::optional{fixed_payload_bytes(schema, snapshot._fields)} : std::nullopt);
      output << "\tfields=";
      write_ids(output, schema._fields);
      output << '\n';
    }
  }

  void flush_output(const char* errorMessage)
  {
    std::cout.flush();
    if (!std::cout)
    {
      fail(ErrorCode::IoError, "cli.stdout", errorMessage);
    }
  }

  void inspect_session(const std::filesystem::path& directory)
  {
    using angaria::detail::value_or_throw;
    auto session = value_or_throw<ToolFailure>(Session::attach(directory));
    const auto metadata = value_or_throw<ToolFailure>(session.metadata());
    const auto options = value_or_throw<ToolFailure>(session.options());
    const auto registry = session.registry();
    const auto snapshot = value_or_throw<ToolFailure>(registry.snapshot());
    const auto ownership = value_or_throw<ToolFailure>(registry.task_statuses());

    write_session_header(std::cout, metadata, options, snapshot);
    write_tasks(std::cout, snapshot, options, ownership);
    write_topology(std::cout, snapshot, options._defaults);
    write_schemas(std::cout, snapshot);
    flush_output("Cannot flush Session report output");
  }

  struct OperatorLimits
  {
    ResourceScanLimits _scan;
    ArchiveLimits _archive;
  };

  OperatorLimits parse_operator_limits(int argc, char** argv, int firstOption, bool replay = false)
  {
    OperatorLimits result;
    std::set<std::string_view> seen;
    for (int index = firstOption; index < argc; index += 2)
    {
      const std::string_view option{argv[index]};
      if (!seen.insert(option).second || index + 1 == argc)
      {
        fail(ErrorCode::InvalidArgument, "cli." + std::string{option}, "A limit needs one value and may be supplied only once");
      }
      const auto value = unsigned_value(argv[index + 1], option);
      if (value == 0)
      {
        fail(ErrorCode::InvalidArgument, "cli." + std::string{option}, "A limit must be positive");
      }
      if (option == "--max-scan-bytes")
      {
        result._scan._maxBytes = value;
        result._archive._maxArchiveBytes = value;
      }
      else if (option == "--max-records")
      {
        result._scan._maxRecords = value;
        result._archive._maxRecords = value;
      }
      else if (replay && option == "--max-record-bytes")
      {
        result._archive._maxRecordBytes = value;
      }
      else if (replay && option == "--max-text-bytes")
      {
        result._archive._maxTextBytes = value;
      }
      else
      {
        fail(ErrorCode::InvalidArgument, "cli." + std::string{option}, "Unknown operator scan limit");
      }
    }
    return result;
  }

  void inspect_producer(const std::filesystem::path& directory, std::string_view taskName, ResourceScanLimits limits)
  {
    using angaria::detail::value_or_throw;
    auto session = value_or_throw<ToolFailure>(Session::attach(directory));
    const auto producer = value_or_throw<ToolFailure>(session.registry().find_task(taskName));
    const auto status = value_or_throw<ToolFailure>(session.recorded_producer_status(producer, limits));
    const auto& capacity = status._capacity;
    std::cout << "PRODUCER_STATUS\ttask_id=" << static_cast<std::uint64_t>(producer)
              << "\tused_bytes=" << capacity._usedBytes << "\tused_records=" << capacity._usedRecords
              << "\tdisk_limited=" << (capacity._diskLimited ? "yes" : "no")
              << "\treserved_bytes=";
    write_optional(std::cout, capacity._diskLimited ? std::nullopt : std::optional{capacity._reservedBytes});
    std::cout << "\treserved_records=";
    write_optional(std::cout, capacity._diskLimited ? std::nullopt : std::optional{capacity._reservedRecords});
    std::cout << "\tremaining_bytes=";
    write_optional(std::cout, capacity._diskLimited ? std::nullopt : std::optional{capacity._remainingBytes});
    std::cout << "\tremaining_records=";
    write_optional(std::cout, capacity._diskLimited ? std::nullopt : std::optional{capacity._remainingRecords});
    std::cout << "\tallocated_bytes=";
    write_optional(std::cout, capacity._allocatedBytes);
    std::cout << "\tfilesystem_available_bytes=";
    write_optional(std::cout, capacity._filesystemAvailableBytes);
    const auto write_boundary = [](std::string_view name, const std::optional<PublicationId>& id)
    {
      std::cout << '\t' << name << "_incarnation=";
      write_optional(std::cout, id ? std::optional{id->_producer._incarnation} : std::nullopt);
      std::cout << '\t' << name << "_publication=";
      write_optional(std::cout, id ? std::optional{id->_sequence} : std::nullopt);
    };
    write_boundary("first", status._firstPublication);
    write_boundary("last", status._lastPublication);
    std::cout << '\n';
    for (const auto& range : status._queues)
    {
      std::cout << "RETAINED_RANGE\tqueue_id=" << static_cast<std::uint64_t>(range._queue)
                << "\tfirst_sequence=" << range._firstSequence << "\tlast_sequence=" << range._lastSequence
                << "\texpired_history=" << (range._hasExpiredHistory ? "yes" : "no") << '\n';
    }
    flush_output("Cannot flush producer status output");
  }

  void inspect_pressure(const std::filesystem::path& directory, std::string_view queueName, ResourceScanLimits limits)
  {
    using angaria::detail::value_or_throw;
    auto session = value_or_throw<ToolFailure>(Session::attach(directory));
    const auto queue = value_or_throw<ToolFailure>(session.registry().find_queue(queueName));
    const auto status = value_or_throw<ToolFailure>(session.queue_pressure(queue, limits));
    std::cout << "QUEUE_PRESSURE\tqueue_id=" << static_cast<std::uint64_t>(status._queue)
              << "\tdelivery=" << delivery_name(status._delivery) << "\tring_capacity=" << status._ringCapacity
              << "\taccepted_sequence=" << status._acceptedSequence << "\treturned_sequence=" << status._returnedSequence
              << "\tunreturned=" << status._unreturned << "\tavailable_credits=";
    write_optional(std::cout, status._availableCredits);
    std::cout << "\tgeneration=";
    if (status._ephemeralGeneration)
    {
      const auto& generation = *status._ephemeralGeneration;
      std::cout << std::hex << std::setfill('0') << std::setw(16) << generation._high
                << std::setw(16) << generation._low << std::dec << std::setfill(' ');
    }
    else
    {
      std::cout << "n/a";
    }
    std::cout << '\n';
    flush_output("Cannot flush Queue pressure output");
  }

  void inspect_replay(int argc, char** argv)
  {
    using angaria::detail::value_or_throw;
    if (argc < 5)
    {
      fail(ErrorCode::InvalidArgument, "cli.replay", "--replay requires a Session, Queue name, first sequence and optional last sequence");
    }
    const auto first = unsigned_value(argv[4], "first-sequence");
    const bool hasLast = argc > 5 && !std::string_view{argv[5]}.starts_with("--");
    const auto last = hasLast ? std::optional{unsigned_value(argv[5], "last-sequence")} : std::nullopt;
    const auto limits = parse_operator_limits(argc, argv, hasLast ? 6 : 5, true);
    if (first == 0 || (last && *last < first))
    {
      fail(ErrorCode::InvalidArgument, "cli.replay", "Use a positive first sequence and a last sequence at or after it");
    }
    auto session = value_or_throw<ToolFailure>(Session::attach(argv[2]));
    const auto queue = value_or_throw<ToolFailure>(session.registry().find_queue(argv[3]));
    const auto archive = value_or_throw<ToolFailure>(LogArchive::capture_queue_producer(session, queue, limits._archive));
    (void)value_or_throw<ToolFailure>(archive.inspect_queue(std::cout, queue, first, last));
    flush_output("Cannot flush replay output");
  }

  void inspect_capture(const Options& options)
  {
    const auto inspector = open_inspector(options);
    std::ifstream input(options._capture, std::ios::binary);
    if (!input)
    {
      fail(ErrorCode::IoError, options._capture.string(), "Cannot open capture for reading");
    }
    auto reader = angaria::detail::value_or_throw<ToolFailure>(MessageCaptureReader::create(input, options._inspection._maxRecordBytes,
                                                     options._captureBytes));
    std::uint64_t outputBytes{};
    for (;;)
    {
      const auto offset = reader.bytes_read();
      const auto index = reader.records_read();
      auto next = angaria::detail::value_or_throw<ToolFailure>(reader.read_next());
      if (!next)
      {
        break;
      }
      auto rendered = inspector.inspect(next->view());
      if (auto* error = std::get_if<Error>(&rendered))
      {
        error->_path = "capture.records[" + std::to_string(index) + "]@" +
            std::to_string(offset) + "." + error->_path;
      }
      const auto text = angaria::detail::value_or_throw<ToolFailure>(std::move(rendered));
      if (text.size() > options._outputBytes - outputBytes ||
          text.size() > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max()))
      {
        fail(ErrorCode::CapacityExceeded, "capture.records[" + std::to_string(index) + "]@" +
             std::to_string(offset) + ".output", "Complete rendered record exceeds the remaining output budget");
      }
      // Previous records may already be printed if a later record fails. Each
      // new record's complete text is checked before any of its bytes are sent.
      std::cout.write(text.data(), static_cast<std::streamsize>(text.size()));
      if (!std::cout)
      {
        fail(ErrorCode::IoError, "cli.stdout", "Cannot write rendered capture output");
      }
      outputBytes += text.size();
    }
    flush_output("Cannot flush rendered capture output");
  }
}

int main(int argc, char** argv)
{
  if (argc == 2 && std::string_view{argv[1]} == "--help")
  {
    usage(std::cout);
    return 0;
  }
  try
  {
    if (argc > 1 && std::string_view{argv[1]} == "--session")
    {
      if (argc != 3)
      {
        fail(ErrorCode::InvalidArgument, "cli.session", "--session requires one Session directory");
      }
      inspect_session(argv[2]);
    }
    else if (argc > 1 && std::string_view{argv[1]} == "--producer-status")
    {
      if (argc < 4)
      {
        fail(ErrorCode::InvalidArgument, "cli.producer_status", "--producer-status requires a Session directory and Task name");
      }
      inspect_producer(argv[2], argv[3], parse_operator_limits(argc, argv, 4)._scan);
    }
    else if (argc > 1 && std::string_view{argv[1]} == "--queue-pressure")
    {
      if (argc < 4)
      {
        fail(ErrorCode::InvalidArgument, "cli.queue_pressure", "--queue-pressure requires a Session directory and Queue name");
      }
      inspect_pressure(argv[2], argv[3], parse_operator_limits(argc, argv, 4)._scan);
    }
    else if (argc > 1 && std::string_view{argv[1]} == "--replay")
    {
      inspect_replay(argc, argv);
    }
    else
    {
      inspect_capture(parse_options(argc, argv));
    }
    return 0;
  }
  catch (const ToolFailure& failure)
  {
    std::cerr << error_name(failure._error._code) << " at ";
    write_diagnostic_text(std::cerr, failure._error._path);
    std::cerr << ": ";
    write_diagnostic_text(std::cerr, failure._error._message);
    std::cerr << '\n';
  }
  catch (const std::bad_alloc&)
  {
    std::cerr << "CapacityExceeded at cli.memory: Insufficient process memory\n";
  }
  catch (const std::exception& error)
  {
    std::cerr << "IoError at cli: ";
    write_diagnostic_text(std::cerr, error.what());
    std::cerr << '\n';
  }
  return 1;
}
