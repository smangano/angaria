// Independent exec worker for public pool interning and a deliberate native
// interruption at the data-before-control publication boundary.
#include "angaria/runtime.h"
#include "coordination_descriptor.h"
#include "native_file.h"
#include "process_support.h"
#include "result_helpers.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string_view>

#include <fcntl.h>
#include <sys/file.h>

int main(int argc, char* argv[])
{
  using namespace angaria;
  using test_support::require_value;
  using test_support::report;
  if (argc != 3)
  {
    return 2;
  }
  try
  {
    const std::filesystem::path directory = argv[1];
    const std::string_view mode = argv[2];
    if (mode == "intern")
    {
      auto session = require_value(Session::attach(directory));
      auto pools = require_value(session.text_pools());
      report('R');
      test_support::wait_for_parent();
      report(std::uint64_t{require_value(pools.intern_symbol("repeat"))._value});
      report(require_value(pools.intern_string("repeat"))._value);
      return 0;
    }
    if (mode == "unpublished")
    {
      namespace mapped = angaria::detail::mapped;
      // Private corruption fixture. A writer would normally encode valid
      // bodies before publishing the count and tail. Here both controls stay 0.
      const auto path = directory / "text-pools.ang";
      auto descriptor = require_value(mapped::open_coordination(AT_FDCWD, path, path, false));
      if (mapped::lock_coordination(descriptor->_fd, LOCK_EX) == -1)
      {
        throw std::runtime_error("Cannot lock the native text pool fixture");
      }
      auto file = require_value(mapped::NativeFile::open_existing(path, mapped::FileAccess::ReadWrite));
      std::array<std::byte, 264> symbol;
      symbol.fill(std::byte{0xff});
      require_value(file.write_exact(4096, symbol));
      std::array<std::byte, 16> string;
      string.fill(std::byte{0xff});
      require_value(file.write_exact(4624, string)); // The fixture reserves two symbol slots.
      test_support::stop_for_kill();
    }
  }
  catch (const std::exception& error)
  {
    std::cerr << error.what() << '\n';
  }
  return 1;
}
