#include <random>
#include <gyldan/radix_map/look_aside_map.h>
#include <gyldan/radix_map/testing/model.h>
#include <gyldan/radix_map/testing/look_aside_inspect.h>
#include <gyldan/store/plain_store.h>
#include <gyldan/testing/reason.h>

namespace {
namespace r = gyldan::radix_map;
namespace s = gyldan::store;
namespace b = gyldan::base;
namespace t = gyldan::testing;
using S = s::TestStore;
using Key = r::testing::ModelKey;
using Value = S::fixed_ref<std::byte>;
using Map = r::LookAsideMap<S, Key, Value, r::Width4, 4>;
using Word = b::Fixed<b::WireU64>;

Value value(S::transaction &tx, std::uint64_t number) {
    return S::fixed_ref<Word>::create(tx, [&](Word &word) { word = number; }).ref.as<std::byte>();
}

struct Owner {
    Map::StoredRoot root;
};
} // namespace

namespace gyldan::store {
template <> struct ObjectLayout<::Owner, ::S> : MemberLayout<::Owner, ::S, &::Owner::root> {};
} // namespace gyldan::store

TEST(LookAside, ModelHistoryDeletionNullAndStoredRootAcrossFolds) {
    S store;
    auto root = Map::empty();
    std::map<Key, Value> expected;

    struct Saved {
        S::published view;
        Map::Root root;
        std::map<Key, Value> values;
    };

    std::vector<Saved> history;
    std::mt19937_64 random(7319);
    for (unsigned step = 0; step < 120; ++step) {
        auto tx = store.begin();
        const auto key = Key::at(random() % 17);
        if (step % 3 == 0) {
            const auto removed = Map::remove(tx, root, key);
            EXPECT_EQ(removed.removal,
                      expected.contains(key) ? r::Removal::removed : r::Removal::absent);
            root = removed.root;
            expected.erase(key);
        } else {
            const auto payload = step % 5 == 0 ? Value::null() : value(tx, step);
            root = Map::set(tx, root, key, payload);
            root = Map::set(tx, root, key, payload);
            expected.insert_or_assign(key, payload);
        }
        const auto owner =
            S::fixed_ref<Owner>::create(tx, [&](Owner &holder) { holder.root.store(tx, root); });
        auto published = store.publish(std::move(tx));
        const auto loaded = owner.ref.read(published)->root.load(published);
        history.push_back({published, loaded, expected});
        for (const auto &saved : history) {
            std::map<Key, Value> actual;
            Map::for_each(saved.view, saved.root, [&](Key k, Value v) { actual.emplace(k, v); });
            EXPECT_EQ(actual, saved.values);
            EXPECT_EQ(Map::is_empty(saved.view, saved.root), saved.values.empty());
            for (std::uint64_t k = 0; k < 17; ++k) {
                const auto found = Map::find(saved.view, saved.root, Key::at(k));
                const auto wanted = saved.values.find(Key::at(k));
                ASSERT_EQ(found.has_value(), wanted != saved.values.end());
                if (found) {
                    EXPECT_EQ(*found, wanted->second);
                }
            }
        }
    }
}

TEST(LookAside, FailedFoldAndAbandonedBatchKeepOwnTransactionRoot) {
    for (std::uint64_t failure = 1; failure < 12; ++failure) {
        S store;
        auto tx = store.begin();
        auto root = Map::empty();
        const auto payload = value(tx, 42);
        for (std::uint64_t key = 0; key < 9; ++key) {
            root = Map::set(tx, root, Key::at(key), payload);
        }
        // Nine inserts leave one delta above an already-owned folded base.
        for (std::uint64_t key = 9; key < 12; ++key) {
            root = Map::set(tx, root, Key::at(key), payload);
        }
        store.fail_creation(s::CreationOrdinal::of(failure));
        {
            Map::Batch abandoned(tx, root);
            try {
                abandoned.set(Key::at(40), payload);
                abandoned.set(Key::at(0), Value::null());
            } catch (const s::AllocationRefused &) {
                EXPECT_THROW(abandoned.prepared_root(), r::InvalidBatchUse);
            }
        }
        store.clear_failure();
        for (std::uint64_t key = 0; key < 12; ++key) {
            EXPECT_EQ(Map::find(tx, root, Key::at(key)), payload);
        }
        EXPECT_FALSE(Map::find(tx, root, Key::at(40)));
        const auto view = store.publish(std::move(tx));
        EXPECT_EQ(Map::find(view, root, Key::at(0)), payload);
    }
}

