#include <limits>
#include <map>
#include <gyldan/radix_map/runtime_radix_map.h>
#include <gyldan/radix_map/testing/model.h>
#include <gyldan/store/plain_store.h>
#include <gyldan/store/testing/shared_store.h>
#include <gyldan/testing/reason.h>
#include "allocation_probe.h"

namespace rm = gyldan::radix_map;
namespace gs = gyldan::store;
namespace gb = gyldan::base;
namespace gt = gyldan::testing;

using TestKey = rm::testing::ModelKey;
using RuntimeMap = rm::RuntimeRadixMap<gs::TestStore, TestKey, std::uint64_t>;

struct RuntimeRootOwner {
    static constexpr auto store_type = gs::ObjectType::named("rtroot");
    RuntimeMap::StoredRoot root;
};

namespace gyldan::store {
template <> struct ObjectLayout<::RuntimeRootOwner, TestStore>
    : MemberLayout<::RuntimeRootOwner, TestStore, &::RuntimeRootOwner::root> {};
} // namespace gyldan::store

TEST(RuntimeRadix, OddWidthsMaximumKeyAndRetainedSnapshots) {
    for (const std::uint64_t width : {2U, 5U, 33U, 732U}) {
        SCOPED_TRACE(width);
        const rm::NodeOptions options{.node_size = width};
        const auto max = std::numeric_limits<std::uint64_t>::max();
        const std::map<std::uint64_t, std::uint64_t> values{
            {0, 1}, {width - 1, 2}, {width, 3}, {width + 1, 4},
            {width * width - 1, 5}, {width * width, 6}, {max - 1, 7}, {max, 8},
        };
        gs::TestStore store;
        auto first = store.begin();
        auto owner = gs::TestStore::ref<RuntimeRootOwner>::create(first, [](RuntimeRootOwner &) {});
        auto root = RuntimeMap::empty(options);
        RuntimeMap::Batch initial(first, root);
        for (const auto &[key, value] : values) {
            initial.set(TestKey::at(key), value);
        }
        const auto location = initial.prepared_location(TestKey::at(max));
        auto stored = RuntimeMap::StoredRoot::prepare(first, owner.object.slot(&RuntimeRootOwner::root),
                                                      initial.prepared_root());
        root = std::move(initial).commit();
        std::move(std::get<0>(stored)).install();
        std::move(std::get<1>(stored)).install();
        const auto published = store.publish(std::move(first));
        const auto reopened = owner.ref.read(published).root.load(published, options);
        EXPECT_EQ(root, reopened);
        EXPECT_EQ(RuntimeMap::read_at(published, location, options), 8U);
        EXPECT_THROW(owner.ref.read(published).root.load(published, rm::NodeOptions{.node_size = width + 1}),
                     gb::Damaged);
        RuntimeMap::Finger finger;
        for (const auto &[key, value] : values) {
            EXPECT_EQ(RuntimeMap::find(published, reopened, TestKey::at(key)), value);
            EXPECT_EQ(finger.find(published, reopened, TestKey::at(key)), value);
        }
        auto expected = values.begin();
        RuntimeMap::for_each(published, reopened, [&](TestKey key, std::uint64_t value) {
            ASSERT_NE(expected, values.end());
            EXPECT_EQ(gb::NumberAccess::raw(key), expected->first);
            EXPECT_EQ(value, expected->second);
            ++expected;
        });
        EXPECT_EQ(expected, values.end());

        auto second = store.begin();
        auto changed = RuntimeMap::remove(second, reopened, TestKey::at(max));
        EXPECT_EQ(changed.removal, rm::Removal::removed);
        changed.root = RuntimeMap::set(second, changed.root, TestKey::at(width), 25);
        EXPECT_EQ(RuntimeMap::find(second, changed.root, TestKey::at(width)), 25U);
        EXPECT_FALSE(RuntimeMap::find(second, changed.root, TestKey::at(max)));
        EXPECT_EQ(RuntimeMap::find(published, reopened, TestKey::at(width)), values.at(width));
        EXPECT_EQ(RuntimeMap::read_at(published, location, options), 8U);
    }
}

