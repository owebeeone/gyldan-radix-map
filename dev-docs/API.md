# Implemented radix-map API

16 November 2026. These signatures and decisions supersede earlier proposed
spellings and mutation-order sketches. They retain the macOS probe's core
algorithm while binding it to the implemented base/store contract.

Namespace gyldan::radix_map, target gyldan::radix_map, C++23, header-only.

17 November addition for grow-list: `Map::Batch` prepares multiple `set`
operations atomically before installing changes to transaction-owned nodes.
Construction takes `(tx, root)`; call `set(key,value)` for each change, then
`std::move(batch).commit()` to install without throwing and obtain the new root.
Dropping a batch leaves old working and published roots unchanged, although
unreachable fixed allocations may remain. Paths shared within a batch are
prepared once. The batch installs only the final prepared write for each
branch link, leaf entry, and presence word. A failed or committed batch rejects
further preparation and inspection with the named `InvalidBatchUse` reasons.
Preparation and inspection check writer liveness before consulting the batch
mirrors. No writer/root mutation or transaction closure may interleave
preparation and commit.
Commit is single-use, like Store field tokens.

`prepared_root()` is for preparing the owner's publication fields, not for
lookup or publication before commit. `Map::StoredRoot::prepare(tx, field,root)`
returns two prepared Store tokens for a nested StoredRoot field. Prepare these
before committing the batch, then install the node and height tokens without
a fallible step. This uses Store's validated `FieldSlot::member` accessor.
Plain versus semantic value codecs are distinguished by whether their held
and runtime types are identical, so custom Store HeldValue codecs can hold
inline data and real stored references. Node admissibility is unchanged.
For removal, a custom semantic codec specializes
`gyldan::radix_map::EmptySlot<S, Value>` with `static Value make()`. The value
returned by `make()` must encode as an all-zero held slot through the Store
binding. Plain values and Store reference families have default implementations.
Presence is independent of that representation, so an occupied zero value or
null reference remains a valid entry.

`Map::Location` is a runtime `LeafLocation` (physical fixed leaf reference plus
typed slot index), explicitly inadmissible as persistent plain data.
`Batch::prepared_location(key)` supplies a locator for an occupied slot in a
prepared leaf; absent/unprepared slots raise `key_not_prepared`. Only use it
after successful commit. `Map::read_at(view,location)` validates and borrows
that physical leaf slot without traversing the radix tree. Owners persist the
reference/index through their Store fields and must keep the referenced entry
immutable while relying on its locator. A locator selects a physical version,
not a logical key's future replacement. It can retain an old leaf after other
keys cause path copying.

```cpp
template<store::AllocationStore S, DenseKey Key, store::HeldValue<S> Value,
         class Width = Width64>
class RadixMap;
```

DenseKey is base UnsignedTypedNumber. Keys range over their complete unsigned
representation, including zero. Key extraction/reconstruction uses NumberAccess.
The implementation supports standard unsigned representations through 64 bits.
Width is a type policy with static constexpr NodeWidth value. It is not a
nonstructural typed-number object passed as a C++ non-type template argument.

## Roots and operations

Map::Root copies freely, contains only a runtime fixed top reference and Level,
and compares exactly those two fields. Empty/null roots are initially
unallocated. **Logical emptiness is transaction-aware**; no count field or
post-removal root collapse is introduced.

```cpp
static Root empty() noexcept;
Level Root::height() const noexcept;
bool Root::is_unallocated() const noexcept;
template<class View> bool Root::is_empty(const View&) const;

template<class View> static bool is_empty(const View&, const Root&);
template<class View> static std::optional<Value> find(const View&, const Root&, Key);
template<class View, class Visit> static void for_each(const View&, const Root&, Visit&&);
static Root set(S::transaction&, const Root&, Key, const Value&);
static Removed remove(S::transaction&, const Root&, Key);
// Removed { Root root; Removal removal; }   removed / absent
```

The last-entry deletion leaves an allocated, logically empty root at its old
height. Logical emptiness may visit retained empty nodes. It is not a constant
time live-entry count. Reading through a closed writer is refused even if the
root is unallocated. An out-of-height lookup checks a non-null top before
returning absent, so a foreign/damaged root is not hidden by that shortcut.