TEST(LookAside, RollbackDoesNotReplacePublishedDeltaOrBase) {
    S store;
    auto first = store.begin();
    const auto payload = value(first, 9);
    auto root = Map::set(first, Map::empty(), Key::at(0), payload);
    const auto old = store.publish(std::move(first));
    auto failed = store.begin();
    auto candidate = root;
    for (std::uint64_t key = 1; key < 20; ++key) {
        candidate = Map::set(failed, candidate, Key::at(key), payload);
    }
    candidate = Map::remove(failed, candidate, Key::at(0)).root;
    store.abandon(std::move(failed));
    EXPECT_EQ(Map::find(old, root, Key::at(0)), payload);
    EXPECT_FALSE(Map::find(store.latest(), root, Key::at(1)));
}

TEST(LookAside, ManyBatchesReuseOneOwnedHead) {
    S store;
    auto tx = store.begin();
    auto root = Map::empty();
    const auto payload = value(tx, 1);
    for (std::uint64_t key = 0; key < 100; ++key) {
        root = Map::set(tx, root, Key::at(key), payload);
    }
    const auto allocations = store.counts(s::ObjectType::named("rdelta")).creations;
    EXPECT_EQ(b::NumberAccess::raw(allocations), 1U);
    const auto old = store.publish(std::move(tx));
    auto next = store.begin();
    auto edited = Map::set(next, root, Key::at(0), Value::null());
    for (std::uint64_t key = 1; key < 100; ++key) {
        edited = Map::set(next, edited, Key::at(key), Value::null());
    }
    const auto newest = store.publish(std::move(next));
    for (std::uint64_t key = 0; key < 100; ++key) {
        EXPECT_EQ(Map::find(old, root, Key::at(key)), payload);
        EXPECT_EQ(Map::find(newest, edited, Key::at(key)), Value::null());
    }
}

TEST(LookAside, RejectsCorruptCountShapeTombstonesAndDuplicateKeys) {
    using Inspect = r::testing::LookAsideInspect<Map>;
    using Head = Inspect::Head;
    for (unsigned corruption = 0; corruption < 4; ++corruption) {
        S store;
        auto tx = store.begin();
        auto root = Map::set(tx, Map::empty(), Key::at(1), Value::null());
        root = Map::set(tx, root, Key::at(2), Value::null());
        auto lease = Inspect::top(root).write(tx);
        if (corruption == 0) {
            lease.slot(&Head::count).store(Word(std::uint64_t{65}));
        } else if (corruption == 1) {
            lease.slot(&Head::shape).store(Word{});
        } else if (corruption == 2) {
            lease.slot(&Head::deleted).store(Word(std::uint64_t{8}));
        } else {
            lease.slot(&Head::keys).element(s::ElementIndex::of(1)).store(Word(std::uint64_t{1}));
        }
        EXPECT_THROW(Map::find(tx, root, Key::at(1)), b::Damaged);
    }
}

TEST(LookAside, OneBatchConsolidatesRepeatedUpdatesAndDeletesBeforeInstallation) {
    S store;
    auto tx = store.begin();
    const auto payload = value(tx, 5);
    const auto original = Map::set(tx, Map::empty(), Key::at(999), payload);
    Map::Batch batch(tx, original);
    for (std::uint64_t key = 0; key < 40; ++key) {
        batch.set(Key::at(key), payload);
    }
    for (std::uint64_t key = 0; key < 20; ++key) {
        batch.erase(Key::at(key));
    }
    batch.set(Key::at(3), Value::null());
    EXPECT_FALSE(Map::find(tx, original, Key::at(0)));
    const auto head_type = s::ObjectType::named("rdelta");
    const auto assignments = b::NumberAccess::raw(store.counts(head_type).assignments);
    const auto edited = std::move(batch).commit();
    // The base's two fields, four keys, four values, count, and deletion mask.
    EXPECT_EQ(b::NumberAccess::raw(store.counts(head_type).assignments) - assignments, 12U);
    const auto published = store.publish(std::move(tx));
    for (std::uint64_t key = 0; key < 40; ++key) {
        const auto found = Map::find(published, edited, Key::at(key));
        if (key == 3) {
            EXPECT_EQ(found, Value::null());
        } else if (key < 20) {
            EXPECT_FALSE(found);
        } else {
            EXPECT_EQ(found, payload);
        }
    }
    EXPECT_EQ(Map::find(published, edited, Key::at(999)), payload);
}

