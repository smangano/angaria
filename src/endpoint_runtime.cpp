#include "angaria/detail/identity_helpers.h"
#include "public_runtime.h"
#include "registry_access.h"
#include "source_notification.h"
#include "source_runtime_state.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>
#include <variant>

namespace angaria::detail
{
  struct ProducerCreditWait
  {
    std::atomic_flag _active{};
    std::unique_ptr<recorded::CreditWaitNotification> _notification;
  };

  class PublishingQueueSetState
  {
  public:
    std::shared_ptr<TaskState> _task;
    PublishingQueueSetId _id{};
    recorded::RecordedPublishing _publisher;
    std::uint64_t _revision{};
    std::uint32_t _count{};
  };

  namespace
  {
    using WaitClock = std::chrono::steady_clock;
    using CreditCheckpoint = recorded::RecordedQueueCheckpoint;

    struct CreditWaitScope
    {
      std::atomic_flag& _active;

      ~CreditWaitScope()
      {
        _active.clear(std::memory_order_release);
      }
    };

    struct CreditArm
    {
      recorded::CreditWaitNotification& _notification;

      ~CreditArm()
      {
        _notification.disarm();
      }
    };

    void credit_checkpoint(recorded::RecordedQueueObserver* observer, CreditCheckpoint point)
    {
      if (observer)
      {
        runtime_value(observer->checkpoint(point));
      }
    }

    recorded::RecordedSendResult wait_for_credit(QueueWriterState& writer, PublicationId publication,
        const MessageView& message, const recorded::SendWaitControl& control, bool finite)
    {
      const auto attempt = [&]
      {
        std::unique_lock lock(writer._task->_producerMutex, std::defer_lock);
        while (!lock.try_lock())
        {
          if (!finite)
          {
            runtime_fail(ErrorCode::OperationBusy, "writer.wait", "Task producer serialization is busy");
          }
          runtime_value(control.check());
          std::this_thread::yield();
        }
        return writer._producer.try_wait_send(publication, message, control);
      };

      for (;;)
      {
        auto sent = attempt();
        const auto* full = std::get_if<recorded::QueueCreditFull>(&sent);
        if (!full)
        {
          return sent;
        }
        runtime_value(control.check());
        if (!finite)
        {
          runtime_fail(ErrorCode::SendTimeout, "writer.wait", "No Queue credit was available for the immediate attempt");
        }

        auto* observer = writer._producer.observer();
        credit_checkpoint(observer, CreditCheckpoint::CreditWaitBlocked);
        if (!writer._producer.uses_credit_notification())
        {
          // Recheck under serialization periodically even with stable credit.
          // Other Queues can exhaust the shared log or supersede this ID.
          const auto recheck = std::min(control._deadline, WaitClock::now() + recorded::notification_watchdog);
          while (writer._producer.returned_credit() == full->_returnedCredit && !control._stop.stop_requested() &&
                 WaitClock::now() < recheck)
          {
            std::this_thread::yield();
          }
          continue;
        }

        auto& notification = writer._wait->_notification;
        if (!notification)
        {
          notification = runtime_value(writer._producer.open_credit_notification());
        }
        runtime_value(control.check());
        credit_checkpoint(observer, CreditCheckpoint::CreditWaitBeforeArm);
        const CreditArm armed{*notification};
        runtime_value(notification->arm());
        credit_checkpoint(observer, CreditCheckpoint::CreditWaitAfterArm);
        sent = attempt();
        if (!std::holds_alternative<recorded::QueueCreditFull>(sent))
        {
          return sent;
        }
        credit_checkpoint(observer, CreditCheckpoint::CreditWaitBeforePoll);
        runtime_value(control.check());
        runtime_value(notification->park(control._deadline, control._stop, observer));
      }
    }

    template <typename State>
    auto endpoint_id(const std::shared_ptr<State>& state)
    {
      try
      {
        runtime_check_messaging_owner(state ? state->_task : nullptr);
        return state->_id;
      }
      catch (...)
      {
        throw std::logic_error(runtime_caught_error()._message);
      }
    }

    PublicationReport publication_error(PublicationId publication, ErrorCode code)
    {
      const auto status = code == ErrorCode::OutcomeUnknown || code == ErrorCode::IoError ||
          code == ErrorCode::HistoryUnavailable ?
          PublicationStatus::OutcomeUnknown : PublicationStatus::Rejected;
      return {publication, status, 0, {}, 0, code};
    }

