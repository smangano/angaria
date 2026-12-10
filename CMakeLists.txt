cmake_minimum_required(VERSION 3.20)

file(READ "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" ANGARIA_VERSION)
string(STRIP "${ANGARIA_VERSION}" ANGARIA_VERSION)
if(NOT ANGARIA_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "VERSION must use major.minor.build format")
endif()
project(Angaria VERSION "${ANGARIA_VERSION}" LANGUAGES CXX)
configure_file(VERSION VERSION COPYONLY)
configure_file(src/build_version.h.in generated/build_version.h @ONLY)
message(STATUS "Angaria version ${PROJECT_VERSION}")

find_package(Boost 1.70 CONFIG REQUIRED)
find_package(Threads REQUIRED)

option(BUILD_SHARED_LIBS "Build Angaria and its CMake dependencies as shared libraries" OFF)

# Research instrumentation is compiled out of ordinary builds.
option(ANGARIA_ENABLE_DIAGNOSTICS "Enable private transport performance instrumentation" OFF)
option(ANGARIA_ENABLE_CACHEGRIND "Enable benchmark-only Cachegrind region requests" OFF)
if(ANGARIA_ENABLE_CACHEGRIND AND ANGARIA_ENABLE_DIAGNOSTICS)
  message(FATAL_ERROR "Cachegrind profiling requires ANGARIA_ENABLE_DIAGNOSTICS=OFF")
endif()

include(FetchContent)
FetchContent_Declare(
  cpptoml
  GIT_REPOSITORY https://github.com/skystrife/cpptoml.git
  GIT_TAG fededad7169e538ca47e11a9ee9251bc361a9a65
  SOURCE_SUBDIR include
)
FetchContent_MakeAvailable(cpptoml)

if(POLICY CMP0135)
  cmake_policy(SET CMP0135 NEW)
endif()
set(RE2_BUILD_TESTING OFF CACHE BOOL "Build RE2's own test suite")
FetchContent_Declare(
  angaria_re2
  URL https://codeload.github.com/google/re2/tar.gz/refs/tags/2023-03-01
  URL_HASH SHA256=7a9a4824958586980926a300b4717202485c4b4115ac031822e29aa4ef207e48
)
FetchContent_MakeAvailable(angaria_re2)
if(CMAKE_CXX_COMPILER_ID MATCHES "^(GNU|AppleClang|Clang)$")
  target_compile_options(re2 PRIVATE -Wno-error)
endif()

