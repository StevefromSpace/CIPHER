# Runs the real cipher binary (no cipher.conf in WORK_DIR, so no backend).
file(REMOVE_RECURSE "${WORK_DIR}")
file(MAKE_DIRECTORY "${WORK_DIR}")

# --serve: stdout is exactly one protocol line, exit code 0.
file(WRITE "${WORK_DIR}/in_serve.txt" "{\"id\":\"1\",\"text\":\"hello\"}\n")
execute_process(COMMAND "${CIPHER_EXE}" --serve WORKING_DIRECTORY "${WORK_DIR}"
                INPUT_FILE "${WORK_DIR}/in_serve.txt" OUTPUT_VARIABLE serve_out RESULT_VARIABLE serve_rc)
if(NOT serve_rc EQUAL 0)
    message(FATAL_ERROR "--serve exit code ${serve_rc}")
endif()
string(STRIP "${serve_out}" serve_out)
if(NOT serve_out MATCHES "^{\"id\":\"1\",\"status\":\"backend_unavailable\",\"text\":\"[^\"]+\"}$")
    message(FATAL_ERROR "--serve stdout was not exactly one protocol line: [${serve_out}]")
endif()

# Without --serve: the REPL banner and prompt are unchanged.
file(WRITE "${WORK_DIR}/in_repl.txt" "exit\n")
execute_process(COMMAND "${CIPHER_EXE}" WORKING_DIRECTORY "${WORK_DIR}"
                INPUT_FILE "${WORK_DIR}/in_repl.txt" OUTPUT_VARIABLE repl_out RESULT_VARIABLE repl_rc)
if(NOT repl_rc EQUAL 0 OR NOT repl_out MATCHES "CIPHER v" OR NOT repl_out MATCHES "CIPHER> ")
    message(FATAL_ERROR "REPL regression, rc=${repl_rc}: [${repl_out}]")
endif()