    Result<PublicationOutcome> own_report(const PublicationReport& report, std::vector<DestinationOutcome> outcomes)
    {
      if (report._error != ErrorCode::None)
      {
        return Error{report._error, "Publication operation did not establish an outcome", "publication"};
      }
      outcomes.resize(report._destinations.size());
      const auto status = report._status == PublicationStatus::Accepted ? AcceptanceStatus::Accepted :
          report._status == PublicationStatus::Partial ? AcceptanceStatus::Partial : AcceptanceStatus::Rejected;
      return PublicationOutcome{report._publication, status, report._topologyRevision, std::move(outcomes)};
    }

    PublicationReport send(const std::shared_ptr<QueueWriterState>& state, PublicationId publication,
                            const MessageView& message, std::span<DestinationOutcome> outcomes)
    {
      // Both public overloads validate ownership before allocation/local locks.
      if (outcomes.empty())
      {
        return {publication, PublicationStatus::OutcomeUnknown, state->_revision, {}, 1, ErrorCode::OutputBufferTooSmall};
      }
      std::lock_guard lock(state->_task->_producerMutex);
      auto result = state->_producer.try_send(publication, message);
      if (const auto* error = std::get_if<Error>(&result))
      {
        return publication_error(publication, error->_code);
      }
      const auto full = std::holds_alternative<recorded::QueueCreditFull>(result);
      outcomes[0] = {state->_id, full ? DestinationStatus::Rejected : DestinationStatus::Accepted,
                    full ? ErrorCode::QueueFull : ErrorCode::None,
                    full ? std::optional<std::uint64_t>{} : std::get<recorded::ProducerAppendResult>(result)._queueSequence};
      return {publication, full ? PublicationStatus::Rejected : PublicationStatus::Accepted,
              state->_revision, outcomes.first(1), 1, ErrorCode::None};
    }

    PublicationReport publish(const std::shared_ptr<PublishingQueueSetState>& state, PublicationId publication,
                              const MessageView& message, std::span<DestinationOutcome> outcomes)
    {
      if (outcomes.size() < state->_count)
      {
        return {publication, PublicationStatus::OutcomeUnknown, state->_revision, {}, state->_count,
                ErrorCode::OutputBufferTooSmall};
      }
      std::lock_guard lock(state->_task->_producerMutex);
      auto result = state->_publisher.publish(publication, message, outcomes);
      if (const auto* error = std::get_if<Error>(&result))
      {
        return publication_error(publication, error->_code);
      }
      return {publication, std::get<PublicationStatus>(result), state->_revision,
              outcomes.first(state->_count), state->_count, ErrorCode::None};
    }

    PublicationReport publication_status(const TaskState& task, PublicationId publication,
        const std::optional<recorded::PublicationRecordView>& record, std::span<DestinationOutcome> outcomes)
    {
      if (!record)
      {
        return {publication, PublicationStatus::Rejected, task._recordedResources->_catalog->_revision, {}, 0,
                ErrorCode::None};
      }
      const auto count = static_cast<std::uint32_t>(record->destination_count());
      if (outcomes.size() < count)
      {
        return {publication, PublicationStatus::OutcomeUnknown, record->_topologyRevision, {}, count,
                ErrorCode::OutputBufferTooSmall};
      }
      const auto status = runtime_value(task._producerLog->publication_outcomes(*record, outcomes));
      return {publication, status, record->_topologyRevision, outcomes.first(count), count,
              ErrorCode::None};
    }
  }
}

namespace angaria
{
  Result<QueuePressureStatus> Session::queue_pressure(QueueId queue, ResourceScanLimits limits) const
  {
    try
    {
      if (!_state)
      {
        detail::runtime_fail(ErrorCode::InvalidState, "queue.pressure", "The Session is empty or moved from");
      }
      if (queue == QueueId::Invalid)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "queue.pressure", "Queue identity must be nonzero");
      }
      std::shared_ptr<const detail::RecordedSessionResources> resources;
      {
        detail::RuntimeAccess access(_state);
        resources = detail::runtime_recorded_resources(access, TaskClaim{});
      }
      const auto ephemeral = resources->_ephemeralQueues.find(queue);
      if (ephemeral != resources->_ephemeralQueues.end())
      {
        return detail::ephemeral_queue_pressure(ephemeral->second, identity());
      }
      const auto recordedQueue = resources->_queues.find(queue);
      if (recordedQueue == resources->_queues.end())
      {
        detail::runtime_fail(ErrorCode::NotFound, "queue.pressure", "Queue is absent from the sealed catalog");
      }
      return detail::recorded::queue_pressure(recordedQueue->second, limits);
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  QueueWriter::QueueWriter(std::shared_ptr<detail::QueueWriterState> state) : _state(std::move(state))
  {
  }

