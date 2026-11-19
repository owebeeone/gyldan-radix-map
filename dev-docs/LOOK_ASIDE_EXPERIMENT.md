# Smaller nodes and persistent look-aside experiment

Target: `main`, alpha. Measured on 19 November 2026. The default radix width
remains 64. The B-plus-tree binding keeps its plain radix directory by default.
The measured alternatives are opt-in; they are not format-compatible readers
for an earlier alpha layout. Create fresh data or replay logical operations
when changing width, buffer capacity or directory representation.

## Available policies

`RadixMap<S, Key, Value, Width>` supports `Width4`, `Width8`, `Width16` and
`Width64` (and the existing `Width2`). Eight-byte branch references give branch
sizes 64, 96, 160 and 544 bytes for widths 4, 8, 16 and 64. Eight-byte payload
leaves are eight bytes larger. Narrower nodes increase depth, allocations and
provider bookkeeping; node size alone does not predict whole-store cost.

`LookAsideMap<S, Key, Value, Width, Capacity>` is an optional directory for
reference payloads. Capacity is between 1 and 63. It supports point reads,
ordered visitation, set/remove and prepared batches, but has no physical leaf
locator API. Grow-list's locator-bearing binding continues using plain radix.

Every immutable root owns a fixed-reference delta head: a stored base root,
kind/shape/generation/count words, deletion bits, keys and held references.
The head records width and capacity and checks its exact extent, shape,
generation, bounds and duplicate keys before indexed access. Null values and
deletion markers are distinct. A collision bitset accelerates uniqueness
checking; collisions still receive exact comparisons.

A lookup checks the delta first and falls back to the base. Existing keys
replace their delta entries. Inserting another key into a full delta stages
consolidation through a radix batch, clears the delta, and adds the new entry.
All consolidation and head-field writes remain prepared until batch commit.
Multiple folds in one batch share the same preparation overlay and commit at
most one write per destination field. `prepared_root()` requires an open
writer and a batch still in preparation. The base and head can reuse
own-transaction nodes without changing reachable state if later preparation
fails. Reference values are loaded when folding, not eagerly for every edit.
Published nodes are copied before mutation.

Committed snapshots retain their exact base and delta versions across folds. No shared
mutable append frontier or process-local cache defines persisted visibility.
The owner commits the batch before publishing its enclosing store; all
fallible work precedes installation/publication. No reclamation, admission,
checksum, synchronization, seal or journal policy is changed. As with the plain
map, there is one mutable owner: do not independently fork own-transaction roots
or change the writer between preparation and commit.

`RadixMap::Batch::contains` and `remove` consult planned child links and leaf
presence bits, including inserts and removals not yet installed. Removing an
absent key allocates nothing. Null remains a present value, empty nodes stay,
and a failed preparation prevents the batch from committing.

## B-plus-tree opt-in

The directory and binding accept explicit policies without changing the
default:

```cpp
using Map = gyldan::radix_map::LookAsideMap<
    S, gyldan::bplus_tree::SlotId, typename S::template fixed_ref<std::byte>,
    gyldan::radix_map::Width16, 48>;
using Directory = gyldan::bplus_tree::RadixDirectory<S, Map>;
using Binding = gyldan::bplus_tree::RadixBinding<S, Directory>;
```

For a plain smaller directory, substitute `RadixMap` with the chosen width.
All owners and readers of a stored directory must select the same policy.
The stock Python backend retains its existing compiled layout.

## Results and decision

The unchanged typed Python benchmark creates 1,000 records with fresh integer
and string values, then checks every value after close/reopen. These are single
local Release-wheel runs, not a statistical performance guarantee:

| Layout experiment | One transaction, records/s | Separate transactions, records/s | Separate-transaction database bytes |
| --- | ---: | ---: | ---: |
| Original 64-way directories | 73.9 | 36.8 | 29,923,144 |
| All directory widths 16 | 62.4 | 36.8 | 25,728,840 |
| All widths 16, B-plus delta capacity 16 | 45.9 | 31.0 | 25,728,840 |
| Object/history widths 64, B-plus base 16 and delta capacity 48 | 44.2 | 29.0 | 29,923,144 |

The eight-way trial overlapped compilation and is excluded from the timing
comparison. Its allocation census still shows why narrower is not always
smaller overall: many more nodes and allocation headers offset smaller bodies.

In a deterministic isolated trace of 200 transactions updating 16 of 32
widely spaced hot keys per transaction, retained structural allocation fell
from 1,105,264 bytes for plain width 16 to 164,800 with capacity 48. All
historical scans and reads matched the same logical trace. With one update per
transaction, that larger delta instead increased bytes from 129,600 to 164,800.

The application workload did not obtain that amortization. All 1,003 retained
delta heads had different adjacent base-root identities at both tested
capacities: consolidation still changed the base every generation. The extra
delta allocation and lookup/preparation work therefore did not earn a default
change. Width 16 saved space but regressed the large transaction rate. Keep
the original default and retain the candidates for explicit workload testing.

The allocation census includes newly allocated/copied nodes and retained
history, not only reachable latest-state nodes or memcpy byte counts. UUID
assignment varies in the end-to-end runs; the isolated traces use fixed seeds
and identical keys, values, transactions and snapshot retention.

Validation includes historical reads across folds, deletion/null semantics,
repeated updates, failed preparation, rollback, corruption checks, native
replay/fault/capture checks, the Python suite and ASan/UBSan. Full raw results,
wheels and run commands are saved in the task's scratch report.

The deterministic hot-set comparison is saved as an explicit build target. It
is disabled by default and requires no testing framework:

```sh
cmake -S gyldan-radix-map -B scratch/radix-compare -DCMAKE_BUILD_TYPE=Release \
  -DGYLDAN_DEPENDENCY_ROOT="$PWD" -DGYLDAN_RADIX_MAP_BUILD_TESTS=OFF \
  -DGYLDAN_RADIX_MAP_INSTALL=OFF -DGYLDAN_RADIX_MAP_BUILD_EXPERIMENTS=ON
cmake --build scratch/radix-compare --target radix_directory_compare
scratch/radix-compare/radix_directory_compare
```

Run from the workspace root. Output is JSON lines; structural bytes count
allocation payloads including all retained versions, excluding provider/host
bookkeeping. This is a structural comparison, not a native durability or
end-to-end throughput measurement. The saved Shared Py performance test remains
skipped unless explicitly enabled with `--run-performance`.
