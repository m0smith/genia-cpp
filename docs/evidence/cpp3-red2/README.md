# CPP-3 review RED evidence (preserved)

The independent review of candidate `41bb491` found wrong answers that no earlier
case exposed (B-1 to B-6, N-1, N-2). Cases for each were added to
`tests/cpp3_cases.json` (group `review`, observed on the Python reference) and run
against the unchanged `41bb491` build: 19 failures, then a segmentation fault on the
deep-Some equality case (N-1), which is why `review-red-cpp3-check.stdout` has no
group summary. The original RED (`docs/evidence/cpp3-red`) and this file are both
preserved.
