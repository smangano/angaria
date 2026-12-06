#pragma once

#include "angaria/descriptors.h"
#include "field_constraints.h"

#include <cstdint>
#include <map>
#include <vector>

namespace angaria::detail
{
  struct CompoundPayloadNode
  {
    FieldDescriptor _field;
    std::vector<const CompoundPayloadNode*> _children;
    std::uint32_t _rowWidth{};
    std::shared_ptr<const re2::RE2> _pattern;
    unsigned _depth{};
    bool _hasWireConstraints{};
    bool _hasValueConstraints{};
    bool _compiled{};
  };

  struct CompoundPayloadLayout
  {
    // Pointers refer to nodes in the owning map. The compiled layout is shared
    // immutably by codec copies and by retained message contexts.
    std::map<FieldId, CompoundPayloadNode> _nodes;
    std::vector<const CompoundPayloadNode*> _roots;
  };
} // namespace angaria::detail
