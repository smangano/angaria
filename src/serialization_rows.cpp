#include "serialization_value.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

namespace angaria::detail::serialization
{
  namespace
  {
    constexpr std::string_view csv_end = "\r\n";

    void write_csv_cell(TextWriter& writer, const Value& value)
    {
      TextWriter token(writer.remaining());
      write_json(token, value);
      std::string_view bytes = token.text();
      if (bytes.find_first_of(",\"\r\n") == std::string_view::npos)
      {
        writer.append(bytes);
        return;
      }

      writer.append('"');
      for (auto quote = bytes.find('"'); quote != std::string_view::npos; quote = bytes.find('"'))
      {
        writer.append(bytes.substr(0, quote));
        writer.append("\"\"");
        bytes.remove_prefix(quote + 1);
      }
      writer.append(bytes);
      writer.append('"');
    }

    Value read_csv_cell(std::string_view& input, NodeBudget& budget)
    {
      if (!input.starts_with('"'))
      {
        const auto end = input.find_first_of(",\r\n");
        const auto token = input.substr(0, end);
        if (token.find('"') != std::string_view::npos)
        {
          invalid_text("CSV quotes must enclose the entire cell");
        }
        input.remove_prefix(token.size());
        return parse_json(token, budget, 1);
      }

      input.remove_prefix(1);
      std::string token;
      for (;;)
      {
        const auto quote = input.find('"');
        if (quote == std::string_view::npos)
        {
          invalid_text("Unterminated CSV cell");
        }
        token.append(input.substr(0, quote));
        input.remove_prefix(quote + 1);
        if (!input.starts_with('"'))
        {
          return parse_json(token, budget, 1);
        }
        token.push_back('"');
        input.remove_prefix(1);
      }
    }
  }

  void write_csv(TextWriter& writer, const Value& root)
  {
    for (std::size_t index = 0; index < root._children.size(); ++index)
    {
      if (index != 0)
      {
        writer.append(',');
      }
      write_csv_cell(writer, root._children[index]);
    }
    writer.append(csv_end);
  }

  Value parse_csv(std::string_view input, NodeBudget& budget)
  {
    budget.take(0);
    Value root;
    // The one optional terminal CRLF also represents a zero-column record.
    if (input.empty() || input == csv_end)
    {
      return root;
    }

    for (;;)
    {
      root._children.push_back(read_csv_cell(input, budget));
      if (input.empty() || input == csv_end)
      {
        return root;
      }
      if (!input.starts_with(','))
      {
        invalid_text("CSV must contain one comma-separated record with an optional terminal CRLF");
      }
      input.remove_prefix(1);
    }
  }

  void write_text(TextWriter& writer, const Value& root, std::span<const FieldDescriptor> fields)
  {
    if (root._children.size() != fields.size())
    {
      invalid_text("Text row count must match the ordered Fields");
    }
    for (std::size_t index = 0; index < fields.size(); ++index)
    {
      write_json_string(writer, fields[index]._name);
      writer.append('=');
      write_json(writer, root._children[index]);
      writer.append('\n');
    }
  }

  Value parse_text(std::string_view input, NodeBudget& budget, std::span<const FieldDescriptor> fields)
  {
    budget.take(0);
    Value root;
    for (const auto& field : fields)
    {
      const auto end = input.find('\n');
      if (end == std::string_view::npos)
      {
        invalid_text("Text requires one LF-terminated row per ordered Field");
      }
      auto row = input.substr(0, end);
      input.remove_prefix(end + 1);
      if (!row.starts_with('"'))
      {
        invalid_text("Text row must start with a JSON-quoted Field name");
      }
      NodeBudget nameBudget(1);
      const auto name = read_json(row, nameBudget);
      if (name._kind != Kind::String || name._text != field._name || !row.starts_with('='))
      {
        invalid_text("Text row name or separator differs from the ordered Field");
      }
      row.remove_prefix(1);
      root._children.push_back(parse_json(row, budget, 1));
    }
    if (!input.empty())
    {
      invalid_text("Text contains extra rows after the last ordered Field");
    }
    return root;
  }
}
