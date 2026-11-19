#pragma once
#include <gyldan/radix_map/look_aside_map.h>

namespace gyldan::radix_map::testing {
template <class Map> struct LookAsideInspect {
    using Head = typename Map::Head;

    static auto top(const typename Map::Root &root) {
        return Map::head_of(root);
    }
};
} // namespace gyldan::radix_map::testing
