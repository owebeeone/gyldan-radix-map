# Radix-map optimization and journal replay

Status: 17 November 2026. Future experiments, not changes to the implemented
contract or a commitment to replace the current representation.

Update, 19 November 2026: the optional reference-directory prototype, narrower
width measurements and adoption decision are recorded in
[LOOK_ASIDE_EXPERIMENT.md](LOOK_ASIDE_EXPERIMENT.md). The default remains plain
width 64; the prototype does not implement all candidate architectures below.

## Baseline and purpose

Keep the current fixed-width copy-on-write radix map as the correctness and
performance baseline. Consider alternative representations when representative
workloads show unacceptable memory use, copying cost or read latency. Evaluate
them by replaying the same logical journal, rather than choosing from isolated
node-size estimates.

The current implementation supports width policies including 4 and 64. It
shares published subtrees and copies an old node only on its first write in a
transaction. Empty nodes remain after deletion. Consequently, buffered updates
must be compared with that existing reuse, not with a model that copies a full
path for every operation.

## Candidate representations

### Smaller fixed-width nodes

Width4 is the simplest experiment: no adaptive layout is required. With the
current 32-byte header and eight-byte child references, a branch has 64 bytes
instead of Width64's 544 bytes. For a 64-bit key, maximum path depth increases
from 11 to 32 levels. Leaves also become smaller, but there are more nodes and
headers for a densely populated key range.

This can reduce waste for sparse keys while increasing pointer reads and the
number of first-write copies. Measure whole-map allocation, including provider
alignment and bookkeeping, rather than treating the per-node reduction as the
whole-map saving. Width is part of the stored layout: replay into a new map;
do not reopen an existing root under another width.

### Compact or adaptive nodes

Store an occupancy bitmap and packed children or values instead of reserving
every slot. For a branch, the bitmap identifies whether a child exists and a
population count identifies its position in the packed array. Dense nodes can
retain direct indexing. Small capacity classes can avoid reallocating at every
insertion; promotion and demotion need explicit rules.

Smaller copies and fewer cache lines may offset extra indexing work. Inserts,
removals, capacity transitions and persistent object construction become more
complex. Leaf presence must remain separate from value: zero and null remain
valid values. Any packed layout must satisfy store construction, alignment,
reference and persistence rules.

### Path compression and pruning

Collapse single-child chains by recording skipped key bits and checking them
during lookup. Insertions may split a compressed path. This saves nodes and
pointer hops but changes node formats and traversal logic.

Pruning empty subtrees after deletion is a separate experiment. Removing links
from the new root does not authorize freeing nodes visible to an older root.
The storage owner, not radix-map, controls reclamation.

### Bounded delta buffer

Keep a small contiguous append-only array of pending key updates above a base
root. Entries distinguish replacement values from deletion markers. Lookup
scans backward from the snapshot's visible end; the newest applicable entry
wins. An unmatched key falls back to the base map. A deletion marker suppresses
fallback and cannot be treated as an absent buffer entry.

When a threshold is reached, consolidate effective updates into a new base
root. Grouping updates by key/path can amortize copying. A heap is not the
initial choice: it exposes an extremum efficiently but does not directly find
the newest update for an arbitrary key. Compare a bounded linear scan before
adding another lookup structure.

A snapshot needs a consistent base root and buffer view. Transaction numbers
alone do not establish visibility: unpublished or abandoned writes must remain
invisible, and concurrent appends must not change a reader's recorded view.
Old snapshots retain their required roots and buffer contents after a fold.
Within-transaction update order also matters when one key is changed repeatedly.

This may greatly reduce copying for small transactions, but it adds entry
metadata, buffer storage, read work and occasional consolidation. No particular
memory reduction, including an orders-of-magnitude improvement, is established.

### B-plus-tree base with a radix overlay

Store a compact immutable B-plus-tree base and newer changes in a radix overlay.
Lookup checks the overlay first, honoring deletion markers, and then the base.
Periodically merge into a new base and publish a matching fresh overlay as one
consistent state. Ordered scans must merge both sources and suppress replaced
or deleted base entries.

Compaction produces a new representation; garbage collection later reclaims
obsolete representations when no retained snapshot needs them. Folding many
generations into only the latest values is insufficient if intermediate views
are still required. Retain the old views or explicitly preserve their versions.
The generation count alone is not a safe reclamation criterion.

A B-plus tree alone is also a candidate. It offers packed nodes and logarithmic
search, with node search, splits, merges and copy-on-write page costs to measure.
The current radix already has bounded depth for fixed-width keys; the comparison
is about total space, locality, update cost and scans, not repairing unbounded
radix lookup. A base/overlay design adds two lookup structures and compaction
coordination, so it must justify that complexity against either structure alone.

These are owner-layer or alternative-backend experiments. Do not introduce a
dependency cycle if a candidate tree itself relies on this map's object table.

## Evaluate through logical journal replay

Replay must use logical operations and transaction boundaries, with stable
logical identities independent of physical pointers, node widths and allocation
layouts. If a journal records only physical writes, provide an appropriate
logical trace before comparing different representations. This document does
not assert that such a replay harness already exists.

For each candidate:

1. Start from the same logical initial state and replay identical operations,
   commits and rollbacks. Preserve repeated-update ordering within transactions.
2. Verify equivalent reads, presence, ordered traversal and logical state at
   transaction boundaries. Exercise retained snapshots before and after folds,
   deletions and reclamation. Compare logical results, not physical root bytes.
3. Use the same explicit snapshot-retention policy and allocator settings.
   Separate structural bytes, allocator overhead, old versions, pending deltas
   and temporary compaction memory.
4. Replay representative dense sequential IDs, scattered IDs, hot-key updates,
   inserts/deletes, small and large transactions, and long-lived readers.
   Record the source workload and deterministic seed where applicable.
5. Sweep node width, buffer capacity and consolidation thresholds independently
   before combining optimizations. Include the unmodified Width64 baseline and
   Width4 before adding new formats.
6. Record compiler/build settings, machine, trace identity, repetitions and
   cache conditions. Repeat on the relevant GCI platforms; use Release builds
   for performance and separate correctness/sanitizer runs from timing.

Measure peak and steady-state resident memory, allocated and reachable bytes,
bytes retained by old snapshots, allocation count, copied bytes, read latency
(including tail latency), write/commit throughput, scan cost, consolidation
pauses and temporary space. Include reclamation cost and, for a persistent
binding, bytes written. End-to-end replay throughput alone can hide read costs:
use a recorded query trace or deterministic read probes alongside journal replay.

## Decision rule

Keep optimizations optional until replay establishes a worthwhile improvement
under an agreed memory and latency budget. Report regressions as well as wins;
there may be no single best configuration across dense and sparse workloads.
Any adopted persistent format needs versioning or explicit rebuild/migration,
failure and rollback tests, and compatibility with store restrictions. Keep
the existing public behavior and snapshot guarantees unless a separate contract
change is deliberately agreed.

Related research: adaptive node layouts and path compression are described in
the [Adaptive Radix Tree paper](https://www.db.in.tum.de/~leis/papers/ART.pdf).
Delta updates and consolidation are described in the
[Bw-tree research](https://www.microsoft.com/en-us/research/publication/bw-tree-latch-free-b-tree-log-structured-flash-storage/).
These are reference techniques, not claims that this radix map implements
either architecture.
