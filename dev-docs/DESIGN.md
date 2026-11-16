# gyldan-radix-map design

Status: 16 November 2026. Header-only implementation and typed-world tests.
[Requirements](REQUIREMENTS.md) are authoritative; [API.md](API.md) records
selected bindings, top-down allocation and transaction-aware emptiness,
superseding older sketches. [VALIDATION.md](VALIDATION.md) records executed checks.
[OPTIMIZATION_AND_REPLAY.md](OPTIMIZATION_AND_REPLAY.md) records future
representation experiments and their proposed evaluation using logical journal replay.

## Responsibility and boundary

This repository implements a persistent map from a typed unsigned number to a
fixed-size value. It owns radix traversal, node layout, path copying, presence,
ordered visitation and root representation. Its caller owns the root and the
transaction lifecycle. It does not assign IDs, publish transactions, allocate
segments, interpret database objects, access files or reclaim storage.

The direct production dependencies are
[gyldan-store](../../gyldan-store/dev-docs/REQUIREMENTS.md), using its
`AllocationStore` interface, and
[gyldan-base](../../gyldan-base/dev-docs/REQUIREMENTS.md), for typed unsigned
keys, semantic numbers, plain-value rules, encoded fields and errors. The map
requires no copied-node capability; copied references are accepted as payloads
only when the supplied store offers them. In particular, the
[object table](../../gyldan-object-table/dev-docs/REQUIREMENTS.md) can build a
copying store above this map without a cycle. The other direct consumer is the
[engine](../../gyldan-engine/dev-docs/REQUIREMENTS.md).

Tests instantiate the identical templates over store's plain and checking
stores and the shared-pointer allocation-only binding described below, using
GoogleTest. Optional workspace test helpers cannot be required
to build with store and base alone. No
generations, mapped-space or database implementation is needed to build or
test this repository. Implementation changes live in this member's headers/tests/build metadata.
Provider or consumer contract changes require coordination.

## Contracts

### Key, width and values

`DenseKey` is base's `UnsignedTypedNumber` concept. The map reads and rebuilds
the underlying unsigned integer only through base's access type; a competing
key adapter is unnecessary. Public interfaces retain the typed key. `Level`,
`NodeWidth`, `Digit` and a traversal index are separate semantic types.

The default width is 64. Supported widths are powers of two of at least two,
selected at compile time. Invalid widths or a node size that cannot fit the
store's allocation-size type fail compilation. A binding must separately
verify that its largest node fits its provider's maximum single allocation.
Width changes the layout and is part of a map type's identity; a caller cannot
reopen a root with another width or value layout.

For width `W = 2^b` and a `B`-bit key, maximum height is `ceil(B / b)`;
the top digit may contain fewer than `b` meaningful bits. A leaf is height one.
The range of a height `h` is the unsigned keys with at most `b*h` significant
bits, capped at `B`. Test the key's highest digit instead of computing a value
one past the largest representable key. No shift is ever performed by `B` or
more. For 64-bit keys and the standard width, height is at most 11.

Every value of the unsigned integer type, including zero, is an admissible
key. An owning component may reserve a key meaning; radix does not acquire
that convention or refuse zero.

`Value` uses the store's `HeldValue<S>` definition directly: plain data,
fixed references, and copied references when the binding offers them. A leaf
stores `store::Held<S, Value>`, while find/visit return the runtime value. Null
references and all-zero plain values are valid and distinct from absence.
Plain values preserve caller bytes. Only the map's own numeric metadata uses
canonical big-endian fields; it does not impose another encoding policy on
arbitrary plain payloads. Values aligned beyond eight bytes fail compilation.

The store owns load, preparation and semantic assignment for held fields.
Cloning loads a runtime reference from its old holder and re-encodes it in the
new holder; it never copies a position-dependent stored reference or persistent
runtime address. After preparation, installing a validated field is nonthrowing
and allocation-free. No additional radix value concept or required public
storage-policy collaborator is introduced.

### Root and transaction use

`Root` contains a runtime fixed reference to the top node and a typed height.
It is freely copyable; the initial empty root has a null reference and
`Level::none()`. Equality compares exactly top reference and height. A
zero-filled StoredRoot loads that initial root without a writing initializer.
`StoredRoot` contains a stored fixed reference and an encoded height. Its
`load(view)` and `store(tx, root)` use the same transaction-aware storage rules
as other stored fields. The requirement's parameterless `get()` sketch is
refined here because reaching stored references must identify the transaction.

