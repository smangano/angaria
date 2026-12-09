# Step 10.3 configuration tool costs

| Host | Operation | p50 (ms) | p95 (ms) |
| --- | --- | ---: | ---: |
| macOS ARM64 | Validate TOML | 4.53 | 5.33 |
| macOS ARM64 | Convert JSON and validate | 42.75 | 43.59 |
| macOS ARM64 | Convert XML and validate | 43.00 | 43.78 |
| macOS ARM64 | Convert YAML and validate | 55.34 | 56.19 |
| Linux ARM64 | Validate TOML | 3.79 | 4.54 |
| Linux ARM64 | Convert JSON and validate | 73.52 | 79.91 |
| Linux ARM64 | Convert XML and validate | 76.78 | 82.21 |
| Linux ARM64 | Convert YAML and validate | 137.73 | 141.76 |

Validation measures one native process reading a standalone TOML creation plan. Conversion includes a fresh Python process, parsing, writing staged TOML, native validation, and publishing the checked file. The expected added cost comes from these stages. YAML had the highest end-to-end cost on both hosts. Measure these as setup operations.

The workload configures nine Tasks, four Source Queue Sets, four Queues, 32 Fields, and eight message schemas. Every timed conversion produces the same expected TOML bytes and leaves the configured Session uncreated. Each host runs 32 groups after one warmup group, with the command order rotated. Fixture creation and equivalence checks are outside the timer. Both native executables use Release `-O3 -DNDEBUG` and `-Wall -Wextra -Werror` with diagnostics disabled. macOS ARM64 used Apple M3 Ultra, Apple Clang 21.0.0 and Python 3.13.9. Linux ARM64 used Neoverse-N1, GCC 11.4 and Python 3.10.12. Both used PyYAML 6.0.4. macOS ARM64 was about 83–86% idle at the timing preflight. Compare operations within a host. [Measured runtime and tool source](https://github.com/smangano/angaria/commit/de4cc47732efefc59c79a1aaef98b36e88a813a8) · [Timing fixture](https://github.com/smangano/angaria/commit/4852d95d4cd66c3cea6f77ed493a3c4fc6f507c4)

## Correctness

macOS ARM64’s strict suite passed 1,347 tests with one opt-in disk-capacity test skipped. The 73 focused macOS ARM64 tests and 71 focused Linux ARM64 tests passed. The configuration tests run all three converters, compare effective Registry declarations and order through the native loader, and verify rejection of lossy inputs without replacing an existing output. JSON and XML checks also ran on macOS ARM64 with Python 3.9. The initial primer and Linux ARM64 fixture attempts omitted required capacity keys. The common loader rejected them, and the corrected fixture was used on both hosts. [Configuration tool contract](../../../docs/configuration-tools.md) · [Evidence and replay](ARCHIVE.md)
