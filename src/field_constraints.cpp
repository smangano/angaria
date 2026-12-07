#include "field_constraints.h"

#include "angaria/detail/utf8.h"
#include "runtime_state.h"

#include <re2/re2.h>

namespace angaria::detail
{
  bool matches_field_pattern(const re2::RE2& pattern, std::string_view text)
  {
    return re2::RE2::FullMatch(re2::StringPiece{text.data(), text.size()}, pattern);
  }

  std::shared_ptr<const re2::RE2> compile_field_pattern(std::string_view pattern, ErrorCode code)
  {
    if (pattern.size() > max_field_pattern_bytes || !utf8_scalar_count(pattern))
    {
      runtime_fail(code, "field.pattern", "Pattern requires valid UTF-8 and at most 1024 bytes");
    }

    re2::RE2::Options settings;
    settings.set_log_errors(false);
    settings.set_never_capture(true);
    settings.set_max_mem(1024 * 1024);
    auto compiled = std::make_shared<re2::RE2>(re2::StringPiece{pattern.data(), pattern.size()}, settings);
    if (!compiled->ok())
    {
      runtime_fail(code, "field.pattern", compiled->error());
    }
    return compiled;
  }

  void validate_field_pattern(std::string_view pattern, ErrorCode code)
  {
    (void)compile_field_pattern(pattern, code);
  }
}
