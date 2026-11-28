# gyldan-radix-map

Header-only C++23 copy-on-write radix map for typed unsigned keys. The default
node width is 64. It uses only gyldan-base and gyldan-store in production and
requires **AllocationStore only**. Production nodes use the supplied store's
fixed segment-pointer references; tests also run on plain, checking and
shared-pointer stores. See [API](dev-docs/API.md), [design](dev-docs/DESIGN.md),
[probe comparison](dev-docs/DESIGN_READINESS.md) and [validation](dev-docs/VALIDATION.md).

Future space/time tradeoffs and their proposed journal-replay evaluation are
recorded in [Optimization and replay](dev-docs/OPTIMIZATION_AND_REPLAY.md).

```cpp
#include <gyldan/radix_map/radix_map.h>
#include <gyldan/store/testing/shared_store.h>

class Slot : public gyldan::base::TypedNumber<Slot, std::uint64_t> {
public:
    static constexpr Slot at(std::uint64_t key) noexcept { return Slot(key); }
private:
    friend struct gyldan::base::NumberAccess;
    constexpr explicit Slot(std::uint64_t key) noexcept : TypedNumber(key) {}
    static constexpr Slot from_representation(std::uint64_t key) noexcept { return at(key); }
};

using S = gyldan::store::testing::SharedStore;
using Word = gyldan::base::Fixed<gyldan::base::WireU64>;
using Map = gyldan::radix_map::RadixMap<S, Slot, Word>;
S store;
auto writer = store.begin();
auto root = Map::set(writer, Map::empty(), Slot::at(7), Word{std::uint64_t{42}});
auto snapshot = store.publish(std::move(writer));
// Map::find(snapshot, root, Slot::at(7))->value() == 42
```

## Runtime node sizes

`RuntimeRadixMap` uses a node size supplied by its owner. Sizes of two or more
are supported within the store's allocation limit, including odd sizes. The
owner passes the size from its working-copy metadata when it opens the root.

```cpp
#include <gyldan/radix_map/runtime_radix_map.h>

using Radix = gyldan::radix_map::RuntimeRadixMap<S, Slot, Word>;
const gyldan::radix_map::NodeOptions options{.node_size = 33};
auto root = Radix::empty(options);
// When reopening a persisted root:
// auto root = stored_root.load(snapshot, options);
```

`Radix::allocation_size(options)` reports the maximum node payload for the
selected key and value types. Each allocation records its width and validates
it against the reopened root's options. Batches prepare all typed field
assignments before installing them, and published nodes are copied before
changes. See the [runtime API](dev-docs/API.md#runtime-node-sizes).

## Behavior

Keep the returned root after every set/remove. A published root is immutable;
new transactions copy touched old nodes and share untouched subtrees. A node
already created in the writer is reused. Each logical map has one working root;
copying an already mutable root does not create an independent branch. Start
independent maps from a published root instead.

Presence is separate from value, so zero values and null references are present
values. Removing an absent key changes no root and makes no allocation/write
request. Empty nodes and the previous height remain after deletion.
`root.is_unallocated()` tests a null top; `root.is_empty(view)` tests logical
emptiness. Root equality compares only top reference and height.

The owner controls transactions and persistence. `Map::StoredRoot` is a zero-null
16-byte stored top/height, with load(view) and store(tx, root). Use it in a
StoreObject owner with a lawful ObjectLayout; MemberLayout supports its cloning.
No map-owned root slots, ID allocator, segment registry or publication mechanism
is introduced.

Values follow store HeldValue/Held. Plain payload bytes, including padding, are
preserved in storage; reference payloads use stored references and semantic
load/assignment. Node metadata and presence words are big-endian Fixed fields.
Stored schemas keep the existing address-free, trivially-destructible rules.
The shared-pointer test binding changes runtime ownership only.

`Width2`, `Width4` and `Width64` are supplied width policies. Another policy
provides a constexpr `NodeWidth value = NodeWidth::entries(power_of_two)`.
Levels derive from key representation and width; 64-way 64-bit keys need at
most eleven levels. Find performs at most one bounded allocation read per level without
allocating or comparing stored keys. Ordered traversal uses bounded recursion.

The macOS probe's top-down path copying and old-root growth order are retained.
Leaf value/presence changes use prepared writes; copied/missing paths remain
unreachable until linked. Allocation or preparation failure leaves the working
map unchanged, although unreachable private allocations can remain until
abandonment. Traversal callbacks must not mutate the map or end its view.

GCC 14 currently rejects std::bit_cast results whose type deletes both copy and
move constructors. Such an unusual trivially-copyable payload is supported on
the tested Clang/MSVC implementations; CMake reports the GCC capability skip
explicitly. Ordinary plain values, including values without a default
constructor, run on every tested platform.

## Build and test

```cmake
find_package(gyldan-radix-map CONFIG REQUIRED)
target_link_libraries(my_target PRIVATE gyldan::radix_map)
```

Install dependencies or supply the workspace root explicitly. Presets enable
pinned GoogleTest fetching for development.

```console
cmake --preset debug -DGYLDAN_DEPENDENCY_ROOT=..
cmake --build --preset debug
ctest --preset debug
gyldan-gci --repo gyldan-radix-map --dependency gyldan-base=gyldan-base --dependency gyldan-store=gyldan-store --dependency gyldan-testing=gyldan-testing --platforms rpi,win11-x64-ntfs,win10-x64-ntfs,macos-arm,macos-x86,wsl-gcc,wsl-clang --parallel
```

The exported GoogleTest `testing/model.h` suite runs through StoreWorld's four
lifecycle calls, without counters. It works with base/store and GoogleTest
alone. Set GYLDAN_RADIX_MAP_USE_TESTING_SUPPORT=OFF for this standalone mode.
Optional gyldan-testing adds extended diagnostics, source/isolated-header checks
and source/installed/standalone consumer checks. `testing/inspect.h` provides
optional node/path inspection for corruption and cost tests.
