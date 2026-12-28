# lifecycle_require edges, each checked against the full eval result the reference host
# (genia-2026 Python) produces for the same program (#99 slice 4).
function(check_result name source result)
  set(request "${CMAKE_CURRENT_BINARY_DIR}/${name}.json")
  file(WRITE "${request}" "{\"protocol_version\":\"1\",\"case_id\":\"${name}\",\"operation\":\"eval\",\"input\":{\"source\":${source}}}")
  execute_process(COMMAND "${adapter}" INPUT_FILE "${request}" OUTPUT_VARIABLE response
                  RESULT_VARIABLE status TIMEOUT 5)
  string(FIND "${response}" "\"result\":${result},\"status\":\"ok\"" found)
  if(NOT status STREQUAL "0" OR found EQUAL -1)
    message(SEND_ERROR "${name} returned ${response}")
  endif()
endfunction()


check_result(r14-require-list
  [=["bad(t) = 1 / 0\nlate = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> err(\"late\", {n: 1})}\nlog = ref([])\ntx = {name: quote(tx), enter: (s) -> some(1), exit: (s, r) -> { ref_update(log, (x) -> [..x, r.status])\n  some(nil) }}\nrs = lifecycle_repeat([], [1, 0, 2, 0], (t) -> 6 / unwrap_or(1, lifecycle_context(t, quote(element))))\no = lifecycle_scope([tx], (s) -> lifecycle_require([..rs, 42]))\n[ref_get(log), o.primary_failure]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[error], {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{index: 2, scope: element, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}, {index: 4, scope: element, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}, {index: 5, cause: not_result}]}}]\n"}]=])

check_result(r14-require-nested-failure
  [=["bad(t) = 1 / 0\nlate = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> err(\"late\", {n: 1})}\nlog = ref([])\ntx = {name: quote(tx), enter: (s) -> some(1), exit: (s, r) -> { ref_update(log, (x) -> [..x, r.status])\n  some(nil) }}\no = lifecycle_scope([tx], (s) -> lifecycle_require(lifecycle_child(s, [late], bad)))\n[o.status, ref_get(log), o.primary_failure]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[error, [error], {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{scope: child, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: [{peer: some(b), phase: exit, reason: \"late\", context: {n: 1}}]}]}}]\n"}]=])

check_result(r14-require-none-is-misuse
  [=["bad(t) = 1 / 0\nlate = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> err(\"late\", {n: 1})}\nlog = ref([])\ntx = {name: quote(tx), enter: (s) -> some(1), exit: (s, r) -> { ref_update(log, (x) -> [..x, r.status])\n  some(nil) }}\ndirect = lifecycle_scope([tx], (s) -> lifecycle_require(lifecycle_child(s, none(\"no-config\"), bad)))\npiped = lifecycle_scope([tx], (s) -> lifecycle_child(s, none(\"no-config\"), bad) |> lifecycle_require)\n[direct.primary_failure, piped.status, piped.result, ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[{peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle_require expected a lifecycle result or a list of them\", context: {}}, ok, some(none(\"no-config\")), [error, ok]]\n"}]=])

check_result(r14-require-pipeline-and-levels
  [=["bad(t) = 1 / 0\nlate = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> err(\"late\", {n: 1})}\nlog = ref([])\ntx = {name: quote(tx), enter: (s) -> some(1), exit: (s, r) -> { ref_update(log, (x) -> [..x, r.status])\n  some(nil) }}\nid(x) = x\no = lifecycle_scope([tx], (s) -> lifecycle_child(s, [], (t) -> lifecycle_child(t, [], bad) |> lifecycle_require) |> lifecycle_require |> id)\n[ref_get(log), o.primary_failure]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[error], {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{scope: child, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{scope: child, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}]}}, cleanup_failures: []}]}}]\n"}]=])

check_result(r14-require-reason-text
  [=["bad(t) = 1 / 0\nlate = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> err(\"late\", {n: 1})}\nlog = ref([])\ntx = {name: quote(tx), enter: (s) -> some(1), exit: (s, r) -> { ref_update(log, (x) -> [..x, r.status])\n  some(nil) }}\npeer(v) = {name: quote(p), enter: (s) -> v(), exit: (s, r) -> some(nil)}\ntext(v) = { o = lifecycle_scope([], (s) -> lifecycle_require(lifecycle_child(s, [peer(v)], (t) -> 1)))\n  f = o.primary_failure\n  f.reason }\n[() -> err(\"\"), () -> err(42), () -> err(quote(sym)), () -> err(\"boom\", {nested: []}), () -> err(\"boom\", {nested: [{index: 1, cause: quote(not_result)}]})] |> map(text)\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[\"lifecycle-nested-failure\", \"lifecycle-nested-failure: 42\", \"lifecycle-nested-failure: sym\", \"lifecycle-nested-failure: boom\", \"boom\"]\n"}]=])

