#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <map>
#include <random>
#include <string_view>
#include <thread>
#include <gyldan/radix_map/testing/model.h>
#include <gyldan/radix_map/testing/inspect.h>
#include <gyldan/store/plain_store.h>
#include <gyldan/store/testing/shared_store.h>
#include <gyldan/testing/reason.h>
#include <gyldan/testing/worlds.h>
#include "allocation_probe.h"

namespace rm = gyldan::radix_map;
namespace gs = gyldan::store;
namespace gb = gyldan::base;
namespace gt = gyldan::testing;

struct PlainWorld : gs::BasicWorld<gs::PlainStore> {
    static constexpr std::string_view name = "Plain";
};

struct CheckedWorld : gs::BasicWorld<gs::TestStore> {
    static constexpr std::string_view name = "Checked";
};

struct SharedWorld : gs::BasicWorld<gs::testing::SharedStore> {
    static constexpr std::string_view name = "Shared";
};

using Worlds = gt::WorldList<PlainWorld, CheckedWorld, SharedWorld>;
static_assert(gs::AllocationStore<SharedWorld::store> && !gs::CopyingStore<SharedWorld::store>);

namespace gyldan::radix_map::testing {
INSTANTIATE_TYPED_TEST_SUITE_P(Providers, MapAgainstModel, ::Worlds, gt::WorldNames);
}

using TestKey = rm::testing::ModelKey;
using TestPayload = rm::testing::ModelValue;
using TestMap = rm::RadixMap<gs::TestStore, TestKey, TestPayload>;

struct InlineValue {
    std::uint64_t number;
    friend bool operator==(InlineValue, InlineValue) = default;
};

struct StoredInlineValue {
    gb::Fixed<gb::WireU64> number{};

    void install(InlineValue value) noexcept {
        number = value.number;
    }
};

namespace gyldan::store {
template <> struct FieldValue<::StoredInlineValue> {
    using type = ::InlineValue;
};

template <class S> struct ValueBinding<::InlineValue, S> {
    using held = ::StoredInlineValue;
    using read = ::InlineValue;

    template <class View> static read read_value(const View &, const held &value) {
        return {value.number.value()};
    }
};
} // namespace gyldan::store

namespace gyldan::radix_map {
template <class S> struct EmptySlot<S, ::InlineValue> {
    static InlineValue make() {
        return {0};
    }
};
} // namespace gyldan::radix_map

TEST(Radix, RemovesCustomInlineValueWithoutValueNull) {
    using Map = rm::RadixMap<gs::TestStore, TestKey, InlineValue>;
    using Inspect = rm::testing::Inspect<Map>;
    gs::TestStore store;
    auto initial = store.begin();
    const auto key = TestKey::at(0);
    const auto neighbor = TestKey::at(1);
    auto root = Map::set(initial, Map::empty(), key, InlineValue{42});
    root = Map::set(initial, root, neighbor, InlineValue{0});
    const auto published = store.publish(std::move(initial));
    EXPECT_EQ(Map::find(published, root, key), InlineValue{42});

    auto writer = store.begin();
    const auto removed = Map::remove(writer, root, key);
    ASSERT_EQ(removed.removal, rm::Removal::removed);
    EXPECT_FALSE(Map::find(writer, removed.root, key));
    EXPECT_EQ(Map::find(writer, removed.root, neighbor), InlineValue{0});
    const auto bytes = Inspect::top(removed.root).read_bytes(writer);
    constexpr auto offset = offsetof(Inspect::Leaf, entries);
    for (const auto byte : bytes.subspan(offset, sizeof(StoredInlineValue))) {
        EXPECT_EQ(byte, std::byte{});
    }
    const auto repeated = Map::remove(writer, removed.root, key);
    EXPECT_EQ(repeated.removal, rm::Removal::absent);
    EXPECT_EQ(repeated.root, removed.root);
    const auto after = store.publish(std::move(writer));
    EXPECT_FALSE(Map::find(after, removed.root, key));
    EXPECT_EQ(Map::find(published, root, key), InlineValue{42});
}

static TestPayload payload(TestKey key) {
    return {gb::NumberAccess::raw(key), std::uint64_t{8}};
}

template <class W> struct RootOwner {
    using Map = rm::RadixMap<typename W::store, TestKey, TestPayload>;
    typename Map::StoredRoot root;
};

