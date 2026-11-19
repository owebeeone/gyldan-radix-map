#include <iostream>
#include <map>
#include <random>
#include <stdexcept>
#include <gyldan/radix_map/look_aside_map.h>
#include <gyldan/store/plain_store.h>

namespace b = gyldan::base;
namespace s = gyldan::store;
namespace r = gyldan::radix_map;
using S = s::TestStore;
using K = s::Quantity<struct KeyTag>;
using V = S::fixed_ref<std::byte>;

template <class M> void run(const char *name, unsigned per_transaction) {
    S store;
    auto first = store.begin();
    const auto value = S::fixed_ref<b::Fixed<b::WireU64>>::create(first).ref.as<std::byte>();
    store.publish(std::move(first));
    auto root = M::empty();
    std::mt19937_64 random(7319);

    struct Snapshot {
        S::published view;
        typename M::Root root;
        std::map<K, V> model;
    };

    std::vector<Snapshot> history;
    std::map<K, V> model;
    for (unsigned transaction = 0; transaction < 200; ++transaction) {
        auto tx = store.begin();
        for (unsigned step = 0; step < per_transaction; ++step) {
            const auto key = K::of((random() % 32) * 1024 + 1);
            const auto payload = step % 5 == 0 ? V::null() : value;
            root = M::set(tx, root, key, payload);
            model.insert_or_assign(key, payload);
        }
        const auto published = store.publish(std::move(tx));
        history.push_back({published, root, model});
    }
    for (const auto &snapshot : history) {
        std::map<K, V> found;
        M::for_each(snapshot.view, snapshot.root, [&](K k, V v) { found.emplace(k, v); });
        if (found != snapshot.model) {
            throw std::runtime_error("history mismatch");
        }
        for (const auto &[key, value] : found) {
            if (M::find(snapshot.view, snapshot.root, key) != value) {
                throw std::runtime_error("point mismatch");
            }
        }
    }
    std::size_t bytes = 0;
    const auto image = store.image();
    for (const auto &allocation : image) {
        bytes += allocation.bytes.size();
    }
    std::cout << "{\"policy\":\"" << name << "\",\"updates_per_transaction\":" << per_transaction
              << ",\"transactions\":200,\"structural_bytes\":" << bytes - 8
              << ",\"allocations\":" << image.size() - 1 << "}\n";
}

int main() {
    for (unsigned updates : {1U, 16U}) {
        run<r::RadixMap<S, K, V, r::Width64>>("w64", updates);
        run<r::RadixMap<S, K, V, r::Width16>>("w16", updates);
        run<r::LookAsideMap<S, K, V, r::Width16, 16>>("w16-d16", updates);
        run<r::LookAsideMap<S, K, V, r::Width16, 48>>("w16-d48", updates);
        run<r::LookAsideMap<S, K, V, r::Width64, 48>>("w64-d48", updates);
    }
}
