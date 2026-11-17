#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <gyldan/base/fixed.h>
#include <gyldan/base/wire.h>
#include <gyldan/store/reference.h>
#include <gyldan/radix_map/types.h>

namespace gyldan::radix_map::detail {
// Copy initialization from a conversion result permits C++17 guaranteed
// elision even for a plain value with deleted copy/move constructors.
template <class Value> struct PlainCopy {
    const Value &source;

    operator Value() const noexcept {
        return std::bit_cast<Value>(std::bit_cast<std::array<std::byte, sizeof(Value)>>(source));
    }
};

template <class Value> struct PlainZero {
    operator Value() const noexcept {
        return std::bit_cast<Value>(std::array<std::byte, sizeof(Value)>{});
    }
};

using Word = base::Fixed<base::WireU64>;
inline constexpr store::ObjectType node_type = store::ObjectType::named("radix");
enum class Kind : std::uint64_t { leaf = 0x677972786c656166ULL, branch = 0x6779727862726368ULL };

struct Header {
    Word kind{};
    Word level{};
    Word entry_size{};
    Word created{};

    template <class Level>
    void stamp(Kind which, Level height, base::ByteCount entry,
               store::TransactionNumber number) noexcept {
        kind = static_cast<std::uint64_t>(which);
        level = base::NumberAccess::raw(height);
        entry_size = base::NumberAccess::raw(entry);
        created = base::NumberAccess::raw(number);
    }
};

template <class S, class Width> struct Branch {
    static constexpr auto store_type = node_type;
    static constexpr std::size_t fanout =
        static_cast<std::size_t>(base::NumberAccess::raw(Width::value));
    static constexpr auto entry_size =
        base::ByteCount::of<typename S::template stored_fixed_ref<std::byte>>();
    Header header{};
    typename S::template stored_fixed_ref<std::byte> children[fanout]{};
};

template <class S, class Value, class Width> struct Leaf {
    using Held = store::Held<S, Value>;
    static_assert(base::StoreObject<Held> && alignof(Held) <= 8);
    static constexpr bool reference_payload = !std::same_as<Held, Value>;
    static constexpr auto store_type = node_type;
    static constexpr std::size_t fanout =
        static_cast<std::size_t>(base::NumberAccess::raw(Width::value));
    static constexpr auto entry_size = base::ByteCount::of<Held>();
    static constexpr std::size_t bitmap_words = (fanout - 1) / 64 + 1;
    Header header{};
    Word present[bitmap_words]{};
    Held entries[fanout];
};

template <class Node, std::size_t... Indices>
void construct_entries(store::ObjectMemory<Node> memory, std::index_sequence<Indices...>) {
    using Held = typename Node::Held;
    // Establish every subobject lifetime without asking a plain-value author
    // to provide a default constructor. No stored-reference object uses this.
    ::new (static_cast<void *>(store::LayoutAccess::address(memory)))
        Node{Header{}, {}, {(static_cast<void>(Indices), PlainZero<Held>{})...}};
}

template <class Node> void construct_node(store::ObjectMemory<Node> memory) {
    Node *address = store::LayoutAccess::address(memory);
    if constexpr (std::is_default_constructible_v<Node>) {
        std::construct_at(address);
    } else {
        static_assert(base::PlainValue<typename Node::Held>);
        construct_entries(memory, std::make_index_sequence<Node::fanout>{});
    }
}
} // namespace gyldan::radix_map::detail

namespace gyldan::store {
template <class S, class Width> struct ObjectLayout<radix_map::detail::Branch<S, Width>, S> {
    using Node = radix_map::detail::Branch<S, Width>;

    static void construct(ObjectMemory<Node> memory) {
        radix_map::detail::construct_node(memory);
    }

    static void clone(ObjectMemory<Node> memory, const Node &source) {
        construct(memory);
        auto *target = LayoutAccess::address(memory);
        LayoutAccess::clone_field(target->header, source.header);
        LayoutAccess::clone_field(target->children, source.children);
    }
};

template <class S, class Value, class Width>
struct ObjectLayout<radix_map::detail::Leaf<S, Value, Width>, S> {
    using Node = radix_map::detail::Leaf<S, Value, Width>;

    static void construct(ObjectMemory<Node> memory) {
        if constexpr (Node::reference_payload) {
            radix_map::detail::construct_node(memory);
        } else {
            radix_map::detail::construct_entries(memory, std::make_index_sequence<Node::fanout>{});
            // Plain values are held as bytes. Constructor defaults and padding
            // must not make never-present slots nonzero or nondeterministic.
            std::memset(static_cast<void *>(LayoutAccess::address(memory)->entries), 0,
                        sizeof(LayoutAccess::address(memory)->entries));
        }
    }

    static void clone(ObjectMemory<Node> memory, const Node &source) {
        construct(memory);
        auto *target = LayoutAccess::address(memory);
        LayoutAccess::clone_field(target->header, source.header);
        LayoutAccess::clone_field(target->present, source.present);
        LayoutAccess::clone_field(target->entries, source.entries);
        constexpr auto tail = offsetof(Node, entries) + sizeof(source.entries);
        std::memcpy(reinterpret_cast<std::byte *>(target) + tail,
                    reinterpret_cast<const std::byte *>(&source) + tail, sizeof(Node) - tail);
    }
};
} // namespace gyldan::store