namespace gyldan::store {
template <class W>
struct ObjectLayout<::RootOwner<W>, typename W::store>
    : MemberLayout<::RootOwner<W>, typename W::store, &::RootOwner<W>::root> {};
} // namespace gyldan::store

template <class W> class Roots : public ::testing::Test {};

GYLDAN_WORLD_TESTS(Roots, Worlds);

TYPED_TEST(Roots, StoredZeroRootPublishReloadAndClone) {
    using S = typename TypeParam::store;
    using Map = typename RootOwner<TypeParam>::Map;
    using Owner = RootOwner<TypeParam>;
    using OwnerRef = typename S::template fixed_ref<Owner>;
    static_assert(gb::StoreObject<typename Map::StoredRoot>);
    static_assert(sizeof(typename Map::StoredRoot) == 16);
    S store;
    auto tx = store.begin();
    auto owner = OwnerRef::create(tx);
    EXPECT_TRUE(owner.ref.read(tx)->root.load(tx).is_unallocated());
    const auto key = TestKey::at(gb::NumberAccess::raw(rm::NodeWidth::standard()));
    auto root = Map::set(tx, Map::empty(), key, payload(key));
    owner.object.with_object([&](auto &object) { object.root.store(tx, root); });
    const auto view = store.publish(std::move(tx));
    const auto loaded = owner.ref.read(view)->root.load(view);
    EXPECT_EQ(loaded, root);
    EXPECT_EQ(Map::find(view, loaded, key), payload(key));
    auto writer = store.begin();
    auto copied = OwnerRef::copy(writer, *owner.ref.read(view));
    EXPECT_EQ(std::memcmp(copied.ref.read(writer), owner.ref.read(view), sizeof(Owner)), 0);
    EXPECT_EQ(copied.ref.read(writer)->root.load(writer), root);
    const auto *bytes = reinterpret_cast<const std::byte *>(&owner.ref.read(view)->root);
    for (std::size_t offset = 8; offset < 15; ++offset) {
        EXPECT_EQ(bytes[offset], std::byte{});
    }
    EXPECT_EQ(bytes[15], std::byte{2});
}

TYPED_TEST(Roots, MalformedRootHeightNullnessAndTopLevel) {
    using S = typename TypeParam::store;
    using Map = typename RootOwner<TypeParam>::Map;
    using Owner = RootOwner<TypeParam>;
    using OwnerRef = typename S::template fixed_ref<Owner>;
    for (unsigned corruption = 0; corruption < 3; ++corruption) {
        S store;
        auto tx = store.begin();
        auto owner = OwnerRef::create(tx);
        if (corruption != 1) {
            auto root = Map::set(tx, Map::empty(), TestKey::at(64), TestPayload{});
            owner.object.with_object([&](auto &object) { object.root.store(tx, root); });
        }
        owner.object.with_object([&](auto &object) {
            gb::Fixed<gb::WireU64> height(corruption == 0 ? std::uint64_t{100} : std::uint64_t{1});
            std::memcpy(reinterpret_cast<std::byte *>(&object.root) + 8, &height, sizeof(height));
        });
        const auto reason = corruption == 0 ? gb::Damage::invalid_value : gb::Damage::inconsistent;
        EXPECT_EQ(gt::reason_of(&gb::Damaged::reason, [&] { owner.ref.read(tx)->root.load(tx); }),
                  reason);
    }
}

TYPED_TEST(Roots, PublishedTraversalDuringWriterPublication) {
    using S = typename TypeParam::store;
    using Map = typename RootOwner<TypeParam>::Map;
    S store;
    auto tx = store.begin();
    auto root = Map::empty();
    for (std::uint64_t key = 0; key < 128; ++key) {
        root = Map::set(tx, root, TestKey::at(key), payload(TestKey::at(key)));
    }
    const auto old_root = root;
    const auto view = store.publish(std::move(tx));
    std::atomic<bool> correct{true};
    std::thread reader([&] {
        for (unsigned pass = 0; pass < 300; ++pass) {
            unsigned count = 0;
            Map::for_each(view, old_root, [&](TestKey key, const TestPayload &value) {
                if (!(value == payload(key))) {
                    correct.store(false);
                }
                ++count;
            });
            if (count != 128) {
                correct.store(false);
            }
        }
    });
    for (unsigned pass = 0; pass < 20; ++pass) {
        auto writer = store.begin();
        root = Map::set(writer, root, TestKey::at(100), TestPayload{});
        store.publish(std::move(writer));
    }
    reader.join();
    EXPECT_TRUE(correct.load());
}

