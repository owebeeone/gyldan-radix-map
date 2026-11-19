#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <tuple>
#include <gyldan/radix_map/radix_map.h>

namespace gyldan::radix_map::detail {
template <class S, class Key, class Value, class Width, std::size_t Capacity> struct DeltaHead {
    static constexpr auto store_type = store::ObjectType::named("rdelta");
    using Map = RadixMap<S, Key, Value, Width>;
    typename Map::StoredRoot base;
    Word kind{}, shape{}, created{}, count{}, deleted{};
    Word keys[Capacity]{};
    store::Held<S, Value> values[Capacity]{};
};
} // namespace gyldan::radix_map::detail

namespace gyldan::store {
template <class S, class K, class V, class W, std::size_t N>
struct ObjectLayout<radix_map::detail::DeltaHead<S, K, V, W, N>, S>
    : MemberLayout<radix_map::detail::DeltaHead<S, K, V, W, N>, S,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::base,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::kind,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::shape,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::created,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::count,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::deleted,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::keys,
                   &radix_map::detail::DeltaHead<S, K, V, W, N>::values> {};
} // namespace gyldan::store

namespace gyldan::radix_map {
namespace testing {
template <class Map> struct LookAsideInspect;
}

// Optional persistent directory experiment. Every root owns its bounded delta
// version. No process-local buffer is needed to recover or read old snapshots.
// Fixed-reference payloads only; this map does not expose physical leaf locators.
template <store::AllocationStore S, DenseKey Key, class Value, class Width = DirectoryWidth,
          std::size_t Capacity = 8>
class LookAsideMap {
    template <class> friend struct testing::LookAsideInspect;
    static_assert(Capacity > 0 && Capacity < 64);
    static_assert(store::RuntimeReferenceFamily<Value>::value);
    using Base = RadixMap<S, Key, Value, Width>;
    using Head = detail::DeltaHead<S, Key, Value, Width, Capacity>;
    using Ref = typename S::template fixed_ref<Head>;
    using Tx = typename S::transaction;
    static constexpr std::uint64_t kind = 0x67797264656c7431ULL;
    static constexpr auto shape = (base::NumberAccess::raw(Width::value) << 32) | Capacity;

  public:
    class Root {
        friend class LookAsideMap;
        Ref head_{};

        explicit Root(Ref head) : head_(std::move(head)) {}

      public:
        Root() = default;

        bool is_unallocated() const noexcept {
            return head_.is_null();
        }

        friend bool operator==(const Root &, const Root &) noexcept = default;
    };

  private:
    template <class View> static const Head &open(const View &view, const Root &root) {
        if (root.head_.template as<std::byte>().read_bytes(view).size() != sizeof(Head)) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        const auto &head = *root.head_.read(view);
        const auto count = head.count.value();
        if (head.kind.value() != kind) {
            throw base::Damaged(base::Damage::unknown_kind);
        }
        if (head.shape.value() != shape || count > Capacity || head.created.value() == 0 ||
            head.created.value() > base::NumberAccess::raw(view.number()) ||
            (head.deleted.value() >> count) != 0) {
            throw base::Damaged(base::Damage::invalid_value);
        }
        std::uint64_t seen = 0;
        for (std::size_t index = 0; index < count; ++index) {
            if (head.keys[index].value() >
                std::numeric_limits<typename Key::representation>::max()) {
                throw base::Damaged(base::Damage::invalid_value);
            }
            const auto bit = std::uint64_t{1} << (head.keys[index].value() & 63);
            if ((seen & bit) != 0) {
                for (std::size_t prior = 0; prior < index; ++prior) {
                    if (head.keys[index].value() == head.keys[prior].value()) {
                        throw base::Damaged(base::Damage::inconsistent);
                    }
                }
            }
            seen |= bit;
        }
        return head;
    }

    static Key key_of(std::uint64_t value) {
        return base::NumberAccess::make<Key>(static_cast<typename Key::representation>(value));
    }

    static Ref head_of(const Root &root) {
        return root.head_;
    }

  public:
    class StoredRoot {
        friend struct store::LayoutAccess;
        typename S::template stored_fixed_ref<Head> head_{};
        detail::Word reserved_{};

        void clone_word(const StoredRoot &source) noexcept {
            store::LayoutAccess::clone_field(head_, source.head_);
            reserved_ = source.reserved_;
        }

      public:
        StoredRoot() = default;
        StoredRoot(const StoredRoot &) = delete;
        StoredRoot &operator=(const StoredRoot &) = delete;

        template <class View> Root load(const View &view) const {
            if (reserved_.value() != 0) {
                throw base::Damaged(base::Damage::invalid_value);
            }
            Root root(head_.load(view));
            if (!root.is_unallocated()) {
                static_cast<void>(open(view, root));
            }
            return root;
        }

