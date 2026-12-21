# Drop the last public handle in start(). Each adapter has its own hang guard.
function(check_queue name source)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/queued-${name}.json")
  file(WRITE "${request}" "{\"protocol_version\":\"1\",\"case_id\":\"${name}\",\"operation\":\"eval\",\"input\":{\"source\":\"${source}\"}}")
  foreach(attempt RANGE 1 3)
    execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" TIMEOUT 2
                    RESULT_VARIABLE status OUTPUT_VARIABLE response)
    if(NOT status STREQUAL "0" OR NOT response MATCHES [["stdout":"7\\n"]])
      message(SEND_ERROR "${name} attempt ${attempt} returned ${status} with ${response}")
    endif()
  endforeach()
endfunction()

check_queue(self [[r = ref()\nh(m) = 0 -> 0 | 1 -> ref_set(r, 7) | _ -> 0\nstart(p) = { send(p, p)\n send(p, 1)\n 0 }\nstart(spawn(h))\nref_get(r)]])
check_queue(plain [[r = ref()\nstart(p) = { send(p, 0)\n send(p, 1)\n 0 }\nh(m) = 1 -> ref_set(r, 7) | _ -> 0\nstart(spawn(h))\nref_get(r)]])
check_queue(cell [[r = ref()\nstart(c) = { cell_send(c, (n) -> n + 1)\n cell_send(c, (n) -> ref_set(r, n + 6))\n 0 }\nstart(cell(0))\nref_get(r)]])
check_queue(blocked [[r = ref()\nstart(p) = { send(p, 0)\n send(p, 1)\n 0 }\nstart(spawn((m) -> ref_get(r)))\n7]])
check_queue(blocked-cell [[r = ref()\nstart(c) = { cell_send(c, (n) -> ref_get(r))\n 0 }\nstart(cell(0))\n7]])