Every find, visit, set and remove receives the transaction whose state it
accesses. Published transactions are read-only. An open transaction can read
its current working root and write nodes that it created. An owner must retain
the transaction or published snapshot for the duration of every operation;
neither a root nor a returned reference-valued payload owns that lifetime.

There is exactly one working root per logical map in an open transaction.
`set` returns its replacement. `remove` returns the replacement and a named
`removed` or `absent` outcome. The owner installs that root before its next
operation and persists it before publication. Copies of a working root are
temporary arguments, not independent branches: a later operation may update
their shared own-transaction nodes in place. Independent maps may start from the same published root; each has its own
working root and copies touched nodes before changing them. This includes two
independent maps begun in one later transaction. Copying an already mutable
working root to fork it is unsupported. No own-transaction nodes may be shared
between those independent maps.

The empty root is immutable, but removal of the last entry does not restore
it: the existing allocated root and its height remain. This implements the
settled rule that emptied nodes stay. A mutation copying no node and adding
no level returns a root equal to its input. The meaning of the parameterless
root emptiness query is resolved by Root::is_empty(view), distinct from the
structural Root::is_unallocated(). No root count or changed equality is added.

`find` returns `optional<Value>` by value. An absent key is an ordinary result,
not an exception. Visiting supplies values in ascending numeric key order.
The callback may throw; it must not mutate the map or its transaction during
the traversal. A published traversal remains stable while other transactions
are published. An open-transaction traversal sees the root's state at entry
under the non-reentrancy rule.

### Provider requirements and faults

The map consumes transaction numbers, fixed allocation, readonly access,
writable access restricted to the creating transaction, and stored fixed
reference operations. It uses the provider's policy-neutral access leases;
raw C++ references, if exposed within a callback, do not escape that callback.
Checks for epoch, domain, type and lifetime remain provider responsibilities.

The owner supplies a root belonging to the same allocation domain and the
correct key/value/width type. A mismatched root is a contract error, not an
absent key. Checked stores diagnose invalid reference/lifetime access. Invalid
encoded heights, node tags, recorded levels/entry sizes or presence fields
are reported through the common stored-damage error. A non-node is
`unknown_kind`; wrong level/entry size or inconsistent top/height is
`inconsistent`; height above the key type's maximum is `invalid_value`.
`Level::above()` beyond the highest level and `below()` below a leaf raise
named `above_highest` and `below_leaf` use errors. Runtime contract errors use named
radix reasons such as incompatible root or invalid traversal use. Messages
are constructed only when raising.

The map does not begin, commit or abandon a transaction and does not translate
allocation or provider errors into successful results. If a provider violates
its prepared no-fail install guarantee, the operation cannot claim successful
rollback; its transaction must be unusable. This is a provider contract fault,
not a normal allocation-failure path.

## Representation and modules

### Shared-pointer test binding and C++ object lifetimes

The owner selected an additional heap-only test binding after inspecting the
MacBook probe. It is implemented in store's reusable test support as
`gyldan::store::testing::SharedStore`, under
`gyldan/store/testing/shared_store.h`. It offers AllocationStore only, with no
copied-object reference aliases. Radix nodes still use `S::fixed_ref<T>` and
`S::stored_fixed_ref<T>`: the production generations binding uses segment
pointers, and this test binding uses shared ownership around real C++ objects.
The radix algorithm must acquire no dependency on either concrete mechanism.

The runtime fixed reference may carry a shared_ptr control record; stored
references remain exactly eight big-endian bytes containing an identity.
Shared ownership, native pointers and control blocks are outside the stored
node. Loading a stored reference extracts its identity; target resolution
happens on access. Snapshot directories are immutable, new transactions have
distinct ownership epochs, and writes are restricted to the creating open
transaction. Abandoned identities cannot revive old runtime handles.

`SharedObject<T>` in `gyldan/store/testing/shared_object.h` constructs T in
aligned, zero-filled storage and preserves a typed control-block destructor
through shared_ptr's aliasing ownership. Its final owner calls destroy_at<T>
exactly once and releases the control allocation. Constructor failure releases
storage without destroying an object whose construction never completed.
Payload construction/cloning in SharedStore uses ObjectLayout<T, S>.