  SourceQueueSet::SourceQueueSet(std::shared_ptr<detail::SourceQueueSetState> state) : _state(std::move(state))
  {
  }

  PublishingQueueSet::PublishingQueueSet(std::shared_ptr<detail::PublishingQueueSetState> state) : _state(std::move(state))
  {
  }

  QueueId QueueWriter::id() const
  {
    return detail::endpoint_id(_state);
  }

  Result<std::uint64_t> QueueWriter::acknowledged_sequence() const
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      std::lock_guard lock(_state->_task->_producerMutex);
      return _state->_producer.acknowledged_sequence();
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<RecordedRetainedRange> QueueWriter::recorded_retained_range() const
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      std::lock_guard lock(_state->_task->_producerMutex);
      return _state->_producer.recorded_retained_range();
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<RecordedReclamation> QueueWriter::reclaim_recorded_prefix(std::uint64_t throughQueueSequence)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      std::lock_guard lock(_state->_task->_producerMutex);
      return _state->_producer.reclaim_recorded_prefix(throughQueueSequence);
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  SourceQueueSetId SourceQueueSet::id() const
  {
    try
    {
      const auto task = detail::runtime_source_task(_state);
      return _state->_id;
    }
    catch (...)
    {
      throw std::logic_error(detail::runtime_caught_error()._message);
    }
  }

  PublishingQueueSetId PublishingQueueSet::id() const
  {
    return detail::endpoint_id(_state);
  }

