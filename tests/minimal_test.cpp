#include <gyldan/radix_map/testing/model.h>
#include <gyldan/store/plain_store.h>
#include <gyldan/store/testing/shared_store.h>

// This file intentionally includes no gyldan-testing header or counter API.
struct MinimalPlain : gyldan::store::BasicWorld<gyldan::store::PlainStore> {};

struct MinimalChecked : gyldan::store::BasicWorld<gyldan::store::TestStore> {};

struct MinimalFixed : gyldan::store::BasicWorld<gyldan::store::testing::SharedStore> {};

static_assert(!gyldan::store::CopyingStore<MinimalFixed::store>);
using MinimalWorlds = ::testing::Types<MinimalPlain, MinimalChecked, MinimalFixed>;

namespace gyldan::radix_map::testing {
INSTANTIATE_TYPED_TEST_SUITE_P(Standalone, MapAgainstModel, ::MinimalWorlds);
}
