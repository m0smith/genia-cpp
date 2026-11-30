# CPP-3 RED evidence (preserved)

Collected on `efbd6b53e11869997f0a17f9f0dce6c46b8b6d68` (the CPP-3 baseline;
no CPP-3 code present) with the unchanged adapter.

| File | Meaning |
|---|---|
| `red-cpp3-check.stdout` / `.stderr` | Output of `genia-cpp3-check`; one `FAIL <id>` line per failing reference observation (exit code 1). |
| `baseline-prov-summary.txt`, `baseline-prov-nonpass.txt` | Full shared conformance against provider baseline `86e8ae3095cdb653d790bfca035e83ee192f2dba` (1,237 cases) and the cases that were not passing. |
| `baseline-pin-summary.txt`, `baseline-pin-nonpass.txt` | Full shared conformance against C++ contract pin `8ad371551b0de2ada39bf39266066e918b966200` (1,197 cases). |
| `red-named-cases-provider.log`, `red-named-cases-pin.log` | The 22 named shared cases (`docs/r31-cpp3-named-cases.txt`) run directly; all `unsupported`. |

The adapter's own protocol was used throughout (`tools.spec_runner --host`).