TYPED_TEST(Roots, ShortAndNonNodeAllocationsAreRejectedBeforeBodyAccess) {
    using S = typename TypeParam::store;
    using Map = typename RootOwner<TypeParam>::Map;
    using Bytes = typename S::template fixed_ref<std::byte>;
    using Leaf = typename rm::testing::Inspect<Map>::Leaf;
    S store;
    auto tx = store.begin();
    auto short_bytes = Bytes::allocate(tx, gb::ByteCount::bytes(8), gb::Alignment::word());
    auto short_root = rm::testing::Inspect<Map>::root_from(short_bytes.ref, Map::Level::leaf());
    EXPECT_EQ(
        gt::reason_of(&gb::Damaged::reason, [&] { Map::find(tx, short_root, TestKey::at(0)); }),
        gb::Damage::cut_short);
    auto non_node = Bytes::allocate(tx, gb::ByteCount::of<Leaf>(), gb::Alignment::word());
    auto bad_root = rm::testing::Inspect<Map>::root_from(non_node.ref, Map::Level::leaf());
    EXPECT_EQ(gt::reason_of(&gb::Damaged::reason, [&] { Map::find(tx, bad_root, TestKey::at(0)); }),
              gb::Damage::unknown_kind);
}

template <class W> class ReferenceValues : public ::testing::Test {};

GYLDAN_WORLD_TESTS(ReferenceValues, Worlds);

TYPED_TEST(ReferenceValues, NullFixedAndVariableByteReferences) {
    using S = typename TypeParam::store;
    using Ref = typename S::template fixed_ref<std::byte>;
    using Map = rm::RadixMap<S, TestKey, Ref>;
    S store;
    auto tx = store.begin();
    auto bytes = Ref::allocate(tx, gb::ByteCount::bytes(13), gb::Alignment::word());
    bytes.object.with_bytes([](auto span) { span.back() = std::byte{49}; });
    auto root = Map::set(tx, Map::empty(), TestKey::at(7), bytes.ref);
    root = Map::set(tx, root, TestKey::at(70), Ref::null());
    const auto before = store.publish(std::move(tx));
    auto found = Map::find(before, root, TestKey::at(7));
    ASSERT_TRUE(found);
    EXPECT_EQ(found->read_bytes(before).back(), std::byte{49});
    EXPECT_TRUE(Map::find(before, root, TestKey::at(70))->is_null());
    auto writer = store.begin();
    auto updated = Map::set(writer, root, TestKey::at(8), bytes.ref);
    EXPECT_EQ(Map::find(writer, updated, TestKey::at(7)), bytes.ref);
    updated = Map::remove(writer, updated, TestKey::at(70)).root;
    EXPECT_FALSE(Map::find(writer, updated, TestKey::at(70)));
    EXPECT_TRUE(Map::find(before, root, TestKey::at(70))->is_null());
}

TEST(Cost, OneReadPerLevelSharingAndOncePerTransactionCopies) {
    gs::TestStore store;
    auto tx = store.begin();
    auto root = TestMap::empty();
    for (std::uint64_t key = 0; key < 128; ++key) {
        root = TestMap::set(tx, root, TestKey::at(key), payload(TestKey::at(key)));
    }
    const auto before = store.publish(std::move(tx));
    const auto height = gb::NumberAccess::raw(root.height());
    const auto reads = gb::NumberAccess::raw(store.counts(rm::detail::node_type).reads);
    EXPECT_TRUE(TestMap::find(before, root, TestKey::at(100)));
    EXPECT_EQ(gb::NumberAccess::raw(store.counts(rm::detail::node_type).reads) - reads, height);
    const auto old_left = rm::testing::Inspect<TestMap>::path(before, root, TestKey::at(5));
    const auto old_right = rm::testing::Inspect<TestMap>::path(before, root, TestKey::at(100));
    auto writer = store.begin();
    const auto creations = gb::NumberAccess::raw(store.counts(rm::detail::node_type).creations);
    auto changed = TestMap::set(writer, root, TestKey::at(100), TestPayload{});
    EXPECT_EQ(gb::NumberAccess::raw(store.counts(rm::detail::node_type).creations) - creations,
              height);
    const auto after_first = store.counts(rm::detail::node_type).creations;
    auto again = TestMap::set(writer, changed, TestKey::at(101), TestPayload{});
    EXPECT_EQ(again, changed);
    EXPECT_EQ(store.counts(rm::detail::node_type).creations, after_first);
    const auto new_left = rm::testing::Inspect<TestMap>::path(writer, again, TestKey::at(5));
    const auto new_right = rm::testing::Inspect<TestMap>::path(writer, again, TestKey::at(100));
    EXPECT_NE(new_left[0], old_left[0]);
    EXPECT_EQ(new_left[1], old_left[1]);
    EXPECT_NE(new_right.back(), old_right.back());
    const auto counts = store.counts(rm::detail::node_type);
    auto absent = TestMap::remove(writer, again, TestKey::at(900));
    EXPECT_EQ(absent.root, again);
    EXPECT_EQ(absent.removal, rm::Removal::absent);
    EXPECT_EQ(store.counts(rm::detail::node_type).creations, counts.creations);
    EXPECT_EQ(store.counts(rm::detail::node_type).write_requests, counts.write_requests);
}

