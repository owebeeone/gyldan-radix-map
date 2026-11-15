# gyldan-radix-map design

Status: 16 November 2026. Implementation design; no implementation or runtime
validation is claimed. [Requirements](REQUIREMENTS.md) are authoritative.
Exact new API spellings and the value-storage policy below are design proposals.
The default width and retention of emptied nodes are already settled.

## Responsibility and boundary

This repository implements a persistent map from a typed unsigned number to a
fixed-size value. It owns radix traversal, node layout, path copying, presence,
ordered visitation and root representation. Its caller owns the root and the
transaction lifecycle. It does not assign IDs, publish transactions, allocate
segments, interpret database objects, access files or reclaim storage.

The only production Gyldan dependency is
[gyldan-store](../../gyldan-store/dev-docs/REQUIREMENTS.md), using its
`AllocationStore` interface. Base concepts and semantic storage types are
obtained through that contract; no new direct dependency is introduced.
The map requires no copying references. In particular, the
[object table](../../gyldan-object-table/dev-docs/REQUIREMENTS.md) can build a
copying store above this map without a cycle. The other direct consumer is the
[engine](../../gyldan-engine/dev-docs/REQUIREMENTS.md).

Tests instantiate the identical templates over store's plain and checking
stores, using GoogleTest and the test-only helpers from gyldan-testing. No
generations, mapped-space or database implementation is needed to build or
test this repository. The future implementation agent may change this member's
headers, tests and build metadata; provider or consumer changes require
coordination. This design task changes only this member's documentation.

## Contracts

### Key, width and values

`DenseKey` is a semantic unsigned quantity. Its access policy supplies the bit
width and radix digits without exposing an untyped integer in the map's public
interface. It also reconstructs a key from traversal digits. `Level`,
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

The introductory examples use positive dense IDs; RADIX-10 permits any value
of the supplied unsigned key type. Therefore zero is an ordinary key if that
type permits it. ObjectId owns its exclusion of zero; radix does not acquire
the object table's null-ID convention.

The proposed `Value` is the freely copyable runtime result, satisfying the
base plain-value concept. A value's all-zero representation is valid and is
not an absence marker. A separate storage policy defines its fixed-size,
address-free `StoredValue` and transaction-aware load, prepare-store and
clone operations. This policy is necessary because a runtime fixed reference
may contain process-local state and cannot be copied into persistent bytes.

Two policies are required initially:

- A plain-field policy for explicitly declared canonical fields. Numeric
  fields use the store's big-endian stored types; opaque byte arrays preserve
  their bytes. Padding is zeroed, never copied from an arbitrary host object.
- A fixed-reference policy for object-table locations. A leaf slot is an
  `S::stored_fixed_ref<T>` and loading it produces `S::fixed_ref<T>`. Cloning
  loads the runtime reference from its old holder and assigns it to its new
  holder. It never byte-copies a relative or noncopyable stored reference.

The policy is a template collaborator; the exact added template/traits spelling
is provisional. It may not introduce model or segment knowledge. Invalid
value data is rejected during preparation. Installation into a validated
writable holder must not allocate or throw. This does not claim all arbitrary
trivially copyable C++ objects have a portable raw-byte representation.

### Root and transaction use

`Root` contains a runtime fixed reference to the top node and a typed height.
It is freely copyable; an empty root has a null reference and `Level::none()`.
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
their shared own-transaction nodes in place. Branching from an older published
root requires a new transaction, not two working roots in one transaction.

The empty root is immutable, but removal of the last entry does not restore
it: the existing allocated root and its height remain. This implements the
settled rule that emptied nodes stay.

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
encoded heights, node tags or presence fields are reported through the common
stored-damage error, with a named reason. Runtime contract errors use named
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
| `key_traits.h` | DenseKey adaptation, width, level and typed digit operations. |
| `value_storage.h` | Canonical plain fields and fixed-reference storage policies. |
| `nodes.h` | Branch/leaf schemas, stored creation stamps and presence bitmap. |
| `root.h` | Runtime and stored roots, validation and lifetime documentation. |
| `read.h` | Nonallocating find and bounded-stack ordered traversal. |
| `mutate.h` | Path preparation, deterministic allocation and no-fail installation. |
| `radix_map.h` | Public type and forwarding operations. |

A branch stores its creating transaction number and `W` stored fixed child
references. A leaf stores its creating transaction number, a `W`-bit presence
bitmap and `W` stored value slots. Branch versus leaf is established by the
remaining level and distinct provider object-type tags. There are no parent
pointers, linked leaves, embedded root owners or node-local locks.

Each allocation starts zero-filled. Constructors do not hide stores to
published memory. Header fields, bitmap words and canonical numeric value
fields use declared big-endian representations. Fixed-reference encodings are
owned by the provider. Node copying is field-wise through the storage policies;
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
   Copy old child/value fields through their semantic policies. Every new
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

Let `H` be the current height, `T` the stored transaction-stamp width, `P` the
stored child-reference width, `V` the value slot width, and `A` the declared
node alignment. Define `round_A(x)` as layout rounding, with padding zeroed:

- Branch bytes: `N = round_A(T + W*P)`.
- Leaf bytes: `L = round_A(T + ceil(W/8) + W*V)`.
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

