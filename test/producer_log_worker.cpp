// Independent exec process for private producer-log qualification. Pipes carry
// test barriers only; accepted data always travels through the actual mapped log.
#include "producer_log_fixture.h"
#include "process_support.h"
#include "coordination_descriptor.h"
#include "native_claim.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <csignal>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include <unistd.h>
#include <sys/resource.h>

namespace
{
  namespace recorded = angaria::detail::recorded;
  namespace mapped = angaria::detail::mapped;
  namespace support = angaria::test_support;

  template <typename T>
  bool wrong_owner(const angaria::Result<T>& result)
  {
    const auto* error = std::get_if<angaria::Error>(&result);
    return error != nullptr && error->_code == angaria::ErrorCode::WrongOwner;
  }

  template <typename Check>
  void check_in_fork_child(Check&& check)
  {
    const auto child = ::fork();
    if (child == -1)
    {
      throw std::runtime_error("Cannot fork ownership-token observer");
    }
    if (child == 0)
    {
      ::alarm(3);
      try
      {
        ::_exit(check() ? 0 : 1);
      }
      catch (...)
      {
        ::_exit(2);
      }
    }
    const auto status = support::wait_for_exit(child, "Cannot reap ownership-token child", "Ownership-token child deadline");
    if (support::exit_code(status) != 0)
    {
      throw std::runtime_error("Forked ownership checks did not reject inherited state");
    }
  }

  void process_token_first(const std::filesystem::path& directory)
  {
    // This fresh exec has opened no NativeFile or NativeClaim. Binding a token
    // alone must install the handler, with no descriptor needed to keep it alive.
    if (mapped::owns_process(mapped::ProcessToken{}))
    {
      throw std::runtime_error("An empty process token must not own a process");
    }
    const auto token = support::require_value(mapped::bind_process_token(directory));
    const auto copied = token;
    if (!mapped::owns_process(token) || !mapped::owns_process(copied))
    {
      throw std::runtime_error("A bound process token must belong to this process");
    }
    check_in_fork_child([&]
    {
      return !mapped::owns_process(token) && !mapped::owns_process(copied) &&
          !mapped::owns_process(mapped::ProcessToken{}) &&
          wrong_owner(mapped::bind_process_token(directory)) &&
          wrong_owner(mapped::NativeClaim::create_exclusive(directory / "unexpected.claim"));
    });
    if (!mapped::owns_process(token) || !mapped::owns_process(copied))
    {
      throw std::runtime_error("Fork invalidated the parent's process token");
    }
    support::report('T');
  }

  void standalone_reader_first(const std::filesystem::path& directory)
  {
    // No writer or lifetime claim has initialized coordination in this exec.
    // Reader opening itself must bind fork identity before exposing mappings.
    const auto paths = support::producer_log_paths(directory);
    const auto options = support::producer_log_options();
    auto reader = support::require_value(recorded::ProducerLogReader::open(paths._log, options));
    const auto before = support::require_value(reader.capture());
    check_in_fork_child([&]
    {
      const bool rejected = wrong_owner(reader.committed_end()) && wrong_owner(reader.capture()) &&
          wrong_owner(recorded::ProducerLogReader::open(paths._log, options)) &&
          wrong_owner(mapped::NativeClaim::create_exclusive(directory / "unexpected.claim"));
      reader = recorded::ProducerLogReader{};
      return rejected;
    });
    const auto after = support::require_value(reader.capture());
    if (before.record_count() != after.record_count())
    {
      throw std::runtime_error("Child rejection changed the parent's replay cut");
    }
    support::report('R');
    support::report(static_cast<std::uint64_t>(after.record_count()));
  }

  class PauseAtCheckpoint final : public recorded::ProducerLogObserver
  {
  public:
    explicit PauseAtCheckpoint(recorded::ProducerLogCheckpoint point) : _point(point)
    {
    }

    angaria::OperationResult checkpoint(recorded::ProducerLogCheckpoint point) override
    {
      if (!_stopped && point == _point)
      {
        _stopped = true;
        support::report('R');
        support::wait_for_parent();
      }
      return std::monostate{};
    }

  private:
    recorded::ProducerLogCheckpoint _point;
    bool _stopped{};
  };
}

