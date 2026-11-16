# gyldan-radix-map: requirements

Status: 16 November 2026. Requirements for the first implementation.
[API.md](API.md) records selected signatures and implementation decisions;
[VALIDATION.md](VALIDATION.md) records platform evidence and limits.

## Purpose

gyldan-radix-map is a copy-on-write map keyed by a dense number: 0, 1, 2 and
upwards. It finds an entry in a fixed number of steps with no comparisons,
and it is the structure a table from an id to something is built on.

## Where it sits

- **Uses:** [gyldan-store](../../gyldan-store/dev-docs/REQUIREMENTS.md), and
  [gyldan-base](../../gyldan-base/dev-docs/REQUIREMENTS.md) directly, for
  typed numbers and the concept of one over an unsigned integer, the
  plain-value rule, the numbers with a fixed byte order and the shared error.
  Nothing else of gyldan. Of a store it needs only fixed objects, so it runs
  on a store that offers no copied objects.
- **Used by:**
  [gyldan-object-table](../../gyldan-object-table/dev-docs/REQUIREMENTS.md)
  and [gyldan-engine](../../gyldan-engine/dev-docs/REQUIREMENTS.md). See
  [the repository map](../../dev-docs/repo-map.md).
- **Rules for the code:**
  [C++ coding standards](../../dev-docs/CPP_CODING_STANDARDS.md).

## Requirements

### Written against a store

- **RADIX-1.** The map takes the store as a template parameter. It needs the
  `AllocationStore` definition only: fixed objects and transaction numbers.
- **RADIX-2.** It builds and runs, with its tests, on gyldan-store and
  gyldan-base alone.
- **RADIX-3.** Every operation takes the transaction it is done in.
- **RADIX-4.** A map is reached from its root value: the top node and the
  height. The owner keeps the root. Every operation that changes the map
  returns the new root for the owner to store.
- **RADIX-5.** A root value, with a transaction view, says whether its map is empty and gives its
  height. Two root values are equal exactly when the top node and the height
  are the same.
- **RADIX-6.** A root is kept inside an owner's object as a stored root. A
  stored root in zero-filled memory is the empty map, so a newly created
  owner holds an empty map without initialising it.
- **RADIX-7.** Every number the map keeps in a node or a stored root (a
  level, a height, an entry size, a transaction number, the record of which
  entries are present) is held in gyldan-base's numbers with a fixed byte
  order, which is big-endian (BASE-40). Nothing the map stores records a byte
  order. A caller's plain value is held as the bytes the caller gives.

### Behaviour

- **RADIX-10.** The key is a typed number over an unsigned integer, as
  gyldan-base's concept for one defines it (BASE-16). The map reads the key's
  number, and makes a key back when it visits entries, through gyldan-base's
  access type and in no other way. Every value of that integer type, zero
  included, is a key the map can hold. The map grows taller as larger keys
  are set.
- **RADIX-11.** A value is of a fixed size and is held in the leaf. It is
  plain data, or a reference of the same store, which is what gyldan-store
  lets a structure hold (STORE-16). Any value can be held, including one that
  is all zero bytes and a null reference: presence is recorded apart from the
  value.
- **RADIX-12.** It offers: find a key; set a key; remove a key; and visit
  every entry in key order.
- **RADIX-13.** A published transaction reads the map as it was when that
  transaction was published.
- **RADIX-14.** A value that is a reference is held in the leaf in the
  reference's stored form. It is given to the map, and read back from it, in
  the runtime form (STORE-17). A reference to a fixed object can be a value
  on any store; a reference to a copied object only on a store that offers
  copied objects.
- **RADIX-15.** A value that needs a stricter alignment than a word of eight
  bytes is refused at compile time. This is the plain-value rule of
  gyldan-base (BASE-50).
- **RADIX-16.** Removing a key the map does not hold returns the root
  unchanged and reports that the key was absent. It makes no call to the
  store that creates or changes anything. That holds for a key never set, a
  key larger than the map's height allows, and a key just removed.