For the illustrative shipping binding `W=64`, `T=P=V=8`, `A=8`, branches are
520 bytes and leaves 528 bytes. A maximum-height 64-bit existing-key change
copies at most 5,728 node bytes. These are layout calculations, not measured
performance or a promise about every store binding. The object table adds its
object header/body bytes and provider allocation overhead to this bound.

All allocation and field-initialization order follows the numeric path and
the fixed algorithm above. It does not depend on addresses, hash iteration,
clock time, thread scheduling, callback allocation or error strings. Changing
width/value schema/algorithm can change the representation and therefore
requires the integrating owner to treat it as a layout change.

## Acceptance and requirement coverage

GoogleTest typed tests run against both the plain and checking store. A small
ordered in-memory model is the oracle; it is not the implementation under
test. Keep a root for every published transaction and check all of them after
later changes. A narrow key type makes exhaustive height-boundary tests cheap.

| Requirements | Design mechanism | Acceptance evidence required |
| --- | --- | --- |
| RADIX-1, RADIX-2 | Allocation-only fixed references; no external storage concepts. | Compile an allocation-only traits binding that intentionally has no copied-reference types; build/test with store only. |
| RADIX-3 | Transaction on every operation and stored assignment. | Compile-time rejection of transaction-free calls; checking-store wrong-domain/expired-access failures. |
| RADIX-4 | Caller-owned runtime/stored root; returned root on every mutation. | Persist/reload roots; root installation and abandonment fixture; no hidden root registry. |
| RADIX-10 | Typed digits, dynamic height, bounded partial top digit. | Values around every power-of-width boundary, zero where allowed, narrow-key exhaustive range and maximum 64-bit key. |
| RADIX-11 | Separate presence bitmap and explicit value storage policy. | All-zero payload differs from absent; integer wire-byte fixtures; fixed-reference payload relocation and clone tests. |
| RADIX-12 | Find/set/remove and ascending traversal. | Random operation sequences versus ordered model, callback order, exception propagation and absent removal. |
| RADIX-13 | Earlier roots retain immutable nodes. | Verify every published root after each commit, remove and aborted transaction. |
| RADIX-20 | Path-only copying and sharing of off-path nodes. | Checking-store allocation/type counts and unchanged off-path references; immutable-byte guards. |
| RADIX-21, RADIX-22 | Transaction stamps and own-path in-place updates. | Count exact copies once per touched older node; repeat updates under shared ancestors; provider integration across allocation rollover. |
| RADIX-23 | One working root; argument copies are aliases, not branches. | Owner fixture always replaces root; explicit misuse example and checked lineage detection where supplied by the owner. |
| RADIX-30 | Digit indexing only. | Count one readonly access per visited level; instrument key type with no ordering comparison available; successful find allocates no memory. |
| RADIX-31 | Compile-time width and distinct node type. | Run widths 2, 4 and 64, invalid-width compile checks, partial top levels and layout-size assertions. |
| RADIX-32 | Fixed allocation/initialization order and canonical bytes. | Same operation trace twice has identical logical allocation trace and normalized node bytes; replay with different host addresses. |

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

1. Agree the proposed value-storage policy and prepared-write guarantees with
   store and object-table owners. Record exact types in their implementation
   headers without changing the dependency direction.
2. Implement typed keys/widths and root/node schemas, size checks, endian
   fixtures and allocation-only compilation tests.
3. Implement readonly lookup and ordered visitation against handcrafted nodes,
   including malformed root and partial-top-digit tests.
4. Implement set with a bounded preparation plan, path copies and root growth.
   Add exact allocation counts and failure injection before optimizing.
5. Implement retained-node remove, multi-transaction random model tests,
   reference payloads, abandonment and deterministic trace comparisons.
6. Supply the object-table integration fixture and validate node-byte bounds.
   The generations integration owner must close the rollover issue below
   before claiming the production store meets RADIX-21.

Completion means every first-build requirement in the coverage table passes
on both supplied store bindings, stored-node schemas are checked, the consumer
can use fixed-reference payloads, and there is no unresolved ambiguity about
copy counts, root ownership or allocation failure. This repository has no
deferred feature requirement; compaction and reclamation remain outside scope.

## Integration finding

Shared [cost checks](../../dev-docs/DESIGN_RATIONALE.md#cost-and-verification)
and [deterministic replay rationale](../../dev-docs/DESIGN_RATIONALE.md#deterministic-working-copies)
apply to the traversal, copying and canonical layout defined above.

**Confirmed integration conflict: sealing versus in-place transaction edits.**
RADIX-21 requires a node created in the open transaction to remain editable in
place. GEN-90 through GEN-92 require allocation rollover to seal the previous
segment permanently. A later operation can revisit an own-transaction node
in that now-sealed segment; even preparing allocations for the current
operation can cause rollover. A transaction stamp alone does not prove that
the physical location remains writable. The allocation-only provider must
resolve this while preserving both requirements, or the project must explicitly
reconcile them. Copying own-transaction nodes again, silently limiting transaction
size, or writing into sealed memory is not a resolution authorized here.

The provider/coordination disposition belongs in
[dependency contracts](../../dev-docs/DEPENDENCY_CONTRACTS.md). This does not
block implementing and testing the map over the plain/checking stores, but it
does block claiming that its production generations binding satisfies the
same copy-once guarantee until that disposition is implemented and tested.
The small feasibility test is: create a leaf, force base-store segment rollover,
then set another entry in that same leaf before committing; assert no second
leaf copy and no write to a sealed segment.
