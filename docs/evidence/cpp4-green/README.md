# CPP-4 verification

The unchanged C++ adapter at `03464b6dddad2d5af88300dcfaaf6bc340e10f0d`
returned unsupported for all 46 direct Sheet cases and failed the 29 original
local reference comparisons. See [RED evidence](../cpp4-red/). Python at provider
`86e8ae3095cdb653d790bfca035e83ee192f2dba` matched all 46 shared cases and
supplied stdout, stderr and exit-code expectations for the focused fixtures.

Build from the C++ checkout. The documented workflow pins a separate provider
checkout for the documentation checker.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build
ctest --test-dir build --output-on-failure
build/genia-sheet-check
build/genia-cpp3-check
build/genia-symbol-check
clang-format --dry-run --Werror src/*.cpp src/*.hpp tests/*.cpp
clang-tidy -p build src/main.cpp src/adapter.hpp src/protocol.hpp
```

From the documentation checker checkout at
`469748098f1513aa38753ba3f0a24db29f4b1cb4`, run the workflow command.

```sh
python -m tools.code_documentation --root "$CPP" \
  --base-ref 03464b6dddad2d5af88300dcfaaf6bc340e10f0d \
  --inventory cpp-documentation-inventory.json
```

From the provider comparison checkout, with `CPP` pointing to the C++ checkout
and `ADAPTER` to its built adapter, run the shared diagnostics.

```sh
for suite in sheet relational; do
  python "$CPP/tests/tools/direct_eval_runner.py" "$ADAPTER" \
    --names "$CPP/docs/evidence/cpp4-red/$suite-cases.txt"
done
python "$CPP/tests/tools/direct_eval_runner.py" "$ADAPTER" \
  --names "$CPP/docs/r31-cpp3-named-cases.txt"
python "$CPP/tests/tools/direct_eval_runner.py" "$ADAPTER" --filter ordinary-call-none-
```

Run `python -m tools.spec_runner -v --host "$ADAPTER" --evidence evidence.json`
with each adapter at the pinned and provider comparison checkouts. The pinned
provider commit is `8ad371551b0de2ada39bf39266066e918b966200`. Each gated
comparison matches case outcomes by category, name and relative specification
path. The complete result maps have identical digests between baseline and
candidate in each checkout. The comparator derives pass from the catalog minus
the official runner's explicit non-pass lines and reconciles both counts with
the runner evidence.

The direct Sheet result is 38 pass and 8 unsupported. The relational result
is 40 unsupported. The five isolated source probes substitute a legal scalar
key for the List key, omit the parenthesized-lambda assertion, or supply the
provider's `inc` step locally, respectively. The unmodified shared specs keep
their observed unsupported results. Neither direct probe bypasses the evaluator.
See [remaining prerequisites](../../r31-cpp4-sheet-core.md#remaining-prerequisites).
