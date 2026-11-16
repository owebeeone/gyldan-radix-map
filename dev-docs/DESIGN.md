# gyldan-radix-map design

Status: 16 November 2026. Implementation design; no implementation or runtime
validation is claimed. [Requirements](REQUIREMENTS.md) are authoritative.
Exact new API spellings and internal module boundaries are design proposals.
The default width and retention of emptied nodes are already settled.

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
stores, using GoogleTest. Optional workspace test helpers cannot be required
to build with store and base alone. No
generations, mapped-space or database implementation is needed to build or
test this repository. The future implementation agent may change this member's
headers, tests and build metadata; provider or consumer changes require
coordination. This design task changes only this member's documentation.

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
`get(tx)` and `assign(tx, root)` use the same transaction-aware storage rules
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
root emptiness query after complete removal needs the clarification below.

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

All implementation is header-only templates. Proposed cohesive headers are:

| Module | Responsibility |
| --- | --- |
| `key_traits.h` | Base DenseKey/access use, width, level and typed digit operations. |
| `value_storage.h` | Internal use of store Held/assignment for plain and reference values. |
| `nodes.h` | Node schemas, level/entry-size metadata, creation stamps and presence bitmap. |
| `root.h` | Runtime and stored roots, validation and lifetime documentation. |
| `read.h` | Nonallocating find and bounded-stack ordered traversal. |
| `mutate.h` | Path preparation, deterministic allocation and no-fail installation. |
| `radix_map.h` | Public type and forwarding operations. |

Every node stores its creating transaction number, level and entry size. A
branch additionally stores `W` stored fixed child references; a leaf stores a
`W`-bit presence bitmap and `W` held-value slots. On every node opening verify
its kind, level and entry size against the expected position/schema before
indexing. Stored roots validate maximum height and top/height agreement. Branch versus leaf is established by the
remaining level and distinct provider object-type tags. There are no parent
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

Visitation performs depth-first traversal of child digits from lowest to
highest, then visits present leaf digits in the same order. A fixed-capacity
stack bounded by the key type's maximum height holds parent references,
levels and next digits. It skips null children and absent leaf slots. It does
not allocate an array sized by the largest key or by the number of entries.
The reconstructed key is checked against a partial top digit's legal range.

### Set: prepare, allocate, install

A set is split so a failed creation leaves all map entries and the caller's
working root unchanged, including nodes modified by earlier successful
operations in this same transaction:

1. Validate root/key/value and walk the complete existing path. Record, in
   bounded stack storage, which nodes already belong to this transaction,
   which need copies, and which are missing. Validate the references and
   acquire prepared write authority for every existing own node to be changed.
2. Determine the target height. Allocate all missing nodes and copies in a
   fixed, documented order: leaf to root along the changed path, then any
   additional new spine nodes required to attach the old root. Initialize
   fresh objects completely while they are unreachable from the working root.
   Copy old child/value fields through the store's semantic held-field operations. Every new
   node is stamped with the current transaction number.
3. Prepare all remaining edge and value assignments, including assignments
   into newly allocated holders. No reachable own-transaction node has changed
   yet. If any allocation, validation or preparation fails, discard the private
   plan and propagate the failure. Unreachable allocation bytes may remain
   until transaction abandonment; the map has no reclamation responsibility.
4. Perform the prepared, allocation-free, nonthrowing installation from leaf
   to root, updating only the selected value/bit and edges that changed.
   Return the new root. The caller installs it as its sole working root.

Height extension preserves the old root under the all-zero prefix in the new
spine; the new key follows its own digit path. Common prefixes are represented
once. Empty maps allocate only the path needed for the first key, not all
possible children. This plan must deduplicate any common old/new spine node
before allocation.

If an existing node's stamp equals the current transaction number, later
successful operations update that node in place. If it belongs to an earlier
transaction, copy it exactly once before modification. Thus changing several
entries under one branch copies that branch once for the whole transaction.
The stamp is only an ownership optimization; it never substitutes for the
transaction's read visibility or access validation.

Setting the same encoded value may still perform the normal set operation;
no equality API or application-level no-op elimination is required here.
The object table already avoids calling set a second time when an object's
copy is owned by the transaction. An optional equal-value shortcut must not
become a requirement or change deterministic allocation behavior unnoticed.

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
both the plain and checking store. A minimal allocation-only world supplies
only begin/publish/abandon/latest beyond AllocationStore. Counters and corruption
fixtures remain separate local tests. A small
ordered in-memory model is the oracle; it is not the implementation under
test. Keep a root for every published transaction and check all of them after
later changes. A narrow key type makes exhaustive height-boundary tests cheap.

| Requirements | Design mechanism | Acceptance evidence required |
| --- | --- | --- |
| RADIX-1, RADIX-2 | Compile an allocation-only binding with no copied-reference types; build/test with store and base alone. |
| RADIX-3, RADIX-4 | Transaction on object operations; caller-owned roots; persist/reload roots, root installation and abandonment without a hidden registry. |
| RADIX-5, RADIX-6 | Root top/height equality and zero-filled StoredRoot; clarify logical emptiness after removal before claiming that subcase. |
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
on both supplied store bindings, stored-node schemas are checked, the consumer
can use fixed-reference payloads, and there is no unresolved ambiguity about
copy counts, root ownership or allocation failure. This repository has no
deferred feature requirement; compaction and reclamation remain outside scope.

## Integration checks and remaining clarification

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

**Root emptiness needs requirement-owner clarification.** RADIX-5 says the root
reports whether its map is empty. The root contains only top and height;
removal retains emptied nodes, and RADIX-25 returns an equal root when an
own-transaction removal copies no node and adds no level. A parameterless query
on that unchanged value cannot distinguish one present entry from the same map
after its last entry was removed without traversing transaction-dependent nodes.
Calling an allocated-but-entryless map nonempty would silently weaken RADIX-5.

The owner must settle whether this query means the initial null-root state or
logical absence of entries, and, for the latter, the required transaction-aware
contract. The decision affects root-query API/acceptance, not the settled
retained-node removal algorithm. Include last-entry removal on an already owned
path in its acceptance case. This ambiguity blocks claiming complete RADIX-5
coverage; other operations and provider integration can proceed. No extra root
field, provider feature or changed equality rule is authorized here.