Map::StoredRoot is a 16-byte, standard-layout, trivially-destructible stored
record: eight-byte stored fixed reference, then eight-byte Fixed height.
It has load(view) and store(tx, root), retaining the probe's load/store names
with explicit view/transaction. Zero-filled storage loads an empty root.
Loading validates height/nullness and opens a non-null top to validate its
recorded level. MemberLayout can clone it lawfully inside an owner object.
The generic map supplies no generation-specific root-slot helpers.

## Nodes, reads and copying

Branches and leaves have separate C++ schemas. Both use the provider object
tag "radix"; their canonical 32-byte header carries a distinct kind word,
level, entry size and creating transaction number. A single read_bytes access
admits the complete bounded allocation. The map copies/validates its header,
checks exact extent/alignment, then interprets the already-constructed node
body. Even the unchecked plain provider cannot make a too-short allocation
look like a full header. No separate typed-prefix read is needed. Provider
domain/lifetime/admission failures propagate unchanged.

Branches contain W stored fixed byte references. Leaves contain ceil(W/64)
presence words and W store::Held<S, Value> entries. Default 64-way branch size
is 544 bytes; a leaf of eight-byte held values is 552 bytes. Plain slots use
proper C++ aggregate/subobject construction without requiring user default
constructors, then zero their representation before becoming present.
Reference slots use their provider's real stored-reference construction.
Map copying loads/reassigns held references semantically, never memcpy-copies
a complete reference-bearing node. Absent slots are zeroed on removal.

The probe's allocation sequence is selected: grow the old-root spine first,
then allocate/copy the changed path top-down. Leaf value and bitmap assignments
are both prepared before either is installed. While unwinding, the changed
subtree remains unreachable until the first reachable own parent's edge is
installed. After that installation higher edges are unchanged, so no further
fallible assignment is needed. With valid roots/providers this gives the
required strong logical failure guarantee without a new batch manager.
It deliberately supersedes DESIGN's earlier bottom-up allocation sketch.

Read and traversal borrows follow STORE-15. One mutable working root per map
remains a precondition; branching mutable roots is unsupported. Snapshot roots
may seed independent maps, including two maps in a later single transaction.
Visit callbacks can throw but must not mutate the map or end its transaction.

## Errors and test boundary

InvalidLevel::fault(): above_highest / below_leaf.
InvalidWidth::fault(): not_a_power_of_two / too_small.
base::Damaged::reason(): unknown_kind for a non-node kind; inconsistent for
level/entry-size/root disagreement; invalid_value for excessive height,
invalid creation stamps, unused presence bits or out-of-key-space top digits;
cut_short for an allocation too short to contain the node header.
Provider domain/lifetime/no-object/admission failures retain their errors.

The GoogleTest MapAgainstModel suite is exported in testing/model.h and uses
only StoreWorld lifecycle plus AllocationStore. Plain, TestStore and SharedStore
run the same model. Counters/path inspection/corruption fixtures are separate.
The minimal build requires only base/store plus external GoogleTest; extended
self-tests optionally use gyldan-testing. Neither production code nor the model
suite names a concrete generation, segment allocator or file implementation.

The tested GCC 14 bit_cast implementation cannot return a trivially-copyable
class with both copy/move constructors deleted. The capability test is explicit
and skipped there, rather than adding C++ preprocessor branches or weakening
the common plain-value concept. The optional-value construction path works on
the tested Clang/MSVC toolchains. See VALIDATION.md for actual runs and scope.
## Runtime node sizes

`<gyldan/radix_map/runtime_radix_map.h>` exports `NodeOptions` and
`RuntimeRadixMap<S, Key, Value>`. Construct an empty map with
`Map::empty(NodeOptions{.node_size = width})`. Reopen a persisted root with
`stored_root.load(view, options)`. Node sizes start at two. Calculate the
largest allocation with `Map::allocation_size(options)` before accepting a
size for a specific store or segment.

The runtime working-copy format stores five big-endian words in every node.
They record kind, level, creation revision, node size, and entry size. A branch
then holds exactly `node_size` stored child references. A leaf holds
`ceil(node_size / 64)` presence words followed by exactly `node_size` stored
entries. The root's loaded options determine the expected node size. A stored
width or shape mismatch is damaged data.

The map uses quotient and remainder in the chosen radix, including widths
that are not powers of two. It stops multiplying its divisors at the key type's
maximum and bounds the high digit during ordered traversal. Prepared batches
share paths across operations and defer changes to existing owned nodes until
commit. `read_at(view, location, options)` reads a retained leaf location with
the same node size. For store owners exposing `tree_layout()`, the overloads
without options use the owner's radix node size.
