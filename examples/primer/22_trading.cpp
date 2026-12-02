// The coordinator starts this executable separately for each application role.
// Standard input controls the walkthrough. Market messages use the Session.
#include "trading/roles.h"

#include "angaria/runtime.h"

#include <exception>
#include <filesystem>
#include <iostream>
#include <string_view>
#include <utility>
#include <variant>

namespace
{
  int report_error(const angaria::Error& error)
  {
    if (error._code == angaria::ErrorCode::Conflict)
    {
      std::cerr << "Conflict: ";
    }
    std::cerr << error._path << ": " << error._message
              << " (code " << static_cast<int>(error._code) << ")\n";
    return 1;
  }
}

int main(int argc, char** argv)
{
  using namespace angaria;
  const std::string_view role = argc >= 3 ? argv[2] : "";
  const bool initialize = role == "init";
  if (argc != (initialize ? 3 : 4))
  {
    std::cerr << "Usage: " << argv[0] << " CONFIG init\n"
              << "       " << argv[0] << " CONFIG MarketData|Strategy|Risk|Exchange|Audit AUDIT_LOG\n";
    return 2;
  }

  const std::filesystem::path configuration = argv[1];
  try
  {
    if (initialize)
    {
      auto creation = Session::create_from_file(configuration, "Setup");
      if (const auto* error = std::get_if<Error>(&creation))
      {
        return report_error(*error);
      }
      std::cout << "INITIALIZED\n";
      return 0;
    }

    auto attachment = Session::attach_from_file(configuration);
    if (const auto* error = std::get_if<Error>(&attachment))
    {
      return report_error(*error);
    }
    auto session = std::get<Session>(std::move(attachment));
    auto result = trading::run_role(session, role, std::filesystem::path{argv[3]});
    if (const auto* error = std::get_if<Error>(&result))
    {
      return report_error(*error);
    }
    return 0;
  }
  catch (const std::exception& error)
  {
    std::cerr << "Trading simulation: " << error.what() << '\n';
    return 1;
  }
}
