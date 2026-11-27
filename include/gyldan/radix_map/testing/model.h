#pragma once
#include <cstdint>
#include <cstddef>
#include <functional>
#include <limits>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <stdexcept>
#include <vector>
#include <gtest/gtest.h>
#include <gyldan/radix_map/radix_map.h>

namespace gyldan::radix_map::testing {
class ModelKey : public base::TypedNumber<ModelKey, std::uint64_t> {
  public:
    static constexpr ModelKey at(std::uint64_t key) noexcept {
        return ModelKey(key);
    }

  private:
    friend struct base::NumberAccess;

    constexpr explicit ModelKey(std::uint64_t key) noexcept : TypedNumber(key) {}

    static constexpr ModelKey from_representation(std::uint64_t key) noexcept {
        return at(key);
    }
};

struct ModelValue {
    base::Fixed<base::WireU64> key{};
    base::Fixed<base::WireU64> version{};

    static ModelValue of(ModelKey key, store::TransactionNumber version) noexcept {
        return {base::NumberAccess::raw(key), base::NumberAccess::raw(version)};
    }

    friend bool operator==(const ModelValue &left, const ModelValue &right) noexcept {
        return left.key.value() == right.key.value() &&
               left.version.value() == right.version.value();
    }
};

template <store::StoreWorld World> class MapAgainstModel : public ::testing::Test {
  public:
    using S = typename World::store;
    using Map = RadixMap<S, ModelKey, ModelValue>;
    using Model = std::map<std::uint64_t, ModelValue>;

    template <class View>
    static void matches(const View &view, const typename Map::Root &root, const Model &model) {
        Model visited;
        std::optional<std::uint64_t> previous;
        Map::for_each(view, root, [&](ModelKey key, const ModelValue &value) {
            const auto index = base::NumberAccess::raw(key);
            if (previous) {
                EXPECT_LT(*previous, index);
            }
            previous = index;
            visited.emplace(index, value);
        });
        EXPECT_EQ(visited, model);
        EXPECT_EQ(Map::is_empty(view, root), model.empty());
        for (const auto &[key, value] : model) {
            EXPECT_EQ(Map::find(view, root, ModelKey::at(key)), value);
        }
    }
};

TYPED_TEST_SUITE_P(MapAgainstModel);

TYPED_TEST_P(MapAgainstModel, HeightsAndRetainedSnapshots) {
    using W = TypeParam;
    using Map = typename TestFixture::Map;
    using Model = typename TestFixture::Model;
    auto store = W::make_store();
    typename Map::Root root = Map::empty();
    Model model;

    struct Snapshot {
        typename W::store::published view;
        typename Map::Root root;
        Model model;
    };

    std::vector<Snapshot> snapshots;
    constexpr auto width = base::NumberAccess::raw(NodeWidth::standard());
    for (const auto key : {std::uint64_t{0}, width - 1, width, width * width - 1, width * width,
                           std::uint64_t{1} << 60, std::numeric_limits<std::uint64_t>::max()}) {
        auto tx = W::begin(*store);
        const auto value = ModelValue::of(ModelKey::at(key), tx.number());
        root = Map::set(tx, root, ModelKey::at(key), value);
        model[key] = value;
        auto expected = Map::Level::leaf();
        auto remaining = key / width;
        while (remaining != 0) {
            expected = expected.above();
            remaining /= width;
        }
        EXPECT_EQ(root.height(), expected);
        TestFixture::matches(tx, root, model);
        snapshots.push_back({W::publish(*store, std::move(tx)), root, model});
    }
    for (const auto &snapshot : snapshots) {
        TestFixture::matches(snapshot.view, snapshot.root, snapshot.model);
    }
}

TYPED_TEST_P(MapAgainstModel, RandomChangesAcrossTransactions) {
    using W = TypeParam;
    using Map = typename TestFixture::Map;
    using Model = typename TestFixture::Model;
    auto store = W::make_store();
    auto root = Map::empty();
    Model model;
    std::mt19937_64 random(20261115);

    struct Snapshot {
        typename W::store::published view;
        typename Map::Root root;
        Model model;
    };

    std::vector<Snapshot> snapshots;
    for (unsigned generation = 0; generation < 18; ++generation) {
        auto tx = W::begin(*store);
        for (unsigned operation = 0; operation < 45; ++operation) {
            const auto choice = random() % 10;
            auto key = random() % 5000;
            if (choice == 0) {
                key = random();
            }
            if (choice < 7) {
                auto value = ModelValue::of(ModelKey::at(key), tx.number());
                root = Map::set(tx, root, ModelKey::at(key), value);
                model[key] = value;
            } else {
                if (!model.empty() && choice < 9) {
                    auto at = model.begin();
                    std::advance(at, static_cast<std::ptrdiff_t>(random() % model.size()));
                    key = at->first;
                }
                auto removed = Map::remove(tx, root, ModelKey::at(key));
                EXPECT_EQ(removed.removal == Removal::removed, model.erase(key) == 1);
                root = removed.root;
            }
            const auto found = model.find(key);
            EXPECT_EQ(Map::find(tx, root, ModelKey::at(key)),
                      found == model.end() ? std::nullopt : std::optional(found->second));
        }
        snapshots.push_back({W::publish(*store, std::move(tx)), root, model});
    }
    for (const auto &snapshot : snapshots) {
        TestFixture::matches(snapshot.view, snapshot.root, snapshot.model);
    }
}

TYPED_TEST_P(MapAgainstModel, ForkAbandonAndRetainedEmptyNodes) {
    using W = TypeParam;
    using Map = typename TestFixture::Map;
    auto store = W::make_store();
    auto tx = W::begin(*store);
    auto root = Map::empty();
    typename TestFixture::Model model;
    for (std::uint64_t key = 0; key < 128; ++key) {
        const auto value = ModelValue::of(ModelKey::at(key), tx.number());
        root = Map::set(tx, root, ModelKey::at(key), value);
        model[key] = value;
    }
    const auto published = W::publish(*store, std::move(tx));
    auto branching = W::begin(*store);
    const auto replacement = ModelValue::of(ModelKey::at(99), branching.number());
    const auto left = Map::set(branching, root, ModelKey::at(99), replacement);
    const auto right = Map::set(branching, root, ModelKey::at(1), replacement);
    EXPECT_EQ(Map::find(branching, right, ModelKey::at(99)), model.at(99));
    EXPECT_EQ(Map::find(branching, left, ModelKey::at(1)), model.at(1));
    W::abandon(*store, std::move(branching));
    TestFixture::matches(published, root, model);
    auto removing = W::begin(*store);
    auto current = root;
    for (std::uint64_t key = 0; key < 128; ++key) {
        const auto removed = Map::remove(removing, current, ModelKey::at(key));
        ASSERT_EQ(removed.removal, Removal::removed);
        current = removed.root;
    }
    EXPECT_TRUE(current.is_empty(removing));
    EXPECT_FALSE(current.is_unallocated());
    EXPECT_EQ(current.height(), root.height());
    auto absent = Map::remove(removing, current, ModelKey::at(1));
    EXPECT_EQ(absent.removal, Removal::absent);
    EXPECT_EQ(absent.root, current);
    const auto after = W::publish(*store, std::move(removing));
    TestFixture::matches(after, current, {});
    TestFixture::matches(published, root, model);
}

REGISTER_TYPED_TEST_SUITE_P(MapAgainstModel, HeightsAndRetainedSnapshots,
                            RandomChangesAcrossTransactions, ForkAbandonAndRetainedEmptyNodes);
} // namespace gyldan::radix_map::testing
