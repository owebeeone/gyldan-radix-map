#pragma once
#include <vector>
#include <gyldan/radix_map/radix_map.h>

namespace gyldan::radix_map::testing {
// Optional test administration, never required of a consumer StoreWorld.
template <class Map> struct Inspect {
    using Branch = typename Map::Branch;
    using Leaf = typename Map::Leaf;

    static auto top(const typename Map::Root &root) {
        return Map::node_of(root);
    }

    template <class Ref> static auto root_from(Ref node, typename Map::Level height) {
        return Map::root_from(std::move(node), height);
    }

    template <class View, class Key>
    static auto path(const View &view, const typename Map::Root &root, Key key) {
        std::vector<typename Map::NodeRef> nodes;
        auto level = root.height();
        const auto index = Map::index_of(key);
        if (!Map::holds(level, index)) {
            return nodes;
        }
        auto at = top(root);
        while (!at.is_null()) {
            nodes.push_back(at);
            if (level.is_leaf()) {
                break;
            }
            at = Map::template open<Branch>(view, at, level)
                     ->children[Map::digit(level, index)]
                     .load(view);
            level = level.below();
        }
        return nodes;
    }
};
} // namespace gyldan::radix_map::testing
