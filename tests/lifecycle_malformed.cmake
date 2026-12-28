# Compare the entire eval response with the genia-2026 Python adapter's response.
# Write one request per case and report every timeout, refusal, or output difference.
function(check_result name source result)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/${name}.json")
  set(envelope "{\"case_id\":\"${name}\",\"operation\":\"eval\",\"protocol_version\":\"1\"")
  file(WRITE "${request}" "${envelope},\"input\":{\"source\":${source}}}")
  execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" OUTPUT_VARIABLE response
                  RESULT_VARIABLE status TIMEOUT 5 OUTPUT_STRIP_TRAILING_WHITESPACE)
  set(expected "${envelope},\"result\":${result},\"status\":\"ok\",\"unsupported_reason\":null}")
  if(NOT status STREQUAL "0" OR NOT response STREQUAL expected)
    message(SEND_ERROR "${name} returned ${response}, expected ${expected}")
  endif()
endfunction()

check_result(r14-malformed-element-keeps-neighbors
  [=["odd = {name: quote(b), enter: (s) -> unwrap_or(0, lifecycle_context(s, quote(element))), exit: (s, r) -> some(nil)}\nmap((r) -> [r.status, r.result], lifecycle_repeat([odd], [some(1), 2, some(3)], (t) -> lifecycle_context(t, quote(index))))\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[ok, some(some(1))], [error, none(\"lifecycle-no-result\")], [ok, some(some(3))]]\n"}]=])