TEST(Cost, LookupAllocatesNothingAndCallbackExceptionsPropagate) {
    gs::TestStore store;
    auto tx = store.begin();
    const auto root =
        TestMap::set(tx, TestMap::empty(), TestKey::at(~std::uint64_t{0}), TestPayload{});
    const auto view = store.publish(std::move(tx));
    bool found = true;
    begin_allocation_probe();
    for (unsigned iteration = 0; iteration < 10000; ++iteration) {
        if (!TestMap::find(view, root, TestKey::at(~std::uint64_t{0}))) {
            found = false;
        }
    }
    const auto attempts = end_allocation_probe();
    EXPECT_TRUE(found);
    EXPECT_EQ(attempts, gt::AttemptCount::of(0));
    EXPECT_THROW(
        TestMap::for_each(
            view, root, [](TestKey, const TestPayload &) { throw std::runtime_error("visitor"); }),
        std::runtime_error);
}

TEST(Transactions, ClosedWriterIsRejectedEvenForAnUnallocatedRoot) {
    gs::TestStore store;
    auto tx = store.begin();
    store.publish(std::move(tx));
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault,
                            [&] { TestMap::find(tx, TestMap::empty(), TestKey::at(0)); }),
              gs::TransactionFault::not_open);
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault,
                            [&] {
                                TestMap::for_each(tx, TestMap::empty(),
                                                  [](TestKey, const TestPayload &) {});
                            }),
              gs::TransactionFault::not_open);
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault,
                            [&] { TestMap::is_empty(tx, TestMap::empty()); }),
              gs::TransactionFault::not_open);
}

TEST(Transactions, PreparedBatchRefusesClosedWriterBeforeLookupShortcuts) {
    gs::TestStore store;
    const auto key = TestKey::at(4096);
    auto empty_writer = store.begin();
    TestMap::Batch empty(empty_writer, TestMap::empty());
    store.abandon(std::move(empty_writer));
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault, [&] { empty.contains(key); }),
              gs::TransactionFault::not_open);
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault, [&] { empty.remove(key); }),
              gs::TransactionFault::not_open);

    auto writer = store.begin();
    TestMap::Batch mirrored(writer, TestMap::empty());
    mirrored.set(key, TestPayload{});
    ASSERT_TRUE(mirrored.contains(key));
    store.publish(std::move(writer));
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault, [&] { mirrored.contains(key); }),
              gs::TransactionFault::not_open);
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault, [&] { mirrored.remove(key); }),
              gs::TransactionFault::not_open);
    EXPECT_EQ(gt::reason_of(&gs::InvalidTransaction::fault, [&] { mirrored.prepared_root(); }),
              gs::TransactionFault::not_open);
    EXPECT_EQ(
        gt::reason_of(&gs::InvalidTransaction::fault, [&] { mirrored.prepared_location(key); }),
        gs::TransactionFault::not_open);
}

