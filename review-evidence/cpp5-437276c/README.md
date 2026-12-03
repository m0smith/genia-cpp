# CPP-5 independent acceptance review evidence: candidate 437276c

Raw evidence for the independent acceptance review of genia-cpp PR #68 at
`437276c26410c14384d012b0ee5757d799c22fc4`. The review prompt is
m0smith/genia-2026#1330 comment 7390079910, which applies the full CPP-5
prompt in comment 7387500603. The verdict is a top-level comment on
m0smith/genia-2026#1330.

This is review output only. It sits on a reviewer branch whose base is
`bb7fced` (CPP-4) and touches only `review-evidence/`. The candidate branch,
pins, capabilities and gap records were not modified.

## Revisions

| Role | SHA |
| --- | --- |
| Candidate | 437276c26410c14384d012b0ee5757d799c22fc4 |
| Teardown RED checkpoint | 7e187938b1521b401f4dcabee81bae9f8cfc7f65 |
| Previous candidate | f9bdf36cde7d6400e3b15a8891098e33a8784fcc |
| Earlier candidates (historical columns only) | 8b763b4, 41c73db |
| CPP-4 base | bb7fced7ba60e7d25470bad4c6909ca58cf7f379 |
| Python provider | 86e8ae3095cdb653d790bfca035e83ee192f2dba |
| Contract pin | 8ad371551b0de2ada39bf39266066e918b966200 |
| Documentation checker | 469748098f1513aa38753ba3f0a24db29f4b1cb4 |

The candidate, 7e18793, f9bdf36 and bb7fced were each built in their own detached
worktree with GCC 13.3.0 (Ubuntu 24.04):
`cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON && cmake --build build`.
TSan builds used `-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG="-fsanitize=thread -O1 -g1"`.
Python ran from detached worktrees with `PYTHONPATH=src:.`.

The 41c73db and 8b763b4 sweep and gated columns come from the previous review bundle
(`aff32c3`, `review-evidence/cpp5-f9bdf36`). They were reused only after the
fresh provider, pin, CPP-4 and f9bdf36 columns were shown to be byte-identical
to that bundle on every case. See `sweeps/*-delta.txt`.

## Layout

- `scripts/`: the reviewer's own tools. Paths are this reviewer's scratch layout under `/home/user/rev`.
  - `probe.py` runs cases (eval, scripted REPL, parse, lower) on any chosen hosts.
  - `conc.py` runs concurrency scenarios and records full process output.
  - `rerecord.py` re-runs committed fixture columns against the live references.
  - `delta.py` computes the per-case sweep deltas.
- `probes/`: case files and per-host results.
  - `b1*` covers B-1: all 20 committed arity fixtures plus 27 independent probes.
  - `absn*` covers the REPL `none` display baseline.
  - `prior-all*` replays all 240 probes of the previous review (prior, review3, scope, indep, ugsys, ugfail).
  - `indep2*` holds the reviewer's new sequential probes.
- `stress/`: ordinary-build stress results, one JSON line per run.
  - `<sha>-{load,assignment}-400` and `<sha>-lifetime-300` used the committed harness.
  - `rev-<sha>-<scenario>` are the reviewer scenarios, 400 runs each.
  - `negctl-session-release.txt` is the old-`cell.hpp` negative control abort.
- `tsan/`: full TSan process output, 20 runs per scenario per revision. `native-check.txt` is the instrumented barrier test.
- `sweeps/`: fresh load (521) and name (4569) sweeps with columns provider, pin, cpp4=bb7fced, ordered=f9bdf36 and final=437276c, plus per-case delta JSON.
- `gated/`: spec_runner evidence and verbose logs for the pin and the provider at the candidate.
- `rerecord/`: the live re-record of the arity (20), load (52) and initialization (76) fixtures.
- `suites/`, `direct/`, `ctest/`: focused suites, direct runs and five parallel CTest runs at the candidate.
- `tidy/`: local clang-tidy 18.1.3 and hosted LLVM 21.1.8 logs, normalized to `file check` pairs.
- `hosted/`: hosted job logs and the PR clang-tidy artifact.
- `docs/`: the local documentation inventory. It is identical to both hosted artifacts.
