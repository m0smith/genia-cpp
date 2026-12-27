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

# A refused callback must interrupt the wait, but only in its own run.
function(check_wait name source expected)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/worker-${name}.json")
  file(WRITE "${request}" "{\"protocol_version\":\"1\",\"case_id\":\"${name}\",\"operation\":\"eval\",\"input\":{\"source\":\"${source}\"}}")
  execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" TIMEOUT 2
                  RESULT_VARIABLE status OUTPUT_VARIABLE response)
  if(expected STREQUAL "blocked")
    if(NOT status MATCHES "timeout")
      message(SEND_ERROR "${name} unexpectedly returned ${status}: ${response}")
    endif()
  elseif(NOT status STREQUAL "0" OR NOT response MATCHES "${expected}")
    message(SEND_ERROR "${name} returned ${status}: ${response}")
  endif()
endfunction()

check_wait(refused-process [[r = ref()\nq = spawn((m) -> { cons(1, 2)\n ref_set(r, 5) })\nsend(q, 1)\nref_get(r)]] [["status":"unsupported"]])
check_wait(refused-cell [[r = ref()\nc = cell(0)\ncell_send(c, (n) -> { cons(1, 2)\n ref_set(r, 5) })\nref_get(r)]] [["status":"unsupported"]])
check_wait(supported-process [[r = ref()\nq = spawn((m) -> ref_set(r, 5))\nsend(q, 1)\nref_get(r)]] [["stdout":"5\\n"]])
check_wait(supported-cell [[r = ref()\nc = cell(0)\ncell_send(c, (n) -> ref_set(r, 5))\nref_get(r)]] [["stdout":"5\\n"]])
check_wait(unset [[ref_get(ref())]] blocked)

# The updater must wait for initialization unless this run refuses the setter.
check_wait(update-refused-process [[r = ref()\nq = spawn((m) -> { cons(1, 2)\n ref_set(r, 5) })\nsend(q, 1)\nref_update(r, (x) -> x + 1)]] [["status":"unsupported"]])
check_wait(update-refused-cell [[r = ref()\nc = cell(0)\ncell_send(c, (n) -> { cons(1, 2)\n ref_set(r, 5) })\nref_update(r, (x) -> x + 1)]] [["status":"unsupported"]])
check_wait(update-supported-process [[r = ref()\nq = spawn((m) -> ref_set(r, 5))\nsend(q, 1)\nref_update(r, (x) -> x + 1)]] [["stdout":"6\\n"]])
check_wait(update-supported-cell [[r = ref()\nc = cell(0)\ncell_send(c, (n) -> ref_set(r, 5))\nref_update(r, (x) -> x + 1)]] [["stdout":"6\\n"]])
check_wait(update-unset [[ref_update(ref(), (x) -> x + 1)]] blocked)

# A ref handoff orders the worker's output before the result, without sleeps.
check_wait(print-process [[r = ref()\nq = spawn((m) -> { print(m)\n ref_set(r, 1) })\nsend(q, 5)\nref_get(r)]] [["stdout":"5\\n1\\n"]])
check_wait(print-cell [[r = ref()\nc = cell(5)\ncell_send(c, (n) -> { print(n)\n ref_set(r, 1) })\nref_get(r)]] [["stdout":"5\\n1\\n"]])
check_wait(print-order [[r = ref()\nq = spawn((m) -> { print(m)\n ref_set(r, 1) })\nprint(4)\nsend(q, 5)\nx = ref_get(r)\nprint(6)\nx]] [["stdout":"4\\n5\\n6\\n1\\n"]])
check_wait(print-error [[r = ref()\nc = cell(5)\ncell_send(c, (n) -> { print(n)\n ref_set(r, 1) })\nx = ref_get(r)\nx / 0]] [["stdout":"5\\n"]])

# Force the receiver state before admission and wait for staged dispatch
# before observing the sender. A direct send observes the failed Cell diagnostic.
function(check_rejection name setup send observe)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/worker-${name}.json")
  set(source "a = cell(0)\\n${setup}\\n_r25_await_idle()\\n${send}\\n_r25_await_idle()\\n${observe}")
  file(WRITE "${request}" "{\"protocol_version\":\"1\",\"case_id\":\"${name}\",\"operation\":\"eval\",\"input\":{\"fixtures\":[\"r25_concurrency\"],\"source\":\"${source}\"}}")
  execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" TIMEOUT 2
                  RESULT_VARIABLE status OUTPUT_VARIABLE response)
  if(name STREQUAL "main-to-failed")
    set(expected [["stderr":"Error: Cell has failed: exact division by zero\\n"]])
  else()
    set(expected [["status":"unsupported"]])
  endif()
  if(NOT status STREQUAL "0" OR NOT response MATCHES "${expected}")
    message(SEND_ERROR "${name} returned ${status}: ${response}")
  endif()
endfunction()

foreach(state failed stopped)
  if(state STREQUAL "failed")
    set(setup "cell_send(a, (n) -> 1 / 0)")
  else()
    set(setup "cell_stop(a)")
  endif()
  check_rejection(cell-to-${state} "${setup}"
    [[c = cell(0)\ncell_send(c, (n) -> { cell_send(a, (k) -> k)\n 5 })]] "cell_status(c)")
  check_rejection(process-to-${state} "${setup}"
    [[p = spawn((m) -> cell_send(a, (k) -> k))\nsend(p, 1)]] "process_alive?(p)")
  check_rejection(main-to-${state} "${setup}" "cell_send(a, (k) -> k)" "7")
endforeach()
