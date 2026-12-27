# Exercise each operation in an independent adapter with the idle fixture enabled.
function(check_failure source operation stdout stderr code)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/failure-text.json")
  file(WRITE "${request}" "{\"protocol_version\":\"1\",\"case_id\":\"failure-text\",\"operation\":\"eval\",\"input\":{\"fixtures\":[\"r25_concurrency\"],\"source\":\"${source}\\n_r25_await_idle()\\n${operation}\"}}")
  execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" TIMEOUT 5
                  RESULT_VARIABLE status OUTPUT_VARIABLE response)
  set(expected "{\"exit_code\":${code},\"stderr\":\"${stderr}\",\"stdout\":\"${stdout}\"}")
  string(FIND "${response}" "${expected}" found)
  if(NOT status STREQUAL "0" OR found EQUAL -1)
    message(SEND_ERROR "${operation} expected ${expected}, received ${response}")
  endif()
endfunction()

set(cell [[c = cell(0)\ncell_send(c, (_) -> 1 / 0)]])
set(process [[p = spawn((_) -> 1 / 0)\nsend(p, 1)]])
foreach(operation "cell_get(c)" "cell_state(c)" "cell_send(c, (x) -> x)")
  check_failure("${cell}" "${operation}" "" [[Error: Cell has failed: exact division by zero\n]] 1)
endforeach()
check_failure("${process}" "send(p, 2)" "" [[Error: Process has failed: exact division by zero\n]] 1)
check_failure("${cell}" "cell_error(c)" [[some(\"exact division by zero\")\n]] "" 0)
check_failure("${process}" "process_error(p)" [[some(\"exact division by zero\")\n]] "" 0)

# A second diagnostic guards against replacing one fixed worker message with another.
check_failure([[c = cell(0)\ncell_send(c, (_) -> absent_name)]] "cell_error(c)"
              [[some(\"Undefined name: absent_name\")\n]] "" 0)