TEST(Transactions, BatchRemovalPreservesCommittedAndFailedStages) {
    gs::TestStore store;
    auto writer = store.begin();
    const auto key = TestKey::at(1);
    TestMap::Batch committed(writer, TestMap::empty());
    std::move(committed).commit();
    EXPECT_EQ(gt::reason_of(&rm::InvalidBatchUse::fault, [&] { committed.remove(key); }),
              rm::BatchFault::already_committed);
    EXPECT_EQ(
        gt::reason_of(&rm::InvalidBatchUse::fault, [&] { committed.set(key, TestPayload{}); }),
        rm::BatchFault::already_committed);

    TestMap::Batch failed(writer, TestMap::empty());
    store.fail_creation(gs::CreationOrdinal::of(1));
    EXPECT_EQ(gt::reason_of(&gs::AllocationRefused::fault, [&] { failed.set(key, TestPayload{}); }),
              gs::AllocationFault::no_room);
    EXPECT_EQ(gt::reason_of(&rm::InvalidBatchUse::fault, [&] { failed.remove(key); }),
              rm::BatchFault::failed_preparation);
}

TEST(Transactions, ForeignRootCannotLookLikeAnAbsentOutOfRangeKey) {
    gs::TestStore first;
    gs::TestStore second;
    auto tx = first.begin();
    auto other = second.begin();
    auto root = TestMap::set(tx, TestMap::empty(), TestKey::at(1), TestPayload{});
    EXPECT_EQ(gt::reason_of(&gs::InvalidReference::fault,
                            [&] { TestMap::find(other, root, TestKey::at(~std::uint64_t{0})); }),
              gs::ReferenceFault::wrong_transaction);
}

TEST(Failure, EveryAllocationBeforeVisibleChangeAndRetryInSameTransaction) {
    for (std::uint64_t failure = 1; failure <= 4; ++failure) {
        gs::TestStore store;
        auto initial = store.begin();
        const auto root =
            TestMap::set(initial, TestMap::empty(), TestKey::at(1), payload(TestKey::at(1)));
        const auto old = store.publish(std::move(initial));
        auto tx = store.begin();
        const auto working = TestMap::set(tx, root, TestKey::at(2), payload(TestKey::at(2)));
        store.fail_creation(gs::CreationOrdinal::of(failure));
        EXPECT_EQ(gt::reason_of(&gs::AllocationRefused::fault,
                                [&] {
                                    TestMap::set(tx, working, TestKey::at(4096),
                                                 payload(TestKey::at(4096)));
                                }),
                  gs::AllocationFault::no_room);
        EXPECT_EQ(TestMap::find(tx, working, TestKey::at(2)), payload(TestKey::at(2)));
        EXPECT_FALSE(TestMap::find(tx, working, TestKey::at(4096)));
        EXPECT_FALSE(TestMap::find(old, root, TestKey::at(2)));
        store.clear_failure();
        const auto retried = TestMap::set(tx, working, TestKey::at(4096), TestPayload{});
        EXPECT_TRUE(TestMap::find(tx, retried, TestKey::at(4096)));
    }
}

TEST(Failure, RemoveFailureKeepsEveryEntry) {
    for (std::uint64_t failure = 1; failure <= 3; ++failure) {
        gs::TestStore store;
        auto initial = store.begin();
        auto root = TestMap::set(initial, TestMap::empty(), TestKey::at(4096), TestPayload{});
        const auto old = store.publish(std::move(initial));
        auto tx = store.begin();
        store.fail_creation(gs::CreationOrdinal::of(failure));
        EXPECT_EQ(gt::reason_of(&gs::AllocationRefused::fault,
                                [&] { TestMap::remove(tx, root, TestKey::at(4096)); }),
                  gs::AllocationFault::no_room);
        EXPECT_TRUE(TestMap::find(tx, root, TestKey::at(4096)));
        EXPECT_TRUE(TestMap::find(old, root, TestKey::at(4096)));
        store.clear_failure();
        EXPECT_EQ(TestMap::remove(tx, root, TestKey::at(4096)).removal, rm::Removal::removed);
    }
}

template <class R> class NarrowKey : public gb::TypedNumber<NarrowKey<R>, R> {
  public:
    static constexpr NarrowKey at(R value) noexcept {
        return NarrowKey(value);
    }

  private:
    friend struct gb::NumberAccess;

    constexpr explicit NarrowKey(R value) noexcept : gb::TypedNumber<NarrowKey<R>, R>(value) {}

    static constexpr NarrowKey from_representation(R value) noexcept {
        return at(value);
    }
};

