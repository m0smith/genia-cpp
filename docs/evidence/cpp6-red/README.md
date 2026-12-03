# CPP-6 RED: Sheet capability declaration

Base `c5f0dfc03f47dab8346b93025505650ae679c8c1` (CPP-5 merge). Contract pin
`8ad371551b0de2ada39bf39266066e918b966200`, unchanged. Toolchain: g++ (Ubuntu 13.3.0-6ubuntu2~24.04.1) 13.3.0,
Ninja Release build.

The RED commit changes only `tests/test_protocol.cpp` and this directory.
It tightens the existing capability test, which now expects
`sheet_values` to be `supported`. It still expects `sheet_relational`
to be absent, because the pinned manifest does not define it. The commit
also adds two consistency guards. The first checks that the committed
`evidence.json` was generated at the declared pin, matches the declared
capability map and operations, and has no failure-class outcomes. The
second checks that the README pin table names the declared revision.

Observed at this commit:

- [capabilities-red.txt](capabilities-red.txt): the capability test fails
  only on `"unsupported" == "supported"` for `sheet_values` (92 of 93
  assertions pass).
- The two new guards pass, since nothing in the declaration has changed
  yet.
- [ctest-red.txt](ctest-red.txt): CTest reports 15 of 16 passing.
  `genia-adapter-tests` is the only failure.

Before this commit, at the same base, the shared runner selected none of
the 46 original Sheet cases. The pin run gave 1197 total, 404 pass and
793 unsupported; the provider `86e8ae3` run gave 1237 total, 404 pass
and 833 unsupported. Every failure class was zero in both runs. The
direct diagnostic runner, which bypasses `requires`, passed all 46 cases
at both revisions.
