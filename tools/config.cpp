#include "angaria/detail/error_support.h"
#include "angaria/detail/text_escaping.h"
#include "angaria/runtime.h"

#include <exception>
#include <iostream>
#include <string_view>
#include <variant>

namespace
{
  void usage(std::ostream& stream)
  {
    stream << "Usage: angaria_config validate <toml-file> [creator-task]\n"
           << "Validate a configuration for Session creation without opening a Session.\n"
           << "If the creator is omitted, use the first configured Process Task.\n";
  }
}

int main(int argc, char** argv)
{
  using namespace angaria;
  using detail::write_diagnostic_text;
  if (argc == 2 && std::string_view{argv[1]} == "--help")
  {
    usage(std::cout);
    return 0;
  }
  if ((argc != 3 && argc != 4) || std::string_view{argv[1]} != "validate")
  {
    usage(std::cerr);
    return 2;
  }
  try
  {
    const std::string_view creator = argc == 4 ? argv[3] : "";
    const auto result = Session::validate_configuration(argv[2], creator);
    if (const auto* error = std::get_if<Error>(&result))
    {
      std::cerr << detail::error_name(error->_code) << " at ";
      write_diagnostic_text(std::cerr, error->_path);
      std::cerr << ": ";
      write_diagnostic_text(std::cerr, error->_message);
      std::cerr << '\n';
      return 1;
    }
    std::cout << "Configuration is valid for Session creation.\n";
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << "IoError at cli: ";
    write_diagnostic_text(std::cerr, error.what());
    std::cerr << '\n';
    return 1;
  }
}