For ordinary heap-only lifetime tests, SharedObject accepts the owner's
`NoVtableOrVirtualBase<T>` predicate: !is_polymorphic_v<T> &&
is_standard_layout_v<T>. Nontrivial, nonthrowing destructors are allowed there.
**This does not relax persistent node admissibility.** Every node, leaf slot
schema and StoredRoot used through a store must still meet base StoreObject:
standard layout, trivially destructible and address-free as declared by its
author. Constructors are already permitted. Actual shared_ptr instances and
heap-only resource-owning test objects never become persistent payloads.

The provider retains allocations for the store lifetime; runtime owners/leases
can pin an allocation longer. Store/view lifetime preconditions still apply
to access. There are no ownership cycles between allocation records and
transaction directories. This is a correctness binding, not a performance or
automatic-reclamation model for segment storage.

Provider allocation conformance already runs on the shared world in store.
The radix model suite runs on it, with fixed-reference
and null payload cases, alongside the plain/checking worlds. A helper-only
lifetime test uses a nontrivial destructor to verify last-owner destruction;
compile-time checks keep that type out of persistent payloads. See VALIDATION.md
for the actual radix model runs.

All implementation is header-only templates. Implemented headers are:

| Module | Responsibility |
| --- | --- |
| types.h | DenseKey, typed width policies, levels and named use errors. |
| detail/nodes.h | Canonical headers, branch/leaf schemas and lawful object layouts. |
| radix_map.h | Runtime/stored roots, bounded reads, traversal and top-down mutation. |
| testing/model.h | Exported GoogleTest model suite over StoreWorld. |
| testing/inspect.h | Optional path/node access for cost/corruption tests. |

Every node stores its creating transaction number, level and entry size. A
branch additionally stores `W` stored fixed child references; a leaf stores a
`W`-bit presence bitmap and `W` held-value slots. On every node opening verify
its kind, level and entry size against the expected position/schema before
indexing. Stored roots validate maximum height and top/height agreement. Branch versus leaf is established by the
remaining level and distinct canonical header kind words. Both complete schemas
use the provider tag "radix". One bounded allocation access checks header,
extent and alignment before interpreting the node body, without the probe's
separate prefix read. There are no parent
pointers, linked leaves, embedded root owners or node-local locks.

Each allocation starts zero-filled. Constructors do not hide stores to
published memory. Node metadata and bitmap words use declared big-endian representations.
Caller plain-value bytes are preserved; no byte-order field is stored.
Fixed-reference encodings are owned by the provider. Node copying is field-wise through the store's held-field operations;
neither the compiler copy constructor nor `memcpy` moves complete nodes.
Unoccupied value slots and unused bitmap bits are zeroed. Logical deletion
clears the value slot as well as its presence bit so identical operations
produce identical bytes independent of an obsolete value's representation.

StoreObject schema validation must accept every node and StoredRoot while
rejecting host pointers or owning containers. The map uses base's concepts
through store rather than maintaining a competing definition of plain data.

## Algorithms

### Find and visit

Find first rejects a key outside the root's height range as absent. It then
uses the next high radix digit as an array index at each branch. A null child
ends the lookup as absent; otherwise traversal reaches one leaf, tests its
presence bit and loads the value. No stored key comparison, heap allocation,
text construction or database-sized registry search occurs.

Visitation retains the probe's depth-first recursion over child digits from
lowest to highest, then present leaf digits in the same order. Stack depth is
bounded by the key type's maximum height. It skips null children and absent leaf slots. It does
not allocate an array sized by the largest key or by the number of entries.
The reconstructed key is checked against a partial top digit's legal range.

### Set: top-down copying, prepared installation

The implementation retains the MacBook probe's allocation sequence: grow the
old-root spine first, then copy/allocate the selected path top-down. Fresh
nodes remain unreachable from the working root. Existing own nodes acquire
write authority before descending. Reference-bearing nodes are cloned through
held-field load/assignment, and every new node receives the writer's number.

At the leaf, prepare both the value and presence-word assignments before
installing either. While unwinding, prepare/install changed child links. If a
child identity changed, that subtree is new and remains unreachable until its
first reachable own parent is linked. Once that link is installed, all higher
child identities are unchanged, so no more fallible installation is needed.
An owned leaf edited directly returns the same identity all the way up.

Thus failures preserve the working map even after earlier edits in the same
writer. Unreachable private allocations may remain until abandonment. This
requires valid roots and provider prepared-write guarantees, not a generic
savepoint manager. See API.md for the selected proof and acceptance tests.