add_library(angaria
  src/performance_diagnostics.cpp
  src/capture.cpp
  src/inspection.cpp
  src/log.cpp
  src/message_record.cpp
  src/message.cpp
  src/producer_log_format.cpp
  src/producer_log.cpp
  src/producer_log_segments.cpp
  src/recorded_queue.cpp
  src/recorded_progress.cpp
  src/payload.cpp
  src/serialization.cpp
  src/serialization_json.cpp
  src/serialization_markup.cpp
  src/serialization_rows.cpp
  src/field_constraints.cpp
  src/field_operations.cpp
  src/configuration.cpp
  src/configuration_runtime.cpp
  src/mapped_superblock.cpp
  src/native_file.cpp
  src/native_reservation.cpp
  src/mapped_region.cpp
  src/native_atomic.cpp
  src/coordination_descriptor.cpp
  src/native_claim.cpp
  src/session_controller.cpp
  src/journal_format.cpp
  src/journal_validation.cpp
  src/mutation_journal.cpp
  src/session_metadata.cpp
  src/text_pool_storage.cpp
  src/runtime_state.cpp
  src/registry_snapshot.cpp
  src/runtime_session.cpp
  src/task_runtime.cpp
  src/task_registry.cpp
  src/schema_metadata.cpp
  src/schema_runtime.cpp
  src/schema_registry.cpp
  src/topology_metadata.cpp
  src/topology_runtime.cpp
  src/topology_registry.cpp
  src/topology_policy.cpp
  src/topology_append.cpp
  src/topology_mutations.cpp
  src/endpoint_runtime.cpp
  src/ephemeral_broker.cpp
  src/ephemeral_queue.cpp
  src/public_runtime.cpp
  src/public_runtime_storage.cpp
  src/source_lifecycle.cpp
  src/source_notification.cpp
  src/source_receive.cpp
)
target_include_directories(angaria PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_include_directories(angaria PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(angaria SYSTEM PRIVATE "${cpptoml_SOURCE_DIR}/include")
target_compile_features(angaria PUBLIC cxx_std_20)
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/angaria-library-$<CONFIG>.path"
  CONTENT "$<TARGET_FILE:angaria>\n")
target_link_libraries(angaria PUBLIC Boost::headers Threads::Threads PRIVATE re2::re2)
target_include_directories(angaria SYSTEM PRIVATE "${angaria_re2_SOURCE_DIR}")
if(ANGARIA_ENABLE_DIAGNOSTICS)
  target_compile_definitions(angaria PRIVATE ANGARIA_ENABLE_DIAGNOSTICS=1)
endif()

option(ANGARIA_BUILD_BENCHMARKS "Build native transport measurement tools" ON)
option(ANGARIA_BUILD_IPC_COMPARISON "Build the optional classic nanomsg IPC comparison" OFF)
if(ANGARIA_BUILD_IPC_COMPARISON AND NOT ANGARIA_BUILD_BENCHMARKS)
  message(FATAL_ERROR "ANGARIA_BUILD_IPC_COMPARISON requires ANGARIA_BUILD_BENCHMARKS=ON")
endif()
if(ANGARIA_BUILD_IPC_COMPARISON AND
   (ANGARIA_ENABLE_CACHEGRIND OR ANGARIA_ENABLE_DIAGNOSTICS))
  message(FATAL_ERROR "Ordinary IPC comparison requires diagnostics and Cachegrind instrumentation OFF")
endif()
if(ANGARIA_ENABLE_CACHEGRIND AND NOT ANGARIA_BUILD_BENCHMARKS)
  message(FATAL_ERROR "ANGARIA_ENABLE_CACHEGRIND requires ANGARIA_BUILD_BENCHMARKS=ON")
endif()
if(ANGARIA_ENABLE_CACHEGRIND)
  message(FATAL_ERROR "The former Session-gated Cachegrind driver is retired; use a pinned pre-admission revision")
endif()

if(ANGARIA_BUILD_BENCHMARKS)
  add_executable(angaria_publishing_retry_cost benchmarks/publishing_retry_cost.cpp)
  target_include_directories(angaria_publishing_retry_cost PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_publishing_retry_cost PRIVATE angaria)

  add_executable(angaria_publishing_recovery_cost benchmarks/publishing_recovery_cost.cpp)
  target_include_directories(angaria_publishing_recovery_cost PRIVATE src test "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_publishing_recovery_cost PRIVATE angaria)

  add_executable(angaria_producer_isolation_cost benchmarks/producer_isolation_cost.cpp)
  target_include_directories(angaria_producer_isolation_cost PRIVATE src test "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_producer_isolation_cost PRIVATE angaria)

  add_executable(angaria_m8_composed_qualification benchmarks/m8_composed_qualification.cpp)
  target_include_directories(angaria_m8_composed_qualification PRIVATE src test)
  target_link_libraries(angaria_m8_composed_qualification PRIVATE angaria)

  add_executable(angaria_receive_wait_cost benchmarks/receive_wait_cost.cpp)
  target_include_directories(angaria_receive_wait_cost PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_receive_wait_cost PRIVATE angaria)

  add_executable(angaria_scalar_codec_cost benchmarks/scalar_codec_cost.cpp)
  target_include_directories(angaria_scalar_codec_cost PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_scalar_codec_cost PRIVATE angaria)

  add_executable(angaria_compound_codec_cost benchmarks/compound_codec_cost.cpp)
  target_include_directories(angaria_compound_codec_cost PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_compound_codec_cost PRIVATE angaria)

  add_executable(angaria_text_pool_cost benchmarks/text_pool_cost.cpp)
  target_include_directories(angaria_text_pool_cost PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_text_pool_cost PRIVATE angaria)

  add_executable(angaria_field_constraint_cost benchmarks/field_constraint_cost.cpp)
  target_include_directories(angaria_field_constraint_cost PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_field_constraint_cost PRIVATE angaria)

  add_executable(angaria_serialization_cost benchmarks/serialization_cost.cpp)
  target_include_directories(angaria_serialization_cost PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_link_libraries(angaria_serialization_cost PRIVATE angaria)

  add_executable(angaria_operator_task_status_cost benchmarks/operator_task_status_cost.cpp)
  target_link_libraries(angaria_operator_task_status_cost PRIVATE angaria)

  add_executable(angaria_operator_replay_cost benchmarks/operator_replay_cost.cpp)
  target_link_libraries(angaria_operator_replay_cost PRIVATE angaria)

  add_executable(angaria_operator_scaling benchmarks/operator_scaling.cpp)
  target_link_libraries(angaria_operator_scaling PRIVATE angaria)
endif()

if(ANGARIA_BUILD_IPC_COMPARISON)
  if(NOT UNIX)
    message(FATAL_ERROR "The initial IPC comparison supports POSIX local processes only")
  endif()
  enable_language(C)
  # The dependency is confined to this opt-in tool. Its fixed source checksum
  # and static linkage make the compared library part of the executable's hash.
  set(NN_STATIC_LIB ON CACHE BOOL "Build the comparison's static nanomsg" FORCE)
  set(NN_TESTS OFF CACHE BOOL "Omit upstream nanomsg tests" FORCE)
  set(NN_TOOLS OFF CACHE BOOL "Omit upstream nanomsg tools" FORCE)
  set(NN_ENABLE_NANOCAT OFF CACHE BOOL "Omit upstream nanocat" FORCE)
  set(NN_ENABLE_DOC OFF CACHE BOOL "Omit upstream nanomsg documentation" FORCE)
  if(POLICY CMP0135)
    cmake_policy(SET CMP0135 NEW)
  endif()
  FetchContent_Declare(angaria_nanomsg
    URL https://github.com/nanomsg/nanomsg/archive/refs/tags/1.3.0.tar.gz
    URL_HASH SHA256=acf65c0ef312f431aa3c4cb114326781c999ec0c977067f3a1f0c81b5ec8710f
  )
  FetchContent_MakeAvailable(angaria_nanomsg)
  # Upstream's build interface does not install-style-prefix its public headers.
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/comparison-include/nanomsg")
  foreach(header IN ITEMS nn.h pipeline.h)
    configure_file("${angaria_nanomsg_SOURCE_DIR}/src/${header}"
      "comparison-include/nanomsg/${header}" COPYONLY)
  endforeach()
  add_executable(angaria_ipc_comparison benchmarks/ipc_comparison.cpp)
  target_include_directories(angaria_ipc_comparison PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_include_directories(angaria_ipc_comparison SYSTEM PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/comparison-include")
  target_link_libraries(angaria_ipc_comparison PRIVATE angaria nanomsg)
  target_compile_definitions(angaria_ipc_comparison PRIVATE
    ANGARIA_NANOMSG_VERSION="1.3.0"
    ANGARIA_NANOMSG_COMMIT="73e89d2ca28d11cbd39bb15e8d2e1edeb7eec68a"
    ANGARIA_NANOMSG_ARCHIVE_SHA256="acf65c0ef312f431aa3c4cb114326781c999ec0c977067f3a1f0c81b5ec8710f")

  add_executable(angaria_source_selection_comparison benchmarks/source_selection_comparison.cpp)
  target_include_directories(angaria_source_selection_comparison PRIVATE src
    "${CMAKE_CURRENT_BINARY_DIR}/generated" "${CMAKE_CURRENT_BINARY_DIR}/comparison-include")
  target_link_libraries(angaria_source_selection_comparison PRIVATE angaria nanomsg)
  add_executable(angaria_loss_comparison benchmarks/loss_comparison.cpp)
  target_include_directories(angaria_loss_comparison PRIVATE src
    "${CMAKE_CURRENT_BINARY_DIR}/generated" "${CMAKE_CURRENT_BINARY_DIR}/comparison-include")
  target_link_libraries(angaria_loss_comparison PRIVATE angaria nanomsg)
  add_executable(angaria_publishing_comparison benchmarks/publishing_comparison.cpp)
  target_include_directories(angaria_publishing_comparison PRIVATE src
    "${CMAKE_CURRENT_BINARY_DIR}/generated")
  target_include_directories(angaria_publishing_comparison SYSTEM PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}/comparison-include")
  target_link_libraries(angaria_publishing_comparison PRIVATE angaria nanomsg)
  target_compile_definitions(angaria_source_selection_comparison PRIVATE
    ANGARIA_NANOMSG_VERSION="1.3.0"
    ANGARIA_NANOMSG_COMMIT="73e89d2ca28d11cbd39bb15e8d2e1edeb7eec68a"
    ANGARIA_NANOMSG_ARCHIVE_SHA256="acf65c0ef312f431aa3c4cb114326781c999ec0c977067f3a1f0c81b5ec8710f")

endif()

add_executable(angaria_inspect tools/inspect.cpp)
target_link_libraries(angaria_inspect PRIVATE angaria)

add_executable(angaria_config tools/config.cpp)
target_link_libraries(angaria_config PRIVATE angaria)
add_custom_target(angaria_config_scripts
  COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_FILE_DIR:angaria_config>"
  COMMAND ${CMAKE_COMMAND} -E copy_if_different
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/angaria_convert.py"
    "${CMAKE_CURRENT_SOURCE_DIR}/tools/config_source.py"
    "$<TARGET_FILE_DIR:angaria_config>"
  VERBATIM)
add_dependencies(angaria_config angaria_config_scripts)

# Compile the future runtime API example as a declaration contract.
add_library(angaria_api_contract OBJECT examples/trading_api.cpp)
target_link_libraries(angaria_api_contract PRIVATE angaria)

# Review-only declarations have no runtime definitions. Compile real caller
# workflows without linking stubs or exposing them as runnable examples.
add_library(angaria_public_api_review OBJECT examples/api_review.cpp)
target_include_directories(angaria_public_api_review PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/include")
target_compile_features(angaria_public_api_review PRIVATE cxx_std_20)

# Primer programs use implemented public APIs and remain runnable without tests.
foreach(lesson IN ITEMS 01_session 02_tasks 03_schemas 04_connections 05_fanout 06_processes 07_configuration 08_registry 09_payload 10_logical_fields 11_message_record 12_capture 13_process_exchange 14_direct_send 15_receive 16_unacknowledged 17_native_pipeline 18_log_replay 19_source_selection 20_allowed_loss 21_publishing 22_trading 23_bounded_bytes 24_cancelable_receive 25_producer_credit_wait 26_producer_capacity 27_ephemeral_queue 28_segmented_recording 29_disk_limited_recording 30_reclaim_recorded_history 31_choose_queue_profiles 32_labeled_payloads 33_scalar_formats 34_compound_fields 35_text_pools 36_field_constraints 37_serialize_payloads)
  add_executable(angaria_primer_${lesson} examples/primer/${lesson}.cpp)
  target_link_libraries(angaria_primer_${lesson} PRIVATE angaria)
endforeach()
target_sources(angaria_primer_17_native_pipeline PRIVATE
  examples/primer/native_pipeline/producers.cpp
  examples/primer/native_pipeline/consumers.cpp
  examples/primer/native_pipeline/fan_in_producers.cpp
  examples/primer/native_pipeline/fan_in_consumer.cpp
)
target_sources(angaria_primer_22_trading PRIVATE examples/primer/trading/roles.cpp)

include(CTest)
if(BUILD_TESTING)
  find_package(GTest REQUIRED)
  find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)

  execute_process(COMMAND "${Python3_EXECUTABLE}" -B -c "import yaml"
                  RESULT_VARIABLE angaria_yaml_import OUTPUT_QUIET ERROR_QUIET)
  set(angaria_yaml_test_argument)
  if(angaria_yaml_import EQUAL 0)
    set(angaria_yaml_test_argument --yaml)
  else()
    message(STATUS "PyYAML is absent from the test Python. Configuration tests cover TOML, JSON, and XML.")
  endif()
  add_test(NAME configuration_tools
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/configuration_tools.py"
            "$<TARGET_FILE:angaria_config>" "$<TARGET_FILE_DIR:angaria_config>/angaria_convert.py"
            --registry "$<TARGET_FILE:angaria_primer_08_registry>" ${angaria_yaml_test_argument})
  set_tests_properties(configuration_tools PROPERTIES TIMEOUT 60)

  add_test(NAME loss_study_schema
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_loss_study.py")
  add_test(NAME matched_input_study_schema
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_matched_input_study.py")

  add_executable(angaria_admission_storage_tests
    test/test_mapped_superblock.cpp
    test/test_session_metadata.cpp
    test/test_topology_metadata.cpp
    test/test_file_configuration.cpp
    test/test_public_runtime_storage.cpp)
  target_include_directories(angaria_admission_storage_tests PRIVATE src)
  target_link_libraries(angaria_admission_storage_tests PRIVATE angaria GTest::gtest_main)
  target_compile_definitions(angaria_admission_storage_tests PRIVATE
    ANGARIA_CONFIGURATION_EXAMPLE="${CMAKE_CURRENT_SOURCE_DIR}/examples/trading.toml")
  include(GoogleTest)
  gtest_discover_tests(angaria_admission_storage_tests NO_PRETTY_VALUES PROPERTIES TIMEOUT 20)

  add_executable(angaria_recorded_admission_tests test/test_recorded_admission.cpp test/test_log_archive.cpp)
  target_include_directories(angaria_recorded_admission_tests PRIVATE src)
  target_link_libraries(angaria_recorded_admission_tests PRIVATE angaria GTest::gtest_main)
  gtest_discover_tests(angaria_recorded_admission_tests NO_PRETTY_VALUES PROPERTIES TIMEOUT 20)

  add_executable(angaria_public_runtime_tests
    test/test_public_runtime_admission.cpp
    test/test_field_constraints.cpp
    test/test_public_producer_capacity.cpp
    test/test_public_bounded_bytes.cpp
    test/test_public_publishing.cpp
    test/test_public_multi_source.cpp
    test/test_public_allowed_loss.cpp
    test/test_public_credit_wait.cpp
    test/test_public_ephemeral_queue.cpp
    test/test_public_source_qualification.cpp)
  add_executable(angaria_public_runtime_consumer_worker test/public_runtime_consumer_worker.cpp)
  target_link_libraries(angaria_public_runtime_consumer_worker PRIVATE angaria)
  add_executable(angaria_public_ephemeral_worker test/public_ephemeral_worker.cpp)
  target_link_libraries(angaria_public_ephemeral_worker PRIVATE angaria)
  add_executable(angaria_recorded_credit_wait_worker test/recorded_credit_wait_worker.cpp)
  target_include_directories(angaria_recorded_credit_wait_worker PRIVATE src)
  target_link_libraries(angaria_recorded_credit_wait_worker PRIVATE angaria)
  target_include_directories(angaria_public_runtime_tests PRIVATE src)
  target_link_libraries(angaria_public_runtime_tests PRIVATE angaria GTest::gtest_main)
  target_compile_definitions(angaria_public_runtime_tests PRIVATE
    ANGARIA_PUBLIC_RUNTIME_CONSUMER_WORKER="$<TARGET_FILE:angaria_public_runtime_consumer_worker>"
    ANGARIA_PUBLIC_EPHEMERAL_WORKER="$<TARGET_FILE:angaria_public_ephemeral_worker>"
    ANGARIA_RECORDED_CREDIT_WAIT_WORKER="$<TARGET_FILE:angaria_recorded_credit_wait_worker>")
  add_dependencies(angaria_public_runtime_tests angaria_public_runtime_consumer_worker angaria_public_ephemeral_worker
                   angaria_recorded_credit_wait_worker)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(angaria_recorded_wait_worker test/recorded_wait_worker.cpp)
    target_include_directories(angaria_recorded_wait_worker PRIVATE src)
    target_link_libraries(angaria_recorded_wait_worker PRIVATE angaria)
    target_sources(angaria_public_runtime_tests PRIVATE test/test_public_eventfd.cpp test/test_public_credit_eventfd.cpp)
    target_compile_definitions(angaria_public_runtime_tests PRIVATE
      ANGARIA_RECORDED_WAIT_WORKER="$<TARGET_FILE:angaria_recorded_wait_worker>")
    add_dependencies(angaria_public_runtime_tests angaria_recorded_wait_worker)
  endif()
  gtest_discover_tests(angaria_public_runtime_tests NO_PRETTY_VALUES PROPERTIES TIMEOUT 30)

  add_executable(angaria_public_runtime_performance test/test_public_runtime_performance.cpp)
  target_include_directories(angaria_public_runtime_performance PRIVATE src)
  target_link_libraries(angaria_public_runtime_performance PRIVATE angaria GTest::gtest_main)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT BUILD_SHARED_LIBS)
    # The executable can intercept libc PID calls from the static library
    # because both are linked together. Shared builds run the other guards.
    target_compile_definitions(angaria_public_runtime_performance PRIVATE ANGARIA_TEST_WRAP_GETPID=1)
    target_link_options(angaria_public_runtime_performance PRIVATE "LINKER:--wrap=getpid")
  endif()
  if(ANGARIA_ENABLE_DIAGNOSTICS)
    target_compile_definitions(angaria_public_runtime_performance PRIVATE ANGARIA_ENABLE_DIAGNOSTICS=1)
  endif()
  add_test(NAME public_runtime_performance COMMAND angaria_public_runtime_performance)
  set_tests_properties(public_runtime_performance PROPERTIES TIMEOUT 30)

  # These evidence checks use only Python's standard library. Keep them in
  # ordinary CI even when the optional nanomsg comparison is not built.
  add_test(NAME source_selection_evidence
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_source_selection_study.py")
  add_test(NAME end_to_end_validation
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_end_to_end_validation.py")
  add_test(NAME end_to_end_coordinator
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_end_to_end_coordinator.py")
  add_test(NAME public_runtime_controls_validation
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_public_runtime_controls.py")
  set_tests_properties(public_runtime_controls_validation PROPERTIES TIMEOUT 20)
  add_test(NAME completion_guard_study_schema
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_completion_guard_study.py")
  set_tests_properties(completion_guard_study_schema PROPERTIES TIMEOUT 20)
  add_test(NAME ownership_performance_coordinator
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_ownership_performance.py")
  set_tests_properties(ownership_performance_coordinator PROPERTIES TIMEOUT 20)

  # Isolate allocation replacement hooks from the ordinary correctness suite.
  add_executable(angaria_producer_log_performance test/test_producer_log_performance.cpp)
  target_include_directories(angaria_producer_log_performance PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_producer_log_performance PRIVATE angaria GTest::gtest_main)
  add_test(NAME producer_log_performance COMMAND angaria_producer_log_performance)
  set_tests_properties(producer_log_performance PROPERTIES TIMEOUT 30)

  add_executable(angaria_producer_log_append_performance test/test_producer_log_append_performance.cpp)
  target_include_directories(angaria_producer_log_append_performance PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_producer_log_append_performance PRIVATE angaria GTest::gtest_main)
  if(ANGARIA_ENABLE_DIAGNOSTICS)
    target_compile_definitions(angaria_producer_log_append_performance PRIVATE ANGARIA_ENABLE_DIAGNOSTICS=1)
  endif()
  add_test(NAME producer_log_append_performance COMMAND angaria_producer_log_append_performance)
  set_tests_properties(producer_log_append_performance PROPERTIES TIMEOUT 30)

  add_executable(angaria_recorded_retention_performance test/recorded_retention_performance.cpp)
  target_include_directories(angaria_recorded_retention_performance PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_retention_performance PRIVATE angaria GTest::gtest_main)
  add_test(NAME recorded_retention_performance COMMAND angaria_recorded_retention_performance)
  set_tests_properties(recorded_retention_performance PROPERTIES TIMEOUT 60)

  add_executable(angaria_recorded_queue_performance test/test_recorded_queue_performance.cpp)
  target_include_directories(angaria_recorded_queue_performance PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_queue_performance PRIVATE angaria GTest::gtest_main)
  if(ANGARIA_ENABLE_DIAGNOSTICS)
    target_compile_definitions(angaria_recorded_queue_performance PRIVATE ANGARIA_ENABLE_DIAGNOSTICS=1)
  endif()
  add_test(NAME recorded_queue_performance COMMAND angaria_recorded_queue_performance)
  set_tests_properties(recorded_queue_performance PROPERTIES TIMEOUT 30)

  add_executable(angaria_recorded_acknowledged_performance test/test_recorded_acknowledged_performance.cpp)
  target_include_directories(angaria_recorded_acknowledged_performance PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_acknowledged_performance PRIVATE angaria GTest::gtest_main)
  if(ANGARIA_ENABLE_DIAGNOSTICS)
    target_compile_definitions(angaria_recorded_acknowledged_performance PRIVATE ANGARIA_ENABLE_DIAGNOSTICS=1)
  endif()
  add_test(NAME recorded_acknowledged_performance COMMAND angaria_recorded_acknowledged_performance)
  set_tests_properties(recorded_acknowledged_performance PROPERTIES TIMEOUT 30)

  if(ANGARIA_BUILD_IPC_COMPARISON)
    add_test(NAME matched_input_smoke
      COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/test_matched_input_smoke.py"
        "$<TARGET_FILE:angaria_loss_comparison>")
    set_tests_properties(matched_input_smoke PROPERTIES TIMEOUT 180)
    add_executable(angaria_ipc_comparison_tests test/test_ipc_comparison_deadlines.cpp)
    target_include_directories(angaria_ipc_comparison_tests PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks" "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(angaria_ipc_comparison_tests PRIVATE angaria GTest::gtest_main)
    if(ANGARIA_ENABLE_DIAGNOSTICS)
      target_compile_definitions(angaria_ipc_comparison_tests PRIVATE ANGARIA_ENABLE_DIAGNOSTICS=1)
    endif()
    add_test(NAME ipc_comparison_deadlines COMMAND angaria_ipc_comparison_tests)
    add_test(NAME ipc_comparison_smoke
      COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/public_ipc_comparison.py"
              "$<TARGET_FILE:angaria_ipc_comparison>")
    set_tests_properties(ipc_comparison_smoke PROPERTIES TIMEOUT 120)
    add_test(NAME ipc_public_send_smoke
      COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/public_ipc_comparison.py"
              "$<TARGET_FILE:angaria_ipc_comparison>" --runtime public-send)
    set_tests_properties(ipc_public_send_smoke PROPERTIES TIMEOUT 120)

  endif()

  add_executable(angaria_native_atomic_worker test/native_atomic_worker.cpp)
  target_include_directories(angaria_native_atomic_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_atomic_worker PRIVATE angaria)

  add_executable(angaria_native_controller_worker test/native_controller_worker.cpp)
  target_include_directories(angaria_native_controller_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_controller_worker PRIVATE angaria)

  add_executable(angaria_native_journal_worker test/native_journal_worker.cpp)
  target_include_directories(angaria_native_journal_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_journal_worker PRIVATE angaria)

  add_executable(angaria_native_session_worker test/native_session_worker.cpp)
  target_include_directories(angaria_native_session_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_session_worker PRIVATE angaria)

  add_executable(angaria_native_registration_worker test/native_registration_worker.cpp)
  target_include_directories(angaria_native_registration_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_registration_worker PRIVATE angaria)

  add_executable(angaria_native_schema_worker test/native_schema_worker.cpp)
  target_include_directories(angaria_native_schema_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_schema_worker PRIVATE angaria)

  add_executable(angaria_native_topology_worker test/native_topology_worker.cpp)
  target_include_directories(angaria_native_topology_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_topology_worker PRIVATE angaria)

  add_executable(angaria_native_activation_worker test/native_activation_worker.cpp)
  target_include_directories(angaria_native_activation_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_activation_worker PRIVATE angaria)

  add_executable(angaria_native_registry_worker test/native_registry_worker.cpp)
  target_include_directories(angaria_native_registry_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_registry_worker PRIVATE angaria)

  add_executable(angaria_text_pool_worker test/text_pool_worker.cpp)
  target_include_directories(angaria_text_pool_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_text_pool_worker PRIVATE angaria)

  add_executable(angaria_capture_diagnostic_worker test/capture_diagnostic_worker.cpp)
  target_link_libraries(angaria_capture_diagnostic_worker PRIVATE angaria)

  add_executable(angaria_producer_log_worker test/producer_log_worker.cpp)
  target_include_directories(angaria_producer_log_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_producer_log_worker PRIVATE angaria)

  add_executable(angaria_recorded_queue_worker test/recorded_queue_worker.cpp)
  target_include_directories(angaria_recorded_queue_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_queue_worker PRIVATE angaria)

  add_executable(angaria_recorded_publishing_worker test/recorded_publishing_worker.cpp)
  target_include_directories(angaria_recorded_publishing_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_publishing_worker PRIVATE angaria)

  add_executable(angaria_recorded_queue_independence_worker test/recorded_queue_independence_worker.cpp)
  target_include_directories(angaria_recorded_queue_independence_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_queue_independence_worker PRIVATE angaria)

  add_executable(angaria_recorded_acknowledged_queue_worker test/recorded_acknowledged_queue_worker.cpp)
  target_include_directories(angaria_recorded_acknowledged_queue_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_acknowledged_queue_worker PRIVATE angaria)

  add_executable(angaria_recorded_multi_source_recovery_worker test/recorded_multi_source_recovery_worker.cpp)
  target_include_directories(angaria_recorded_multi_source_recovery_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_multi_source_recovery_worker PRIVATE angaria)

  add_executable(angaria_recorded_loss_worker test/recorded_loss_worker.cpp)
  target_include_directories(angaria_recorded_loss_worker PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_recorded_loss_worker PRIVATE angaria)

  add_executable(angaria_tests
    test/test.cpp
    test/test_performance_diagnostics.cpp
    test/test_shared_helpers.cpp
    test/test_append_layout.cpp
    test/test_field.cpp
    test/test_payload.cpp
    test/test_message_record.cpp
    test/test_message.cpp
    test/test_producer_log_format.cpp
    test/test_producer_log.cpp
    test/test_producer_log_segments.cpp
    test/test_producer_log_routes.cpp
    test/test_recorded_queue.cpp
    test/test_recorded_queue_restart.cpp
    test/test_recorded_publishing_restart.cpp
    test/test_recorded_publishing_live.cpp
    test/test_publishing_record_validation.cpp
    test/test_recorded_queue_independence.cpp
    test/test_recorded_acknowledged_queue.cpp
    test/test_recorded_multi_source_recovery.cpp
    test/test_recorded_multi_source_independence.cpp
    test/test_recorded_progress.cpp
    test/test_recorded_loss_progress.cpp
    test/test_recorded_loss_recovery.cpp
    test/test_recorded_queue_format.cpp
    test/test_capture.cpp
    test/test_inspection.cpp
    test/test_configuration.cpp
    test/test_registry_snapshot.cpp
    test/test_registry_qualification.cpp
    test/test_task_catalog_validation.cpp
    test/test_identities.cpp
    test/test_api_contract.cpp
    test/test_mapped_format.cpp
    test/test_native_file.cpp
    test/test_native_atomic.cpp
    test/test_session_controller.cpp
    test/test_journal_format.cpp
    test/test_journal_validation.cpp
    test/test_mutation_journal.cpp
    test/test_journal_bulk_redo.cpp
    test/test_runtime_session.cpp
    test/test_runtime_access.cpp
    test/test_task_registration.cpp
    test/test_task_registration_recovery.cpp
    test/test_schema_metadata.cpp
    test/test_schema_registry.cpp
    test/test_text_pools.cpp
    test/test_field_operations.cpp
    test/test_serialization.cpp
    test/test_schema_recovery.cpp
    test/test_topology_registry.cpp
    test/test_topology_recovery.cpp
    test/test_topology_activation.cpp
    test/test_activation_recovery.cpp
  )
  target_include_directories(angaria_tests SYSTEM PRIVATE "${cpptoml_SOURCE_DIR}/include")
  if(ANGARIA_ENABLE_DIAGNOSTICS)
    target_compile_definitions(angaria_tests PRIVATE ANGARIA_ENABLE_DIAGNOSTICS=1)
  endif()
  target_compile_definitions(
    angaria_tests PRIVATE
    ANGARIA_CONFIGURATION_EXAMPLE="${CMAKE_CURRENT_SOURCE_DIR}/examples/trading.toml"
    ANGARIA_TEST_PYTHON="${Python3_EXECUTABLE}"
    ANGARIA_NATIVE_ATOMIC_WORKER="$<TARGET_FILE:angaria_native_atomic_worker>"
    ANGARIA_NATIVE_CONTROLLER_WORKER="$<TARGET_FILE:angaria_native_controller_worker>"
    ANGARIA_NATIVE_JOURNAL_WORKER="$<TARGET_FILE:angaria_native_journal_worker>"
    ANGARIA_NATIVE_SESSION_WORKER="$<TARGET_FILE:angaria_native_session_worker>"
    ANGARIA_NATIVE_REGISTRATION_WORKER="$<TARGET_FILE:angaria_native_registration_worker>"
    ANGARIA_NATIVE_SCHEMA_WORKER="$<TARGET_FILE:angaria_native_schema_worker>"
    ANGARIA_NATIVE_TOPOLOGY_WORKER="$<TARGET_FILE:angaria_native_topology_worker>"
    ANGARIA_NATIVE_ACTIVATION_WORKER="$<TARGET_FILE:angaria_native_activation_worker>"
    ANGARIA_NATIVE_REGISTRY_WORKER="$<TARGET_FILE:angaria_native_registry_worker>"
    ANGARIA_TEXT_POOL_WORKER="$<TARGET_FILE:angaria_text_pool_worker>"
    ANGARIA_TEST_VERSION="${PROJECT_VERSION}"
    ANGARIA_PRODUCER_LOG_WORKER="$<TARGET_FILE:angaria_producer_log_worker>"
    ANGARIA_RECORDED_QUEUE_WORKER="$<TARGET_FILE:angaria_recorded_queue_worker>"
    ANGARIA_RECORDED_PUBLISHING_WORKER="$<TARGET_FILE:angaria_recorded_publishing_worker>"
    ANGARIA_RECORDED_QUEUE_INDEPENDENCE_WORKER="$<TARGET_FILE:angaria_recorded_queue_independence_worker>"
    ANGARIA_RECORDED_ACKNOWLEDGED_QUEUE_WORKER="$<TARGET_FILE:angaria_recorded_acknowledged_queue_worker>"
    ANGARIA_RECORDED_MULTI_SOURCE_RECOVERY_WORKER="$<TARGET_FILE:angaria_recorded_multi_source_recovery_worker>"
    ANGARIA_RECORDED_LOSS_WORKER="$<TARGET_FILE:angaria_recorded_loss_worker>"
  )
  target_include_directories(angaria_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_tests PRIVATE angaria GTest::gtest)
  add_dependencies(angaria_tests angaria_native_atomic_worker angaria_native_controller_worker angaria_native_journal_worker angaria_native_session_worker angaria_native_registration_worker angaria_native_schema_worker angaria_native_topology_worker angaria_native_activation_worker angaria_native_registry_worker)
  add_dependencies(angaria_tests angaria_producer_log_worker)
  add_dependencies(angaria_tests angaria_recorded_queue_worker)
  add_dependencies(angaria_tests angaria_recorded_publishing_worker)
  add_dependencies(angaria_tests angaria_recorded_queue_independence_worker)
  add_dependencies(angaria_tests angaria_recorded_acknowledged_queue_worker)
  add_dependencies(angaria_tests angaria_recorded_multi_source_recovery_worker)
  add_dependencies(angaria_tests angaria_recorded_loss_worker)
  add_dependencies(angaria_tests angaria_text_pool_worker)

  include(GoogleTest)
  gtest_discover_tests(angaria_tests NO_PRETTY_VALUES PROPERTIES TIMEOUT 10)
  add_test(
    NAME primer_examples
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/primer_examples.py"
            "$<TARGET_FILE:angaria_primer_01_session>"
            "$<TARGET_FILE:angaria_primer_02_tasks>"
            "$<TARGET_FILE:angaria_primer_03_schemas>"
            "$<TARGET_FILE:angaria_primer_04_connections>"
            "$<TARGET_FILE:angaria_primer_05_fanout>"
            "$<TARGET_FILE:angaria_primer_06_processes>"
            "$<TARGET_FILE:angaria_primer_07_configuration>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/configuration.toml"
            "$<TARGET_FILE:angaria_primer_14_direct_send>"
            "$<TARGET_FILE:angaria_primer_15_receive>"
            "$<TARGET_FILE:angaria_primer_16_unacknowledged>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/unacknowledged.toml"
            "$<TARGET_FILE:angaria_primer_19_source_selection>"
            "$<TARGET_FILE:angaria_primer_20_allowed_loss>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/allowed-loss.toml"
            "$<TARGET_FILE:angaria_primer_21_publishing>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/publishing.toml"
            "$<TARGET_FILE:angaria_primer_22_trading>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/trading.toml"
            "$<TARGET_FILE:angaria_primer_23_bounded_bytes>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/bounded-bytes.toml"
            "$<TARGET_FILE:angaria_primer_24_cancelable_receive>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/cancelable-receive.toml"
            "$<TARGET_FILE:angaria_primer_25_producer_credit_wait>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/producer-credit-wait.toml"
            "$<TARGET_FILE:angaria_primer_26_producer_capacity>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/producer-capacity.toml"
            "$<TARGET_FILE:angaria_primer_27_ephemeral_queue>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/ephemeral-queue.toml"
            "$<TARGET_FILE:angaria_primer_28_segmented_recording>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/segmented-recording.toml"
            "$<TARGET_FILE:angaria_primer_29_disk_limited_recording>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/disk-limited-recording.toml"
            "$<TARGET_FILE:angaria_primer_30_reclaim_recorded_history>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/recorded-retention.toml"
            "$<TARGET_FILE:angaria_primer_31_choose_queue_profiles>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/queue-profiles.toml"
            "$<TARGET_FILE:angaria_primer_32_labeled_payloads>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/labeled-payloads.toml"
            "$<TARGET_FILE:angaria_primer_33_scalar_formats>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/scalar-formats.toml"
            "$<TARGET_FILE:angaria_primer_34_compound_fields>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/compound-fields.toml"
            "$<TARGET_FILE:angaria_primer_35_text_pools>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/text-pools.toml"
            "$<TARGET_FILE:angaria_primer_36_field_constraints>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/field-constraints.toml"
            "$<TARGET_FILE:angaria_primer_37_serialize_payloads>"
  )
  set_tests_properties(primer_examples PROPERTIES TIMEOUT 45)
  add_test(
    NAME log_replay_example
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/log_replay_example.py"
            "$<TARGET_FILE:angaria_primer_15_receive>"
            "$<TARGET_FILE:angaria_primer_18_log_replay>"
            "$<TARGET_FILE:angaria_inspect>"
  )
  set_tests_properties(log_replay_example PROPERTIES TIMEOUT 45)
  add_test(
    NAME registry_walkthrough
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/registry_walkthrough.py"
            "$<TARGET_FILE:angaria_primer_08_registry>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/configuration.toml"
            --inspector "$<TARGET_FILE:angaria_inspect>"
            --queue-profiles "$<TARGET_FILE:angaria_primer_31_choose_queue_profiles>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/queue-profiles.toml"
  )
  set_tests_properties(registry_walkthrough PROPERTIES TIMEOUT 45)
  add_test(
    NAME payload_example
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/payload_example.py"
            "$<TARGET_FILE:angaria_primer_09_payload>"
  )
  set_tests_properties(payload_example PROPERTIES TIMEOUT 20)
  add_test(
    NAME logical_fields_example
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/logical_fields_example.py"
            "$<TARGET_FILE:angaria_primer_10_logical_fields>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/logical-fields.toml"
  )
  set_tests_properties(logical_fields_example PROPERTIES TIMEOUT 20)
  add_test(
    NAME message_record_example
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/message_record_example.py"
            "$<TARGET_FILE:angaria_primer_11_message_record>"
  )
  set_tests_properties(message_record_example PROPERTIES TIMEOUT 20)
  add_test(
    NAME capture_example
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/capture_example.py"
            "$<TARGET_FILE:angaria_primer_12_capture>" "$<TARGET_FILE:angaria_inspect>"
            "$<TARGET_FILE:angaria_capture_diagnostic_worker>"
  )
  set_tests_properties(capture_example PROPERTIES TIMEOUT 60)
  add_test(
    NAME process_exchange
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/process_exchange.py"
            "$<TARGET_FILE:angaria_primer_13_process_exchange>" "$<TARGET_FILE:angaria_inspect>"
  )
  set_tests_properties(process_exchange PROPERTIES TIMEOUT 60)
  add_test(
    NAME native_pipeline
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/native_pipeline.py"
            "$<TARGET_FILE:angaria_primer_17_native_pipeline>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/native-pipeline.toml"
  )
  set_tests_properties(native_pipeline PROPERTIES TIMEOUT 60)
  add_test(
    NAME native_fan_in
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/test/native_fan_in.py"
            "$<TARGET_FILE:angaria_primer_17_native_pipeline>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/native-fan-in.toml"
            --matrix
  )
  set_tests_properties(native_fan_in PROPERTIES TIMEOUT 90)
  add_test(
    NAME trading_all_destinations
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/run_trading.py"
            "$<TARGET_FILE:angaria_primer_22_trading>" "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/trading.toml"
            --acceptance all_destinations --quotes recover_from_log --selection strict
  )
  add_test(
    NAME trading_partial_retry
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/run_trading.py"
            "$<TARGET_FILE:angaria_primer_22_trading>" "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/trading.toml"
            --acceptance partial --quotes allow_loss --selection fair
  )
  set_tests_properties(trading_all_destinations trading_partial_retry PROPERTIES TIMEOUT 60)

  add_test(
    NAME trading_release_walkthrough
    COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/run_trading_release.py"
            "$<TARGET_FILE:angaria_primer_22_trading>" "$<TARGET_FILE:angaria_inspect>"
            "${CMAKE_CURRENT_SOURCE_DIR}/examples/primer/trading-release.toml"
  )
  set_tests_properties(trading_release_walkthrough PROPERTIES TIMEOUT 60)
  add_test(
    NAME protocol_model
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test/protocol_model.py"
  )
  set_tests_properties(protocol_model PROPERTIES TIMEOUT 10)

  # Keep before-main native initialization checks out of GTest discovery.
  add_executable(angaria_native_storage_startup test/native_storage_startup.cpp)
  target_include_directories(angaria_native_storage_startup PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_storage_startup PRIVATE angaria)
  add_test(NAME native_storage_startup COMMAND "$<TARGET_FILE:angaria_native_storage_startup>")
  set_tests_properties(native_storage_startup PROPERTIES TIMEOUT 10)

  # Retain owners populated in main until normal static destruction.
  add_executable(angaria_native_controller_shutdown test/native_controller_shutdown.cpp)
  target_include_directories(angaria_native_controller_shutdown PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(angaria_native_controller_shutdown PRIVATE angaria)
  add_test(NAME native_controller_shutdown COMMAND "$<TARGET_FILE:angaria_native_controller_shutdown>")
  set_tests_properties(native_controller_shutdown PROPERTIES TIMEOUT 10)
endif()
