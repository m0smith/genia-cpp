# lifecycle_repeat edges, each checked against the full eval result the reference host
# (genia-2026 Python) produces for the same program (#99 slice 2).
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

# The same whole-result check for a successful program (exit 0, empty stderr).
function(check_success name source stdout)
  check_result(${name} "${source}" "{\"exit_code\":0,\"stderr\":\"\",\"stdout\":${stdout}}")
endfunction()

check_success(repeat-list
  [=["work(s) = 6 / unwrap_or(1, lifecycle_context(s, quote(element)))\nmap((r) -> [r.scope, r.status, r.result], lifecycle_repeat([], [2,0,3], work))"]=]
  [=["[[element, ok, some(3)], [element, error, none(\"lifecycle-no-result\")], [element, ok, some(2)]]\n"]=])

check_success(repeat-flow
  [=["log = ref([])\nseen(x) = { ref_update(log, (xs) -> [..xs, x]); x }\nr = lifecycle_repeat([], lines([\"x\",\"y\"]) |> map(seen), (s) -> lifecycle_context(s, quote(index)))\na = ref_get(log)\nout = r |> take(1) |> map((v) -> v.result) |> collect\n[a, out, ref_get(log)]"]=]
  [=["[[], [some(some(1))], [\"x\"]]\n"]=])

check_result(repeat-reserved-name
  [=["p = {name: quote(index), enter: (s) -> some(1), exit: (s, r) -> some(\"nil\")}\nlifecycle_repeat([p], [7], (s) -> 1)\n"]=]
  [=[{"exit_code":1,"stderr":"Error: lifecycle_repeat peer name 'index' shadows context already exposed by this scope or an ancestor scope\n","stdout":""}]=])

check_result(repeat-empty-skips-validation
  [=["p = {name: quote(element), enter: (s) -> some(1), exit: (s, r) -> some(\"nil\")}\nlifecycle_repeat([p], [], (s) -> 1)\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[]\n"}]=])

check_result(repeat-flow-misuse-on-pull
  [=["p = {name: quote(element), enter: (s) -> some(1), exit: (s, r) -> some(\"nil\")}\nr = lifecycle_repeat([p], lines([\"a\"]), (s) -> 1)\nprint(\"created\")\ncollect(r)\n"]=]
  [=[{"exit_code":1,"stderr":"Error: lifecycle_repeat peer name 'element' shadows context already exposed by this scope or an ancestor scope\n","stdout":"created\n"}]=])

check_result(repeat-index-and-element-before-enter
  [=["seen = ref([])\np = {name: quote(probe), enter: (s) -> { ref_update(seen, (xs) -> [..xs, [lifecycle_context(s, quote(index)), lifecycle_context(s, quote(element))]]); some(1) }, exit: (s, r) -> some(\"nil\")}\nr = lifecycle_repeat([p], [\"a\", \"b\"], (s) -> 0)\nref_get(seen)\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[some(1), some(\"a\")], [some(2), some(\"b\")]]\n"}]=])

check_result(repeat-non-seq-source
  [=["lifecycle_repeat([], 5, (s) -> 1)\n"]=]
  [=[{"exit_code":1,"stderr":"Error: lifecycle_repeat expected a Seq-compatible value (list or Flow); received int.\n","stdout":""}]=])

check_result(repeat-flow-index-past-one
  [=["log = ref([])\nseen(x) = { ref_update(log, (xs) -> [..xs, x]); x }\nr = lifecycle_repeat([], lines([\"a\",\"b\",\"c\"]) |> map(seen), (s) -> [lifecycle_context(s, quote(index)), lifecycle_context(s, quote(element))])\nout = r |> take(2) |> map((v) -> v.result) |> collect\n[out, ref_get(log)]\n"]=]
  [=[{"exit_code":0,"stderr":"","stdout":"[[some([some(1), some(\"a\")]), some([some(2), some(\"b\")])], [\"a\", \"b\"]]\n"}]=])

check_result(repeat-reserved-before-duplicate
  [=["p(n) = {name: n, enter: (s) -> some(1), exit: (s, r) -> some(\"nil\")}\nlifecycle_repeat([p(quote(element)), p(quote(element))], [1], (s) -> 1)\n"]=]
  [=[{"exit_code":1,"stderr":"Error: lifecycle_repeat peer name 'element' shadows context already exposed by this scope or an ancestor scope\n","stdout":""}]=])

check_result(repeat-duplicate-before-reserved
  [=["p(n) = {name: n, enter: (s) -> some(1), exit: (s, r) -> some(\"nil\")}\nlifecycle_repeat([p(quote(x)), p(quote(x)), p(quote(index))], [1], (s) -> 1)\n"]=]
  [=[{"exit_code":1,"stderr":"Error: lifecycle_repeat received duplicate peer name 'x' in one peer list\n","stdout":""}]=])

