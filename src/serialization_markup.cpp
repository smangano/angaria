#include "serialization_value.h"

#include "angaria/detail/utf8.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace angaria::detail::serialization
{
  namespace
  {
    struct Element
    {
      Kind _kind;
      std::string_view _open;
      std::string_view _close;
    };

    constexpr Element message{Kind::List, "<message>", "</message>"};
    constexpr std::array elements{
        Element{Kind::String, "<string>", "</string>"},
        Element{Kind::Number, "<number>", "</number>"},
        Element{Kind::Boolean, "<boolean>", "</boolean>"},
        Element{Kind::List, "<array>", "</array>"}};

    bool consume(std::string_view& input, std::string_view token)
    {
      if (!input.starts_with(token))
      {
        return false;
      }
      input.remove_prefix(token.size());
      return true;
    }

    void skip_space(std::string_view& input)
    {
      const auto next = input.find_first_not_of(" \t\r\n");
      input.remove_prefix(std::min(next, input.size()));
    }

    void write_escaped(TextWriter& writer, std::string_view text)
    {
      for (auto next = text.find_first_of("&<>\"'\t\r\n"); next != std::string_view::npos;
           next = text.find_first_of("&<>\"'\t\r\n"))
      {
        writer.append(text.substr(0, next));
        switch (text[next])
        {
        case '&': writer.append("&amp;"); break;
        case '<': writer.append("&lt;"); break;
        case '>': writer.append("&gt;"); break;
        case '"': writer.append("&quot;"); break;
        case '\'': writer.append("&apos;"); break;
        case '\t': writer.append("&#9;"); break;
        case '\n': writer.append("&#10;"); break;
        case '\r': writer.append("&#13;"); break;
        }
        text.remove_prefix(next + 1);
      }
      writer.append(text);
    }

    const Element& element_for(Kind kind)
    {
      for (const auto& element : elements)
      {
        if (element._kind == kind)
        {
          return element;
        }
      }
      invalid_text("Unsupported XML value kind");
    }

    void write_element(TextWriter& writer, const Value& value, const Element& element)
    {
      writer.append(element._open);
      if (value._kind == Kind::List)
      {
        for (const auto& child : value._children)
        {
          write_element(writer, child, element_for(child._kind));
        }
      }
      else if (value._kind == Kind::String)
      {
        // The JSON token protects code points that cannot appear in XML 1.0,
        // including NUL, and preserves literal CR rather than normalizing it.
        TextWriter token{writer.remaining()};
        write_json_string(token, value._text);
        write_escaped(writer, token.text());
      }
      else
      {
        write_json(writer, value);
      }
      writer.append(element._close);
    }

    bool xml_character(std::uint32_t scalar)
    {
      return scalar == 9 || scalar == 10 || scalar == 13 ||
             (scalar >= 0x20 && scalar <= 0xd7ff) ||
             (scalar >= 0xe000 && scalar <= 0xfffd) ||
             (scalar >= 0x10000 && scalar <= 0x10ffff);
    }

    void read_reference(std::string_view entity, std::string& output)
    {
      constexpr std::array<std::pair<std::string_view, char>, 5> named{{
          {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}}};
      for (const auto& [name, value] : named)
      {
        if (entity == name)
        {
          output.push_back(value);
          return;
        }
      }
      if (!consume(entity, "#"))
      {
        invalid_text("Only predefined XML entities and numeric character references are allowed");
      }
      const int base = consume(entity, "x") ? 16 : 10;
      std::uint32_t scalar{};
      const auto end = entity.data() + entity.size();
      const auto parsed = std::from_chars(entity.data(), end, scalar, base);
      if (parsed.ec != std::errc{} || parsed.ptr != end || !xml_character(scalar))
      {
        invalid_text("Invalid XML character reference");
      }
      append_utf8_scalar(output, scalar);
    }

    void check_character_data(std::string_view raw)
    {
      if (raw.find("]]>") != std::string_view::npos || raw.find("\xef\xbf\xbe") != std::string_view::npos ||
          raw.find("\xef\xbf\xbf") != std::string_view::npos ||
          std::ranges::any_of(raw, [](unsigned char byte) { return byte < 0x20 && !xml_character(byte); }))
      {
        invalid_text("Invalid literal XML character data");
      }
    }

    std::string read_escaped(std::string_view raw)
    {
      std::string token;
      token.reserve(raw.size());
      for (auto next = raw.find_first_of("&\r"); next != std::string_view::npos; next = raw.find_first_of("&\r"))
      {
        token.append(raw.substr(0, next));
        raw.remove_prefix(next);
        if (consume(raw, "\r"))
        {
          // Literal line endings are normalized by XML. An encoded character
          // reference is handled below, after that normalization.
          consume(raw, "\n");
          token.push_back('\n');
          continue;
        }
        const auto end = raw.find(';', 1);
        if (end == std::string_view::npos)
        {
          invalid_text("Unterminated XML character reference");
        }
        read_reference(raw.substr(1, end - 1), token);
        raw.remove_prefix(end + 1);
      }
      token.append(raw);
      return token;
    }

    Value read_list(std::string_view& input, NodeBudget& budget, unsigned depth, std::string_view close);

    Value read_atom(std::string_view& input, NodeBudget& budget, unsigned depth, const Element& element)
    {
      const auto raw = input.substr(0, input.find('<'));
      input.remove_prefix(raw.size());
      if (!consume(input, element._close))
      {
        invalid_text("An XML atom must end with its matching tag");
      }
      check_character_data(raw);
      std::string unescaped;
      auto token = raw;
      if (raw.find_first_of("&\r") != std::string_view::npos)
      {
        unescaped = read_escaped(raw);
        token = unescaped;
      }
      auto value = parse_json(token, budget, depth);
      if (value._kind != element._kind)
      {
        invalid_text("XML element contents do not match the declared atom kind");
      }
      return value;
    }

    Value read_element(std::string_view& input, NodeBudget& budget, unsigned depth)
    {
      for (const auto& element : elements)
      {
        if (consume(input, element._open))
        {
          if (element._kind == Kind::List)
          {
            return read_list(input, budget, depth, element._close);
          }
          return read_atom(input, budget, depth, element);
        }
      }
      invalid_text("Expected an XML array, string, number, boolean, or matching closing tag");
    }

    Value read_list(std::string_view& input, NodeBudget& budget, unsigned depth, std::string_view close)
    {
      budget.take(depth);
      Value value;
      skip_space(input);
      while (!consume(input, close))
      {
        value._children.push_back(read_element(input, budget, depth + 1));
        skip_space(input);
      }
      return value;
    }
  }

  void write_xml(TextWriter& writer, const Value& root)
  {
    if (root._kind != Kind::List)
    {
      invalid_text("XML message requires a list of fields");
    }
    write_element(writer, root, message);
  }

  Value parse_xml(std::string_view input, NodeBudget& budget)
  {
    if (!utf8_scalar_count(input))
    {
      invalid_text("XML message must contain valid UTF-8");
    }
    skip_space(input);
    if (!consume(input, message._open))
    {
      invalid_text("XML message requires the exact <message> root element");
    }
    auto value = read_list(input, budget, 0, message._close);
    skip_space(input);
    if (!input.empty())
    {
      invalid_text("Unexpected data after XML message root");
    }
    return value;
  }
}
