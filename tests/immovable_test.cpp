#include <gyldan/radix_map/testing/model.h>
#include <gyldan/store/testing/shared_store.h>
namespace rm = gyldan::radix_map;
namespace gs = gyldan::store;
namespace gb = gyldan::base;
using TestKey = rm::testing::ModelKey;

struct ImmovablePlainValue {
    gb::Fixed<gb::WireU64> word;

    explicit ImmovablePlainValue(gb::ByteCount count) : word(gb::NumberAccess::raw(count)) {}

    ImmovablePlainValue(const ImmovablePlainValue &) = delete;
    ImmovablePlainValue(ImmovablePlainValue &&) = delete;
    ImmovablePlainValue &operator=(const ImmovablePlainValue &) = default;
};

static_assert(gb::PlainValue<ImmovablePlainValue>);

TEST(Layout, PlainValueNeedNotHaveCopyOrMoveConstructors) {
    using Map = rm::RadixMap<gs::testing::SharedStore, TestKey, ImmovablePlainValue>;
    gs::testing::SharedStore store;
    auto tx = store.begin();
    const ImmovablePlainValue value(gb::ByteCount::bytes(61));
    auto root = Map::set(tx, Map::empty(), TestKey::at(1), value);
    EXPECT_EQ(Map::find(tx, root, TestKey::at(1))->word.value(), 61U);
    const auto view = store.publish(std::move(tx));
    auto writer = store.begin();
    auto copy = Map::set(writer, root, TestKey::at(2), value);
    EXPECT_EQ(Map::find(writer, copy, TestKey::at(1))->word.value(), 61U);
    EXPECT_EQ(Map::remove(writer, copy, TestKey::at(1)).removal, rm::Removal::removed);
    EXPECT_EQ(Map::find(view, root, TestKey::at(1))->word.value(), 61U);
}