check_result(r14-require-success-value
  [=["bad(t) = 1 / 0\nlate = {name: quote(b), enter: (s) -> some(1), exit: (s, r) -> err(\"late\", {n: 1})}\nlog = ref([])\ntx = {name: quote(tx), enter: (s) -> some(1), exit: (s, r) -> { ref_update(log, (x) -> [..x, r.status])\n  some(nil) }}\nrun(v) = lifecycle_scope([tx], (s) -> lifecycle_require(lifecycle_child(s, [], (t) -> v())))\na = run(() -> 5)\nb = run(() -> none(\"q\"))\n[a.status, a.result, b.status, b.result, ref_get(log), lifecycle_require([])]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[ok, some(5), ok, some(none(\"q\")), [ok, ok], []]\n"}]=])

check_result(r14-require-unusual-map
  [=["odd = map_put({}, [1], 2)\nfailed = lifecycle_scope([], (s) -> 1 / 0)\np = {name: quote(p), enter: (s) -> err(\"boom\", {nested: [odd]}), exit: (s, r) -> some(nil)}\na = lifecycle_scope([], (s) -> lifecycle_require(odd))\nb = lifecycle_scope([], (s) -> lifecycle_require([odd, failed]))\nc = lifecycle_scope([], (s) -> lifecycle_require(lifecycle_child(s, [p], (t) -> 1)))\ncf = c.primary_failure\n[a.primary_failure, b.primary_failure, cf.reason]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[{peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle_require expected a lifecycle result or a list of them\", context: {}}, {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{index: 1, cause: not_result}, {index: 2, scope: root, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}]}}, \"lifecycle-nested-failure: boom\"]\n"}]=])

check_result(require-overload
  [=["lifecycle_require(a,b)=a+b\n[lifecycle_require([]), lifecycle_require(1,2)]"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[], 3]\n"}]=])

check_result(require-collision
  [=["lifecycle_require(a)=a\nlifecycle_require(1)"]=]
  [=[{"exit_code":1,"stderr":"Error: lifecycle_require expected a lifecycle result or a list of them\n","stdout":""}]=])

check_result(require-success-list
  [=["lifecycle_require([lifecycle_scope([], (s) -> 2), lifecycle_scope([], (s) -> none(\"missing\"))])"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[2, none(\"missing\")]\n"}]=])

check_result(require-exit-after-work-failure
  [=["b = lifecycle_scope([], (s) -> 1/0)\np = {name: quote(x), enter: (s) -> some(1), exit: (s,r) -> lifecycle_require(b)}\nlifecycle_scope([p], (s) -> 1/0)"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"{status: error, state: failed, scope: root, phase: work, peer: none(\"lifecycle-no-peer\"), result: none(\"lifecycle-no-result\"), primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: [{peer: some(x), phase: exit, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{scope: root, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}]}}]}\n"}]=])

check_result(require-duplicate-clause
  [=["lifecycle_require(x)=1\nlifecycle_require(y)=2"]=]
  [=[{"exit_code":1,"stderr":"Error: Duplicate function definition: lifecycle_require/1\n","stdout":""}]=])

# A nested failure keeps its context through a user function, a pipeline stage and a map callback.
check_result(require-through-user-function
  [=["b = lifecycle_scope([], (s) -> 1/0)\nf(x) = lifecycle_require(x)\no = lifecycle_scope([], (s) -> f(b))\n[o.status, o.primary_failure]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[error, {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{scope: root, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}]}}]\n"}]=])

check_result(require-through-pipeline-map
  [=["b = lifecycle_scope([], (s) -> 1/0)\no = lifecycle_scope([], (s) -> [b] |> map(lifecycle_require))\n[o.status, o.primary_failure]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[error, {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{scope: root, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}]}}]\n"}]=])

check_result(require-through-map-callback
  [=["b = lifecycle_scope([], (s) -> 1/0)\no = lifecycle_scope([], (s) -> map((x) -> lifecycle_require(x), [b]))\n[o.status, o.primary_failure]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[error, {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"lifecycle-nested-failure: exact division by zero\", context: {nested: [{scope: root, primary_failure: {peer: none(\"lifecycle-no-peer\"), phase: work, reason: \"exact division by zero\", context: {}}, cleanup_failures: []}]}}]\n"}]=])