- **RADIX-17.** A map's height is the least that holds the largest key ever
  set in it: one level for keys below the node width, two for keys below its
  square, and so on. At 64 entries a node, eleven levels hold every 64-bit
  key. Finding a key larger than the height holds gives none.
- **RADIX-18.** A level is a typed number counted from the leaves. Asking for
  the level above the highest that the key type and the node width need, or
  for the level below a leaf, is refused with a named error.

### Copying

- **RADIX-20.** A node is written once. A change copies the nodes on the path
  from the root to the entry, and leaves every other node shared with earlier
  transactions.
- **RADIX-21.** A node made in the open transaction is changed in place by
  later changes in the same transaction, and is not copied again. Each node
  records the number of the transaction that made it, and that is how the map
  knows.
- **RADIX-22.** So a transaction that changes many entries under one node
  copies that node once.
- **RADIX-23.** Within one transaction a map has one root. Two roots made in
  the same transaction, one copied from the other, are not supported.
- **RADIX-24.** A root taken from a published transaction may be the start of
  more than one map. A change through one copies the nodes it touches and
  leaves the other unaffected.
- **RADIX-25.** A set or a removal that copies no node and adds no level
  returns a root equal to the one it was given.

### Cost

- **RADIX-30.** Finding a key costs one step per level and makes no
  comparison of keys.
- **RADIX-31.** The number of entries per node is a parameter. It sets the
  trade the user of the map is making: wide nodes give fewer levels to read;
  narrow nodes copy fewer bytes per change.
- **RADIX-32.** For the same sequence of operations the map makes the same
  calls to the store.

### Damaged contents

Stored bytes that are not what the map wrote are refused with the shared
error of gyldan-base (BASE-61), each with one of its named reasons (BASE-63).

- **RADIX-40.** Each node records its level and the size of its entries,
  beside the transaction number of RADIX-21. A node that is not a node of a
  map, or is of another level or another entry size than its place requires,
  is refused as damaged when it is opened.
- **RADIX-41.** A stored root whose height is more than the key type needs, or
  whose height and top node disagree, is refused as damaged when it is read.

### Tests another repository runs

- **RADIX-50.** The test of the map against a model in memory is supplied in
  a form another repository can run on a store of its own. It is a typed test
  over worlds (TEST-2). A world names a store, which need offer no copied
  objects, and how a transaction on it is opened, published, abandoned and
  held.
- **RADIX-51.** That test asks nothing of a store beyond gyldan-store's
  definition and those four calls. It uses no counts and nothing else that
  only the test store has.

## Interface

The selected API is [API.md](API.md). Root::is_empty(view) is logical emptiness;
Root::is_unallocated() tests the initial null-root state. This keeps retained
empty nodes and equality by top/height, without adding a count to the root.

Namespace `gyldan::radix_map`. `S` is the store.

```cpp
template<class Key>
concept DenseKey = base::UnsignedTypedNumber<Key>;      // RADIX-10, BASE-16

class NodeWidth;             // typed number: entries per node, a power of two

// What a map holds as a value (RADIX-11, RADIX-14, RADIX-15) is gyldan-store's
// store::HeldValue: plain data, or S::fixed_ref<T>, or S::ref<T> where S has
// one. `Value` names the runtime form. A leaf holds it as
// store::Held<S, Value>. The map defines no concept of its own for it.
template<class S, DenseKey Key, store::HeldValue<S> Value, class Width = Width64>
class RadixMap {
public:
    class Level;             // typed number: none(), leaf(), highest(), above(), below() (RADIX-18)
    class Root;              // top node and height; copies freely
    class StoredRoot;        // load(view), store(tx, root); zero-filled is empty (RADIX-6)

    static Root empty() noexcept;

    template<class Transaction> static std::optional<Value> find(const Transaction&, Root, Key);
    template<class Transaction, class Visit> static void for_each(const Transaction&, Root, Visit&&);

    static Root    set(typename S::transaction&, Root, Key, const Value&);
    static Removed remove(typename S::transaction&, Root, Key);
};

class Root {                 // RADIX-5
public:
    template<class View> bool is_empty(const View&) const;
    bool is_unallocated() const noexcept;
    Level height() const noexcept;
    friend bool operator==(const Root&, const Root&) noexcept;
};

enum class Removal { removed, absent };      // absent: the root is unchanged and nothing was copied (RADIX-16)
struct Removed { Root root; Removal removal; };

enum class LevelFault { above_highest, below_leaf };
class InvalidLevel : public std::logic_error {
public:
    LevelFault fault() const noexcept;
};
```