template <class Width> void check_width() {
    using Key = NarrowKey<std::uint8_t>;
    using Map = rm::RadixMap<gs::testing::SharedStore, Key, std::uint64_t, Width>;
    gs::testing::SharedStore store;
    auto tx = store.begin();
    auto root = Map::empty();
    for (unsigned key = 0; key <= 255; ++key) {
        root = Map::set(tx, root, Key::at(static_cast<std::uint8_t>(key)),
                        static_cast<std::uint64_t>(key));
    }
    EXPECT_EQ(root.height(), Map::Level::highest());
    std::uint64_t expected = 0;
    Map::for_each(tx, root, [&](Key key, std::uint64_t value) {
        EXPECT_EQ(gb::NumberAccess::raw(key), expected);
        EXPECT_EQ(value, expected);
        ++expected;
    });
    EXPECT_EQ(expected, 256U);
}

TEST(Widths, ExhaustiveNarrowKeysAndNamedLevelErrors) {
    check_width<rm::Width2>();
    check_width<rm::Width4>();
    check_width<rm::Width8>();
    check_width<rm::Width64>();
    EXPECT_EQ(gt::reason_of(&rm::InvalidLevel::fault, [] { TestMap::Level::highest().above(); }),
              rm::LevelFault::above_highest);
    EXPECT_EQ(gt::reason_of(&rm::InvalidLevel::fault, [] { TestMap::Level::leaf().below(); }),
              rm::LevelFault::below_leaf);
}

struct Width128 {
    static constexpr auto value = rm::NodeWidth::entries(128);
};

struct Width512 {
    static constexpr auto value = rm::NodeWidth::entries(512);
};

TEST(Widths, MultiwordBitmapAndWidthLargerThanKeySpace) {
    check_width<Width128>();
    check_width<Width512>();
    using Map = rm::RadixMap<gs::TestStore, TestKey, std::uint64_t, rm::Width2>;
    gs::TestStore store;
    auto tx = store.begin();
    auto root = Map::set(tx, Map::empty(), TestKey::at(~std::uint64_t{0}), std::uint64_t{1});
    EXPECT_EQ(gb::NumberAccess::raw(root.height()), 64U);
    EXPECT_EQ(Map::find(tx, root, TestKey::at(~std::uint64_t{0})), 1U);
    EXPECT_EQ(gt::reason_of(&rm::InvalidWidth::fault, [] { rm::NodeWidth::entries(3); }),
              rm::WidthFault::not_a_power_of_two);
    EXPECT_EQ(gt::reason_of(&rm::InvalidWidth::fault, [] { rm::NodeWidth::entries(1); }),
              rm::WidthFault::too_small);
}

TEST(Damage, PartialTopDigitsAndUnusedPresenceBits) {
    using Key = NarrowKey<std::uint8_t>;
    using Map = rm::RadixMap<gs::TestStore, Key, std::uint64_t, rm::Width64>;
    using Branch = rm::testing::Inspect<Map>::Branch;
    gs::TestStore store;
    auto tx = store.begin();
    auto low = Map::set(tx, Map::empty(), Key::at(1), std::uint64_t{1});
    auto root = Map::set(tx, low, Key::at(255), std::uint64_t{2});
    auto branch = rm::testing::Inspect<Map>::top(root).template as<Branch>();
    branch.write(tx)
        .slot(&Branch::children)
        .element(gs::ElementIndex::of(4))
        .store(rm::testing::Inspect<Map>::top(low));
    EXPECT_EQ(gt::reason_of(&gb::Damaged::reason,
                            [&] { Map::for_each(tx, root, [](Key, std::uint64_t) {}); }),
              gb::Damage::invalid_value);
    using Small = rm::RadixMap<gs::TestStore, Key, std::uint64_t, rm::Width2>;
    using Leaf = rm::testing::Inspect<Small>::Leaf;
    auto small = Small::set(tx, Small::empty(), Key::at(0), std::uint64_t{3});
    rm::testing::Inspect<Small>::top(small).template as<Leaf>().write(tx).with_object(
        [](Leaf &leaf) { leaf.present[0] = std::uint64_t{8}; });
    EXPECT_EQ(gt::reason_of(&gb::Damaged::reason, [&] { Small::find(tx, small, Key::at(0)); }),
              gb::Damage::invalid_value);
}

struct PayloadObject {
    static constexpr auto store_type = gs::ObjectType::named("payload");
    gb::Fixed<gb::WireU64> number{};
};

