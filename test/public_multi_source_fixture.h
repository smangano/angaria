#pragma once

// Public-only setup shared by multi-input teaching tests and hot-path guards.
// Each Queue has an explicit producer; a Source owns all of their deliveries.
#include "public_runtime_fixture.h"

#include <optional>
#include <string>
#include <vector>

namespace angaria::test_support
{
  struct MultiSourceConfiguration
  {
    SelectionPolicy _selection{SelectionPolicy::RoundRobin};
    AcknowledgmentMode _acknowledgment{AcknowledgmentMode::Required};
    std::vector<std::uint8_t> _priorities{0, 255, 7};
    bool _sharedProducer{};
    std::uint64_t _ringCapacity{8};
    std::uint64_t _publications{512};
    std::optional<std::uint64_t> _randomSeed;
    std::vector<DeliveryPolicy> _deliveries;
    std::optional<WaitPolicy> _wait{};
  };

  class PublicMultiSourceFixture
  {
  public:
    explicit PublicMultiSourceFixture(MultiSourceConfiguration configuration = {})
        : _configuration(std::move(configuration))
    {
      SessionOptions options;
      options._name = "Public multi-input Source";
      options._directory = directory();
      options._maxLogBytes = 1024 * 1024;
      options._producerLogBytes = 1024 * 1024;
      options._producerLogPublications = _configuration._publications;
      options._limits = CapacityLimits{}.tasks(16).queues(16).source_sets(4)
          .memberships_per_set(16).fields(4).message_schemas(4).symbols(0).string_pool_bytes(0);
      options._defaults._ringCapacity = _configuration._ringCapacity;
      _created.emplace(require_value(Session::create(options, TaskDescriptor{"Producer0"})));
      auto registry = _created->_creator.registry();
      _consumer = require_value(registry.register_task(TaskDescriptor{"Receiver"}));
      SourceQueueSetDescriptor source;
      source._name = "Inputs";
      source._owner = _consumer;
      source._selection = _configuration._selection;
      source._acknowledgment = _configuration._acknowledgment;
      source._randomSeed = _configuration._randomSeed;
      source._wait = _configuration._wait;
      _source = require_value(registry.register_source_set(source));
      FieldDescriptor field;
      field._id = FieldId{0xee000001};
      field._name = "Value";
      field._base = EFieldBase::BASE_INT64;
      field._size = 8;
      require_value(registry.register_field(field));
      MessageDescriptor message;
      message._name = "Sample";
      message._schema = {MessageType{1}, 1};
      message._fields = {field._id};
      _schema = require_value(registry.register_message(message));
      _codec.emplace(require_value(BinaryPayloadCodec::from_registry(registry, _schema, 64)));
      for (std::size_t index = 0; index < _configuration._priorities.size(); ++index)
      {
        auto producer = _created->_creator.claim()._task;
        if (!_configuration._sharedProducer && index != 0)
        {
          producer = require_value(registry.register_task(TaskDescriptor{"Producer" + std::to_string(index)}));
        }
        _producers.push_back(producer);
        QueueDescriptor queue;
        queue._name = "Queue" + std::to_string(index);
        queue._producer = producer;
        queue._sourceSet = _source;
        queue._priority = _configuration._priorities[index];
        queue._ringCapacity = _configuration._ringCapacity;
        if (!_configuration._deliveries.empty())
        {
          queue._delivery = _configuration._deliveries.at(index);
        }
        _queues.push_back(require_value(registry.register_queue(queue)));
      }
      require_value(registry.activate_source_set(_source));
      for (const auto queue : _queues)
      {
        require_value(registry.activate_queue(queue));
      }
      _attachedProducers.resize(_queues.size());
      _writers.resize(_queues.size());
    }

    CreatedSession& created() { return *_created; }
    const std::vector<QueueId>& queues() const { return _queues; }
    SourceQueueSetId source_id() const { return _source; }
    const BinaryPayloadCodec& codec() const { return *_codec; }
    std::filesystem::path directory() const { return _temporary.path() / "session"; }

    Task& producer(std::size_t index)
    {
      if (_producers.at(index) == _created->_creator.claim()._task)
      {
        return _created->_creator;
      }
      auto& task = _attachedProducers.at(index);
      if (!task)
      {
        task.emplace(require_value(_created->_session.attach_task(_producers[index])));
      }
      return *task;
    }

    QueueWriter& writer(std::size_t index)
    {
      auto& writer = _writers.at(index);
      if (!writer)
      {
        writer.emplace(require_value(producer(index).open_writer(_queues[index])));
      }
      return *writer;
    }

    SourceQueueSet open_source()
    {
      if (!_receiver)
      {
        _receiver.emplace(require_value(_created->_session.attach_task(_consumer)));
      }
      return require_value(_receiver->open_source_set(_source));
    }

    void detach_receiver()
    {
      _receiver.reset();
    }

    std::vector<std::byte> payload(std::int64_t value) const
    {
      return require_value(_codec->encode({value}));
    }

    MessageView message(std::span<const std::byte> bytes) const
    {
      MessageHeader header;
      header._schema = _schema;
      header._payloadBytes = bytes.size();
      header._flags = 0x80000001u;
      return {header, bytes};
    }

    PublicationId send_value(std::size_t index, std::int64_t value)
    {
      auto& endpoint = writer(index);
      const auto bytes = payload(value);
      const auto id = require_value(producer(index).next_publication_id());
      const auto sent = require_value(endpoint.send(id, message(bytes)));
      if (sent._status != AcceptanceStatus::Accepted)
      {
        throw std::runtime_error("Expected accepted multi-input fixture send");
      }
      return id;
    }

  private:
    ProducerLogDirectory _temporary;
    MultiSourceConfiguration _configuration;
    std::optional<CreatedSession> _created;
    TaskId _consumer{};
    SourceQueueSetId _source{};
    SchemaId _schema{};
    std::optional<BinaryPayloadCodec> _codec;
    std::vector<TaskId> _producers;
    std::vector<QueueId> _queues;
    std::vector<std::optional<Task>> _attachedProducers;
    std::vector<std::optional<QueueWriter>> _writers;
    std::optional<Task> _receiver;
  };
}