Damaged contents are refused with `base::Damaged` and one of its reasons:

| Reason | What the map found |
| --- | --- |
| `unknown_kind` | Something that is not a node of a map |
| `inconsistent` | A node of another level or entry size than its place requires; a stored root whose height and top node disagree |
| `invalid_value` | A stored root with a height the key type cannot need |

The model test of RADIX-50 is exported in include/gyldan/radix_map/testing/model.h:

```cpp
namespace gyldan::radix_map::testing {

// What the test asks of a world: `World::store`, a store::AllocationStore, and
// a way to open, publish, abandon and hold a transaction on it, as the plain
// store of gyldan-store offers one: begin(), publish(transaction&&),
// abandon(transaction&&) and latest().
template<store::StoreWorld World> class MapAgainstModel; // typed suite over worlds (TEST-2)

}
```

## Tests required

All on the plain store and the test store. The owner also selected the
shared-pointer AllocationStore test binding (SharedStore) for the reusable
model suite and fixed-reference payload cases. Its runtime ownership is
heap-only; persistent node/StoredRoot restrictions remain unchanged. See the
design's shared-pointer binding section for construction/destruction rules.

- Against a model in memory, for random sets and removals over many
  transactions, with every published transaction still reading what it held,
  and the open transaction finding each of its own sets and removals at once.
  This is the model test of RADIX-50: it is written over a world, and is run
  here in a world for each of the two stores.
- RADIX-51: the model test builds in a world whose store offers fixed
  objects, transaction numbers and the four calls, and nothing more.
- RADIX-7: a stored root and a node that hold known numbers have them in
  their bytes most significant first.
- A key type that is not a typed number over an unsigned integer is refused
  at compile time (RADIX-10).
- Heights that grow as keys grow, from key zero up to the largest key: after
  each set the height is the least that holds the key (RADIX-17), and a key
  beyond the height is not found.
- The levels: each refusal of RADIX-18.
- A value of all zero bytes is found, and is distinct from no value.
- A map whose value is a reference to a fixed object: set, found equal to
  what was set, replaced and removed, with a null reference found and
  distinct from no value.
- Cost, using the test store's counts: RADIX-20 to RADIX-22 hold exactly. A
  second set under a node the transaction already made creates nothing and
  returns a root equal to the one before (RADIX-25).
- Removing a key never set, a key beyond the map's height and a key just
  removed: each reports absent, returns the same root and creates and changes
  nothing (RADIX-16).
- Two maps started from one published root: changes through each are not
  seen through the other or through the published transaction (RADIX-24).
- Root values: equality, height and emptiness (RADIX-5). A map kept in a
  stored root inside an owner object that was created zero-filled (RADIX-6).
- An abandoned transaction's changes are seen by no one.
- A failed creation at each point of a set leaves the map as it was.
- Every case of RADIX-40 and RADIX-41 is refused with its reason.
- The compile-time refusal of RADIX-15.

## Out of scope

- Keys that are not dense numbers:
  [gyldan-bplus-tree](../../gyldan-bplus-tree/dev-docs/REQUIREMENTS.md).
- Handing out the numbers used as keys.

## Settled choices

Choices that need no further decision.

- **A node has 64 entries** unless the user of the map says otherwise.
- **A node that removal empties stays,** as an empty node.

## Open decisions

None.