int main(int argc, char** argv)
{
  try
  {
    const bool publishing = argc == 4 && std::string_view{argv[3]} == "publishing";
    if (argc != 3 && !publishing)
    {
      throw std::runtime_error("usage: producer_log_worker directory checkpoint [publishing]");
    }
    ::alarm(15);
    const std::filesystem::path directory{argv[1]};
    const std::string mode{argv[2]};
    if (mode == "process_token")
    {
      process_token_first(directory);
      return 0;
    }
    if (mode == "reader_first")
    {
      standalone_reader_first(directory);
      return 0;
    }
    if (mode == "retention-reader")
    {
      const auto paths = support::producer_log_paths(directory);
      auto reader = support::require_value(recorded::ProducerLogReader::open(
          paths._log, support::retained_producer_log_options()));
      const auto cut = support::require_value(reader.capture());
      support::report('P');
      support::report(static_cast<std::uint64_t>(cut.record_count()));
      support::wait_for_parent();
      return 0;
    }
    const bool retention = mode == "retention-before-publish" || mode == "retention-after-publish" ||
                           mode == "retention-after-unlink";
    const bool diskLimited = mode == "disk-before-tail" || mode == "disk-after-tail";
    const bool segmented = mode == "segment-before-publish" || mode == "segment-reservation-failure" ||
                           mode == "segment-before-tail" || mode == "segment-after-tail";
    if (mode != "partial" && mode != "before" && mode != "after" && mode != "hold" && !segmented && !diskLimited && !retention)
    {
      throw std::runtime_error("Unknown producer-log worker checkpoint");
    }
    const auto point = mode == "retention-before-publish" ? recorded::ProducerLogCheckpoint::RetentionBeforePublish :
                       mode == "retention-after-publish" ? recorded::ProducerLogCheckpoint::RetentionAfterPublish :
                       mode == "retention-after-unlink" ? recorded::ProducerLogCheckpoint::RetentionAfterUnlink :
                       mode == "segment-before-publish" ? recorded::ProducerLogCheckpoint::SegmentBeforePublish :
                       mode == "partial" ? recorded::ProducerLogCheckpoint::PartialMaterialization :
                       mode == "before" || mode == "segment-before-tail" || mode == "disk-before-tail" ?
                           recorded::ProducerLogCheckpoint::BeforeCommit : recorded::ProducerLogCheckpoint::AfterCommit;
    PauseAtCheckpoint observer{point};
    constexpr angaria::PublishingQueueSetId set{9};
    const std::array destinations{angaria::QueueId{5}, angaria::QueueId{4}};
    auto options = retention ? support::retained_producer_log_options() :
                   diskLimited ? support::disk_limited_producer_log_options() :
                   segmented ? support::segmented_producer_log_options() : support::producer_log_options();
    if (publishing)
    {
      support::enable_producer_publishing(options, set, destinations);
    }
    auto writer = support::require_value(recorded::ProducerLog::open_writer(
        support::producer_log_paths(directory), options, mode == "hold" ? nullptr : &observer));
    const auto claim = support::require_value(writer.claim());
    support::report('O');
    support::report(claim._incarnation);
    if (retention)
    {
      (void)support::require_value(writer.reclaim_recorded_prefix(3, 3));
      return 0;
    }
    if (mode == "hold")
    {
      support::wait_for_parent();
      return 0;
    }

    const auto publication = support::require_value(writer.next_publication_id());
    const std::array payload{std::byte{0x31}, std::byte{0x42}, std::byte{0x53}, std::byte{0x64}};
    if (mode == "segment-reservation-failure")
    {
      // Only the child loses room to grow a file. Its existing control/owner
      // mappings remain usable, and the host filesystem is left untouched.
      rlimit limit{};
      if (::getrlimit(RLIMIT_FSIZE, &limit) != 0 || std::signal(SIGXFSZ, SIG_IGN) == SIG_ERR)
      {
        throw std::runtime_error("Cannot set up the segment reservation failure");
      }
      limit.rlim_cur = recorded::producer_segment_header_bytes;
      if (::setrlimit(RLIMIT_FSIZE, &limit) != 0 ||
          !support::has_error(writer.append(support::producer_append_request(publication, payload)),
                             angaria::ErrorCode::IoError))
      {
        throw std::runtime_error("Exhausted segment reservation did not reject without a commit");
      }
      support::report('F');
      return 0;
    }
    const auto appended = support::require_value(publishing ? writer.append(
        support::producer_publishing_append_request(publication, payload, set, destinations)) : writer.append(
        support::producer_append_request(publication, payload)));
    support::report('A');
    support::report(appended._recordOrdinal);
    support::report(appended._queueSequence);
  }
  catch (const std::exception& error)
  {
    std::cerr << "producer-log worker: " << error.what() << '\n';
    return 1;
  }
}
