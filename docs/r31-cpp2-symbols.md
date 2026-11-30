# R31 CPP-2 Symbol values

The C++ host implements the identifier and scalar-literal subset of
`quote(...)` and `quasiquote(...)`. An identifier in the supported C++
grammar becomes a Symbol without environment lookup. Bare special-form
names such as `quote` and `unquote` also become Symbols in this position. Integer, Decimal,
Boolean and String literals retain their runtime types. The lowering
projection uses the existing `IrQuote` and `IrQuasiQuote` nodes with the
portable quoted syntax shape. Compound quote, Pair construction, unquote
and general metacircular evaluation remain outside this subset. Evaluating
a quoted unbound identifier in the existing `empty_env()` path reports an
undefined name.

Symbols compare by exact name, render bare and work as ordinary list and
Flow elements and as payloads in the existing representation match path.
The ordered map uses distinct canonical buckets for Symbols, Strings,
Booleans and numeric values. Updating an existing Symbol key replaces its
value in place in iteration order, with the input map preserved. Display of
a Symbol key uses the bare name. `map_items` returns the original key kinds,
including where Symbol and String keys have the same display spelling.
`print` writes bare Symbol names for scalar Symbols and in the existing
supported List display path, then returns its original argument.
A `map_get` miss for a Symbol returns `none("missing-key", {key: <original key>})`.
The existing `get` path also preserves the typed key in the miss context.
Non-Symbol `map_get` misses remain outside the C++ subset.
Strict JSON's diagnostic labels use Symbols and its encoder rejects Symbol
values and Symbol keys with the reference error category and value type.

See [Genia language state §4.1](https://github.com/m0smith/genia-2026/blob/ca77426f51d7314de27f82f3d2bf155621dcfcc9/GENIA_STATE.md#41-symbols-and-quote)
and the [R18 portable equality and key contract](https://github.com/m0smith/genia-2026/blob/ca77426f51d7314de27f82f3d2bf155621dcfcc9/docs/design/r18-portable-value-equality-contract.md).

## Shared evidence

| Corpus revision | Cases | Pass | Unsupported |
|---|---:|---:|---:|
| C++ contract pin `8ad371551b0de2ada39bf39266066e918b966200` | 1,197 | 353 | 844 |
| Provider comparison `ca77426f51d7314de27f82f3d2bf155621dcfcc9` | 1,236 | 353 | 883 |

Both runs have zero failures, protocol errors, crashes, timeouts and invalid
cases. The additional pass is `quote-expr`. The ten X Part A cases pass in
both corpora. Provider comparison evidence measures the same candidate
against the provider checkout. Provider workflows still select the earlier
C++ baseline.

All 15 `sheet_values` cases that construct Symbols were unsupported in
direct eval requests both before and after CPP-2. The YAML requirements
were preserved. All need identifier parsing, existing quote lowering and
Symbol construction. The additional Symbol observations and remaining
dependencies are listed below. The Sheet capabilities remain unsupported.

| Case | Symbol observation | Remaining dependencies |
|---|---|---|
| `error-render-csv-unsupported-cell` | Column name as Symbol data | Sheet construction and CSV cell validation |
| `error-row-get-missing-column` | Unequal-name Symbol comparison | Row lookup and missing-column diagnostic |
| `error-row-get-not-row` | Symbol as lookup argument | Row type validation |
| `error-sheet-derive-duplicate-column` | Equal-name Symbol comparison | Sheet construction and derive duplicate-name diagnostic |
| `error-sheet-select-missing-column` | Unequal-name Symbol comparison inside a list | Sheet construction and selection diagnostic |
| `error-sheet-unequal-column-lengths` | Symbol names carried in column pairs | Sheet construction and length diagnostic |
| `r29-existing-roundtrip-guards` | Raw Symbol keys and Symbol/String distinction | Sheet/record conversion, Sheet equality and other raw Sheet key types |
| `r29-records-callable-composition` | Symbol column name and equality in record maps | Sheet and record conversion, callable composition |
| `r29-records-ordered-raw-keys` | Canonical map identity and raw Symbol key recovery | Sheet/record conversion, ordered key/value projection, other raw key types |
| `render-csv-core` | Display of Symbol names in the header | Sheet construction and CSV rendering |
| `row-get-core` | Equal-name lookup and rendering derived Symbol names | Sheet and Row primitives, filtering and derivation |
| `sheet-derive-core` | New Symbol name in column and row output | Sheet construction and derivation, Some payload behavior |
| `sheet-select-immutable` | Symbol lookup, ordered output and preservation of original names | Sheet construction and immutable selection |
| `sheet-shape-columns-rows` | Display of Symbols in nested lists and shape fields | Sheet construction, shape, columns and rows |
| `sheet-where-core` | Symbol names carried in filtered row output | Sheet construction, filtering and row access |

The maintained-code documentation baseline retires only entries documented
by this change: the factor parser, runtime tag and payload, and strict JSON
encoding and success context.
