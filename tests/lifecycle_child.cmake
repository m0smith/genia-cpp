# Exercise one public eval request in a fresh adapter and check the whole command result.
function(check_child name source stdout)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/${name}.json")
  file(WRITE "${request}" "{\"protocol_version\":\"1\",\"case_id\":\"${name}\",\"operation\":\"eval\",\"input\":{\"source\":${source}}}")
  execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" OUTPUT_VARIABLE response
                  RESULT_VARIABLE status TIMEOUT 5)
  string(FIND "${response}" "{\"exit_code\":0,\"stderr\":\"\",\"stdout\":${stdout}}" found)
  if(NOT status STREQUAL "0" OR found EQUAL -1)
    message(SEND_ERROR "${name} returned ${response}")
  endif()
endfunction()

check_child(r14-child-failure-is-parent-data
  [=["bad = {name: quote(b), enter: (s) -> err(\"boom\", {}), exit: (s, r) -> some(\"nil\")}\no = lifecycle_scope([], (s) -> lifecycle_child(s, [bad], (t) -> 1))\n[o.status, o.result]\n"]=]
  [=["[ok, some({status: error, state: failed, scope: child, phase: enter, peer: some(b), result: none(\"lifecycle-no-result\"), primary_failure: {peer: some(b), phase: enter, reason: \"boom\", context: {}}, cleanup_failures: []})]\n"]=])

check_child(r14-child-inherits-context
  [=["p(n, v) = {name: n, enter: (s) -> some(v), exit: (s, r) -> some(\"nil\")}\no = lifecycle_scope([p(quote(db), 5)], (s) -> lifecycle_child(s, [p(quote(tx), 6)], (t) -> [lifecycle_context(t, quote(db)), lifecycle_context(t, quote(tx)), lifecycle_context(t, quote(other))]))\no.result\n"]=]
  [=["some({status: ok, state: completed, scope: child, phase: exit, peer: none(\"lifecycle-no-peer\"), result: some([some(5), some(6), none(\"lifecycle-context-absent\")]), primary_failure: none(\"lifecycle-no-failure\"), cleanup_failures: []})\n"]=])