check_result(r14-malformed-enter-element-unwinds
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\npeers = [peer(quote(a), some(1), some(nil)), peer(quote(b), 42, some(nil))]\nrs = collect(lifecycle_repeat(peers, [1, 2], (t) -> 1))\n[map((r) -> [r.status, r.scope, brief(r.primary_failure)], rs), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[[error, element, [some(b), enter, \"lifecycle-malformed-outcome\", {cause: not_outcome}]], [error, element, [some(b), enter, \"lifecycle-malformed-outcome\", {cause: not_outcome}]]], [[a, \"enter\"], [b, \"enter\"], [a, \"exit\", error, enter, some(b)], [a, \"enter\"], [b, \"enter\"], [a, \"exit\", error, enter, some(b)]]]\n"}]=])

check_result(r14-malformed-enter-then-exit
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\npeers = [peer(quote(a), some(1), 42), peer(quote(b), 42, some(nil))]\no = lifecycle_scope([], (s) -> lifecycle_child(s, peers, (t) -> 1))\ni = o.result |> unwrap_or(nil)\nf = i.primary_failure\n[o.status, o.phase, i.status, i.state, i.phase, i.peer, i.result, brief(f), map(brief, i.cleanup_failures), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[ok, exit, error, failed, enter, some(b), none(\"lifecycle-no-result\"), [some(b), enter, \"lifecycle-malformed-outcome\", {cause: not_outcome}], [[some(a), exit, \"lifecycle-malformed-outcome\", {cause: not_outcome}]], [[a, \"enter\"], [b, \"enter\"], [a, \"exit\", error, enter, some(b)]]]\n"}]=])

check_result(r14-malformed-enter-unwinds
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\npeers = [peer(quote(a), some(1), some(nil)), peer(quote(b), 42, some(nil))]\no = lifecycle_scope([], (s) -> lifecycle_child(s, peers, (t) -> 1))\ni = o.result |> unwrap_or(nil)\nf = i.primary_failure\n[o.status, o.phase, i.status, i.state, i.phase, i.peer, i.result, brief(f), map(brief, i.cleanup_failures), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[ok, exit, error, failed, enter, some(b), none(\"lifecycle-no-result\"), [some(b), enter, \"lifecycle-malformed-outcome\", {cause: not_outcome}], [], [[a, \"enter\"], [b, \"enter\"], [a, \"exit\", error, enter, some(b)]]]\n"}]=])

check_result(r14-malformed-err-context-unwinds
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\npeers = [peer(quote(a), some(1), some(nil)), peer(quote(b), err(\"e\", 7), some(nil))]\no = lifecycle_scope([], (s) -> lifecycle_child(s, peers, (t) -> 1))\ni = o.result |> unwrap_or(nil)\nf = i.primary_failure\n[o.status, o.phase, i.status, i.state, i.phase, i.peer, i.result, brief(f), map(brief, i.cleanup_failures), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[ok, exit, error, failed, enter, some(b), none(\"lifecycle-no-result\"), [some(b), enter, \"lifecycle-malformed-outcome\", {cause: context_not_map}], [], [[a, \"enter\"], [b, \"enter\"], [a, \"exit\", error, enter, some(b)]]]\n"}]=])

check_result(r14-malformed-exit-finishes-unwind
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\npeers = [peer(quote(a), some(1), some(nil)), peer(quote(b), some(2), 42)]\no = lifecycle_scope([], (s) -> lifecycle_child(s, peers, (t) -> 1))\ni = o.result |> unwrap_or(nil)\nf = i.primary_failure\n[o.status, o.phase, i.status, i.state, i.phase, i.peer, i.result, brief(f), map(brief, i.cleanup_failures), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[ok, exit, error, failed, exit, some(b), some(1), [some(b), exit, \"lifecycle-malformed-outcome\", {cause: not_outcome}], [], [[a, \"enter\"], [b, \"enter\"], [b, \"exit\", ok, work, none(\"lifecycle-no-peer\")], [a, \"exit\", error, exit, some(b)]]]\n"}]=])

check_result(r14-malformed-exit-keeps-work-failure
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\npeers = [peer(quote(a), some(1), err(\"e\", 7)), peer(quote(b), some(2), 42)]\no = lifecycle_scope([], (s) -> lifecycle_child(s, peers, (t) -> 1 / 0))\ni = o.result |> unwrap_or(nil)\nf = i.primary_failure\n[o.status, o.phase, i.status, i.state, i.phase, i.peer, i.result, brief(f), map(brief, i.cleanup_failures), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[ok, exit, error, failed, work, none(\"lifecycle-no-peer\"), none(\"lifecycle-no-result\"), [none(\"lifecycle-no-peer\"), work, \"exact division by zero\", {}], [[some(b), exit, \"lifecycle-malformed-outcome\", {cause: not_outcome}], [some(a), exit, \"lifecycle-malformed-outcome\", {cause: context_not_map}]], [[a, \"enter\"], [b, \"enter\"], [b, \"exit\", error, work, none(\"lifecycle-no-peer\")], [a, \"exit\", error, work, none(\"lifecycle-no-peer\")]]]\n"}]=])

check_result(r14-malformed-flow-continues
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\npeers = [peer(quote(a), some(1), some(nil)), peer(quote(b), 42, some(nil))]\nrs = collect(lifecycle_repeat(peers, lines([\"x\", \"y\"]), (t) -> 1))\n[map((r) -> [r.status, r.scope, brief(r.primary_failure)], rs), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[[error, element, [some(b), enter, \"lifecycle-malformed-outcome\", {cause: not_outcome}]], [error, element, [some(b), enter, \"lifecycle-malformed-outcome\", {cause: not_outcome}]]], [[a, \"enter\"], [b, \"enter\"], [a, \"exit\", error, enter, some(b)], [a, \"enter\"], [b, \"enter\"], [a, \"exit\", error, enter, some(b)]]]\n"}]=])

check_result(r14-malformed-nested-outer-succeeds
  [=["log = ref([])\nnote(x) = ref_update(log, (xs) -> [..xs, x])\npeer(n, entered, exited) = {\n  name: n,\n  enter: (s) -> { note([n, \"enter\"])\n    entered },\n  exit: (s, r) -> { note([n, \"exit\", r.status, r.phase, r.peer])\n    exited }\n}\nbrief(f) = [f.peer, f.phase, f.reason, f.context]\no = lifecycle_scope([peer(quote(tx), some(1), some(nil))], (s) -> lifecycle_child(s, [peer(quote(b), 42, some(nil))], (t) -> 1))\ni = o.result |> unwrap_or(nil)\n[o.status, o.phase, brief(i.primary_failure), ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[ok, exit, [some(b), enter, \"lifecycle-malformed-outcome\", {cause: not_outcome}], [[tx, \"enter\"], [b, \"enter\"], [tx, \"exit\", ok, work, none(\"lifecycle-no-peer\")]]]\n"}]=])

check_result(r14-malformed-worked-example
  [=["bad = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> 42}\nlifecycle_scope([bad], (t) -> 1 / 0)\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"{status: error, state: failed, scope: root, phase: work, peer: none(\"lifecycle-no-peer\"), result: none(\"lifecycle-no-result\"), primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: [{peer: some(b), phase: exit, reason: \"lifecycle-malformed-outcome\", context: {cause: not_outcome}}]}\n"}]=])

# Peer err contexts end to end: explicit nil is malformed; a map passes through.
check_result(malformed-enter-nil-context
  [=["o = lifecycle_scope([{name:quote(a),enter:(s)->err(\"e\",nil),exit:(s,r)->some(nil)}],(s)->1)\nf = o.primary_failure\nf.context\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"{cause: context_not_map}\n"}]=])

check_result(enter-err-map-context-kept
  [=["o = lifecycle_scope([{name:quote(a),enter:(s)->err(\"e\",{k: 1}),exit:(s,r)->some(nil)}],(s)->1)\n[o.status, o.primary_failure]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[error, {peer: some(a), phase: enter, reason: \"e\", context: {k: 1}}]\n"}]=])
