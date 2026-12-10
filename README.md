# Angaria

<p align="center">
  <a href="assets/logos/README.md"><img src="assets/logos/A1_original_web.png" alt="Angaria — C++ messaging library" width="360"></a>
</p>

Angaria is a C++20 library for bounded inter-process messaging on one Linux or macOS host. Applications declare the Tasks, message schemas, and Queues in a Session before opening messaging endpoints. Use recorded Queues for messages you need to recover or replay, and ephemeral Queues for live-only traffic.

> **Release 1.0.0.** Use matching Angaria programs and libraries on the same host. Check the supported native platforms and format requirements before reusing a Session. [Compatibility](docs/milestones/milestone-10-native-qualification.md#platforms-and-compatibility) · [Release notes](CHANGELOG.md#100--first-stable-release)

## What Angaria provides

- **Recorded and ephemeral delivery.** Recorded producer logs retain accepted messages for recovery and replay subject to retention. Ephemeral Queues hold messages only in bounded shared-memory slots. [Recorded Queues](docs/recorded-queue.md) · [Ephemeral Queues](docs/ephemeral-queue.md)
- **Fan-in and fan-out.** A Source reads from one or more recorded Queues using Strict priority, RoundRobin, Fair budgets, or WeightedRandom selection. A Publishing Queue Set sends to multiple recorded destinations and supports retrying rejected routes after partial acceptance. [Source selection](docs/source-selection-contract.md) · [Publishing](docs/publishing-contract.md)
- **Flow control and processing progress.** Transport credit is room for another message. Processing acknowledgment records completed work separately. Sources support cancelable receive, and reliable direct writers can wait for transport credit with a deadline and cancellation. Linux also supports the EventFd notification backend on qualified profiles. [Endpoint waits](docs/endpoint-waits.md) · [Supported profiles](docs/milestones/milestone-10-native-qualification.md)
- **Structured and pre-encoded messages.** Binary schemas support typed Fields and compound values. Bounded byte schemas carry exact-length OpaqueBytes, FIX TagValue, or SBE payloads supplied by the application. Angaria also supports serializing typed messages as JSON, XML, CSV, or plain text. [Payload profiles](docs/bounded-byte-payloads.md) · [FIX and SBE labels](docs/labeled-payloads.md) · [Serialization](docs/serialization.md)
- **Configuration and operator tools.** Define a Session in TOML or convert JSON, XML, or YAML to TOML. Inspect live topology, ownership, and capacity, or replay retained messages by Queue sequence. [Configuration tools](docs/configuration-tools.md) · [Operator inspection](docs/operator-inspection.md)

## Build and test

Use CMake 3.20 or later, Git, Boost 1.70 or later, and a C++20 compiler and standard library with `<stop_token>` support. On macOS, use Xcode 26 or later. The default test build also requires GoogleTest and Python 3.9 or later. On Ubuntu with a suitable toolchain, install the dependencies using APT.

```sh
sudo apt-get install cmake g++ git libboost-dev libgtest-dev python3
```

Configure, build, and test from the repository root.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3
ctest --test-dir build --output-on-failure
```

CMake fetches pinned versions of cpptoml and RE2. To configure offline, pass `-DFETCHCONTENT_SOURCE_DIR_CPPTOML=/path/to/cpptoml` and `-DFETCHCONTENT_SOURCE_DIR_ANGARIA_RE2=/path/to/re2` with local source trees matching the pins in [CMakeLists.txt](CMakeLists.txt). Use `-DBUILD_TESTING=OFF` to omit the test targets. YAML conversion and its test coverage require [PyYAML](docs/configuration-tools.md#convert-and-validate-a-configuration).

## Library linkage

The default build produces `libangaria.a`. To build a shared library, use a separate build directory.

```sh
cmake -S . -B build-shared -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON
cmake --build build-shared --parallel 3
ctest --test-dir build-shared --output-on-failure
```

The shared build produces `libangaria.so` on Linux or `libangaria.dylib` on macOS. Applications that add Angaria as a CMake subdirectory link the same target in either mode with `target_link_libraries(my_app PRIVATE angaria)`. If you move executables out of the shared build tree, keep Angaria and its shared dependencies discoverable by the runtime loader.

## Learn the public API

The [programmer primer](docs/primer.md) has 41 runnable lessons. Start with a Session and one Queue, then work through acknowledgment, replay, multiple inputs, Publishing, and the operator tools. After building, try a recorded send, receive, and replay.

```sh
example_dir=$(mktemp -d "${TMPDIR:-/tmp}/angaria-example.XXXXXX")
./build/angaria_primer_15_receive "$example_dir/session"
./build/angaria_primer_18_log_replay "$example_dir/session" "$example_dir/capture.bin"
```

For a complete application, run the [five-process trading walkthrough](docs/trading-walkthrough.md). It combines recorded order flow, an ephemeral feed, producer capacity alerts, cooperative shutdown, and targeted replay.

## Reference

- [Public C++ API](docs/api.md) · [TOML configuration](docs/configuration.md) · [Glossary](docs/glossary.md)
- [Native platform and compatibility matrix](docs/milestones/milestone-10-native-qualification.md#platforms-and-compatibility) · [Mapped storage format](docs/mapped-format.md)
- [Benchmark guide and nanomsg comparison](docs/public-runtime-performance.md) · [Test environments](docs/performance-environments.md) · [Report and evidence index](benchmarks/results/README.md)
- [Changelog](CHANGELOG.md) · [Versioning policy](ROADMAP.md#versioning)
