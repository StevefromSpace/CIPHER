cmake_minimum_required(VERSION 3.16)

project(CIPHER VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---------------------------------------------------------------------------
# Generated version header (single source of truth from project VERSION)
# ---------------------------------------------------------------------------
configure_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/include/cipher/version.hpp.in
    ${CMAKE_CURRENT_BINARY_DIR}/generated/include/cipher/version.hpp
    @ONLY
)

# ---------------------------------------------------------------------------
# cipher_core  â€”  command handling
# ---------------------------------------------------------------------------
add_library(cipher_core
    src/cipher_core.cpp
)
target_include_directories(cipher_core PUBLIC
    include
    ${CMAKE_CURRENT_BINARY_DIR}/generated/include
)

if(MSVC)
    target_compile_options(cipher_core PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_config  â€”  configuration parser
# ---------------------------------------------------------------------------
add_library(cipher_config
    src/config.cpp
)
target_include_directories(cipher_config PUBLIC include)

if(MSVC)
    target_compile_options(cipher_config PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_config PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_logger  â€”  diagnostic logger
# ---------------------------------------------------------------------------
add_library(cipher_logger
    src/logger.cpp
)
target_include_directories(cipher_logger PUBLIC include)
target_link_libraries(cipher_logger PUBLIC cipher_config)

if(MSVC)
    target_compile_options(cipher_logger PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_logger PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_memory  â€”  persistent memory subsystem (v0.3 foundation)
# ---------------------------------------------------------------------------
add_library(cipher_atomic_file src/atomic_file.cpp)
target_include_directories(cipher_atomic_file PUBLIC include)
if(MSVC)
    target_compile_options(cipher_atomic_file PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_atomic_file PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(cipher_memory
    src/memory.cpp
)
target_include_directories(cipher_memory PUBLIC include)
target_link_libraries(cipher_memory PUBLIC cipher_atomic_file)

if(MSVC)
    target_compile_options(cipher_memory PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_memory PRIVATE -Wall -Wextra -Wpedantic)
endif()

add_library(cipher_notes src/notes.cpp)
target_include_directories(cipher_notes PUBLIC include)
target_link_libraries(cipher_notes PUBLIC cipher_atomic_file)
if(MSVC)
    target_compile_options(cipher_notes PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_notes PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_memory_commands â€”  REPL memory commands (remember/recall/forget)
# ---------------------------------------------------------------------------
add_library(cipher_memory_commands
    src/memory_commands.cpp
)
target_include_directories(cipher_memory_commands PUBLIC include)
target_link_libraries(cipher_memory_commands PUBLIC cipher_memory cipher_assistant)

if(MSVC)
    target_compile_options(cipher_memory_commands PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_memory_commands PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_assistant  â€”  assistant capability provider boundary (v0.4 preview)
# ---------------------------------------------------------------------------
add_library(cipher_assistant
    src/assistant_backend.cpp
    src/conversation_history.cpp
)
target_include_directories(cipher_assistant PUBLIC include)

if(MSVC)
    target_compile_options(cipher_assistant PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_assistant PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_tools  â€”  v0.5 permissioned tool registry (static, built-in only)
# ---------------------------------------------------------------------------
add_library(cipher_tools
    src/tool_registry.cpp
    src/tool_commands.cpp
    src/filesystem_tools.cpp
)
target_include_directories(cipher_tools PUBLIC include)
target_link_libraries(cipher_tools PUBLIC cipher_assistant cipher_core cipher_memory)

if(MSVC)
    target_compile_options(cipher_tools PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_tools PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_orchestration  â€”  v1.x Stage 1 pure workflow state machine (no GitHub, model or network)
# ---------------------------------------------------------------------------
add_library(cipher_orchestration
    src/orchestration/state_machine.cpp
    src/orchestration/github_facts.cpp
    src/orchestration/orchestrator.cpp
    src/orchestration/job_store_file.cpp
    src/orchestration/scheduler.cpp
    src/orchestration/worktree_allocator.cpp
    src/orchestration/github_adapter.cpp
    src/orchestration/gh_process_runner.cpp
    src/orchestration/claude_role_executor.cpp
    src/orchestration/governed_merge.cpp
    src/orchestration/event_log.cpp
    src/orchestration/claude_executor.cpp
    src/orchestration/codex_executor.cpp
    src/orchestration/process_runner.cpp
    src/orchestration/executable_resolver.cpp
    src/orchestration/git_worktree_backend.cpp
    src/orchestration/job_commands.cpp
    src/orchestration/job_lock.cpp
    src/orchestration/worktree_tools.cpp
    src/orchestration/implementation_executor.cpp
    src/orchestration/coding_preview.cpp
    src/orchestration/local_tool_agent.cpp
    src/orchestration/readonly_executor.cpp
    src/orchestration/implementation_rig.cpp
    src/orchestration/qa_profile.cpp
    src/orchestration/pipeline_roles.cpp
)
target_include_directories(cipher_orchestration PUBLIC include)
target_link_libraries(cipher_orchestration PUBLIC cipher_assistant cipher_atomic_file)
target_include_directories(cipher_orchestration SYSTEM PRIVATE third_party)

if(MSVC)
    target_compile_options(cipher_orchestration PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_orchestration PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_openclaw  -  OpenClaw CLI assistant backend (runs the CLI through the orchestration ProcessRunner)
add_library(cipher_openclaw src/openclaw_backend.cpp)
target_include_directories(cipher_openclaw PUBLIC include)
target_include_directories(cipher_openclaw SYSTEM PRIVATE third_party)
target_link_libraries(cipher_openclaw PUBLIC cipher_assistant cipher_orchestration)
if(MSVC)
    target_compile_options(cipher_openclaw PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_openclaw PRIVATE -Wall -Wextra -Wpedantic)
endif()

# cipher_backends  â€”  loopback HTTP client, frontier/router backends, `ask`, serve mode
# ---------------------------------------------------------------------------
add_library(cipher_backends
    src/loopback_http.cpp src/frontier_backend.cpp src/claude_cli_transport.cpp
    src/codex_cli_transport.cpp src/cli_transport_common.cpp src/router_backend.cpp
    src/ask_commands.cpp
    src/model_tool_loop.cpp
    src/serve_mode.cpp
    src/abilities.cpp
    src/system_status.cpp
    src/reminders.cpp
    src/calendar.cpp
    src/apps.cpp
    src/web_search.cpp
    src/tutor.cpp
)
target_include_directories(cipher_backends PUBLIC include)
# Vendored single header (nlohmann/json 3.11.3, MIT); SYSTEM keeps its warnings out of /W4.
target_include_directories(cipher_backends SYSTEM PRIVATE third_party)
find_package(Threads REQUIRED) # serve mode reads stdin on a reader thread (cancel support)
target_link_libraries(cipher_backends PUBLIC cipher_assistant cipher_tools cipher_memory_commands cipher_notes cipher_orchestration Threads::Threads)
if(WIN32)
    target_link_libraries(cipher_backends PRIVATE ws2_32 shell32 winhttp)
endif()

if(MSVC)
    target_compile_options(cipher_backends PRIVATE /W4 /permissive-)
else()
    target_compile_options(cipher_backends PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ---------------------------------------------------------------------------
# cipher_llama  â€”  optional in-process llama.cpp backend (v0.6)
#
# llama.cpp is the default local backend (ON). Pass -DCIPHER_WITH_LLAMA=OFF for a
# frontier-only build with no download. When ON, CMake fetches the
# pinned llama.cpp source release below and checks its SHA-256. For an offline build,
# pass -DFETCHCONTENT_SOURCE_DIR_LLAMA_CPP=<path to an unpacked llama.cpp v0.7.0>.
# No model is downloaded; the owner sets llama_model_path in cipher.conf.
# ---------------------------------------------------------------------------
option(CIPHER_WITH_LLAMA "Build the in-process llama.cpp backend (default local backend)" ON)

if(CIPHER_WITH_LLAMA)
    if(CMAKE_VERSION VERSION_LESS 3.24)
        message(FATAL_ERROR "CIPHER_WITH_LLAMA needs CMake 3.24 or newer (found ${CMAKE_VERSION}).")
    endif()
    include(FetchContent)
    # Static, CPU-only libllama with no tools, server, network (RPC/HTTPS) or shared common code.
    set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_COMMON OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_SERVER OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_APP OFF CACHE BOOL "" FORCE)
    set(LLAMA_BUILD_UI OFF CACHE BOOL "" FORCE)
    set(LLAMA_OPENSSL OFF CACHE BOOL "" FORCE)
    set(GGML_RPC OFF CACHE BOOL "" FORCE)
    FetchContent_Declare(llama_cpp
        URL https://github.com/ggml-org/llama.cpp/archive/refs/tags/v0.7.0.tar.gz
        URL_HASH SHA256=55d67acf3ad2ad747a9bbeb75f9f0e173dbcc0d1753a471038a90c819421c5e1
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(llama_cpp)

    add_library(cipher_llama src/llama_backend.cpp)
    target_include_directories(cipher_llama PUBLIC include)
    target_link_libraries(cipher_llama PUBLIC cipher_assistant PRIVATE llama)
    target_compile_definitions(cipher_llama PUBLIC CIPHER_WITH_LLAMA)

    if(MSVC)
        target_compile_options(cipher_llama PRIVATE /W4 /permissive-)
    else()
        target_compile_options(cipher_llama PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()

# ---------------------------------------------------------------------------
# cipher  â€”  main executable
# ---------------------------------------------------------------------------
add_executable(cipher src/main.cpp)
target_link_libraries(cipher PRIVATE cipher_core cipher_config cipher_logger cipher_memory_commands cipher_tools cipher_backends cipher_openclaw cipher_orchestration cipher_notes)
if(CIPHER_WITH_LLAMA)
    target_link_libraries(cipher PRIVATE cipher_llama)
endif()

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
include(CTest)
if(BUILD_TESTING)
    # Original command tests (all 18 must keep passing).
    add_executable(cipher_tests tests/test_cipher_core.cpp)
    target_link_libraries(cipher_tests PRIVATE cipher_core)
    add_test(NAME cipher_core_tests COMMAND cipher_tests)

    # Configuration subsystem tests.
    add_executable(cipher_config_tests tests/test_config.cpp)
    target_link_libraries(cipher_config_tests PRIVATE cipher_config)
    add_test(NAME cipher_config_tests COMMAND cipher_config_tests)

    # Logger tests.
    add_executable(cipher_logger_tests tests/test_logger.cpp)
    target_link_libraries(cipher_logger_tests PRIVATE cipher_logger)
    add_test(NAME cipher_logger_tests COMMAND cipher_logger_tests)

    # Persistent memory subsystem tests.
    add_executable(cipher_atomic_file_tests tests/test_atomic_file.cpp)
    target_link_libraries(cipher_atomic_file_tests PRIVATE cipher_atomic_file)
    add_test(NAME cipher_atomic_file_tests COMMAND cipher_atomic_file_tests)

    add_executable(cipher_memory_tests tests/test_memory.cpp)
    target_link_libraries(cipher_memory_tests PRIVATE cipher_memory)
    add_test(NAME cipher_memory_tests COMMAND cipher_memory_tests)

    add_executable(cipher_notes_tests tests/test_notes.cpp)
    target_link_libraries(cipher_notes_tests PRIVATE cipher_notes)
    add_test(NAME cipher_notes_tests COMMAND cipher_notes_tests)

    add_executable(cipher_memory_commands_tests tests/test_memory_commands.cpp)
    target_link_libraries(cipher_memory_commands_tests PRIVATE cipher_memory_commands)
    add_test(NAME cipher_memory_commands_tests COMMAND cipher_memory_commands_tests)

    # Assistant capability provider subsystem tests.
    add_executable(cipher_assistant_tests tests/test_assistant_backend.cpp)
    target_link_libraries(cipher_assistant_tests PRIVATE cipher_assistant)
    add_test(NAME cipher_assistant_tests COMMAND cipher_assistant_tests)

    add_executable(cipher_conversation_history_tests tests/test_conversation_history.cpp)
    target_link_libraries(cipher_conversation_history_tests PRIVATE cipher_assistant)
    add_test(NAME cipher_conversation_history_tests COMMAND cipher_conversation_history_tests)

    # v0.4 no-model verification: core, memory and provider layer with no provider.
    add_executable(cipher_no_model_tests tests/test_no_model_runtime.cpp)
    target_link_libraries(cipher_no_model_tests PRIVATE cipher_core cipher_memory_commands cipher_assistant)
    add_test(NAME cipher_no_model_tests COMMAND cipher_no_model_tests)

    # v0.5 Phase 1-2: tool registry, lifecycle, permission gate and audit.
    add_executable(cipher_tool_registry_tests tests/test_tool_registry.cpp)
    target_link_libraries(cipher_tool_registry_tests PRIVATE cipher_tools)
    add_test(NAME cipher_tool_registry_tests COMMAND cipher_tool_registry_tests)

    # v0.5 Phase 3: owner `tool` REPL commands.
    add_executable(cipher_tool_commands_tests tests/test_tool_commands.cpp)
    target_link_libraries(cipher_tool_commands_tests PRIVATE cipher_tools)
    add_test(NAME cipher_tool_commands_tests COMMAND cipher_tool_commands_tests)

    # v0.5 Phase 4: read-only filesystem.read under an allowlisted root.
    add_executable(cipher_filesystem_tools_tests tests/test_filesystem_tools.cpp)
    target_link_libraries(cipher_filesystem_tools_tests PRIVATE cipher_tools)
    add_test(NAME cipher_filesystem_tools_tests COMMAND cipher_filesystem_tools_tests)

    add_executable(cipher_openclaw_tests tests/test_openclaw_backend.cpp)
    target_link_libraries(cipher_openclaw_tests PRIVATE cipher_openclaw)
    add_test(NAME cipher_openclaw_tests COMMAND cipher_openclaw_tests)

    add_executable(cipher_router_tests tests/test_router_backend.cpp)
    target_link_libraries(cipher_router_tests PRIVATE cipher_backends cipher_config)
    target_include_directories(cipher_router_tests SYSTEM PRIVATE third_party)
    add_test(NAME cipher_router_tests COMMAND cipher_router_tests)

    add_executable(cipher_claude_cli_transport_tests tests/test_claude_cli_transport.cpp)
    target_link_libraries(cipher_claude_cli_transport_tests PRIVATE cipher_backends cipher_orchestration cipher_config)
    target_include_directories(cipher_claude_cli_transport_tests SYSTEM PRIVATE third_party)
    add_test(NAME cipher_claude_cli_transport_tests COMMAND cipher_claude_cli_transport_tests)

    add_executable(cipher_codex_cli_transport_tests tests/test_codex_cli_transport.cpp)
    target_link_libraries(cipher_codex_cli_transport_tests PRIVATE cipher_backends cipher_orchestration cipher_config)
    target_include_directories(cipher_codex_cli_transport_tests SYSTEM PRIVATE third_party)
    add_test(NAME cipher_codex_cli_transport_tests COMMAND cipher_codex_cli_transport_tests)

    add_executable(cipher_ask_commands_tests tests/test_ask_commands.cpp)
    target_link_libraries(cipher_ask_commands_tests PRIVATE cipher_backends)
    add_test(NAME cipher_ask_commands_tests COMMAND cipher_ask_commands_tests)

    add_executable(cipher_serve_mode_tests tests/test_serve_mode.cpp)
    target_link_libraries(cipher_serve_mode_tests PRIVATE cipher_backends)
    target_include_directories(cipher_serve_mode_tests SYSTEM PRIVATE third_party)
    add_test(NAME cipher_serve_mode_tests COMMAND cipher_serve_mode_tests)
    add_executable(cipher_abilities_tests tests/test_abilities.cpp)
    target_link_libraries(cipher_abilities_tests PRIVATE cipher_backends)
    target_include_directories(cipher_abilities_tests SYSTEM PRIVATE third_party)
    add_test(NAME cipher_abilities_tests COMMAND cipher_abilities_tests)

    add_executable(cipher_tutor_tests tests/test_tutor.cpp)
    target_link_libraries(cipher_tutor_tests PRIVATE cipher_backends)
    target_include_directories(cipher_tutor_tests SYSTEM PRIVATE third_party)
    add_test(NAME cipher_tutor_tests COMMAND cipher_tutor_tests WORKING_DIRECTORY ${CMAKE_BINARY_DIR})

    # Real binary: --serve prints only protocol lines; the REPL is unchanged without it.
    add_test(NAME cipher_serve_repl_regression
             COMMAND ${CMAKE_COMMAND} -DCIPHER_EXE=$<TARGET_FILE:cipher> -DWORK_DIR=${CMAKE_BINARY_DIR}/serve_regression
                     -P ${CMAKE_SOURCE_DIR}/tests/serve_repl_regression.cmake)

    add_executable(cipher_model_tool_loop_tests tests/test_model_tool_loop.cpp)
    target_link_libraries(cipher_model_tool_loop_tests PRIVATE cipher_backends)
    add_test(NAME cipher_model_tool_loop_tests COMMAND cipher_model_tool_loop_tests)

    add_executable(cipher_orchestration_tests tests/test_orchestration.cpp)
    target_link_libraries(cipher_orchestration_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_tests COMMAND cipher_orchestration_tests)

    add_executable(cipher_orchestration_flow_tests tests/test_orchestration_flow.cpp)
    target_link_libraries(cipher_orchestration_flow_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_flow_tests COMMAND cipher_orchestration_flow_tests)

    add_executable(cipher_orchestration_store_tests tests/test_orchestration_store.cpp)
    target_link_libraries(cipher_orchestration_store_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_store_tests COMMAND cipher_orchestration_store_tests)

    add_executable(cipher_orchestration_scheduler_tests tests/test_orchestration_scheduler.cpp)
    target_link_libraries(cipher_orchestration_scheduler_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_scheduler_tests COMMAND cipher_orchestration_scheduler_tests)

    add_executable(cipher_orchestration_github_tests tests/test_orchestration_github.cpp)
    target_link_libraries(cipher_orchestration_github_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_github_tests COMMAND cipher_orchestration_github_tests)
    add_executable(cipher_orchestration_gh_process_tests tests/test_orchestration_gh_process.cpp)
    target_link_libraries(cipher_orchestration_gh_process_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_gh_process_tests COMMAND cipher_orchestration_gh_process_tests)
    add_executable(cipher_orchestration_claude_role_tests tests/test_orchestration_claude_role.cpp)
    target_link_libraries(cipher_orchestration_claude_role_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_claude_role_tests COMMAND cipher_orchestration_claude_role_tests)
    add_executable(cipher_orchestration_recovery_tests tests/test_orchestration_recovery.cpp)
    target_link_libraries(cipher_orchestration_recovery_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_recovery_tests COMMAND cipher_orchestration_recovery_tests)
    add_executable(cipher_orchestration_concurrency_tests tests/test_orchestration_concurrency.cpp)
    target_link_libraries(cipher_orchestration_concurrency_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_concurrency_tests COMMAND cipher_orchestration_concurrency_tests)
    add_executable(cipher_orchestration_claude_tests tests/test_orchestration_claude.cpp)
    target_link_libraries(cipher_orchestration_claude_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_claude_tests COMMAND cipher_orchestration_claude_tests)
    add_executable(cipher_orchestration_process_tests tests/test_orchestration_process.cpp)
    target_link_libraries(cipher_orchestration_process_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_process_tests COMMAND cipher_orchestration_process_tests)
    add_executable(cipher_orchestration_github_json_tests tests/test_orchestration_github_json.cpp)
    target_link_libraries(cipher_orchestration_github_json_tests PRIVATE cipher_orchestration)
    target_compile_definitions(cipher_orchestration_github_json_tests PRIVATE CIPHER_FIXTURE_DIR="${CMAKE_SOURCE_DIR}/tests/fixtures")
    add_test(NAME cipher_orchestration_github_json_tests COMMAND cipher_orchestration_github_json_tests)
    add_executable(cipher_orchestration_executable_tests tests/test_orchestration_executable.cpp)
    target_link_libraries(cipher_orchestration_executable_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_executable_tests COMMAND cipher_orchestration_executable_tests)
    add_executable(cipher_orchestration_job_commands_tests tests/test_orchestration_job_commands.cpp)
    target_link_libraries(cipher_orchestration_job_commands_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_job_commands_tests COMMAND cipher_orchestration_job_commands_tests)
    add_executable(cipher_orchestration_job_lock_tests tests/test_orchestration_job_lock.cpp)
    target_link_libraries(cipher_orchestration_job_lock_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_job_lock_tests COMMAND cipher_orchestration_job_lock_tests)
    add_executable(cipher_orchestration_implementation_tests tests/test_orchestration_implementation.cpp)
    target_link_libraries(cipher_orchestration_implementation_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_implementation_tests COMMAND cipher_orchestration_implementation_tests)
    add_executable(cipher_coding_preview_tests tests/test_coding_preview.cpp)
    target_link_libraries(cipher_coding_preview_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_coding_preview_tests COMMAND cipher_coding_preview_tests)
    add_executable(cipher_orchestration_local_agent_tests tests/test_orchestration_local_agent.cpp)
    target_link_libraries(cipher_orchestration_local_agent_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_local_agent_tests COMMAND cipher_orchestration_local_agent_tests)
    add_executable(cipher_orchestration_worktree_tests tests/test_orchestration_worktree.cpp)
    target_link_libraries(cipher_orchestration_worktree_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_worktree_tests COMMAND cipher_orchestration_worktree_tests)
    # Manual only (nested CMake build): see the header of tests/qa_real_validation.cpp.
    add_executable(cipher_qa_real_validation tests/qa_real_validation.cpp)
    target_link_libraries(cipher_qa_real_validation PRIVATE cipher_orchestration)
    add_executable(cipher_gh_pr_validation tests/gh_pr_live_validation.cpp)
    target_link_libraries(cipher_gh_pr_validation PRIVATE cipher_orchestration)
    add_executable(cipher_claude_tool_agent_validation tests/claude_tool_agent_live_validation.cpp)
    target_link_libraries(cipher_claude_tool_agent_validation PRIVATE cipher_orchestration)
    add_executable(cipher_orchestration_pipeline_tests tests/test_orchestration_pipeline.cpp)
    target_link_libraries(cipher_orchestration_pipeline_tests PRIVATE cipher_orchestration)
    add_test(NAME cipher_orchestration_pipeline_tests COMMAND cipher_orchestration_pipeline_tests)

    # v0.6: in-process llama.cpp backend. Real inference runs only when CIPHER_TEST_GGUF names a model file.
    if(CIPHER_WITH_LLAMA)
        add_executable(cipher_llama_tests tests/test_llama_backend.cpp)
        target_link_libraries(cipher_llama_tests PRIVATE cipher_llama cipher_backends cipher_config)
        add_test(NAME cipher_llama_tests COMMAND cipher_llama_tests)
        # Manual only: runs the local executor against a real .gguf model.
        add_executable(cipher_local_executor_validation tests/local_executor_real_validation.cpp)
        target_link_libraries(cipher_local_executor_validation PRIVATE cipher_orchestration cipher_llama cipher_backends)
    endif()
endif()
