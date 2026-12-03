# CPP-5 concurrent prelude RED

At the prior candidate `f9bdf36cde7d6400e3b15a8891098e33a8784fcc`,
`cpp5_concurrency_check.py` ran the linked independent review's Cell program
in 400 isolated processes with eight in flight. It observed 381 successes,
18 `list/0` duplicate errors and one process segmentation fault after a
successful protocol response. CPP-4 `bb7fced7ba60e7d25470bad4c6909ca58cf7f379`
succeeded 400 times. The function-local Cell control returned 0 in all 300
f9bdf36 runs. The same control aborted 25 times at CPP-4.

With GCC 14.2.0, the separate TSan builds used
`-DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_FLAGS_DEBUG="-fsanitize=thread -O1 -g1"`.
The harness ran each scenario 20 times with `--jobs 1 --tsan`. The f9bdf36
List replay reported 219 races outside the known shutdown condvar pattern
and four shutdown reports. Fourteen results were correct and six returned
a spurious duplicate (five `list/0`, one `first/1`). CPP-4 had 20 correct
results and four shutdown warnings, with no other report. The f9bdf36
Math and lexical assignment probe reported 1,337 other sanitizer reports
and 18 shutdown reports, with 15 correct responses, four spurious duplicates
and one missing protocol response. The compressed transcript samples keep
the full process output for one run in each category.

The new CTest failed on `list/0` before synchronization while testing the
B-1-corrected parent of this commit. See [exact output](ctest.txt). Its barrier
starts ordinary evaluator calls on the entry thread and a real Cell worker.
Subsequent checks cover recovery from a failed load, lexical assignment,
group extension observed through an alias and the last Cell binding's release.

```sh
cmake -S . -B build-tsan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_CXX_FLAGS_DEBUG="-fsanitize=thread -O1 -g1"
cmake --build build-tsan --target genia-adapter
python tests/tools/cpp5_concurrency_check.py build-tsan/genia-adapter load 20 \
  --jobs 1 --tsan --output tsan-load.jsonl
python tests/tools/cpp5_concurrency_check.py build-tsan/genia-adapter assignment 20 \
  --jobs 1 --tsan --output tsan-assignment.jsonl
python tests/tools/cpp5_concurrency_check.py build/genia-adapter load 400 --output load.jsonl
python tests/tools/cpp5_concurrency_check.py build/genia-adapter lifetime 300 --output lifetime.jsonl
```

## Synchronization design

The entry thread and worker can share a lexical frame, including its root.
A session-owned recursive mutex guards bindings in the entire chain and the
root's unit records. Lookup returns a Value copy while locked. Assignment searches
and updates the nearest binding as one operation. Definition and assignment move
the displaced value out of the critical section before releasing it. A copy held
by the declaration path also outlives its synchronization guard. A Cell or
Process destructor can therefore join a worker that still needs its environment.

A unit attempt holds the same lock from its applicability checks through ordered
declaration installation and success marking. Its partial declarations survive
failure and the next attempt may retry after the first lock exits. Sibling
threads cannot mistake a still-running load for a failed load. The evaluator
will admit only plain declarations and existing-binding self-assignment in the
unit installation path. Installing a closure does not run its body, and a
self-assignment preserves the existing value without evaluating another name.
This limits re-entry to host bookkeeping and prevents nested autoload or
arbitrary callbacks during the transaction.

Published function groups keep their existing identity. A per-group mutex
protects overloads, later same-arity clauses, open-arm updates and declaration
metadata. Readers take owning snapshots of mutable dispatch data and release
the mutex before lookup, matching, guard or body evaluation. The lock order
is session state, group, then an individual overload record if required.
No entity or Ref method is called under those locks. No new owner links a group
or a synchronization object back to a session. The existing weak projection
and unit identity links stay weak.

These changes synchronize C++ memory and preserve the sequential reference
observations. Concurrent program ordering, the Cell release-window exception
and the existing shutdown condition-variable reports remain outside this fix.

## Prelude table teardown

At `7e187938b1521b401f4dcabee81bae9f8cfc7f65`, both instrumented probes
produced 20/20 correct protocol replies. The entry thread could still destroy
the generated prelude lookup tables while the callback thread was reading them.
The load and assignment probes recorded 60 and 64 such reports, respectively,
in addition to the original shutdown condvar reports. See the
[load sample](teardown-load-sample.json.gz) and
[assignment sample](teardown-assignment-sample.json.gz). No report in either
run involved a session binding or declaration map.

The four compile-time lifetime assertions also fail with those tables.
[Compiler output](teardown-compile.txt) records all four failures. The generated
tables can hold the same sorted names as constant string-view arrays, which
require no teardown and keep the existing source projection and pin.