        void store(Tx &tx, const Root &root) {
            if (!root.is_unallocated()) {
                static_cast<void>(open(tx, root));
            }
            head_.store(tx, root.head_);
            reserved_ = std::uint64_t{0};
        }

        static auto prepare(Tx &tx, store::FieldSlot<S, StoredRoot> holder, const Root &root) {
            if (!root.is_unallocated()) {
                static_cast<void>(open(tx, root));
            }
            return std::tuple{holder.member(&StoredRoot::head_).prepare(root.head_),
                              holder.member(&StoredRoot::reserved_).prepare(detail::Word{})};
        }
    };

    class Batch {
        Tx *tx_;
        Root root_;
        std::optional<store::Created<Ref, Head, S>> head_;
        std::unique_ptr<typename Base::Batch> folding_;
        std::array<std::uint64_t, Capacity> keys_{};
        std::array<Value, Capacity> values_{};
        std::array<bool, Capacity> loaded_{};
        std::size_t count_ = 0;
        std::uint64_t deleted_ = 0;
        using BaseWrite = decltype(Base::StoredRoot::prepare(
            std::declval<Tx &>(), std::declval<store::FieldSlot<S, typename Base::StoredRoot>>(),
            std::declval<const typename Base::Root &>()));
        std::optional<BaseWrite> base_write_;
        template <class Field> using Write = std::optional<store::PreparedWrite<S, Field>>;
        std::array<Write<detail::Word>, Capacity> key_writes_{};
        std::array<Write<store::Held<S, Value>>, Capacity> value_writes_{};
        Write<detail::Word> count_write_;
        Write<detail::Word> deleted_write_;
        enum class Life { preparing, failed, committed };
        Life life_ = Life::preparing;

        void writable() {
            if (head_) {
                return;
            }
            if (root_.is_unallocated()) {
                head_.emplace(Ref::create(*tx_, [&](Head &head) {
                    head.kind = kind;
                    head.shape = shape;
                    head.created = base::NumberAccess::raw(tx_->number());
                }));
            } else {
                const auto &source = open(*tx_, root_);
                if (source.created.value() == base::NumberAccess::raw(tx_->number())) {
                    head_.emplace(
                        store::Created<Ref, Head, S>{root_.head_, root_.head_.write(*tx_)});
                } else {
                    head_.emplace(Ref::copy(*tx_, source));
                    head_->object.slot(&Head::created)
                        .store(detail::Word(base::NumberAccess::raw(tx_->number())));
                }
            }
            root_ = Root(head_->ref);
        }

        void fold() {
            // Keep all consolidation writes prepared until this batch commits.
            // Reuse owned paths without exposing a partially folded base.
            if (!folding_) {
                folding_ = std::make_unique<typename Base::Batch>(
                    *tx_, head_->ref.read(*tx_)->base.load(*tx_));
            }
            for (std::size_t index = 0; index < count_; ++index) {
                if ((deleted_ & (std::uint64_t{1} << index)) == 0) {
                    if (!loaded_[index]) {
                        values_[index] =
                            store::read_held<S, Value>(*tx_, head_->ref.read(*tx_)->values[index]);
                        loaded_[index] = true;
                    }
                    folding_->set(key_of(keys_[index]), values_[index]);
                }
            }
            for (std::size_t index = 0; index < count_; ++index) {
                if ((deleted_ & (std::uint64_t{1} << index)) != 0) {
                    static_cast<void>(folding_->remove(key_of(keys_[index])));
                }
            }
            base_write_.emplace(Base::StoredRoot::prepare(*tx_, head_->object.slot(&Head::base),
                                                          folding_->prepared_root()));
            for (std::size_t index = 0; index < Capacity; ++index) {
                const auto slot = store::ElementIndex::of(index);
                key_writes_[index].emplace(
                    head_->object.slot(&Head::keys).element(slot).prepare(detail::Word{}));
                value_writes_[index].emplace(
                    head_->object.slot(&Head::values).element(slot).prepare(Value::null()));
                keys_[index] = 0;
                values_[index] = Value::null();
                loaded_[index] = true;
            }
            count_ = 0;
            deleted_ = 0;
        }

