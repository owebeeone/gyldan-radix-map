#include <gyldan/radix_map/radix_map.h>
#include <gyldan/store/testing/shared_store.h>

class Index : public gyldan::base::TypedNumber<Index, std::uint64_t> {
  public:
    static constexpr Index first() noexcept {
        return Index(1);
    }

  private:
    friend struct gyldan::base::NumberAccess;

    constexpr explicit Index(std::uint64_t value) noexcept : TypedNumber(value) {}

    static constexpr Index from_representation(std::uint64_t value) noexcept {
        return Index(value);
    }
};

bool other_translation_unit();

int main() {
    using Store = gyldan::store::testing::SharedStore;
    using Map = gyldan::radix_map::RadixMap<Store, Index, std::uint64_t>;
    Store store;
    auto tx = store.begin();
    auto root = Map::set(tx, Map::empty(), Index::first(), std::uint64_t{25});
    auto view = store.publish(std::move(tx));
    return Map::find(view, root, Index::first()) == 25 && other_translation_unit() ? 0 : 1;
}
