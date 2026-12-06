#pragma once

#include "angaria/descriptors.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace angaria::detail::serialization
{
  enum class Kind { String, Number, Boolean, List };

  struct Value
  {
    Kind _kind{Kind::List};
    std::string _text{};
    std::vector<Value> _children{};
  };

  class TextWriter
  {
  public:
    explicit TextWriter(std::size_t limit) : _limit(limit) {}
    void append(std::string_view bytes);
    void append(char byte);
    std::size_t remaining() const noexcept;
    const std::string& text() const & noexcept { return _text; }
    std::string finish() && noexcept;

  private:
    std::size_t _limit;
    std::string _text;
  };

  class NodeBudget
  {
  public:
    explicit NodeBudget(std::size_t nodes) : _remaining(nodes) {}
    void take(unsigned depth);
    std::size_t remaining() const noexcept { return _remaining; }

  private:
    std::size_t _remaining;
  };

  [[noreturn]] void invalid_text(std::string message);
  [[noreturn]] void text_capacity(std::string message);

  void write_json(TextWriter& writer, const Value& value);
  void write_json_string(TextWriter& writer, std::string_view value);
  Value read_json(std::string_view& input, NodeBudget& budget, unsigned depth = 0);
  Value parse_json(std::string_view input, NodeBudget& budget, unsigned depth = 0);

  void write_xml(TextWriter& writer, const Value& root);
  Value parse_xml(std::string_view input, NodeBudget& budget);
  void write_csv(TextWriter& writer, const Value& root);
  Value parse_csv(std::string_view input, NodeBudget& budget);
  void write_text(TextWriter& writer, const Value& root, std::span<const FieldDescriptor> fields);
  Value parse_text(std::string_view input, NodeBudget& budget, std::span<const FieldDescriptor> fields);
}
