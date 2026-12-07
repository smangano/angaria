#include "serialization_value.h"

#include "angaria/detail/text_escaping.h"
#include "angaria/detail/utf8.h"

#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace angaria::detail::serialization
{
  namespace
  {
    constexpr bool json_space(char byte) noexcept
    {
      return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
    }

    constexpr bool decimal_digit(char byte) noexcept
    {
      return byte >= '0' && byte <= '9';
    }

    void skip_whitespace(std::string_view& input)
    {
      while (!input.empty() && json_space(input.front()))
      {
        input.remove_prefix(1);
      }
    }

    bool consume(std::string_view& input, char byte)
    {
      if (input.empty() || input.front() != byte)
      {
        return false;
      }
      input.remove_prefix(1);
      return true;
    }

    std::uint32_t read_hex_quad(std::string_view& input)
    {
      if (input.size() < 4)
      {
        invalid_text("JSON Unicode escape requires four hexadecimal digits");
      }
      std::uint32_t value{};
      const auto end = input.data() + 4;
      const auto parsed = std::from_chars(input.data(), end, value, 16);
      if (parsed.ec != std::errc{} || parsed.ptr != end)
      {
        invalid_text("JSON Unicode escape requires four hexadecimal digits");
      }
      input.remove_prefix(4);
      return value;
    }

    std::uint32_t read_scalar(std::string_view& input)
    {
      const auto first = read_hex_quad(input);
      if (first >= 0xd800u && first <= 0xdbffu)
      {
        if (!input.starts_with("\\u"))
        {
          invalid_text("JSON high surrogate requires a low surrogate escape");
        }
        input.remove_prefix(2);
        const auto second = read_hex_quad(input);
        if (second < 0xdc00u || second > 0xdfffu)
        {
          invalid_text("JSON high surrogate requires a low surrogate escape");
        }
        return 0x10000u + ((first - 0xd800u) << 10) + (second - 0xdc00u);
      }
      if (first >= 0xdc00u && first <= 0xdfffu)
      {
        invalid_text("JSON low surrogate requires a high surrogate escape");
      }
      return first;
    }

    void read_escape(std::string_view& input, std::string& result)
    {
      if (input.empty())
      {
        invalid_text("Truncated JSON string escape");
      }
      const auto escape = input.front();
      input.remove_prefix(1);
      switch (escape)
      {
      case '"':
      case '\\':
      case '/':
        result.push_back(escape);
        return;
      case 'b': result.push_back('\b'); return;
      case 'f': result.push_back('\f'); return;
      case 'n': result.push_back('\n'); return;
      case 'r': result.push_back('\r'); return;
      case 't': result.push_back('\t'); return;
      case 'u': append_utf8_scalar(result, read_scalar(input)); return;
      }
      invalid_text("Unknown JSON string escape");
    }

    std::string read_string(std::string_view& input)
    {
      // The opening quote has already been consumed.
      std::string result;
      for (;;)
      {
        std::size_t end{};
        while (end < input.size() && input[end] != '"' && input[end] != '\\')
        {
          if (static_cast<unsigned char>(input[end]) < 0x20)
          {
            invalid_text("Unescaped control byte in JSON string");
          }
          ++end;
        }
        if (end == input.size())
        {
          invalid_text("Unterminated JSON string");
        }
        result.append(input.substr(0, end));
        const auto delimiter = input[end];
        input.remove_prefix(end + 1);
        if (delimiter == '"')
        {
          if (!utf8_scalar_count(result))
          {
            invalid_text("JSON string is not valid UTF-8");
          }
          return result;
        }
        read_escape(input, result);
      }
    }

    void take_digits(std::string_view& input)
    {
      if (input.empty() || !decimal_digit(input.front()))
      {
        invalid_text("JSON number requires a decimal digit");
      }
      do
      {
        input.remove_prefix(1);
      } while (!input.empty() && decimal_digit(input.front()));
    }

    std::string read_number(std::string_view& input)
    {
      const auto original = input;
      (void)consume(input, '-');
      if (consume(input, '0'))
      {
        if (!input.empty() && decimal_digit(input.front()))
        {
          invalid_text("JSON number has a leading zero");
        }
      }
      else
      {
        take_digits(input);
      }
      if (consume(input, '.'))
      {
        take_digits(input);
      }
      if (consume(input, 'e') || consume(input, 'E'))
      {
        if (!consume(input, '+'))
        {
          (void)consume(input, '-');
        }
        take_digits(input);
      }
      return std::string{original.substr(0, original.size() - input.size())};
    }

    Value read_list(std::string_view& input, NodeBudget& budget, unsigned depth)
    {
      Value result;
      skip_whitespace(input);
      if (consume(input, ']'))
      {
        return result;
      }
      do
      {
        result._children.push_back(read_json(input, budget, depth + 1));
        skip_whitespace(input);
      } while (consume(input, ','));
      if (!consume(input, ']'))
      {
        invalid_text("JSON array requires a comma or closing bracket");
      }
      return result;
    }
  }

  void write_json_string(TextWriter& writer, std::string_view value)
  {
    if (!utf8_scalar_count(value))
    {
      invalid_text("JSON string is not valid UTF-8");
    }
    writer.append('"');
    std::size_t start{};
    for (std::size_t cursor = 0; cursor < value.size(); ++cursor)
    {
      std::array<char, 6> control{};
      std::string_view escape;
      std::size_t escapedBytes = 1;
      const auto byte = static_cast<unsigned char>(value[cursor]);
      switch (byte)
      {
      case '"': escape = "\\\""; break;
      case '\\': escape = "\\\\"; break;
      case '\b': escape = "\\b"; break;
      case '\f': escape = "\\f"; break;
      case '\n': escape = "\\n"; break;
      case '\r': escape = "\\r"; break;
      case '\t': escape = "\\t"; break;
      default:
        if (byte < 0x20)
        {
          control = {'\\', 'u', '0', '0', hex_digit(byte >> 4), hex_digit(byte)};
          escape = std::string_view{control.data(), control.size()};
        }
        // XML 1.0 excludes these two scalars as literal characters. Shared
        // JSON strings stay reusable as text inside the XML representation.
        else if (byte == 0xef && value.size() - cursor >= 3 &&
                 static_cast<unsigned char>(value[cursor + 1]) == 0xbf)
        {
          const auto last = static_cast<unsigned char>(value[cursor + 2]);
          if (last == 0xbe || last == 0xbf)
          {
            escape = last == 0xbe ? "\\ufffe" : "\\uffff";
            escapedBytes = 3;
          }
        }
        break;
      }
      if (!escape.empty())
      {
        writer.append(value.substr(start, cursor - start));
        writer.append(escape);
        cursor += escapedBytes - 1;
        start = cursor + 1;
      }
    }
    writer.append(value.substr(start));
    writer.append('"');
  }

  void write_json(TextWriter& writer, const Value& value)
  {
    switch (value._kind)
    {
    case Kind::String:
      write_json_string(writer, value._text);
      return;
    case Kind::Number:
    case Kind::Boolean:
      writer.append(value._text);
      return;
    case Kind::List:
      writer.append('[');
      for (std::size_t index = 0; index < value._children.size(); ++index)
      {
        if (index != 0)
        {
          writer.append(',');
        }
        write_json(writer, value._children[index]);
      }
      writer.append(']');
      return;
    }
  }

  Value read_json(std::string_view& input, NodeBudget& budget, unsigned depth)
  {
    skip_whitespace(input);
    budget.take(depth);
    if (consume(input, '['))
    {
      return read_list(input, budget, depth);
    }
    if (consume(input, '"'))
    {
      return Value{Kind::String, read_string(input)};
    }
    for (const std::string_view literal : {"true", "false"})
    {
      if (input.starts_with(literal))
      {
        input.remove_prefix(literal.size());
        return Value{Kind::Boolean, std::string{literal}};
      }
    }
    if (!input.empty() && (input.front() == '-' || decimal_digit(input.front())))
    {
      return Value{Kind::Number, read_number(input)};
    }
    invalid_text("Expected a JSON array, string, number, or Boolean");
  }

  Value parse_json(std::string_view input, NodeBudget& budget, unsigned depth)
  {
    auto value = read_json(input, budget, depth);
    skip_whitespace(input);
    if (!input.empty())
    {
      invalid_text("Unexpected text after the JSON value");
    }
    return value;
  }
}