This deliberately supersedes the earlier leaf-to-root allocation proposal;
RADIX-32 requires a deterministic order, not that particular order. Common
old-root prefixes are still allocated once and empty maps allocate only the
path required by the first key. No equal-value no-op shortcut is required.

### Remove

First perform a readonly lookup. If the key is absent, return the identical
root and `absent` without allocation or mutation. If present, prepare copies
of older nodes on its path with the same allocation-before-install protocol.
Clear the selected slot and presence bit, return `removed`, and retain every
node and the original height, even when that node or whole map becomes empty.
Do not collapse the root, unlink empty children or compact sibling nodes.

### Publication and abandonment

The map has no publication word. The owner stores the returned root in its
own transaction state and publishes through the provider. Old published roots
still reach exclusively old nodes plus shared immutable subtrees. New
transactions compare their number with node stamps and copy before writing.
On abandonment the owner discards its working root; no published root reaches
new nodes or mutations of own nodes. Traversals need no map locks.

## Costs and determinism

Let `H` be the current height, `M` the encoded node metadata width (creation
transaction, level and entry size), `P` the stored child-reference width, `V`
the held-value slot width, and `A` the declared node alignment. Define `round_A(x)` as layout rounding, with padding zeroed:

- Branch bytes: `N = round_A(M + W*P)`.
- Leaf bytes: `L = round_A(M + ceil(W/8) + W*V)`.
- Find: at most `H` readonly node accesses, one per level, independent of entry
  count or database history. The callback or payload's own use is separate.
- An existing-key change from a published path allocates at most `H-1`
  branches and one leaf, or `(H-1)*N + L` node bytes. Changes to an already
  owned path allocate no map nodes. Mixed paths allocate only older nodes.
- Growth can allocate a missing path and an old-root spine; a conservative
  bound is `2*Hmax-1` new branches plus one leaf. Store allocator metadata,
  alignment between allocations and caller-owned root storage are separate.
- Visit costs the allocated reachable nodes and their slots, plus returned
  entries. Retained empty nodes deliberately preserve work after heavy removal;
  the contract does not promise time proportional only to live entries.

For the standard 64-way, 64-bit-key binding, at most eleven nodes lie on an
existing-key path: ten branches plus one leaf. Exact byte figures must include
all required level/entry-size metadata and the provider's actual stored field
widths; size assertions establish `N` and `L` in that binding. The object table
adds its object header/body and provider overhead. These are layout bounds, not
measured performance or a promise about every store binding.

All allocation and field-initialization order follows the numeric path and
the fixed algorithm above. It does not depend on addresses, hash iteration,
clock time, thread scheduling, callback allocation or error strings. Changing
width/value schema/algorithm can change the representation and therefore
requires the integrating owner to treat it as a layout change.

## Acceptance and requirement coverage

The exported model test is a GoogleTest typed suite over worlds and runs with
plain, checking and SharedStore worlds. A minimal allocation-only world supplies
only begin/publish/abandon/latest beyond AllocationStore. Counters and corruption
fixtures remain separate local tests. A small
ordered in-memory model is the oracle; it is not the implementation under
test. Keep a root for every published transaction and check all of them after
later changes. A narrow key type makes exhaustive height-boundary tests cheap.

| Requirements | Design mechanism | Acceptance evidence required |
| --- | --- | --- |
| RADIX-1, RADIX-2 | Compile an allocation-only binding with no copied-reference types; build/test with store and base alone. |
| RADIX-3, RADIX-4 | Transaction on object operations; caller-owned roots; persist/reload roots, root installation and abandonment without a hidden registry. |
| RADIX-5, RADIX-6 | Root top/height equality, zero-filled StoredRoot and transaction-aware logical emptiness after final removal. |
| RADIX-7 | Known node/root metadata and presence words have big-endian bytes; plain payload bytes are preserved. |
| RADIX-10, RADIX-17, RADIX-18 | Base typed-number/access only; zero, each width-power boundary and maximum key; least required height; invalid levels have named errors. |
| RADIX-11, RADIX-14, RADIX-15 | All-zero plain and null-reference payloads distinct from absent; fixed refs everywhere, copied refs on capable stores; runtime round-trips and over-alignment rejection. |
| RADIX-12, RADIX-13 | Random set/remove/find/traversal versus ordered model; every retained published root unchanged; callback order and exceptions. |
| RADIX-16 | Remove never-set, beyond-height and already-removed keys: same root, absent outcome and zero create/change calls. |
| RADIX-20, RADIX-21, RADIX-22 | Exact path copies, unchanged off-path references, once per node per transaction; allocation-rollover integration preserves own-node edits. |
| RADIX-23, RADIX-24, RADIX-25 | One working root per map; independent maps from one published root stay isolated; mutable-root branching unsupported; owned-path/no-growth edits return equal roots. |
| RADIX-30 | One access per level and no key comparison; successful find allocates nothing. |
| RADIX-31, RADIX-32 | Widths 2, 4 and 64, partial top digit and invalid width checks; repeated traces match logical allocation calls and stored bytes. |
| RADIX-40, RADIX-41 | Corrupt node kind/level/entry size and root height/top agreement; assert each named stored-damage reason before indexed access. |
| RADIX-50, RADIX-51 | Export world-typed model header; compile it with fixed objects, transaction numbers and four lifecycle calls only, with no counter assumptions. |