        void change(Key key, const Value &value, bool deleted) {
            static_cast<void>(prepared_root());
            try {
                writable();
                std::size_t index = 0;
                while (index < count_ && keys_[index] != base::NumberAccess::raw(key)) {
                    ++index;
                }
                if (index == count_ && count_ == Capacity) {
                    fold();
                    index = 0;
                }
                const auto slot = store::ElementIndex::of(index);
                value_writes_[index].emplace(
                    head_->object.slot(&Head::values).element(slot).prepare(value));
                key_writes_[index].emplace(
                    head_->object.slot(&Head::keys)
                        .element(slot)
                        .prepare(detail::Word(base::NumberAccess::raw(key))));
                const auto bit = std::uint64_t{1} << index;
                deleted_ = deleted ? deleted_ | bit : deleted_ & ~bit;
                deleted_write_.emplace(
                    head_->object.slot(&Head::deleted).prepare(detail::Word(deleted_)));
                if (index == count_) {
                    ++count_;
                }
                count_write_.emplace(
                    head_->object.slot(&Head::count).prepare(detail::Word(count_)));
                keys_[index] = base::NumberAccess::raw(key);
                values_[index] = value;
                loaded_[index] = true;
            } catch (...) {
                life_ = Life::failed;
                throw;
            }
        }

      public:
        Batch(Tx &tx, const Root &root) : tx_(&tx), root_(root) {
            static_cast<void>(tx.number());
            if (!root.is_unallocated()) {
                const auto &head = open(tx, root);
                count_ = static_cast<std::size_t>(head.count.value());
                deleted_ = head.deleted.value();
                for (std::size_t index = 0; index < count_; ++index) {
                    keys_[index] = head.keys[index].value();
                }
            }
        }

        Batch(const Batch &) = delete;
        Batch &operator=(const Batch &) = delete;

        void set(Key key, const Value &value) {
            change(key, value, false);
        }

        void erase(Key key) {
            change(key, Value::null(), true);
        }

        const Root &prepared_root() const {
            if (life_ != Life::preparing) {
                throw InvalidBatchUse(life_ == Life::failed ? BatchFault::failed_preparation
                                                            : BatchFault::already_committed);
            }
            static_cast<void>(tx_->number());
            return root_;
        }

        Root commit() && noexcept {
            if (life_ != Life::preparing) {
                std::terminate();
            }
            if (folding_) {
                static_cast<void>(std::move(*folding_).commit());
            }
            if (base_write_) {
                std::move(std::get<0>(*base_write_)).install();
                std::move(std::get<1>(*base_write_)).install();
            }
            for (auto &key : key_writes_) {
                if (key) {
                    std::move(*key).install();
                }
            }
            for (auto &value : value_writes_) {
                if (value) {
                    std::move(*value).install();
                }
            }
            if (count_write_) {
                std::move(*count_write_).install();
            }
            if (deleted_write_) {
                std::move(*deleted_write_).install();
            }
            life_ = Life::committed;
            return root_;
        }
    };

    struct Removed {
        Root root;
        Removal removal;
    };

    static Root empty() noexcept {
        return {};
    }

    template <class View>
    static std::optional<Value> find(const View &view, const Root &root, Key key) {
        static_cast<void>(view.number());
        if (root.is_unallocated()) {
            return std::nullopt;
        }
        const auto &head = open(view, root);
        for (std::size_t index = 0; index < head.count.value(); ++index) {
            if (head.keys[index].value() == base::NumberAccess::raw(key)) {
                if ((head.deleted.value() & (std::uint64_t{1} << index)) != 0) {
                    return std::nullopt;
                }
                return store::read_held<S, Value>(view, head.values[index]);
            }
        }
        return Base::find(view, head.base.load(view), key);
    }

    static Root set(Tx &tx, const Root &root, Key key, const Value &value) {
        Batch batch(tx, root);
        batch.set(key, value);
        return std::move(batch).commit();
    }

    static Removed remove(Tx &tx, const Root &root, Key key) {
        if (!find(tx, root, key)) {
            return {root, Removal::absent};
        }
        Batch batch(tx, root);
        batch.erase(key);
        return {std::move(batch).commit(), Removal::removed};
    }

    template <class View, class Visit>
    static void for_each(const View &view, const Root &root, Visit &&visit) {
        static_cast<void>(view.number());
        if (root.is_unallocated()) {
            return;
        }
        const auto &head = open(view, root);
        std::map<Key, Value> entries;
        Base::for_each(view, head.base.load(view),
                       [&](Key key, const Value &value) { entries.emplace(key, value); });
        for (std::size_t index = 0; index < head.count.value(); ++index) {
            const auto key = key_of(head.keys[index].value());
            if ((head.deleted.value() & (std::uint64_t{1} << index)) != 0) {
                entries.erase(key);
            } else {
                entries.insert_or_assign(key, store::read_held<S, Value>(view, head.values[index]));
            }
        }
        for (const auto &[key, value] : entries) {
            std::invoke(visit, key, value);
        }
    }

    template <class View> static bool is_empty(const View &view, const Root &root) {
        bool empty = true;
        for_each(view, root, [&](Key, const Value &) { empty = false; });
        return empty;
    }
};
} // namespace gyldan::radix_map
