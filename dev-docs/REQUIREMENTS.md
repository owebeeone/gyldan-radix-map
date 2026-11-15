# gyldan-radix-map: requirements

Status: 16 November 2026. Requirements, with proposed interfaces. A signature
marked *proposed* is a starting point for review, not a decision.

## Purpose

gyldan-radix-map is a copy-on-write map keyed by a dense number: 1, 2, 3 and
upwards. It finds an entry in a fixed number of steps with no comparisons,
and it is the structure a table from an id to something is built on.

## Where it sits

- **Uses:** [gyldan-store](../../gyldan-store/dev-docs/REQUIREMENTS.md), and
  nothing else of gyldan. It needs only fixed objects, so it runs on a store
  that offers no copied objects.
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
- **RADIX-2.** It builds and runs, with its tests, on gyldan-store alone.
- **RADIX-3.** Every operation takes the transaction it is done in.
- **RADIX-4.** A map is reached from its root value: the top node and the
  height. The owner keeps the root. Every operation that changes the map
  returns the new root for the owner to store.

### Behaviour

- **RADIX-10.** The key is a typed number over an unsigned integer. The map
  holds any key up to the largest its height allows, and grows taller as
  larger keys are set.
- **RADIX-11.** A value is plain data of a fixed size, held in the leaf. Any
  value can be held, including one that is all zero bytes: presence is
  recorded apart from the value.
- **RADIX-12.** It offers: find a key; set a key; remove a key; and visit
  every entry in key order.
- **RADIX-13.** A published transaction reads the map as it was when that
  transaction was published.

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

### Cost

- **RADIX-30.** Finding a key costs one step per level and makes no
  comparison of keys.
- **RADIX-31.** The number of entries per node is a parameter. It sets the
  trade the user of the map is making: wide nodes give fewer levels to read;
  narrow nodes copy fewer bytes per change.
- **RADIX-32.** For the same sequence of operations the map makes the same
  calls to the store.

## Interface (proposed)

Namespace `gyldan::radix_map`. `S` is the store.

```cpp
template<class Key>
concept DenseKey = /* a typed number over an unsigned integer */;

class Level;                 // typed number: none(), leaf(), above()
class NodeWidth;             // typed number: entries per node, a power of two

template<class S, DenseKey Key, base::PlainValue Value, NodeWidth Width = NodeWidth::standard()>
class RadixMap {
public:
    class Root;              // top node and height; copies freely
    class StoredRoot;        // its form inside an object: get(), assign(tx, root)

    static Root empty() noexcept;

    template<class Transaction> static std::optional<Value> find(const Transaction&, Root, Key);
    template<class Transaction, class Visit> static void for_each(const Transaction&, Root, Visit&&);

    static Root    set(typename S::transaction&, Root, Key, const Value&);
    static Removed remove(typename S::transaction&, Root, Key);
};

enum class Removal { removed, absent };
struct Removed { Root root; Removal removal; };
```

## Tests required

All on the plain store and the test store.

- Against a model in memory, for random sets and removals over many
  transactions, with every published transaction still reading what it held.
- Heights that grow as keys grow, up to the largest key.
- A value of all zero bytes is found, and is distinct from no value.
- Cost, using the test store's counts: RADIX-20 to RADIX-22 hold exactly.
- An abandoned transaction's changes are seen by no one.
- A failed creation at each point of a set leaves the map as it was.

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
