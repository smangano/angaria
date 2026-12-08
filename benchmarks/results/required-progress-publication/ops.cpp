// Private ProgressStore fixture. Each process creates and owns its fresh ledger.
// Queue selection, payload work, and endpoint hint publication are outside this scope.
#include "recorded_progress.h"
#include "native_atomic.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include <unistd.h>
#if defined(__APPLE__)
#include <mach/mach_time.h>
#else
#include <time.h>
#endif

namespace
{
  using namespace angaria;
  namespace recorded = detail::recorded;
  namespace mapped = detail::mapped;

  void require(bool condition, const char* message)
  {
    if (!condition)
    {
      throw std::runtime_error(message);
    }
  }

  template<class T>
  T checked(Result<T> result)
  {
    if (const auto* error = std::get_if<Error>(&result))
    {
      throw std::runtime_error(error->_path + ": " + error->_message);
    }
    return std::get<T>(std::move(result));
  }

  std::uint64_t ticks()
  {
#if defined(__APPLE__)
    return mach_absolute_time();
#else
    timespec value{};
    require(clock_gettime(CLOCK_MONOTONIC_RAW, &value) == 0, "clock_gettime failed");
    return static_cast<std::uint64_t>(value.tv_sec) * 1000000000 + value.tv_nsec;
#endif
  }

  void measure(const std::filesystem::path& path, std::uint64_t warmup, std::uint64_t measured)
  {
    require(measured > 0 && measured <= 1048576 && warmup <= 8192, "Invalid sample count");
    const auto count = warmup + measured;
    auto producer = checked(mapped::NativeFile::create_exclusive(path / "producer", 4096));
    auto connection = checked(mapped::NativeFile::create_exclusive(path / "connection", 4096));
    checked(producer.reserve(4096));
    checked(connection.reserve(4096));
    recorded::ProgressOptions options;
    options._path = path / "progress.bin";
    options._session = {ticks(), static_cast<std::uint64_t>(getpid())};
    options._consumer = TaskId{6};
    options._source = SourceQueueSetId{2};
    options._topologyRevision = 1;
    options._liveAbiProfile = checked(mapped::qualify_native_profile())._liveAbiProfile;
    options._selection = SelectionPolicy::RoundRobin;
    options._bindings.push_back({QueueId{4}, TaskId{3}, 1, checked(connection.identity()),
                                 checked(producer.identity()), count, 1});
    static_assert(recorded::progress_receipt_bytes == 64);
    checked(recorded::ProgressStore::create(options));
    const TaskClaim actor{options._session, options._consumer, 7};
    std::vector<std::array<std::uint64_t, 8>> rows(count);
    for (auto& row : rows)
    {
      row[0] = ticks();
      row[1] = ticks();
    }
    {
      auto store = checked(recorded::ProgressStore::open(options));
      const auto previous = checked(store.snapshot());
      recorded::ProgressImage attach;
      attach._generation = previous._generation + 1;
      attach._source = previous._source;
      attach._source._actorIncarnation = 7;
      checked(store.commit(attach));
      for (std::uint64_t sequence = 1; sequence <= count; ++sequence)
      {
        auto& row = rows[sequence - 1];
        const UtcTimestamp issueTime{std::chrono::nanoseconds{2 * sequence}};
        const UtcTimestamp ackTime{std::chrono::nanoseconds{2 * sequence + 1}};
        const auto reference = 4096 + 128 * sequence;
        row[2] = ticks();
        const auto issued = store.issue(actor, 0, sequence, reference, issueTime);
        row[3] = ticks();
        checked(issued._outcome);
        require(issued._image.has_value(), "Issue has no image");
        const auto& image = *issued._image;
        require(image._inputIndex == 0 && image._receiptSequence == sequence &&
                image._source._pinSequence == sequence && image._source._pinIssuance == sequence &&
                image._input._credit == sequence && image._input._protectedReference == reference &&
                image._receipt == recorded::ProgressReceipt{recorded::ProgressReceiptState::Issued, 7, sequence,
                                                            issueTime, std::nullopt}, "Wrong issued identity or receipt");
        const DeliveryToken token{actor, options._source, options._bindings[0]._queue,
                                  image._receiptSequence, image._receipt._issuance};
        row[4] = ticks();
        const auto acknowledged = store.acknowledge(token, ackTime);
        row[5] = ticks();
        checked(acknowledged._outcome);
        require(acknowledged._image.has_value(), "ACK has no image");
        const auto& after = *acknowledged._image;
        require(after._inputIndex == 0 && after._receiptSequence == sequence &&
                after._source._pinInput == recorded::progress_no_index && after._input._acknowledged == sequence &&
                after._input._resolved == sequence && after._input._credit == sequence &&
                after._generation == image._generation + 1 &&
                after._receipt == recorded::ProgressReceipt{recorded::ProgressReceiptState::Acknowledged,
                                                             7, sequence, issueTime, ackTime}, "Wrong ACK identity or receipt");
      }
      const auto current = checked(store.snapshot());
      require(current._generation == attach._generation + 2 * count, "Final generation differs");
    }
    for (auto& row : rows)
    {
      row[6] = ticks();
      row[7] = ticks();
    }
    std::ofstream out(path / "operations.bin", std::ios::binary);
    out.write(reinterpret_cast<const char*>(rows.data()), static_cast<std::streamsize>(rows.size() * sizeof(rows[0])));
    out.close();
    require(out.good(), "Failed to write timing records");
#if defined(__APPLE__)
    mach_timebase_info_data_t timebase{};
    require(mach_timebase_info(&timebase) == KERN_SUCCESS, "No Mach clock calibration");
    std::cout << "{\"clock\":\"mach_absolute_time\",\"numer\":" << timebase.numer << ",\"denom\":" << timebase.denom;
#else
    std::cout << "{\"clock\":\"CLOCK_MONOTONIC_RAW\",\"numer\":1,\"denom\":1";
#endif
    std::cout << ",\"session_high\":" << options._session._high << ",\"pid\":" << getpid()
              << ",\"warmup\":" << warmup << ",\"measured\":" << measured << "}\n";
  }
}

int main(int argc, char** argv)
{
  try
  {
    require(argc == 4, "Use DIRECTORY WARMUP MEASURED");
    measure(argv[1], std::stoull(argv[2]), std::stoull(argv[3]));
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
