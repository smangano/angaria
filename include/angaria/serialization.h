#pragma once

#include "angaria/payload.h"

#include <cstddef>
#include <initializer_list>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace angaria
{
  struct SerializationLimits
  {
    std::size_t _maxTextBytes{1048576};
    // Counts the message, list and scalar nodes in the text representation.
    std::size_t _maxNodes{65536};
  };

  // A compiled fixed Binary schema can also describe independent text
  // representations of its owning values. Text never stores pool ordinals.
  class TextPayloadCodec
  {
  public:
    static Result<TextPayloadCodec> from_registry(const Registry& registry, SchemaId schema,
                                                   SerializationLimits limits = {});
    static Result<TextPayloadCodec> from_snapshot(const RegistrySnapshot& snapshot, SchemaId schema,
                                                   SerializationLimits limits = {});

    SchemaId schema() const;
    std::span<const FieldDescriptor> fields() const;

    Result<std::string> serialize(std::span<const PayloadValue> values, PayloadFormat format) const;
    Result<std::string> serialize(std::initializer_list<PayloadValue> values, PayloadFormat format) const;
    Result<std::vector<PayloadValue>> parse(std::string_view text, PayloadFormat format) const;

  private:
    TextPayloadCodec(BinaryPayloadCodec codec, SerializationLimits limits);
    BinaryPayloadCodec _codec;
    SerializationLimits _limits;
  };
}
