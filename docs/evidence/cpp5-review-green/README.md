# B1–B3 local correction evidence — blocked

This directory records the corrected results for the known review findings and
the newly exposed lexical assignment mismatch. The correction remains local.

- Reviewed candidate: `2e146ae71dd386bc33ff863d6f2c79c3ba4d665a`
- B1 RED: `6bdb5a9`
- B2 RED: `13cc816`
- B3 RED: `e1c8dbc`
- Local runtime correction: `7add072ee3a9a69afe13a5ab292862f0814fc0a7`

The 16 B1–B3 fixtures pass against their reference-backed expectations, including
two expected unsupported results for general closed declarations. The existing
30 focused and 10 prelude cases pass. Direct Sheet is 46/46 and direct relational
is 40 unsupported. The pinned gated corpus is 404 pass and 793 unsupported.
The provider corpus is 404 pass and 833 unsupported. Both have zero failure
classes and identical per-case results to the reviewed candidate. Each retains
the original 29 improvements against CPP-4.

The generated ownership set has the 573 runtime-owned names exposed by the
unchanged contract pin. The newer provider registry adds `inner_join` and
`sort_rows`. Both registries exclude `test`. The generator reads the actual
Python registry and manifest and preserves both shared source units' declaration
text while stripping documentation metadata.

## New blocking observation

```genia
inc(1); f() = {dec = (x) -> x + 5; dec(2)}; [f(), dec(9)]
```

Python updates the existing root `dec` binding and returns `[7, 14]`.
The correction reaches the existing C++ assignment path, which defines a
new binding in the active frame and returns `[7, 8]`. CPP-4 and the reviewed
candidate return unsupported because they do not load `dec` through `inc`.
See [the exact protocol comparison](lexical-assignment-blocker.txt).
The scope of a follow-up correction remains for maintainer authorization.
Publication and acceptance checks are paused.