TEST(LookAside, PreparedRootRequiresAnOpenWriterAndPreparingBatch) {
    S store;
    auto abandoned_writer = store.begin();
    Map::Batch empty(abandoned_writer, Map::empty());
    store.abandon(std::move(abandoned_writer));
    EXPECT_EQ(t::reason_of(&s::InvalidTransaction::fault, [&] { empty.prepared_root(); }),
              s::TransactionFault::not_open);

    auto writer = store.begin();
    Map::Batch populated(writer, Map::empty());
    populated.set(Key::at(1), Value::null());
    EXPECT_FALSE(populated.prepared_root().is_unallocated());
    Map::Batch committed(writer, Map::empty());
    std::move(committed).commit();
    Map::Batch failed(writer, Map::empty());
    store.fail_creation(s::CreationOrdinal::of(1));
    EXPECT_THROW(failed.set(Key::at(1), Value::null()), s::AllocationRefused);
    store.publish(std::move(writer));
    EXPECT_EQ(t::reason_of(&s::InvalidTransaction::fault, [&] { populated.prepared_root(); }),
              s::TransactionFault::not_open);
    EXPECT_EQ(t::reason_of(&r::InvalidBatchUse::fault, [&] { committed.prepared_root(); }),
              r::BatchFault::already_committed);
    EXPECT_EQ(t::reason_of(&r::InvalidBatchUse::fault, [&] { failed.prepared_root(); }),
              r::BatchFault::failed_preparation);
}

TEST(LookAside, LargerBufferPreservesHistoryAndAllowsHashCollisions) {
    using Large = r::LookAsideMap<S, Key, Value, r::Width16, 48>;
    S store;
    auto tx = store.begin();
    const auto payload = value(tx, 8);
    auto root = Large::empty();
    for (std::uint64_t key = 0; key < 64; ++key) {
        root = Large::set(tx, root, Key::at(key * 64 + 1), payload);
    }
    const auto old = store.publish(std::move(tx));
    auto next = store.begin();
    auto edited = root;
    for (std::uint64_t key = 0; key < 128; ++key) {
        if (key < 64 && key % 2 == 0) {
            edited = Large::remove(next, edited, Key::at(key * 64 + 1)).root;
        } else {
            edited = Large::set(next, edited, Key::at(key * 64 + 1), Value::null());
        }
    }
    const auto current = store.publish(std::move(next));
    for (std::uint64_t key = 0; key < 128; ++key) {
        if (key < 64) {
            EXPECT_EQ(Large::find(old, root, Key::at(key * 64 + 1)), payload);
        }
        const auto found = Large::find(current, edited, Key::at(key * 64 + 1));
        if (key < 64 && key % 2 == 0) {
            EXPECT_FALSE(found);
        } else {
            EXPECT_EQ(found, Value::null());
        }
    }
}

TEST(RadixBatch, PendingInsertRemoveAndReinsertPreservePresence) {
    using Base = r::RadixMap<S, Key, Value, r::Width16>;
    S store;
    auto first = store.begin();
    const auto payload = value(first, 7);
    const auto original = Base::set(first, Base::empty(), Key::at(1), Value::null());
    const auto old = store.publish(std::move(first));
    auto tx = store.begin();
    Base::Batch batch(tx, original);
    batch.set(Key::at(4096), payload);
    EXPECT_TRUE(batch.contains(Key::at(4096)));
    EXPECT_EQ(batch.remove(Key::at(4096)), r::Removal::removed);
    EXPECT_FALSE(batch.contains(Key::at(4096)));
    EXPECT_EQ(batch.remove(Key::at(4096)), r::Removal::absent);
    EXPECT_THROW(batch.prepared_location(Key::at(4096)), r::InvalidBatchUse);
    batch.set(Key::at(4096), Value::null());
    batch.set(Key::at(1), payload);
    batch.set(Key::at(2), payload);
    EXPECT_EQ(Base::find(tx, original, Key::at(1)), Value::null());
    EXPECT_FALSE(Base::find(tx, original, Key::at(2)));
    const auto type = r::detail::node_type;
    const auto assignments = b::NumberAccess::raw(store.counts(type).assignments);
    const auto root = std::move(batch).commit();
    // Six branch links, three entries, and two bitmap words. Growing the root
    // and then copying its old leaf both target the same branch link.
    EXPECT_EQ(b::NumberAccess::raw(store.counts(type).assignments) - assignments, 11U);
    EXPECT_EQ(Base::find(tx, root, Key::at(4096)), Value::null());
    EXPECT_EQ(Base::find(tx, root, Key::at(1)), payload);
    EXPECT_EQ(Base::find(tx, root, Key::at(2)), payload);

    Base::Batch failed(tx, root);
    failed.set(Key::at(1), Value::null());
    EXPECT_EQ(failed.remove(Key::at(1)), r::Removal::removed);
    store.fail_creation(s::CreationOrdinal::of(1));
    EXPECT_THROW(failed.set(Key::at(std::uint64_t{1} << 48), payload), s::AllocationRefused);
    EXPECT_THROW(failed.contains(Key::at(1)), r::InvalidBatchUse);
    store.clear_failure();
    EXPECT_EQ(Base::find(tx, root, Key::at(1)), payload);
    const auto published = store.publish(std::move(tx));
    EXPECT_EQ(Base::find(published, root, Key::at(1)), payload);
    EXPECT_EQ(Base::find(old, original, Key::at(1)), Value::null());
}