TEST(ReferenceValues, CopiedReferencesUseStoredFormAndPreserveSnapshots) {
    using Ref = gs::TestStore::ref<PayloadObject>;
    using Map = rm::RadixMap<gs::TestStore, TestKey, Ref>;
    gs::TestStore store;
    auto tx = store.begin();
    auto target = Ref::create(tx, [](PayloadObject &object) { object.number = std::uint64_t{42}; });
    auto root = Map::set(tx, Map::empty(), TestKey::at(7), target.ref);
    root = Map::set(tx, root, TestKey::at(70), Ref::null());
    auto view = store.publish(std::move(tx));
    auto writer = store.begin();
    auto changed = Map::set(writer, root, TestKey::at(8), target.ref);
    target.ref.write(writer).with_object(
        [](PayloadObject &object) { object.number = std::uint64_t{43}; });
    EXPECT_EQ(Map::find(writer, changed, TestKey::at(7))->read(writer).number.value(), 43U);
    EXPECT_EQ(Map::find(view, root, TestKey::at(7))->read(view).number.value(), 42U);
    EXPECT_TRUE(Map::find(view, root, TestKey::at(70))->is_null());
}

TEST(Failure, ReferencePreparationLeavesOwnedLeafUnchanged) {
    using Ref = gs::TestStore::fixed_ref<PayloadObject>;
    using Map = rm::RadixMap<gs::TestStore, TestKey, Ref>;
    gs::TestStore store;
    gs::TestStore other;
    auto tx = store.begin();
    auto foreign_tx = other.begin();
    auto target = Ref::create(tx);
    auto foreign = Ref::create(foreign_tx);
    auto root = Map::set(tx, Map::empty(), TestKey::at(7), target.ref);
    const auto image = store.image();
    EXPECT_EQ(gt::reason_of(&gs::InvalidReference::fault,
                            [&] { Map::set(tx, root, TestKey::at(7), foreign.ref); }),
              gs::ReferenceFault::wrong_transaction);
    EXPECT_EQ(store.image(), image);
    EXPECT_EQ(Map::find(tx, root, TestKey::at(7)), target.ref);
    EXPECT_EQ(Map::find(tx, Map::set(tx, root, TestKey::at(8), Ref::null()), TestKey::at(8)),
              Ref::null());
}

struct NoDefaultValue {
    gb::Fixed<gb::WireU64> word;

    explicit NoDefaultValue(gb::ByteCount count) : word(gb::NumberAccess::raw(count)) {}
};

static_assert(gb::PlainValue<NoDefaultValue> && !std::is_default_constructible_v<NoDefaultValue>);

struct PaddedValue {
    std::byte prefix{};
    gb::Fixed<gb::WireU64> word{};
};

static_assert(!rm::DenseKey<std::uint64_t>);

struct alignas(16) OveralignedValue {
    std::byte bytes[16]{};
};

static_assert(!gs::HeldValue<OveralignedValue, gs::TestStore>);

TEST(Layout, NondefaultConstructiblePlainValueAndCallerPaddingBytes) {
    using Map = rm::RadixMap<gs::testing::SharedStore, TestKey, NoDefaultValue>;
    gs::testing::SharedStore store;
    auto tx = store.begin();
    NoDefaultValue value(gb::ByteCount::bytes(67));
    auto root = Map::set(tx, Map::empty(), TestKey::at(3), value);
    EXPECT_EQ(Map::find(tx, root, TestKey::at(3))->word.value(), 67U);
    EXPECT_EQ(Map::remove(tx, root, TestKey::at(3)).removal, rm::Removal::removed);
    using PaddedMap = rm::RadixMap<gs::testing::SharedStore, TestKey, PaddedValue>;
    using Leaf = rm::testing::Inspect<PaddedMap>::Leaf;
    PaddedValue padded{};
    auto *bytes = reinterpret_cast<std::byte *>(&padded);
    for (std::size_t offset = sizeof(padded.prefix); offset < offsetof(PaddedValue, word);
         ++offset) {
        bytes[offset] = std::byte{0x75};
    }
    auto padded_root = PaddedMap::set(tx, PaddedMap::empty(), TestKey::at(1), padded);
    auto top = rm::testing::Inspect<PaddedMap>::top(padded_root).template as<Leaf>();
    EXPECT_EQ(std::memcmp(&top.read(tx)->entries[1], &padded, sizeof(padded)), 0);
    const auto view = store.publish(std::move(tx));
    auto writer = store.begin();
    auto copied = PaddedMap::set(writer, padded_root, TestKey::at(2), padded);
    auto copy = rm::testing::Inspect<PaddedMap>::top(copied).template as<Leaf>();
    EXPECT_EQ(std::memcmp(&copy.read(writer)->entries[1], &padded, sizeof(padded)), 0);
    EXPECT_EQ(std::memcmp(&top.read(view)->entries[1], &padded, sizeof(padded)), 0);
}

