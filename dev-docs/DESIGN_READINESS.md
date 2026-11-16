# Radix-map design readiness

16 November 2026. Inspection of this member's REQUIREMENTS/DESIGN, implemented
base/store headers and the MacBook scratch implementation. This records the pre-implementation assessment and probe comparison.
Implementation now exists; API.md records selected decisions and VALIDATION.md
records actual runs. The historical questions below are retained as rationale.

## What is ready

The existing algorithm and dependency boundary remain suitable: AllocationStore
only, width 64 by default, caller-owned roots, explicit transactions, retained
empty nodes, creation stamps, one copy per touched old node and deterministic
leaf-to-root preparation followed by no-fail installation. No dependency on
generations, object-table or a concrete segment pointer is needed.

Base now supplies UnsignedTypedNumber/NumberAccess, fixed-order fields and
Damaged/Damage. Store supplies fixed allocation, snapshot views, create/read/
write leases, typed element slots, read_held, HeldValue<Value, S>, Held<S, Value>,
and move-only prepared assignments with nonthrowing installation. The plain and
checking providers, allocation-only shared-pointer binding and world-based
test helpers are available. SharedStore has real typed object construction
and final-owner destruction; its persistent payload constraint remains
StoreObject. Nontrivial destructor tests use the separate heap-only
SharedObject helper. These remove
the earlier dependency/API availability uncertainty.

## Historical questions resolved by API.md

1. **Logical emptiness.** DESIGN already identifies the RADIX-5 conflict.
   Removing the last entry retains its allocated nodes and height; an owned
   path edit can return an equal root. A parameterless Root::is_empty() cannot
   distinguish that state from a nonempty map with the same top/height.
   Recommend a transaction-aware `is_empty(view, root)` for logical emptiness.
   A null-root query may separately identify the initial unallocated state.
   This preserves root equality, retained nodes and the two-field root; it
   must not quietly introduce a root count or collapse empty nodes. The owner
   still needs to choose the meaning explicitly.

2. **Width as a template parameter.** REQUIREMENTS proposes a `NodeWidth`
   class value as a non-type template parameter. If it follows base's typed
   number implementation, its private representation makes it nonstructural
   and unsuitable for that C++ template form. Recommend a width policy type
   with a typed constexpr width, retaining 64 as the default and testing 2/4/64.
   Do not expose a raw public count solely to make the class structural.

3. **Concrete node/root schemas and access.** Select the actual fixed-reference
   types for roots and branch children, and show how a node is opened at its
   expected level. Checked Store reads require exact object type and extent;
   a pointer to a header is not automatically a permitted read of a larger
   branch/leaf allocation. Settle node-kind/level/extent validation and its
   Damaged reasons without assuming unchecked prefix casts or an extra read
   per level. Specify lawful ObjectLayout hooks for reference-bearing nodes
   and StoredRoot inside an owner, using semantic held-field operations.

4. **Failure-atomic installation.** Bind the existing preparation plan to
   actual WriteLease/FieldSlot/PreparedWrite types. Keep bounded private plans;
   complete allocations and every throwing check before installing into any
   reachable own node. A token must not be invalidated or have its destination
   reassigned between prepare/install. A targeted fixture should fail every
   creation and a preparation after earlier edits in the same transaction.
   This is acceptance work for the existing design, not a need for a new
   transaction/savepoint subsystem.

## Historical implementation recommendation (completed)

After the emptiness decision, write the exact API/node-layout amendment and a
small allocation-only binding fixture: create a leaf, grow one branch, persist
and reload StoredRoot, update an owned path, fail a later allocation, remove
the last entry and revisit the prior snapshot. Include zero/null payloads and
a fixed-reference payload. Run it against both providers through GCI, then
implement the full typed-world model suite. The structure is close to ready;
the remaining work is a precise contract and binding proof, not a new algorithm.

## MacBook probe comparison

The owner corrected the host to zt-macbook. Reviewed read-only over SSH:

`/Volumes/projects/limbo/gyldan-wz/gyldan-radix-map/scratch/probe-src/`

- `prop8/mapped/include/gyld8/mapped/radix_map.h` (491 lines).
- `prop8/tests/test_radix_map.cpp` (test source).
- `README.md` and the relevant sections of
  `dev-docs/design/mapped_store_design.md`.
- The supporting `radix_test_worlds.h` in the sibling generations scratch tree.

No scratch tree was copied and the old tests were not executed. The local radix
member still contains documentation only. References below are remote source
line numbers, not local implementation lines.

### What matches and can be retained

| Mechanism | Probe evidence | Comparison with current design |
| --- | --- | --- |
| 64-way radix digits and growing height | Header 94–124, 450–465 | Matches the settled default. Preserve the traversal/growth logic, generalizing key width and fanout. |
| Presence separate from payload; zero values allowed | 190–222 | Matches. Removal already zeroes the old value bytes and clears presence. |
| Caller-owned top reference plus height | 236–258 | Matches the two-field root and top/height equality. |
| Copy old nodes, reuse own nodes | 412–447 | Matches creation-stamp ownership and once-per-transaction copying. |
| Share untouched subtrees and retain empty nodes | 367–375, 430–447 | Matches; no compaction or root collapse is needed. |
| Ordered traversal | 467–488 | Matches numeric ordering. Recursion is bounded by height; the design currently proposes an explicit bounded stack. |
| Snapshot/model tests | Test source | Useful existing scenarios to port, not discard. |

