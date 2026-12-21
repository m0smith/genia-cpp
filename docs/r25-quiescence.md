# R25 private quiescence accounting

The C++ R25 evidence fixture waits for accepted Cell updates and Process messages,
including causally committed nested sends. This is host-private test provisioning,
not a public Genia wait operation. `cell_get` still reads the latest committed
state without draining work. The semantic authority is genia-2026 STATE and its
R25 stateful-runtime/concurrency contract and concurrency-evidence design.

`R25Quiescence` counts accepted items across both entity types. Admission is
recorded under the entity mutex before its worker can observe the queue item.
A successful parent remains outstanding while its staged actions run, outside
that mutex. Child admission therefore precedes parent retirement. A zero count
is a causal fixed point even for alternating entity types and targets created
inside callbacks; it does not depend on a registry snapshot or fixed sweeps.
Unrelated producers admitting work after zero is observed are outside the wait's
guarantee. The condition wait has no polling or semantic time limit.

Each entity also retains its local accepted/completed counters. Local completion
now includes committed staged dispatch, but does not itself wait for descendant
execution. The combined fixture and either `await_all_idle` helper use the shared
condition instead. A callback failure discards queued work and staged sends.
Restart retires queued old-generation items. An older callback remains
outstanding until its stale result is discarded. Stop rejects new admissions
and drains accepted work.

## Publication and failure

A Genia Cell marks a staged commit in progress before admitting any child
send. It dispatches outside the Cell mutex, then publishes the replacement
under that mutex. Cell reads, status, error, stop and restart wait for this
commit to finish. Send admission stays open during dispatch so self-sends
and reciprocal sends can proceed. After checking publication and failure,
`cell_get` releases the mutex before reading a possibly unset Ref. Direct
reads of a shared backing Ref can race publication.

Both workers catch exceptions during staged dispatch and skip the remaining
actions. Earlier admissions stand. A Cell withholds its replacement and
wakes readers. A recognized raise during dispatch marks the run unsupported,
whereas a recognized raise in the callback fails the entity. Unsupported
callbacks also mark the run unsupported. Workers store unknown faults for
the submitting thread to rethrow when it checks the run.

Commands and scripted REPL sessions check shared refusal and fault state
without waiting for idle. A worker that finishes after the final check can
outlive the result. Only the evidence fixture waits for causal quiescence.
Calling an entity's `await_idle` or either `await_all_idle` helper from its
own callback or staged action would wait for that same work to retire.

## Worker lifetime

A Cell or Process worker retains its storage independently of public handles.
Releasing the last public handle asks the worker to exit once its queue
is empty. It continues processing accepted items in FIFO order, including
when the active message held the last handle. Last release does not retire
items from the shared counter. Normal completion, callback failure and Cell
restart retain the accounting rules above.

Workers created during a Genia run detach on last release. A command can
therefore return even if a handler waits forever on an unset Ref. The worker
retains its storage until it finishes, and each item keeps its submitting
run's refusal state. Returning from a command does not guarantee that
unobserved background work finishes before the host process exits.

Standalone native workers created outside a run still join on off-worker
release so callers can safely borrow callback state. Self-release always
detaches to avoid joining the current thread.
The shared counter owns no handles. Avoid ownership cycles through callbacks
and queued values.

Cells and Processes release discarded work outside their entity locks.
A Cell also releases displaced state after unlocking. Dropping a final handle
can join another worker that needs to inspect the entity being updated.

Lock order is entity mutex then accounting mutex. The accounting mutex is never
held while acquiring an entity mutex or running a callback/action. Self-send is
therefore admitted outside the sender's mutex. The private fixture remains
unavailable in ordinary evaluation. No capability, protocol, Core IR or semantic
contract revision changes accompany this accounting repair.

CPP-5 also synchronizes environment lookup, assignment and lazy prelude load
between the entry thread and callbacks. Unit installation holds the session
state lock, and declaration extension acquires the function group's lock after
the session lock. Both are released before evaluating user code or destroying
a replaced binding. See [the CPP-5 prerequisites](r31-cpp5-sheet-prerequisites.md).

Regression coverage is in `tests/check_quiescence.cpp`: paused Cell and Process
dispatch, the exact local/shared completion predicates, alternating newly created
targets, stale restart and stopped draining, failure rollback, self-send, and
draining queued work after last release. `tests/queued_exit.cmake` checks
the adapter with ordinary messages, a self-message, Cell updates and
blocked handlers. The original shared
`r25-cell-nested-send-transaction` expectation remains `[1, 15, true]`.