  Result<PublicationOutcome> QueueWriter::send(PublicationId publication, MessageView message)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      std::vector<DestinationOutcome> outcomes(1);
      const auto report = detail::send(_state, publication, message, outcomes);
      return detail::own_report(report, std::move(outcomes));
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  PublicationReport QueueWriter::send(PublicationId publication, MessageView message, std::span<DestinationOutcome> outcomes)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      return detail::send(_state, publication, message, outcomes);
    }
    catch (...)
    {
      return detail::publication_error(publication, detail::runtime_caught_error()._code);
    }
  }

  Result<PublicationOutcome> QueueWriter::send_wait(PublicationId publication, MessageView message,
      std::chrono::nanoseconds timeout, std::stop_token stop)
  {
    try
    {
      using Clock = std::chrono::steady_clock;
      const bool finite = timeout.count() > 0;
      const auto start = finite ? Clock::now() : Clock::time_point{};
      const auto state = _state;
      detail::runtime_check_messaging_owner(state ? state->_task : nullptr);
      if (timeout.count() < 0 || timeout > Clock::time_point::max() - start)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "writer.wait", "The send timeout is outside the clock range");
      }
      const auto& actor = state->_task->_claim;
      if (!detail::publication_belongs_to(publication, actor._session, actor._task) ||
          message._header._payloadBytes != message._payload.size())
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "writer.wait", "Invalid publication identity or message length");
      }
      if (!state->_wait)
      {
        detail::runtime_fail(ErrorCode::UnsupportedPolicy, "writer.wait", "Credit waiting requires a reliable Queue");
      }
      if (state->_wait->_active.test_and_set(std::memory_order_acquire))
      {
        detail::runtime_fail(ErrorCode::OperationBusy, "writer.wait", "Another send wait owns the Queue reservation");
      }
      const detail::CreditWaitScope reservation{state->_wait->_active};
      const detail::recorded::SendWaitControl control{finite ? start + timeout : Clock::time_point::max(), stop};
      // Reserve the owning result before crossing an acceptance boundary.
      std::vector<DestinationOutcome> outcomes(1);
      auto sent = detail::wait_for_credit(*state, publication, message, control, finite);
      if (auto* error = std::get_if<Error>(&sent))
      {
        return std::move(*error);
      }
      outcomes[0] = {state->_id, DestinationStatus::Accepted, ErrorCode::None,
                    std::get<detail::recorded::ProducerAppendResult>(sent)._queueSequence};
      return PublicationOutcome{publication, AcceptanceStatus::Accepted, state->_revision, std::move(outcomes)};
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<ProducerCapacity> Task::producer_capacity() const
  {
    try
    {
      detail::runtime_check_messaging_owner(_state);
      std::lock_guard lock(_state->_producerMutex);
      return detail::runtime_producer_log(_state, false)->capacity();
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<PublicationOutcome> Task::publication_status(PublicationId publication)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state);
      std::lock_guard lock(_state->_producerMutex);
      const auto record = detail::runtime_recorded_publication(_state, publication);
      std::vector<DestinationOutcome> outcomes(record ? record->destination_count() : 0);
      const auto report = detail::publication_status(*_state, publication, record, outcomes);
      return detail::own_report(report, std::move(outcomes));
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  PublicationReport Task::publication_status(PublicationId publication, std::span<DestinationOutcome> outcomes)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state);
      std::lock_guard lock(_state->_producerMutex);
      return detail::publication_status(*_state, publication, detail::runtime_recorded_publication(_state, publication), outcomes);
    }
    catch (...)
    {
      return detail::publication_error(publication, detail::runtime_caught_error()._code);
    }
  }

  Result<QueueWriter> Task::open_writer(std::string_view name)
  {
    try
    {
      detail::runtime_check_task_owner(_state);
      return open_writer(detail::runtime_value(Registry{_state->_session, _state}.find_queue(name)));
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<SourceQueueSet> Task::open_source_set(std::string_view name)
  {
    try
    {
      detail::runtime_check_task_owner(_state);
      return open_source_set(detail::runtime_value(Registry{_state->_session, _state}.find_source_set(name)));
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<PublishingQueueSet> Task::open_publishing_set(std::string_view name)
  {
    try
    {
      detail::runtime_check_task_owner(_state);
      return open_publishing_set(detail::runtime_value(Registry{_state->_session, _state}.find_publishing_set(name)));
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<QueueWriter> Task::open_writer(QueueId queue)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state);
      std::lock_guard lock(_state->_producerMutex);
      const auto resources = detail::runtime_task_resources(_state, queue);
      const auto found = resources->_queues.find(queue);
      if (found == resources->_queues.end())
      {
        detail::runtime_fail(ErrorCode::NotActive, "writer.queue", "Queue is not an admitted Active connection");
      }
      if (found->second._log._header._producer != _state->_claim._task)
      {
        detail::runtime_fail(ErrorCode::WrongOwner, "writer.queue", "Task does not own this outgoing Queue");
      }
      auto state = std::make_shared<detail::QueueWriterState>();
      state->_task = _state;
      state->_id = queue;
      state->_revision = found->second._topologyRevision;
      state->_producer = detail::runtime_value(detail::recorded::RecordedProducer::open_shared(
          found->second, detail::runtime_producer_log(_state)));
      if (found->second._delivery == DeliveryPolicy::RecoverFromLog)
      {
        auto& slot = _state->_creditWaits[queue];
        state->_wait = slot.lock();
        if (!state->_wait)
        {
          state->_wait = std::make_shared<detail::ProducerCreditWait>();
          slot = state->_wait;
        }
      }
      return QueueWriter{std::move(state)};
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<SourceQueueSet> Task::open_source_set(SourceQueueSetId source)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state);
      const auto resources = detail::runtime_task_resources(_state, {}, source);
      const auto found = resources->_sources.find(source);
      if (found == resources->_sources.end() || found->second._inputs.empty())
      {
        detail::runtime_fail(ErrorCode::NotActive, "source.members", "Source requires admitted Active input Queues");
      }
      if (found->second._inputs.front()._consumer != _state->_claim._task)
      {
        detail::runtime_fail(ErrorCode::WrongOwner, "source.owner", "Task does not own this Source");
      }
      auto state = std::make_shared<detail::SourceQueueSetState>();
      state->_task = _state;
      state->_process = _state->_process;
      state->_ownerThread = _state->_thread;
      state->_threadAffine = _state->_kind == TaskKind::Thread;
      state->_id = source;
      state->_reservation = std::make_shared<detail::SourceReservation>();
      state->_reservation->_id = source;
      state->_reservation->_claim = _state->_claim;
      std::lock_guard lock(_state->_endpointMutex);
      if (!_state->_openSources.emplace(source, state->_reservation).second)
      {
        detail::runtime_fail(ErrorCode::OwnershipBusy, "source", "Source already has an open handle in this Task claim");
      }
      state->_registered = true;
      state->_consumer = detail::runtime_value(detail::recorded::RecordedSource::open(
          found->second, nullptr, nullptr, _state->_claim));
      return SourceQueueSet{std::move(state)};
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<PublishingQueueSet> Task::open_publishing_set(PublishingQueueSetId publisher)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state);
      if (publisher == PublishingQueueSetId::Invalid)
      {
        detail::runtime_fail(ErrorCode::InvalidArgument, "publishing.id", "Publishing identity is zero");
      }
      std::lock_guard lock(_state->_producerMutex);
      const auto resources = detail::runtime_task_resources(_state, {}, {}, publisher);
      const auto& catalog = resources->_catalog->_publishing;
      const auto set = std::find_if(catalog.begin(), catalog.end(), [publisher](const auto& entry)
      {
        return entry._id == publisher;
      });
      if (set == catalog.end())
      {
        detail::runtime_fail(ErrorCode::NotFound, "publishing.id", "Publishing set is not registered");
      }
      if (set->_descriptor._owner != _state->_claim._task)
      {
        detail::runtime_fail(ErrorCode::WrongOwner, "publishing.owner", "Task does not own this Publishing set");
      }
      if (set->_state != EntityState::Active)
      {
        detail::runtime_fail(ErrorCode::NotActive, "publishing.state", "Publishing set is not Active");
      }
      const auto& producer = resources->_producers.at(_state->_claim._task);
      const auto bindings = producer._options.publishing_sets();
      const auto binding = std::find_if(bindings.begin(), bindings.end(), [publisher](const auto& entry)
      {
        return entry._id == publisher;
      });
      if (binding == bindings.end())
      {
        detail::runtime_fail(ErrorCode::ConfigurationMismatch, "publishing.binding", "Publishing set lacks a frozen producer binding");
      }
      std::vector<const detail::recorded::RecordedQueueOptions*> queues;
      queues.reserve(binding->_destinations.size());
      for (const auto queue : binding->_destinations)
      {
        queues.push_back(&resources->_queues.at(queue));
      }
      auto state = std::make_shared<detail::PublishingQueueSetState>();
      state->_task = _state;
      state->_id = publisher;
      state->_revision = binding->_topologyRevision;
      state->_count = static_cast<std::uint32_t>(binding->_destinations.size());
      state->_publisher = detail::runtime_value(detail::recorded::RecordedPublishing::open_shared(
          {producer._options._publishingSets, &*binding}, queues, detail::runtime_producer_log(_state)));
      return PublishingQueueSet{std::move(state)};
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  Result<PublicationOutcome> PublishingQueueSet::publish(PublicationId publication, MessageView message)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      std::vector<DestinationOutcome> outcomes(_state->_count);
      const auto report = detail::publish(_state, publication, message, outcomes);
      return detail::own_report(report, std::move(outcomes));
    }
    catch (...)
    {
      return detail::runtime_caught_error();
    }
  }

  PublicationReport PublishingQueueSet::publish(PublicationId publication, MessageView message,
                                                std::span<DestinationOutcome> outcomes)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      return detail::publish(_state, publication, message, outcomes);
    }
    catch (...)
    {
      return detail::publication_error(publication, detail::runtime_caught_error()._code);
    }
  }

  PublicationReport PublishingQueueSet::retry(PublicationId publication, std::span<const QueueId> destinations,
                                              std::span<DestinationOutcome> outcomes)
  {
    try
    {
      detail::runtime_check_messaging_owner(_state ? _state->_task : nullptr);
      if (outcomes.size() < _state->_count)
      {
        return {publication, PublicationStatus::OutcomeUnknown, _state->_revision, {}, _state->_count,
                ErrorCode::OutputBufferTooSmall};
      }
      std::lock_guard lock(_state->_task->_producerMutex);
      const auto result = _state->_publisher.retry(publication, destinations, outcomes);
      if (const auto* error = std::get_if<Error>(&result))
      {
        return detail::publication_error(publication, error->_code);
      }
      return {publication, std::get<PublicationStatus>(result), _state->_revision,
              outcomes.first(_state->_count), _state->_count, ErrorCode::None};
    }
    catch (...)
    {
      return detail::publication_error(publication, detail::runtime_caught_error()._code);
    }
  }
}