Additional failure tests fail each creation in a set or remove. Include an
already partly edited transaction, height growth, a present zero payload and a
reference-valued leaf. After each failure verify the working root and every
entry, then perform a successful update in the same still-valid transaction.
Unreachable temporary allocations are not mistaken for visible map changes.
Inject a preparation error separately from creation failure.

Tests must verify retained empty nodes and unchanged height after deleting all
entries, plus a later insertion into that shape. They must also verify that
node-copy code does not invoke a deleted stored-reference copy constructor.

Syntax-aware source checks inspect all authored headers and any platform
sources even when inactive: braces on every control-flow body; no preprocessor
conditionals; no concrete storage collaborators; semantic public counts;
declared address-free stored schemas. This component itself has no platform
branch. These checks do not claim that every platform was compiled in this
documentation pass.

## Implementation sequence

1. Bind store HeldValue/Held and prepared-write guarantees with store and
   object-table owners. Resolve the root-emptiness question below and record
   exact provider API types without changing dependency direction.
2. Implement typed keys/widths and root/node schemas, size checks, endian
   fixtures and allocation-only compilation tests.
3. Implement readonly lookup and ordered visitation against handcrafted nodes,
   including malformed root and partial-top-digit tests.
4. Implement set with a bounded preparation plan, path copies and root growth.
   Add exact allocation counts and failure injection before optimizing.
5. Implement retained-node remove, reusable world-based random model tests,
   reference payloads, branching from published roots, abandonment and
   deterministic trace comparisons.
6. Supply the object-table integration fixture and validate node-byte bounds.
   The provider integration owner exercises in-place mutation, abandonment and
   reuse across rollover, then publication sealing under the settled contract.

Completion means every first-build requirement in the coverage table passes
on the plain/checking bindings and the allocation-only shared world where
applicable, stored-node schemas are checked, the consumer
can use fixed-reference payloads, and there is no unresolved ambiguity about
copy counts, root ownership or allocation failure. This repository has no
deferred feature requirement; compaction and reclamation remain outside scope.

## Integration checks and selected emptiness semantics

Shared [cost checks](../../dev-docs/DESIGN_RATIONALE.md#cost-and-verification)
and [deterministic replay rationale](../../dev-docs/DESIGN_RATIONALE.md#deterministic-working-copies)
apply to traversal, copying and layout. GEN-90 through GEN-96 seal completed
segments at publication, not allocation rollover. Own-transaction fixed nodes
remain writable across rollover and abandoned segments remain reusable. The
provider must validate the creating transaction and never permit writes into
published sealed storage. The integration fixture creates a leaf, forces
rollover, changes it again without a second leaf copy, then separately publishes
and abandons/reuses the allocation range. This is an acceptance check under the
settled contract, not a dependency change or unresolved sealing conflict.

**Root emptiness is transaction-aware in the implementation.**
Root::is_unallocated() keeps the probe's null-top meaning. Root::is_empty(view)
checks logical absence by traversing retained nodes. A last-entry removal can
therefore return an equal root yet change the answer for the current writer,
while an older published view remains unchanged. The root still stores only
top and height. This resolves RADIX-5 without compaction or another root field.

The remaining external-provider acceptance is segment rollover/publication
integration when generations is implemented. The exported world suite is
ready for that adapter; this package does not import generations to simulate it.
