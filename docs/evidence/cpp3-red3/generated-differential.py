"""Generated admission differential: closure forms x delegate names x arg shapes x values.

C++ runs on the full space; the Python reference runs only where a C++ build answered
ok, which is where a wrong answer can occur. A wrong answer is a C++ status of ok whose
stdout plus stderr differs from the reference's.

Usage, from a genia-2026 checkout (the reference host), with absolute paths:

    python3 generated-differential.py PREV_ADAPTER NEW_ADAPTER EVALUATOR_HPP

PREV_ADAPTER and NEW_ADAPTER are the two genia-adapter builds to compare, and
EVALUATOR_HPP is src/evaluator.hpp, which supplies the Option-aware name sets. The JSON
report goes to stdout. It has no side effects beyond running the adapters and the
reference host as subprocesses.
"""
import sys, re, json, subprocess, itertools, collections
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
sys.path.insert(0, str(Path.cwd())); sys.path.insert(0, str(Path.cwd() / "src"))
from hosts.python.adapter import run_eval_subprocess
SRC = Path(sys.argv[3]).read_text()
def names_in(fn):
    """Return the quoted names in the evaluator set returned by function `fn`."""
    m = re.search(r"inline bool %s\(const std::string& name\) \{.*?names = \{(.*?)\};" % fn, SRC, re.S)
    return re.findall(r'"([^"]+)"', m.group(1))
names = sorted(set(names_in("public_handles_none")) | set(names_in("registered_handles_none")) |
               {"represent", "representation_match", "json_encode", "json_decode", "err", "none", "length", "filter", "map_keys",
                "display", "debug_repr", "unwrap_or", "get", "some", "map", "reduce"})
names = [n for n in names if re.fullmatch(r"[a-z_][a-z0-9_?]*", n)]
args = {"x": "{n}(x)", "1x": "{n}(1, x)", "x1": "{n}(x, 1)", "sx": '{n}("a", x)'}
forms = {
 "named":   lambda c, v, p: f"f(x) = {c}\n{p('f', v)}",
 "open":    lambda c, v, p: f"open f(x) = {c}\n{p('f', v)}",
 "lambda":  lambda c, v, p: p(f"((x) -> {c})", v),
 "alias":   lambda c, v, p: f"g = (x) -> {c}\n{p('g', v)}",
 "named2":  lambda c, v, p: f"f(a, x) = {c}\n{p('f(0)', v)}",
 "lambda2": lambda c, v, p: f"g = (a, x) -> {c}\n{p('g(0)', v)}",
}
vals = {"some1": "some(1)", "somenone": 'some(none("a"))', "somectx": "some(1, {k: 1})", "none": 'none("a")', "plain": "[1, 2]"}
def pipe(stage, v):
    """Source that pipes value `v` into `stage`."""
    return f"{v} |> {stage}"
def call(stage, v):
    """Source that calls `stage` ordinarily with value `v`."""
    return f"{stage}({v})"
progs = []
for n, (ak, at), (fk, fm), (vk, v) in itertools.product(names, args.items(), forms.items(), vals.items()):
    c = at.format(n=n)
    if fk.endswith("2") and "x" not in c: continue
    progs.append((f"{n}|{ak}|{fk}|{vk}|pipe", fm(c, v, pipe)))
    if fk in ("named", "open", "alias"):
        progs.append((f"{n}|{ak}|{fk}|{vk}|call", fm(c, v, call)))
def cpp(adapter, s):
    """Evaluate source `s` on a C++ adapter; return (status, stdout plus stderr)."""
    env = {"protocol_version": "1", "case_id": "g", "operation": "eval", "input": {"source": s, "argv": None, "stdin": None}}
    try:
        p = subprocess.run([adapter], input=json.dumps(env) + "\n", capture_output=True, text=True, timeout=20)
        r = json.loads(p.stdout.strip().splitlines()[-1])
    except Exception as e:
        return ("harness-error", str(e))
    res = r.get("result") or {}
    return (r["status"], ((res.get("stdout") or "") + (res.get("stderr") or "")).strip())
def ref(s):
    """Evaluate source `s` on the Python reference host; return stdout plus stderr."""
    r = run_eval_subprocess(s, None, (), None, ()); return (r["stdout"] + r["stderr"]).strip()
builds = {"prev": sys.argv[1], "new": sys.argv[2]}
with ThreadPoolExecutor(8) as ex:
    out = {b: dict(zip((k for k, _ in progs), ex.map(lambda kv: cpp(builds[b], kv[1]), progs))) for b in builds}
need = sorted({k for b in builds for k, (st, _) in out[b].items() if st == "ok"})
src = dict(progs)
with ThreadPoolExecutor(8) as ex:
    refs = dict(zip(need, ex.map(lambda k: ref(src[k]), need)))
report = {"programs": len(progs), "ref_runs": len(need)}
for b in builds:
    c = collections.Counter(st for st, _ in out[b].values())
    wrong = sorted(k for k, (st, o) in out[b].items() if st == "ok" and o != refs[k])
    harness = [k for k, (st, _) in out[b].items() if st in ("harness-error", "crash", "protocol_error")]
    report[b] = {"status": dict(c), "wrong_answers": len(wrong), "harness_or_crash": len(harness), "wrong_examples": wrong}
fixed = sorted(k for k in need if out["prev"][k][0] == "ok" and out["prev"][k][1] != refs[k] and not (out["new"][k][0] == "ok" and out["new"][k][1] != refs[k]))
regress = sorted(k for k in need if not (out["prev"][k][0] == "ok" and out["prev"][k][1] != refs[k]) and out["new"][k][0] == "ok" and out["new"][k][1] != refs[k])
changed_ok = sorted(k for k in need if out["prev"][k] != out["new"][k] and out["prev"][k][0] == "ok" and out["new"][k][0] == "ok")
report.update(fixed_by_change=len(fixed), fixed_examples=fixed[:10], newly_wrong=len(regress), ok_to_ok_changed=len(changed_ok),
              status_changes=sorted(collections.Counter((out["prev"][k][0], out["new"][k][0]) for k in out["prev"] if out["prev"][k][0] != out["new"][k][0]).items()))
report["residual_detail"] = {k: {"prog": src[k], "ref": refs[k], "cpp": out["new"][k][1]} for k in report["new"]["wrong_examples"]}
print(json.dumps(report, indent=1))