struct NonzeroDefault {
    gb::Fixed<gb::WireU64> word{std::uint64_t{99}};
};

TEST(Layout, NeverPresentPlainSlotsStayZeroDespiteConstructorDefaults) {
    using Map = rm::RadixMap<gs::testing::SharedStore, TestKey, NonzeroDefault>;
    using Leaf = rm::testing::Inspect<Map>::Leaf;
    gs::testing::SharedStore store;
    auto tx = store.begin();
    NonzeroDefault value;
    auto root = Map::set(tx, Map::empty(), TestKey::at(3), value);
    auto top = rm::testing::Inspect<Map>::top(root).template as<Leaf>();
    EXPECT_EQ(top.read(tx)->entries[2].word.value(), 0U);
    EXPECT_EQ(top.read(tx)->entries[3].word.value(), 99U);
    Map::remove(tx, root, TestKey::at(3));
    EXPECT_EQ(top.read(tx)->entries[3].word.value(), 0U);
}

TEST(Damage, HeaderKindLevelEntrySizeAndZeroStamp) {
    using Leaf = rm::testing::Inspect<TestMap>::Leaf;
    for (unsigned corruption = 0; corruption < 4; ++corruption) {
        gs::TestStore store;
        auto tx = store.begin();
        auto root = TestMap::set(tx, TestMap::empty(), TestKey::at(1), TestPayload{});
        auto leaf = rm::testing::Inspect<TestMap>::top(root).template as<Leaf>();
        leaf.write(tx).with_object([&](Leaf &node) {
            if (corruption == 0) {
                node.header.kind = std::uint64_t{0};
            } else if (corruption == 1) {
                node.header.level = std::uint64_t{2};
            } else if (corruption == 2) {
                node.header.entry_size = std::uint64_t{999};
            } else {
                node.header.created = std::uint64_t{0};
            }
        });
        const auto expected = corruption == 0   ? gb::Damage::unknown_kind
                              : corruption == 3 ? gb::Damage::invalid_value
                                                : gb::Damage::inconsistent;
        EXPECT_EQ(
            gt::reason_of(&gb::Damaged::reason, [&] { TestMap::find(tx, root, TestKey::at(1)); }),
            expected);
    }
}

TEST(Layout, CanonicalMetadataAndDeterministicImages) {
    using Leaf = rm::testing::Inspect<TestMap>::Leaf;
    auto populate = [](gs::TestStore &store) {
        auto tx = store.begin();
        auto root = TestMap::set(tx, TestMap::empty(), TestKey::at(7), TestPayload{});
        const auto *leaf = rm::testing::Inspect<TestMap>::top(root).template as<Leaf>().read(tx);
        const auto *bytes = reinterpret_cast<const std::byte *>(&leaf->header.level);
        for (std::size_t offset = 0; offset < 7; ++offset) {
            EXPECT_EQ(bytes[offset], std::byte{});
        }
        EXPECT_EQ(bytes[7], std::byte{1});
        bytes = reinterpret_cast<const std::byte *>(&leaf->present[0]);
        EXPECT_EQ(bytes[7], std::byte{128});
        const auto old_root = root;
        const auto before = store.publish(std::move(tx));
        auto writer = store.begin();
        root = TestMap::set(writer, root, TestKey::at(70), payload(TestKey::at(70)));
        root = TestMap::remove(writer, root, TestKey::at(7)).root;
        store.publish(std::move(writer));
        EXPECT_TRUE(TestMap::find(before, old_root, TestKey::at(7)));
    };
    gs::TestStore left;
    gs::TestStore right;
    // Images compare logical positions and bytes, never heap addresses.
    populate(left);
    populate(right);
    EXPECT_EQ(left.image(), right.image());
}