TEST(RuntimeRadix, PreparationFailurePreservesReachableOwnedFields) {
    using Ref = gs::TestStore::fixed_ref<std::byte>;
    using Map = rm::RuntimeRadixMap<gs::TestStore, TestKey, Ref>;
    gs::TestStore store;
    gs::TestStore other;
    auto tx = store.begin();
    auto foreign_tx = other.begin();
    const auto local = Ref::allocate(tx, gb::ByteCount::bytes(8), gb::Alignment::word()).ref;
    const auto foreign = Ref::allocate(foreign_tx, gb::ByteCount::bytes(8), gb::Alignment::word()).ref;
    const auto key = TestKey::at(32);
    const auto neighbor = TestKey::at(31);
    const auto root = Map::set(tx, Map::empty(rm::NodeOptions{.node_size = 33}), key, local);
    {
        Map::Batch batch(tx, root);
        batch.set(neighbor, local);
        EXPECT_EQ(Map::find(tx, root, neighbor), std::nullopt);
        EXPECT_EQ(gt::reason_of(&gs::InvalidReference::fault, [&] { batch.set(key, foreign); }),
                  gs::ReferenceFault::wrong_transaction);
        EXPECT_THROW(batch.prepared_root(), rm::InvalidBatchUse);
    }
    EXPECT_EQ(Map::find(tx, root, key), local);
    EXPECT_EQ(Map::find(tx, root, neighbor), std::nullopt);
}

TEST(RuntimeRadix, RefusesInvalidWidthAndUnrepresentableAllocations) {
    EXPECT_THROW(RuntimeMap::empty(rm::NodeOptions{.node_size = 1}), rm::InvalidWidth);
    EXPECT_THROW(RuntimeMap::allocation_size(rm::NodeOptions{
        .node_size = std::numeric_limits<std::uint64_t>::max()}), gs::AllocationRefused);
    EXPECT_GT(RuntimeMap::allocation_size(rm::NodeOptions{.node_size = 732}),
              RuntimeMap::allocation_size(rm::NodeOptions{.node_size = 33}));
    gs::TestStore constrained(gs::AllocationLimits::bounded(gb::ByteCount::bytes(128),
                                                            gb::ByteCount::bytes(1024)));
    auto tx = constrained.begin();
    const auto root = RuntimeMap::empty(rm::NodeOptions{.node_size = 33});
    EXPECT_THROW(RuntimeMap::set(tx, root, TestKey::at(0), 1), gs::AllocationRefused);
    EXPECT_TRUE(root.is_unallocated());
}

TEST(RuntimeRadix, OrdinaryAndFingerLookupsAllocateNothing) {
    gs::TestStore store;
    auto tx = store.begin();
    const auto key = TestKey::at(732 * 732 + 6);
    const auto root = RuntimeMap::set(tx, RuntimeMap::empty(rm::NodeOptions{.node_size = 732}),
                                      key, 42);
    const auto published = store.publish(std::move(tx));
    auto writer = store.begin();
    RuntimeMap::Finger finger;
    std::uint64_t total = 0;
    bool absent = true;
    begin_allocation_probe();
    for (std::size_t i = 0; i < 100; ++i) {
        total += RuntimeMap::find(published, root, key).value_or(0);
        total += finger.find(published, root, key).value_or(0);
        const auto unchanged = RuntimeMap::remove(writer, root, TestKey::at(0));
        absent = absent && unchanged.root == root && unchanged.removal == rm::Removal::absent;
    }
    const auto attempts = end_allocation_probe();
    EXPECT_EQ(attempts, gt::AttemptCount::of(0));
    EXPECT_EQ(total, 8400U);
    EXPECT_TRUE(absent);
}