### Concrete differences to close

| Area | Probe | Current design / required adaptation |
| --- | --- | --- |
| Store dependency | Includes generation, object_access, segment_pointer and old numbers/errors (42–46); ObjectReader/MappedCommit constraints | Take associated types from S and use AllocationStore. Keep segment pointers inside a generations provider. |
| Values | Private RadixValue accepts trivially copyable plain representations; leaf uses memcpy/bit_cast (57–59, 199–221) | Use store HeldValue/Held/read_held and semantic assignment. Current runtime references contain process metadata and must never fall through to raw-byte leaf storage. |
| Metadata encoding | Header tag/level/size/generation, presence and stored-root height are native integer fields (159–166, 220, 284–285) | Encode the map's own numbers through base Fixed fields. Caller plain payload bytes still remain unchanged. |
| Node opening | Read as RadixNodeHeader, validate, then read again as Node (405–409) | Current checked store requires exact type and extent. The prefix read cannot be copied directly; two reads also miss the design's one-read-per-level target. Specify and prove the actual node-opening protocol. |
| Copying | copy_object of a complete node followed by restamping (425–427) | Reference-bearing schemas need lawful ObjectLayout/field cloning with the current provider. Do not transplant the old complete-object memcpy assumptions. |
| Width/key limits | Fanout fixed to 64; calculations use uint64 and highest level 11 (63–68, 94–124, 398–402) | Parameterize width and derive height from the key representation, including narrow keys, partial top digits and invalid-width tests. |
| Mutation order | Grow the old-root spine first; copy/allocate the changed path top-down; change leaf; link while unwinding (358–364, 432–464) | DESIGN specifies leaf-to-root allocation and then prepared installation. Both orders can be deterministic; this is a real allocation-trace difference, not an API rename. Choose deliberately before freezing. |
| Root persistence | StoredRoot::load()/store(root), and generation RootSlot helpers that allocate a root holder (269–285, 378–393) | Add explicit view/transaction to stored-field access. Root-slot publication belongs in the caller/provider adapter, not the generic map. Consider retaining load/store spellings rather than the design's proposed get/assign. |
| Errors | DatabaseRefused(damaged), generic overflow_error/logic_error | Use base Damaged with distinct reasons, and named radix level/use faults. Preserve provider admission/lifetime failures appropriately. |

**Emptiness is now an observed difference, not just a hypothetical concern.**
Probe Root::is_empty() at line 242 tests only whether the top reference is null.
After the last removal, the nodes and top remain allocated, so it returns false
although visitation finds no entries. The removal test checks empty contents,
but does not assert logical Root::is_empty() after that deletion. To stay close
to the probe, name/document that structural query explicitly; a logical empty
query needs a view. This still needs a requirement decision.

**Do not infer an allocation-failure bug merely from top-down recursion.** The
probe allocates nodes before changing the leaf and links copied children while
unwinding. This is a useful basis to preserve. It has no fail-each-allocation
test, however, and its leaf/child setters are noexcept plain-word operations.
The current design extends that to fallible reference/holder preparation and
explicit prepared tokens. Prove failure atomicity for those operations before
retaining or changing the mutation structure. Bottom-up allocation is not
itself a requirement of RADIX-32; deterministic ordering is.

### Existing tests and missing acceptance evidence

The source registers eleven cases: one level test plus five cases each in heap
and mapped worlds. The cases cover height boundaries through UINT64_MAX, random
updates across 24 generations, all retained snapshots, untouched subtree
sharing, no additional allocation for repeated writes, abandonment/reuse,
zero-valued presence and absent removal. The two worlds are heap segments and
mapped files with writer locks, not the new PlainStore/TestStore pair.

Reuse these model scenarios in GoogleTest typed worlds. Add current-contract
coverage for fail-each-creation/preparation, stored reference/null payloads,
canonical metadata bytes, configured widths/narrow keys, corruption reasons,
logical last-entry emptiness, independent maps from a published root, exact
node-read counts and an allocation-only facade. The copied scratch subset is
not a standalone build: its world/helper and provider dependencies live in
other scratch members. Historical test source is not a fresh passing run.

### Conclusion after the comparison

The core design is close to the reference and does not need a new data
structure algorithm. Finalize by resolving emptiness, fixing the exact
base/store binding and choosing the deterministic mutation order explicitly.
Prefer adapting the existing traversal, path-copying and tests. A small binding
fixture remains the next useful implementation step; that inspection itself did not implement radix. The later implementation and
selected contracts are now recorded in API.md and VALIDATION.md.

Source fingerprints (SHA-256):

- Header: `e63b2266ce34c0e309dddfd0820fe4113d595e9c691833425ac58954696ac8f4`.
- Tests: `1c848c85ae052de5029e9cb1edc162c6fb29494c6ff91a5a1e017dddd90b5673`.
