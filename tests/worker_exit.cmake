# Run each nonterminating worker in its own adapter so fixture barriers in
# other tests cannot accidentally join it.
function(check_exit name source)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/worker-${name}.json")
  file(WRITE "${request}" "{\"protocol_version\":\"1\",\"case_id\":\"${name}\",\"operation\":\"eval\",\"input\":{\"source\":\"${source}\"}}")
  execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" TIMEOUT 5
                  RESULT_VARIABLE status OUTPUT_VARIABLE response)
  if(NOT status STREQUAL "0" OR NOT response MATCHES [["stdout":"7\\n"]])
    message(FATAL_ERROR "${name} returned ${status} with ${response}")
  endif()
endfunction()

check_exit(blocked-process [[r = ref()\nq = spawn((m) -> ref_get(r))\nsend(q, 1)\n7]])
check_exit(blocked-cell [[r = ref()\nc = cell(0)\ncell_send(c, (n) -> ref_get(r))\n7]])
check_exit(self-send [[r = ref()\nq = spawn((m) -> send(ref_get(r), m))\nref_set(r, q)\nsend(q, 1)\n7]])
