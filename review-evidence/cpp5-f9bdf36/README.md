# CPP-5 independent acceptance review evidence: candidate f9bdf36

This directory holds the raw evidence behind the CPP-5 acceptance review of
genia-cpp PR #68 at `f9bdf36cde7d6400e3b15a8891098e33a8784fcc`. The review
prompt is m0smith/genia-2026#1330 comment 7387500603. The verdict is posted as
a top-level comment on m0smith/genia-2026#1330.

This is review output only. It sits on a reviewer branch whose base is
`bb7fced` and does not touch the candidate branch, pins, capabilities or gap
records.

## Revisions

| Role | SHA |
| --- | --- |
| Candidate | f9bdf36cde7d6400e3b15a8891098e33a8784fcc |
| Failed candidate | 8b763b4458628987d7e7ae063a7495539d5da5bc |
| Earlier candidate | 41c73dbd6016fc99eafb09a100571d92ba51a4a0 |
| CPP-4 base | bb7fced7ba60e7d25470bad4c6909ca58cf7f379 |
| Python provider | 86e8ae3095cdb653d790bfca035e83ee192f2dba |
| Contract pin | 8ad371551b0de2ada39bf39266066e918b966200 |

Each C++ revision was built in its own detached worktree:
`cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON && cmake --build build`.
Python ran from detached worktrees with `PYTHONPATH=src:.`. Paths written as
`$SCRATCH` are the reviewer's scratch directory.

## Layout

- `scripts/`: the reviewer's own tools.
  - `probe.py` runs cases (eval, scripted-REPL `cli`, `parse`, `lower`) on the provider, the pin and the four C++ builds.
  - `delta.py` computes the per-case sweep deltas.
  - `rederive.py` re-derives the focused expectations from live Python.
  - `rerecord.py` independently re-records the load and initialization fixtures.
  - `race.py` replays Finding 2.
- `probes/`: case files and results. Each `*.json` is the input, `*-out.json` holds every host's result, and `*.txt` is the readable comparison.
  - `ugsys` and `ugfail` cover Finding 1.
  - `prior` and `review3` replay the earlier FAIL findings.
  - `indep` and `scope` are the independent probes.
- `sweeps/`: fresh runs of the committed sweep tools on the load set (521) and the name set (4569).
  - The TSV columns are `cpp4`=bb7fced, `reviewed`=41c73db, `candidate`=8b763b4 and `ordered`=f9bdf36. These labels come from the committed tool.
  - `*-delta.json` holds the per-case `lost`, `gained`, `to_unsupported`, `from_unsupported`, `new_wrong` and `wrong_changed` sets for the final column against each earlier column.
- `gated/`: the capability-gated `spec_runner` summaries for {pin 8ad3715, provider 86e8ae3} x {four C++ revisions}, with the non-pass lines and the gain sets against CPP-4.
- `focused/`, `direct/`, `ctest/`: focused suites, direct runs, and five parallel CTest runs at the candidate.
- `rerecord/`: the independent re-record of the 52 load and 76 initialization fixtures.
- `tidy/`: clang-tidy 18.1.3 and 21.1.6 logs (gzip) for 8b763b4 and f9bdf36, normalized as `file:line:col check`.
- `hosted/`: the hosted clang-tidy artifact from the PR CI run at the candidate.
- `cell/`: exit-code tallies for the function-local Cell reproducer (300 runs per revision) and the old `cell.hpp` negative control.
- `tsan/`: the ThreadSanitizer summary plus one full report from each of the candidate and CPP-4 (Finding 2).
- `finding2/`: tallies of the Cell-concurrent autoload program (Finding 2) on each host.
- `docs/`: the documentation ratchet inventory (gzip).
- `generator/`: the prelude header regenerated from the pin and the provider. It is byte-identical to `src/cpp5_prelude.hpp` after clang-format.
