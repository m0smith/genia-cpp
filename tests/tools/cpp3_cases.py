#!/usr/bin/env python3
"""Regenerate or verify tests/cpp3_cases.json against the Python reference host.

CPP-3 (m0smith/genia-2026#1330) regression cases pair a Genia source with the
reference host's observable result. The C++ check executable
(`tests/check_cpp3_primitives.cpp`) reads the JSON file; this tool is the only
place expectations come from, so every expectation is a Python reference
observation rather than a hand-written guess.

Run from a genia-2026 checkout (the provider baseline or later):

    python3 cpp3_cases.py --generate OUT.json    # observe and write
    python3 cpp3_cases.py --verify tests/cpp3_cases.json   # re-observe, compare

`cpp` is "match" when the C++ adapter must reproduce the reference result
exactly, and "unsupported" when the C++ adapter must honestly answer
`unsupported` for a source it deliberately does not evaluate (the reference
result is still recorded so the boundary is explicit).
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path.cwd()))
sys.path.insert(0, str(Path.cwd() / "src"))

from hosts.python.adapter import run_eval_subprocess  # noqa: E402


def lst(n: int) -> str:
    """Return the source of a list literal with `n` integer elements."""
    return "[" + ", ".join(["1"] * n) + "]"


# (group, id, source, cpp) -- see the module docstring for `cpp`.
CASES: list[tuple[str, str, str, str]] = [
    # --- some -------------------------------------------------------------
    ("some", "some-basic", "some(1)", "match"),
    ("some", "some-context", 'some(42, {source: "cache"})', "match"),
    ("some", "some-non-map-context", "some(1, 2)", "match"),
    ("some", "some-nested", "some(some(1))", "match"),
    ("some", "some-of-nil", "some(nil)", "match"),
    ("some", "some-in-list", '[some(1), some("x", {k: 1}), none("a")]', "match"),
    ("some", "some-zero-arguments", "some()", "match"),
    ("some", "some-three-arguments", "some(1, 2, 3)", "match"),
    ("some", "some-predicates", 'x = some(1)\n[some?(x), none?(x), some?(none("a")), none?(none("a"))]', "match"),
    # --- nil --------------------------------------------------------------
    ("nil", "nil-top-level", "nil", "match"),
    ("nil", "nil-assigned-print", "x = nil\nprint(x)", "match"),
    ("nil", "nil-in-list", "[nil]", "match"),
    ("nil", "nil-in-map-value", 'map_put(map_new(), "a", nil)', "match"),
    ("nil", "nil-equality", 'x = nil\n[x == nil, x != nil, nil == none("nil"), none("nil") == nil, nil != 1, [nil] == [none("nil")]]', "match"),
    ("nil", "nil-predicates", "[none?(nil), some?(nil)]", "match"),
    ("nil", "nil-unwrap-or", "unwrap_or(7, nil)", "match"),
    ("nil", "nil-function-return", "f() = nil\n[f(), f() == none(\"nil\")]", "match"),
    ("nil", "nil-ordinary-call-propagates", "f(x) = [x]\nf(nil)", "match"),
    ("nil", "nil-raw-delivery", "apply_raw((x) -> none?(x), [nil])", "match"),
    ("nil", "nil-none-pattern", 'check(none(r, c)) = r\ncheck(nil)', "match"),
    ("nil", "nil-in-callback", 'map((o) -> unwrap_or(0, o), [some(1), nil, none("x")])', "match"),
    # --- unwrap_or --------------------------------------------------------
    ("unwrap_or", "unwrap-or-some", "unwrap_or(0, some(5))", "match"),
    ("unwrap_or", "unwrap-or-some-context", 'unwrap_or(0, some(5, {k: "v"}))', "match"),
    ("unwrap_or", "unwrap-or-none", 'unwrap_or(0, none("x"))', "match"),
    ("unwrap_or", "unwrap-or-none-context", 'unwrap_or(1, none("a", {b: 2}))', "match"),
    ("unwrap_or", "unwrap-or-nested", "unwrap_or(1, some(some(3)))", "match"),
    ("unwrap_or", "unwrap-or-nil-default", "unwrap_or(nil, some(3))", "match"),
    ("unwrap_or", "unwrap-or-some-default-kept", 'unwrap_or(some(1), none("a"))', "match"),
    ("unwrap_or", "unwrap-or-err", 'unwrap_or(1, err("x", {k: 1}))', "match"),
    ("unwrap_or", "unwrap-or-int", "unwrap_or(1, 2)", "match"),
    ("unwrap_or", "unwrap-or-string", 'unwrap_or(1, "s")', "match"),
    ("unwrap_or", "unwrap-or-list", "unwrap_or(1, [1])", "match"),
    ("unwrap_or", "unwrap-or-map", "unwrap_or(1, {a: 1})", "match"),
    ("unwrap_or", "unwrap-or-symbol", "unwrap_or(1, quote(x))", "match"),
    ("unwrap_or", "unwrap-or-represented", 'unwrap_or(1, represent("a", 1))', "match"),
    ("unwrap_or", "unwrap-or-pipeline-some", "some(5) |> unwrap_or(7)", "match"),
    ("unwrap_or", "unwrap-or-pipeline-int", "5 |> unwrap_or(7)", "match"),
    ("unwrap_or", "unwrap-or-over-existing-options", 'nth(0, [1]) |> unwrap_or(9)', "match"),
    ("unwrap_or", "unwrap-or-map-option-elements", '[none("a"), some(2), none("b")] |> map((o) -> unwrap_or(0, o))', "match"),
    ("unwrap_or", "unwrap-or-reduce-none-elements", 'reduce((acc, o) -> acc + unwrap_or(0, o), 0, [some(1), none("x"), some(3)])', "match"),
    # --- Outcome equality -------------------------------------------------
    ("outcome-equality", "outcome-eq-kinds", '[some(1) == some(1), some(1) == some(2), some(1) == none("1"), some(1) == err(1), none("x") == err("x"), some(1) == 1, 1 == some(1)]', "match"),
    ("outcome-equality", "outcome-eq-numeric-payload", "[some(1) == some(1.0), some(rational(1, 2)) == some(0.5)]", "match"),
    ("outcome-equality", "outcome-eq-contexts", '[some(1, {a: 1}) == some(1, {a: 1}), some(1, {a: 1}) == some(1), some(1) == some(1, nil), some(1, {a: 1}) == some(1, {a: 2})]', "match"),
    ("outcome-equality", "outcome-eq-none", '[none("a") == none("a"), none("a") == none("b"), none("a") == none("a", {}), none("a", {k: 1}) == none("a", {k: 1}), none("a", {k: 1}) == none("a", {k: 2})]', "match"),
    ("outcome-equality", "outcome-eq-err", '[err("a") == err("a"), err("a") == err("b"), err("a", {k: 1}) == err("a", {k: 1}), err("a") == err("a", {k: 1})]', "match"),
    ("outcome-equality", "outcome-eq-inequality", '[some(1) != some(1), some(1) != some(2), none("a") != none("a"), err("a") != err("b"), some(1) != err(1)]', "match"),
    ("outcome-equality", "outcome-eq-nested", '[some(some(1)) == some(some(1)), some([1, some(2)]) == some([1, some(2)]), [none("a")] == [none("a")], {a: some(1)} == {a: some(1)}, {a: some(1)} == {a: some(2)}]', "match"),
    ("outcome-equality", "outcome-eq-map-lookup-miss", 'm = map_put(map_new(), "a", 1)\n[map_get(m, "zz") == none("missing-key", {key: "zz"}), get("zz", m) == none("missing-key", {key: "zz"}), get("a", m) == some(1)]', "match"),
    ("outcome-equality", "outcome-eq-identity-bearing-payload", 'r = ref(1)\nalias = r\nother = ref(1)\n[some(r) == some(alias), some(r) == some(other)]', "match"),
    ("outcome-equality", "outcome-eq-filter-callback", 'filter((o) -> o == some(1), [some(1), some(2), none("x")])', "match"),
    # --- Represented equality --------------------------------------------
    ("represented-equality", "represented-eq-basic", '[represent("json", 1) == represent("json", 1), represent("json", 1) == represent("x", 1), represent("json", 1) == represent("json", 2), represent("json", 1) == 1, 1 == represent("json", 1), represent("json", 1) != represent("json", 2)]', "match"),
    ("represented-equality", "represented-eq-numeric-payload", 'represent("json", 1) == represent("json", 1.0)', "match"),
    ("represented-equality", "represented-eq-layers", '[represent("a", represent("b", 1)) == represent("a", represent("b", 1)), represent("a", represent("b", 1)) == represent("b", represent("a", 1)), represent("a", represent("a", 1)) == represent("a", 1)]', "match"),
    ("represented-equality", "represented-eq-in-collections", '[[represent("json", [1, 2])] == [represent("json", [1, 2])], {k: represent("a", 1)} == {k: represent("a", 1)}, some(represent("a", 1)) == some(represent("a", 1))]', "match"),
    ("represented-equality", "represented-eq-json-decode", 'json_decode("[1, 2]") == json_decode("[1, 2]")', "match"),
    # --- length -----------------------------------------------------------
    ("length", "length-lists", "[length([1, 2, 3]), length([]), length([[1, 2], [3]]), length([nil, nil])]", "match"),
    ("length", "length-pipeline", "[1, 2, 3] |> length", "match"),
    ("length", "length-over-300-elements", "length(" + lst(1000) + ")", "match"),
    ("length", "length-user-definition-wins", "length(xs) = 42\nlength([1, 2])", "match"),
    ("length", "length-nil-propagates", "length(nil)", "match"),
    ("length", "length-non-list-int", "length(1)", "match"),
    ("length", "length-non-list-string", 'length("abc")', "match"),
    ("length", "length-non-list-map", "length(map_new())", "match"),
    ("length", "length-non-list-bool", "length(true)", "match"),
    ("length", "length-non-list-symbol", "length(quote(x))", "match"),
    ("length", "length-non-list-outcome", 'length(some(1))', "match"),
    ("length", "length-non-list-err", 'length(err("x"))', "match"),
    ("length", "length-non-list-bytes", 'length(utf8_encode("ab"))', "match"),
    ("length", "length-non-list-decimal", "length(1.5)", "match"),
    ("length", "length-non-list-pipeline", '"abc" |> length', "match"),
    # --- filter -----------------------------------------------------------
    ("filter", "filter-list-basic", "[1, 2, 3, 4, 5] |> filter((x) -> x % 2 == 0)", "match"),
    ("filter", "filter-list-no-match", "[1, 3, 5] |> filter((x) -> x % 2 == 0)", "match"),
    ("filter", "filter-list-empty", "filter((x) -> true, [])", "match"),
    ("filter", "filter-list-direct", "filter((x) -> x > 1, [1, 2, 3])", "match"),
    ("filter", "filter-only-boolean-true-keeps", 'filter((x) -> x, [true, false, 1, "a", true])', "match"),
    ("filter", "filter-non-boolean-verdict-drops", "filter((x) -> 1, [1, 2])", "match"),
    ("filter", "filter-option-elements", '[some(1), none("x"), some(3)] |> filter((o) -> some?(o))', "match"),
    ("filter", "filter-raw-delivery-of-none", '[some(1), none("x")] |> filter((o) -> none?(o))', "match"),
    ("filter", "filter-absence-or-err-verdict-drops", 'filter((x) -> err("boom"), [1, 2])', "match"),
    ("filter", "filter-callback-order", "filter((x) -> print(x) == x, [1, 2])", "match"),
    ("filter", "filter-callback-error-propagates", "filter((x) -> float64(1.0) / float64(0.0) == float64(1.0), [1])", "match"),
    ("filter", "filter-user-definition-wins", 'filter(p, xs) = "mine"\nfilter((x) -> true, [1])', "match"),
    ("filter", "filter-nil-source-propagates", "filter((x) -> true, nil)", "match"),
    ("filter", "filter-non-seq-int", "42 |> filter((x) -> true)", "match"),
    ("filter", "filter-non-seq-direct-string", 'filter((x) -> true, "abc")', "match"),
    ("filter", "filter-non-seq-direct-map", "filter((x) -> true, {a: 1})", "match"),
    ("filter", "filter-flow-unchanged", '["1", "2", "3"] |> lines |> filter((s) -> s != "2") |> collect', "match"),
    ("filter", "filter-callback-arity-failure-stays-unsupported", "filter((x, y) -> true, [1])", "unsupported"),
    # --- map_keys / map_values -------------------------------------------
    ("map-keys-values", "map-keys-basic", 'm = map_put(map_put(map_new(), "a", 1), "b", 2)\nmap_keys(m)', "match"),
    ("map-keys-values", "map-values-basic", 'm = map_put(map_put(map_new(), "a", 1), "b", 2)\nmap_values(m)', "match"),
    ("map-keys-values", "map-keys-values-empty", "[map_keys(map_new()), map_values(map_new())]", "match"),
    ("map-keys-values", "map-keys-literal-order", "[map_keys({a: 1, b: 2}), map_values({a: 1, b: 2})]", "match"),
    ("map-keys-values", "map-keys-original-key-kinds", 'm = map_put(map_put(map_new(), 1, "one"), "b", "two")\n[map_keys(m), map_values(m), map_keys(map_put(m, 1.0, "ONE")), map_keys(map_put(map_new(), quote(k), 1)), map_keys(map_put(map_new(), true, 1))]', "match"),
    ("map-keys-values", "map-keys-replacement-keeps-position", 'm = map_put(map_put(map_put(map_new(), "a", 1), "b", 2), "c", 3)\nmap_keys(map_put(m, "a", 99))', "match"),
    ("map-keys-values", "map-keys-remove-reinsert", 'm = map_put(map_put(map_new(), "a", 1), "b", 2)\nmap_keys(map_put(map_remove(m, "a"), "a", 3))', "match"),
    ("map-keys-values", "map-values-nil-value", 'map_values(map_put(map_new(), true, nil))', "match"),
    ("map-keys-values", "map-keys-nil-propagates", 'map_values(none("a"))', "match"),
    ("map-keys-values", "map-keys-non-map-int", "map_keys(3)", "match"),
    ("map-keys-values", "map-keys-non-map-string", 'map_keys("abc")', "match"),
    ("map-keys-values", "map-keys-non-map-list", "map_keys([])", "match"),
    ("map-keys-values", "map-values-non-map-err", 'map_values(err("a"))', "match"),
    # --- each / scan on non-Seq inputs -----------------------------------
    ("non-seq", "each-non-seq-decimal", "each((x) -> x, 1.5)", "match"),
    ("non-seq", "each-non-seq-rational", "each((x) -> x, rational(1, 2))", "match"),
    ("non-seq", "each-non-seq-float64", "each((x) -> x, float64(1.5))", "match"),
    ("non-seq", "each-non-seq-bytes", 'each((x) -> x, utf8_encode("a"))', "match"),
    ("non-seq", "each-non-seq-err", 'each((x) -> x, err("a"))', "match"),
    ("non-seq", "each-non-seq-some", "each((x) -> x, some(1))", "match"),
    ("non-seq", "each-non-seq-function", "each((x) -> x, (y) -> y)", "match"),
    ("non-seq", "each-non-seq-ref", "each((x) -> x, ref(1))", "match"),
    ("non-seq", "each-non-seq-cell", "each((x) -> x, cell(1))", "match"),
    ("non-seq", "each-non-seq-represented", 'each((x) -> x, represent("json", 1))', "match"),
    ("non-seq", "each-non-seq-symbol", "each((x) -> x, quote(x))", "match"),
    ("non-seq", "each-non-seq-int-pipeline", "5 |> each((x) -> x)", "match"),
    ("non-seq", "each-non-seq-decimal-pipeline", "1.5 |> each((x) -> x)", "match"),
    ("non-seq", "each-non-seq-bytes-pipeline", 'utf8_encode("a") |> each((x) -> x)', "match"),
    ("non-seq", "each-non-seq-ref-pipeline", "ref(1) |> each((x) -> x)", "match"),
    ("non-seq", "each-non-seq-nil-propagates", "nil |> each((x) -> x)", "match"),
    ("non-seq", "each-non-seq-some-pipeline-stays-unsupported", "some(1) |> each((x) -> x)", "unsupported"),
    ("non-seq", "scan-non-seq-decimal", "scan((s, x) -> [s, x], 0, 1.5)", "match"),
    ("non-seq", "scan-non-seq-rational", "scan((s, x) -> [s, x], 0, rational(1, 2))", "match"),
    ("non-seq", "scan-non-seq-float64", "scan((s, x) -> [s, x], 0, float64(1.5))", "match"),
    ("non-seq", "scan-non-seq-bytes", 'scan((s, x) -> [s, x], 0, utf8_encode("a"))', "match"),
    ("non-seq", "scan-non-seq-err", 'scan((s, x) -> [s, x], 0, err("a"))', "match"),
    ("non-seq", "scan-non-seq-some", "scan((s, x) -> [s, x], 0, some(1))", "match"),
    ("non-seq", "scan-non-seq-function", "scan((s, x) -> [s, x], 0, (y) -> y)", "match"),
    ("non-seq", "scan-non-seq-ref", "scan((s, x) -> [s, x], 0, ref(1))", "match"),
    ("non-seq", "scan-non-seq-cell", "scan((s, x) -> [s, x], 0, cell(1))", "match"),
    ("non-seq", "scan-non-seq-represented", 'scan((s, x) -> [s, x], 0, represent("json", 1))', "match"),
    ("non-seq", "scan-non-seq-int-pipeline", "5 |> scan((s, x) -> [s, x], 0)", "match"),
    ("non-seq", "scan-non-seq-float64-pipeline", "float64(1.5) |> scan((s, x) -> [s, x], 0)", "match"),
    ("non-seq", "scan-non-seq-nil-propagates", "nil |> scan((s, x) -> [s, x], 0)", "match"),
    # --- F-1: json_decode names a Symbol -----------------------------------
    ("f1", "f1-json-decode-symbol", "json_decode(quote(x))", "match"),
    ("f1", "f1-json-decode-symbol-keyword-name", "json_decode(quote(some))", "match"),
    ("f1", "f1-json-decode-decimal", "json_decode(1.5)", "match"),
    ("f1", "f1-json-decode-rational", "json_decode(rational(1, 2))", "match"),
    ("f1", "f1-json-decode-float64", "json_decode(float64(1.5))", "match"),
    ("f1", "f1-json-decode-some", "json_decode(some(1))", "match"),
    ("f1", "f1-json-decode-err", 'json_decode(err("a"))', "match"),
    ("f1", "f1-json-decode-function", "json_decode((x) -> x)", "match"),
    ("f1", "f1-json-decode-represented", 'json_decode(represent("json", 1))', "match"),
    ("f1", "f1-json-decode-existing-kinds", "[]", "match"),
    # --- F-2: map_get missing-key Outcomes for every supported key kind ---
    ("f2", "f2-map-get-miss-integer", "map_get(map_new(), 5)", "match"),
    ("f2", "f2-map-get-miss-negative-integer", "map_get(map_new(), -3)", "match"),
    ("f2", "f2-map-get-miss-string", 'map_get(map_new(), "zz")', "match"),
    ("f2", "f2-map-get-miss-empty-string", 'map_get(map_new(), "")', "match"),
    ("f2", "f2-map-get-miss-boolean", "map_get(map_new(), true)", "match"),
    ("f2", "f2-map-get-miss-decimal-preserves-spelling", "map_get(map_new(), 2.50)", "match"),
    ("f2", "f2-map-get-miss-rational", "map_get(map_new(), rational(5, 3))", "match"),
    ("f2", "f2-map-get-miss-float64", "map_get(map_new(), float64(1.5))", "match"),
    ("f2", "f2-map-get-miss-symbol", "map_get(map_new(), quote(q))", "match"),
    ("f2", "f2-map-get-miss-vs-hit-numeric-bridge", 'm = map_put(map_new(), 1, "one")\n[map_get(m, 1.0), map_get(m, 2), map_get(m, 2.5), map_get(m, 1.25), map_get(m, true), map_get(m, "zz"), map_get(m, quote(q))]', "match"),
    ("f2", "f2-map-get-consistent-with-get", 'm = map_put(map_new(), 1, "one")\n[map_get(m, 2) == get(2, m), unwrap_or(0, get(1.0, m)) == map_get(m, 1.0), map_get(m, "a") == get("a", m), map_get(m, true) == get(true, m), map_get(m, 2.50) == get(2.50, m), map_get(m, float64(0.5)) == get(float64(0.5), m), map_get(m, quote(q)) == get(quote(q), m)]', "match"),
    ("f2", "f2-map-get-miss-context-pattern", 'check(none(r, c)) = [r, map_get(c, "key")]\n[check(map_get(map_new(), 7)), check(map_get(map_new(), "7")), check(map_get(map_new(), quote(k)))]', "match"),
    ("f2", "f2-map-get-miss-composes", 'm = map_put(map_new(), "a", 1)\n[unwrap_or(0, map_get(m, "zz")), map_get(m, "a") == 1]', "match"),
    ("f2", "f2-map-get-list-key-stays-unsupported", "map_get(map_new(), [1])", "unsupported"),
    ("f2", "f2-map-get-map-key-stays-unsupported", "map_get(map_new(), {})", "unsupported"),
    # --- composition across equality, collections, lookup, rendering, callbacks ---
    ("compose", "compose-record-pipeline", '[{id: 1, n: 10}, {id: 3, n: 5}] |> filter((r) -> r.id != 3) |> map((r) -> map_put(r, "n", r.n + 1))', "match"),
    ("compose", "compose-symbol-and-string-keys", 'm = map_put(map_put(map_new(), quote(a), 1), "a", 2)\n[map_keys(m), map_values(m), length(map_keys(m)), map_keys(m) == [quote(a), "a"]]', "match"),
    ("compose", "compose-unwrap-or-nth-map-keys", 'rs = [{a: 1}, {b: 2}]\n[map_keys(unwrap_or(nil, nth(0, rs))), map_values(unwrap_or(nil, nth(1, rs))), unwrap_or(nil, nth(5, rs)) == nil]', "match"),
    ("compose", "compose-filter-with-lookup-and-default", 'filter((r) -> unwrap_or(false, get("ok", r)), [{ok: true}, {ok: false}, {}])', "match"),
    ("compose", "compose-callback-misuse-diagnostic", 'map((x) -> unwrap_or(0, x), [1])', "match"),
    ("compose", "compose-rendering-nested-options", '[map_get({a: 1}, "zz"), some({a: some(1)}, {src: nil}), none("r", {x: some(1, {y: 2})})]', "match"),
    ("compose", "compose-equality-nested-options", '[map_get(map_new(), 1) == none("missing-key", {key: 1.0}), [some(1)] == [some(1.0)], {k: [none("a", {x: some(1)})]} == {k: [none("a", {x: some(1)})]}, {k: [none("a", {x: some(1)})]} == {k: [none("a", {x: some(2)})]}]', "match"),
    ("compose", "compose-length-of-filtered-keys", 'length(filter((k) -> k != "b", map_keys({a: 1, b: 2, c: 3})))', "match"),
    ("compose", "compose-nil-flows-through-collections", '[length([nil]), map_values({a: nil}), unwrap_or(0, nth(0, [nil])) == nil, filter((x) -> none?(x), [nil, 1, none("q")])]', "match"),
    ("compose", "compose-some-aware-lambda-stage", 'some(5) |> ((o) -> unwrap_or(0, o))', "match"),
    ("compose", "compose-some-aware-delegating-predicate", 'get("a", {a: 1}) |> ((x) -> some?(x))', "match"),
    ("compose", "compose-some-pipeline-plain-stage-stays-unsupported", 'get("a", {a: 1}) |> ((x) -> x + 1)', "unsupported"),
    ("compose", "compose-some-pipeline-comparison-stays-unsupported", 'get("a", {a: [1, 2]}) |> ((x) -> x == [1, 2])', "unsupported"),
    ("compose", "compose-some-pipeline-native-stage-stays-unsupported", 'some([1, 2]) |> length', "unsupported"),
    # --- independent-review findings (B-1..B-6, N-1, N-2) -------------------------
    ("review", "b1-some-delegation-none-argument", 'f(x) = some(x)\nf(none("a"))', "match"),
    ("review", "b1-some-delegation-nil-argument", "f(x) = some(x)\nf(nil)", "match"),
    ("review", "b1-some-delegation-lambda", 'g = (x) -> some(x)\ng(none("a"))', "match"),
    ("review", "b1-some-delegation-pipeline-lambda", "some(1) |> ((x) -> some(x))", "unsupported"),
    ("review", "b1-some-delegation-pipeline-named", "f(x) = some(x)\nsome(1, {c: 1}) |> f", "unsupported"),
    ("review", "b1-two-argument-some-still-delegates", 'f(x) = some(x, 1)\nf(none("a"))', "match"),
    ("review", "b2-one-argument-some-cannot-be-shadowed", "some(x) = 42\nsome(1)", "match"),
    ("review", "b3-represent-stage-unwraps-some", 'some(1) |> represent("x")', "unsupported"),
    ("review", "b3-represent-chain-unwraps-some", 'some(1) |> represent("x") |> representation_match("x")', "unsupported"),
    ("review", "b3-representation-match-unwraps-some", 'some(represent("j", 1)) |> representation_match("j")', "unsupported"),
    ("review", "b4-unwrap-or-rejects-missing-context", 'check(none(r, c)) = unwrap_or(5, c)\ncheck(none("a"))', "match"),
    ("review", "b4-unwrap-or-rejects-nil-context", "check(none(r, c)) = unwrap_or(5, c)\ncheck(nil)", "match"),
    ("review", "b5-missing-context-is-no-context", 'check(none(r, c)) = some(1, c)\ncheck(none("a"))', "match"),
    ("review", "b5-missing-context-equality", 'check(none(r, c)) = [some(1, c) == some(1), some(1, c) == some(1, nil)]\ncheck(none("a"))', "match"),
    ("review", "b5-missing-context-payload-and-context", 'check(none(r, c)) = some(c, c)\ncheck(nil)', "match"),
    ("review", "b6-native-reference-identity", "[length == length, map_keys == map_keys, map_values == map_values, length != map_keys]", "match"),
    ("review", "b6-native-reference-alias-identity", "f = length\n[f == length, f == f]", "match"),
    ("review", "b6-native-reference-in-outcome", "some(length) == some(length)", "match"),
    ("review", "b6-native-reference-filter", "length(filter((f) -> f == length, [length, map_keys]))", "match"),
    ("review", "n2-some-pattern-missing-context", "g = (some(x, c)) -> [x, c]\ng(some(5))", "match"),
    ("review", "n1-deep-some-equality-is-bounded", "x = evolve(1, (x) -> some(x)) |> drop(100000) |> take(1) |> collect\nx == x", "unsupported"),
    # --- second independent review, finding C-1: Some admission by delegation ------
    # The reference classifies a closure that ends in a call to an Option-aware callee
    # (`callable.py` `_body_delegates_to_option_aware`). A named or open function
    # consults its closure environment for natives carrying an awareness flag; an
    # anonymous lambda is classified from its body alone, so only the public Option-aware
    # name set counts. Neither `represent` nor `representation_match` is in that set or
    # bound in the closure environment, so delegating to them is never Some-aware: the
    # reference unwraps the Some, calls the stage and re-wraps. This host does not lift,
    # so those stages must stay honestly `unsupported`.
    ("review2", "c1-represent-named", 'f(x) = represent("a", x)\nsome(1) |> f', "unsupported"),
    ("review2", "c1-represent-lambda", 'some(1) |> ((x) -> represent("a", x))', "unsupported"),
    ("review2", "c1-represent-lambda-alias", 'g = (x) -> represent("a", x)\nsome(1) |> g', "unsupported"),
    ("review2", "c1-represent-open", 'open f(x) = represent("a", x)\nsome(1) |> f', "unsupported"),
    ("review2", "c1-represent-call-stage", 'f(a, x) = represent(a, x)\nsome(1) |> f("a")', "unsupported"),
    ("review2", "c1-represent-after-use", 'y = represent("a", 1)\nsome(1) |> ((x) -> represent("a", x))', "unsupported"),
    ("review2", "c1-represent-native-alias", 'g = represent\nf(x) = g("a", x)\nsome(1) |> f', "unsupported"),
    ("review2", "c1-representation-match-named", 'f(x) = representation_match("a", x)\nsome(represent("a", 1)) |> f', "unsupported"),
    ("review2", "c1-representation-match-lambda", 'some(represent("a", 1)) |> ((x) -> representation_match("a", x))', "unsupported"),
    ("review2", "c1-representation-match-open", 'open f(x) = representation_match("a", x)\nsome(represent("a", 1)) |> f', "unsupported"),
    ("review2", "c1-representation-match-call-stage", 'f(a, x) = representation_match(a, x)\nsome(represent("a", 1)) |> f("a")', "unsupported"),
    ("review2", "c1-representation-match-native-alias", 'g = representation_match\nf(x) = g("a", x)\nsome(represent("a", 1)) |> f', "unsupported"),
    # `display` is a registered native that the reference counts for a named or open
    # function only; a lambda delegating to it is not Some-aware (reference `some("1")`),
    # yet this host handed the lambda the Some unchanged and answered `"some(1)"`.
    ("review2", "c1-display-lambda-stage", 'some(1) |> ((x) -> display(x))', "unsupported"),
    ("review2", "c1-display-lambda-alias", 'g = (x) -> display(x)\nsome(1) |> g', "unsupported"),
    ("review2", "c1-display-lambda-call-stage", 'g = (a, x) -> display(x)\nsome(1) |> g(0)', "unsupported"),
    ("review2", "c1-display-lambda-after-use", 'y = display(1)\nsome(1) |> ((x) -> display(x))', "unsupported"),
    ("review2", "c1-display-lambda-nested-group", 'some(1) |> (((x) -> display(x)))', "unsupported"),
    # Controls that already matched the reference and must keep matching: a named or open
    # function delegating to a registered native is Some-aware, and so is a lambda that
    # delegates to a public Option-aware name.
    ("review2", "c1-display-named-is-some-aware", 'f(x) = display(x)\nsome(1) |> f', "match"),
    ("review2", "c1-display-open-is-some-aware", 'open f(x) = display(x)\nsome(1) |> f', "match"),
    ("review2", "c1-display-call-stage-named-is-some-aware", 'f(a, x) = display(x)\nsome(1) |> f(0)', "match"),
    ("review2", "c1-public-name-lambda-none-predicate", 'some(1) |> ((x) -> none?(x))', "match"),
    ("review2", "c1-public-name-lambda-some-predicate", 'some(1) |> ((x) -> some?(x))', "match"),
    ("review2", "c1-public-name-lambda-unwrap-or", 'some(1) |> ((x) -> unwrap_or(0, x))', "match"),
    ("review2", "c1-public-name-named-unwrap-or", 'f(x) = unwrap_or(0, x)\nsome(1) |> f', "match"),
    ("review2", "c1-public-name-alias-lambda", 'g = (x) -> some?(x)\nsome(1) |> g', "match"),
    # None admission is a separate path and is deliberately unchanged by this correction.
    ("review2", "c1-none-display-named", 'f(x) = display(x)\nf(none("a"))', "match"),
    ("review2", "c1-none-display-open", 'open f(x) = display(x)\nf(none("a"))', "match"),
    ("review2", "c1-none-public-name-lambda", 'f = (x) -> none?(x)\nf(none("a"))', "match"),
    ("review2", "c1-none-public-name-pipeline", 'none("a") |> ((x) -> none?(x))', "match"),
    ("review2", "c1-none-represent-lambda-propagates", 'f = (x) -> represent("a", x)\nf(none("a"))', "match"),
    ("review2", "c1-none-represent-named-propagates", 'f(x) = represent("a", x)\nf(none("a"))', "match"),
]


def observe(source: str) -> dict:
    """Run `source` on the Python reference host and return its normalized result."""
    result = run_eval_subprocess(source, None, (), None, ())
    return {
        "stdout": result["stdout"].replace("\r\n", "\n"),
        "stderr": result["stderr"].replace("\r\n", "\n"),
        "exit_code": result["exit_code"],
    }


def build() -> list[dict]:
    """Observe every case on the reference host."""
    ids = set()
    rows = []
    for group, case_id, source, cpp in CASES:
        assert case_id not in ids, case_id
        ids.add(case_id)
        rows.append({"group": group, "id": case_id, "source": source, "cpp": cpp, **observe(source)})
    return rows


def main() -> int:
    """Generate or verify the JSON expectation file."""
    parser = argparse.ArgumentParser()
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--generate")
    mode.add_argument("--verify")
    args = parser.parse_args()
    rows = build()
    if args.generate:
        Path(args.generate).write_text(json.dumps(rows, indent=1, ensure_ascii=False) + "\n")
        print(f"wrote {len(rows)} reference observations to {args.generate}")
        return 0
    stored = json.loads(Path(args.verify).read_text())
    if stored != rows:
        stored_by_id = {row["id"]: row for row in stored}
        for row in rows:
            if stored_by_id.get(row["id"]) != row:
                print("MISMATCH", row["id"], file=sys.stderr)
        print("reference observations differ from the stored file", file=sys.stderr)
        return 1
    print(f"verified {len(rows)} reference observations")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
