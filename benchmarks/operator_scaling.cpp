// Prepare the same retained inputs once, then run each cold observation in
// a fresh process. Render timings include the cursor and formatted messages.
#include "angaria/detail/error_support.h"
#include "angaria/log.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <sys/resource.h>

namespace
{
  using namespace angaria;
  using Clock = std::chrono::steady_clock;

  struct ApiFailure
  {
    Error _error;
  };

  template<typename T>
  T value(Result<T> result)
  {
    return detail::value_or_throw<ApiFailure>(std::move(result));
  }

  void require(bool condition, const char* message)
  {
    if (!condition)
    {
      throw std::runtime_error(message);
    }
  }

  auto elapsed(Clock::time_point start)
  {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count();
  }

  void prepare(const std::filesystem::path& directory, std::uint32_t queues, std::uint32_t fields,
               std::uint64_t records)
  {
    require(queues >= 1 && queues <= 512 && fields >= 1 && fields <= 512 && records <= 1024,
            "Use 1–512 Queues, 1–512 Fields, and at most 1024 records");
    SessionOptions options;
    options._directory = directory;
    options._name = "Operator scaling";
    options._maxLogBytes = 8 * 1024 * 1024;
    options._producerLogBytes = 1048576;
    options._producerLogPublications = 1024;
    options._limits = CapacityLimits::empty().tasks(2).queues(queues).source_sets(1)
                         .memberships_per_set(queues).fields(fields).message_schemas(1);
    auto created = value(Session::create(options, TaskDescriptor{"Producer"}));
    auto registry = created._creator.registry();
    const auto consumer = value(registry.register_task(TaskDescriptor{"Consumer"}));
    SourceQueueSetDescriptor source;
    source._name = "Inputs";
    source._owner = consumer;
    source._acknowledgment = AcknowledgmentMode::None;
    const auto sourceId = value(registry.register_source_set(source));
    std::vector<QueueId> routes;
    routes.reserve(queues);
    for (std::uint32_t index = 0; index < queues; ++index)
    {
      QueueDescriptor route;
      route._name = "Queue" + std::to_string(index);
      route._producer = created._creator.claim()._task;
      route._sourceSet = sourceId;
      route._ringCapacity = index == 0 ? std::max<std::uint64_t>(1u, records) : 1u;
      routes.push_back(value(registry.register_queue(route)));
    }
    (void)value(registry.activate_source_set(sourceId));
    for (const auto queue : routes)
    {
      (void)value(registry.activate_queue(queue));
    }

    constexpr FieldId payloadField{0xee000001};
    for (std::uint32_t index = 0; index < fields; ++index)
    {
      (void)value(registry.register_field(FieldDescriptor{
          FieldId{0xee000001u + index}, "Value" + std::to_string(index), EFieldBase::BASE_UINT64, 8}));
    }
    MessageDescriptor message;
    message._schema = {MessageType{1}, 1};
    message._name = "Value";
    message._fields = {payloadField};
    const auto schema = value(registry.register_message(message));
    auto writer = value(created._creator.open_writer(routes.front()));
    const std::array<std::byte, 8> bytes{std::byte{42}};
    MessageHeader header;
    header._schema = schema;
    header._payloadBytes = bytes.size();
    for (std::uint64_t index = 0; index < records; ++index)
    {
      const auto report = value(writer.send(value(created._creator.next_publication_id()), MessageView{header, bytes}));
      require(report._status == AcceptanceStatus::Accepted, "Fixture send failed");
    }
  }

  void pressure(const std::filesystem::path& directory)
  {
    auto session = value(Session::attach(directory));
    const auto queue = value(session.registry().find_queue("Queue0"));
    const auto measure = [&]
    {
      const auto start = Clock::now();
      const auto sample = value(session.queue_pressure(queue));
      const auto ns = elapsed(start);
      require(sample._acceptedSequence == 0 && sample._returnedSequence == 0 && sample._availableCredits == 1,
              "Empty Queue reported unexpected pressure");
      return ns;
    };
    const auto cold = measure();
    const auto warm = measure();
    rusage usage{};
    require(::getrusage(RUSAGE_SELF, &usage) == 0, "Could not read peak RSS");
#if defined(__linux__)
    const auto rss = usage.ru_maxrss * 1024;
#else
    const auto rss = usage.ru_maxrss;
#endif
    std::cout << "cold_ns,warm_ns,peak_rss_bytes\n" << cold << ',' << warm << ',' << rss << '\n';
  }

  void render(const std::filesystem::path& directory, const std::filesystem::path& output, std::uint64_t count)
  {
    auto session = value(Session::attach(directory));
    const auto queue = value(session.registry().find_queue("Queue0"));
    auto archive = value(LogArchive::capture_queue_producer(session, queue));
    std::ostringstream text;
    const auto start = Clock::now();
    (void)value(archive.inspect_queue(text, queue, 1, count));
    const auto ns = elapsed(start);
    const auto rendered = std::move(text).str();
    std::size_t lines{};
    constexpr std::string_view valueLine = "uint64 = 42";
    for (auto offset = rendered.find(valueLine); offset != std::string::npos;
         offset = rendered.find(valueLine, offset + valueLine.size()))
    {
      ++lines;
    }
    require(lines == count, "Decoded values or replay count differ");
    std::ofstream saved(output, std::ios::binary);
    saved << rendered;
    require(static_cast<bool>(saved), "Could not save rendered replay");
    std::cout << "render_ns,records,output_bytes\n" << ns << ',' << count << ',' << rendered.size() << '\n';
  }
}

int main(int argc, char** argv)
{
  try
  {
    const std::string_view mode = argc > 1 ? argv[1] : "";
    if (mode == "prepare" && argc == 6)
    {
      prepare(argv[2], static_cast<std::uint32_t>(std::stoul(argv[3])),
              static_cast<std::uint32_t>(std::stoul(argv[4])), std::stoull(argv[5]));
    }
    else if (mode == "pressure" && argc == 3)
    {
      pressure(argv[2]);
    }
    else if (mode == "render" && argc == 5)
    {
      render(argv[2], argv[3], std::stoull(argv[4]));
    }
    else
    {
      std::cerr << "Usage: angaria_operator_scaling prepare NEW_SESSION QUEUES FIELDS RECORDS\n"
                << "       angaria_operator_scaling pressure SESSION\n"
                << "       angaria_operator_scaling render SESSION OUTPUT RECORDS\n";
      return 2;
    }
    return 0;
  }
  catch (const ApiFailure& failure)
  {
    std::cerr << detail::error_name(failure._error._code) << " at " << failure._error._path
              << ": " << failure._error._message << '\n';
  }
  catch (const std::exception& failure)
  {
    std::cerr << failure.what() << '\n';
  }
  return 1;
}
