#pragma once
#include <algorithm>
#include <limits>
#include <span>
#include <gyldan/radix_map/radix_map.h>

namespace gyldan::radix_map {

struct RuntimeWidth {};

struct NodeOptions {
    std::uint64_t node_size = base::NumberAccess::raw(NodeWidth::standard());
};

// A radix directory whose node width comes from the owning working copy.
// Prepared writes install only after the whole operation has been admitted.
template <store::AllocationStore S, DenseKey Key, store::HeldValue<S> Value>
class RuntimeRadixMap {
    using Representation = typename Key::representation;
    using NodeRef = typename S::template fixed_ref<std::byte>;
    using StoredNodeRef = typename S::template stored_fixed_ref<std::byte>;
    using Held = store::Held<S, Value>;
    using Tx = typename S::transaction;
    using Word = detail::Word;
    using Bytes = std::span<const std::byte>;
    static constexpr auto default_width = base::NumberAccess::raw(NodeWidth::standard());
    static constexpr auto key_max = std::numeric_limits<Representation>::max();
    static constexpr auto key_bits = std::numeric_limits<Representation>::digits;
    static constexpr std::size_t bitmap_bits = std::numeric_limits<std::uint64_t>::digits;
    static_assert(key_bits <= 64);
    static_assert(base::StoreObject<Held> && alignof(Held) <= 8);
    static_assert(alignof(StoredNodeRef) <= 8);

    struct Header {
        Word kind{};
        Word level{};
        Word created{};
        Word width{};
        Word entry_size{};
    };

    enum class Kind : std::uint64_t { leaf = 0x677972746c656166ULL, branch = 0x6779727462726e63ULL };
    static_assert(sizeof(Header) == 40);

    struct Shape {
        std::size_t width;
        std::size_t bitmap_words;
        std::size_t entry_offset;
        std::size_t leaf_bytes;
        std::size_t branch_bytes;

        explicit Shape(std::uint64_t requested) {
            if (requested < 2) {
                throw InvalidWidth(WidthFault::too_small);
            }
            constexpr auto maximum = std::numeric_limits<std::size_t>::max();
            if (requested > (maximum - sizeof(Header)) / sizeof(StoredNodeRef)) {
                throw store::AllocationRefused(store::AllocationFault::too_large);
            }
            width = static_cast<std::size_t>(requested);
            bitmap_words = (width - 1) / bitmap_bits + 1;
            entry_offset = sizeof(Header) + bitmap_words * sizeof(Word);
            if (width > (maximum - entry_offset) / sizeof(Held)) {
                throw store::AllocationRefused(store::AllocationFault::too_large);
            }
            leaf_bytes = entry_offset + width * sizeof(Held);
            branch_bytes = sizeof(Header) + width * sizeof(StoredNodeRef);
        }

        static constexpr auto bitmap(std::size_t word) noexcept {
            return sizeof(Header) + word * sizeof(Word);
        }

        constexpr auto entry(std::size_t slot) const noexcept {
            return entry_offset + slot * sizeof(Held);
        }

        static constexpr auto child(std::size_t slot) noexcept {
            return sizeof(Header) + slot * sizeof(StoredNodeRef);
        }
    };

    struct Geometry {
        Shape shape;
        std::array<std::uint64_t, key_bits> divisors{};
        std::size_t levels = 1;
        bool binary;

        explicit Geometry(std::uint64_t width) : shape(width), binary(std::has_single_bit(width)) {
            divisors[0] = 1;
            while (divisors[levels - 1] <= key_max / width) {
                divisors[levels] = divisors[levels - 1] * width;
                ++levels;
            }
        }

        std::uint64_t quotient(std::uint64_t index, std::size_t digits) const noexcept {
            if (digits >= levels) {
                return 0;
            }
            const auto divisor = divisors[digits];
            return binary ? index >> std::countr_zero(divisor) : index / divisor;
        }

        std::size_t slot(std::uint64_t index, std::size_t level) const noexcept {
            const auto local = quotient(index, level - 1);
            return static_cast<std::size_t>(binary ? local & (shape.width - 1)
                                                   : local % shape.width);
        }

        bool holds(std::uint64_t index, std::size_t level) const noexcept {
            return level != 0 && quotient(index, level) == 0;
        }

        std::uint64_t extend(std::uint64_t prefix, std::size_t level, std::size_t slot) const {
            const auto divisor = divisors[level - 1];
            if (slot > (key_max - prefix) / divisor) {
                throw base::Damaged(base::Damage::invalid_value);
            }
            return prefix + slot * divisor;
        }
    };

    template <class View> static std::uint64_t width_of(const View &view) {
        if constexpr (requires { view.owner().tree_layout().radix_node_size; }) {
            return view.owner().tree_layout().radix_node_size;
        } else {
            static_cast<void>(view);
            return default_width;
        }
    }

    template <class Field> static const Field &field(Bytes bytes, std::size_t offset) noexcept {
        return *std::launder(reinterpret_cast<const Field *>(bytes.data() + offset));
    }

    static constexpr std::uint64_t bit(std::size_t slot) noexcept {
        return std::uint64_t{1} << (slot % bitmap_bits);
    }

    static bool present(Bytes leaf, std::size_t slot) noexcept {
        return (field<Word>(leaf, Shape::bitmap(slot / bitmap_bits)).value() & bit(slot)) != 0;
    }

    template <class View>
    static Bytes open(const View &view, const NodeRef &ref, std::size_t level, const Shape &shape) {
        const auto bytes = ref.read_bytes(view);
        const auto leaf = level == 1;
        if (bytes.size() < sizeof(Header)) {
            throw base::Damaged(base::Damage::cut_short);
        }
        if (bytes.size() != (leaf ? shape.leaf_bytes : shape.branch_bytes) ||
            reinterpret_cast<std::uintptr_t>(bytes.data()) % 8 != 0) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        const auto &header = field<Header>(bytes, 0);
        if (header.kind.value() != static_cast<std::uint64_t>(leaf ? Kind::leaf : Kind::branch) ||
            header.width.value() != shape.width || header.level.value() != level ||
            header.entry_size.value() != (leaf ? sizeof(Held) : sizeof(StoredNodeRef)) ||
            header.created.value() == base::NumberAccess::raw(store::TransactionNumber::initial()) ||
            header.created.value() > base::NumberAccess::raw(view.number())) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        const auto remainder = shape.width % bitmap_bits;
        if (leaf && remainder != 0) {
            const auto mask = (std::uint64_t{1} << remainder) - 1;
            if ((field<Word>(bytes, Shape::bitmap(shape.bitmap_words - 1)).value() & ~mask) != 0) {
                throw base::Damaged(base::Damage::invalid_value);
            }
        }
        return bytes;
    }

    struct NodeImage {
        store::AllocatedBytes<S> allocation;
        Bytes bytes;
    };

    static NodeImage fresh(Tx &tx, std::size_t level, const Shape &shape) {
        const auto leaf = level == 1;
        const auto size = base::ByteCount::bytes(leaf ? shape.leaf_bytes : shape.branch_bytes);
        auto image = NodeRef::allocate(tx, size, base::Alignment::word());
        Bytes contents;
        image.object.with_bytes([&](auto bytes) {
            std::ranges::fill(bytes, std::byte{0});
            auto *header = std::construct_at(reinterpret_cast<Header *>(bytes.data()));
            header->kind = static_cast<std::uint64_t>(leaf ? Kind::leaf : Kind::branch);
            header->level = level;
            header->created = base::NumberAccess::raw(tx.number());
            header->width = shape.width;
            header->entry_size = leaf ? sizeof(Held) : sizeof(StoredNodeRef);
            if (leaf) {
                for (std::size_t word = 0; word < shape.bitmap_words; ++word) {
                    std::construct_at(reinterpret_cast<Word *>(bytes.data() + Shape::bitmap(word)));
                }
                for (std::size_t slot = 0; slot < shape.width; ++slot) {
                    auto *entry = reinterpret_cast<Held *>(bytes.data() + shape.entry(slot));
                    if constexpr (std::same_as<Held, Value>) {
                        ::new (static_cast<void *>(entry)) Held(detail::PlainZero<Held>{});
                        std::memset(static_cast<void *>(entry), 0, sizeof(Held));
                    } else {
                        std::construct_at(entry);
                    }
                }
            } else {
                for (std::size_t slot = 0; slot < shape.width; ++slot) {
                    std::construct_at(reinterpret_cast<StoredNodeRef *>(
                        bytes.data() + Shape::child(slot)));
                }
            }
            contents = bytes;
        });
        return {std::move(image), contents};
    }

    static NodeImage writable(Tx &tx, const NodeRef &ref, std::size_t level, const Shape &shape) {
        if (ref.is_null()) {
            return fresh(tx, level, shape);
        }
        const auto source = open(tx, ref, level, shape);
        if (field<Header>(source, 0).created.value() == base::NumberAccess::raw(tx.number())) {
            return {{ref, ref.write_bytes(tx), base::ByteCount::bytes(source.size())}, source};
        }
        auto copy = fresh(tx, level, shape);
        if (level == 1) {
            for (std::size_t word = 0; word < shape.bitmap_words; ++word) {
                const auto offset = Shape::bitmap(word);
                auto occupied = field<Word>(source, offset).value();
                if (occupied != 0) {
                    copy.allocation.object.template slot<Word>(base::ByteOffset::at(offset))
                        .store(Word(occupied));
                }
                while (occupied != 0) {
                    const auto slot = word * bitmap_bits +
                                      static_cast<std::size_t>(std::countr_zero(occupied));
                    const auto at = shape.entry(slot);
                    copy.allocation.object.template slot<Held>(base::ByteOffset::at(at))
                        .store(store::read_held<S, Value>(tx, field<Held>(source, at)));
                    occupied &= occupied - 1;
                }
            }
        } else {
            for (std::size_t slot = 0; slot < shape.width; ++slot) {
                const auto at = Shape::child(slot);
                const auto child = field<StoredNodeRef>(source, at).load(tx);
                if (!child.is_null()) {
                    copy.allocation.object.template slot<StoredNodeRef>(base::ByteOffset::at(at))
                        .store(child);
                }
            }
        }
        return copy;
    }

  public:
    using Location = LeafLocation<NodeRef>;
    class StoredRoot;

    class Root {
        friend class RuntimeRadixMap;
        friend class StoredRoot;
        NodeRef node_{};
        std::size_t height_ = 0;
        std::uint64_t width_ = default_width;

        Root(NodeRef node, std::size_t height, std::uint64_t width) noexcept
            : node_(std::move(node)), height_(height), width_(width) {}

      public:
        Root() noexcept = default;
        bool is_unallocated() const noexcept { return node_.is_null(); }
        template <class View> bool is_empty(const View &view) const {
            return RuntimeRadixMap::is_empty(view, *this);
        }
        friend bool operator==(const Root &, const Root &) noexcept = default;
    };

  private:
    static void verify_height(const Root &root, const Geometry &geometry) {
        if (root.height_ > geometry.levels || root.is_unallocated() != (root.height_ == 0)) {
            throw base::Damaged(base::Damage::inconsistent);
        }
    }

    template <class View>
    static void verify_root(const View &view, const Root &root, const Geometry &geometry) {
        verify_height(root, geometry);
        if (!root.is_unallocated()) {
            static_cast<void>(open(view, root.node_, root.height_, geometry.shape));
        }
    }

  public:
    class StoredRoot {
        friend struct store::LayoutAccess;
        StoredNodeRef node_{};
        Word height_{};

        void clone_word(const StoredRoot &source) noexcept {
            store::LayoutAccess::clone_field(node_, source.node_);
            height_ = source.height_;
        }

      public:
        StoredRoot() noexcept = default;
        StoredRoot(const StoredRoot &) = delete;
        StoredRoot &operator=(const StoredRoot &) = delete;

        template <class View> Root load(const View &view, NodeOptions options) const {
            const Geometry geometry(options.node_size);
            if (height_.value() > geometry.levels) {
                throw base::Damaged(base::Damage::invalid_value);
            }
            Root result(node_.load(view), static_cast<std::size_t>(height_.value()), options.node_size);
            verify_root(view, result, geometry);
            return result;
        }

        template <class View> Root load(const View &view) const {
            return load(view, NodeOptions{.node_size = width_of(view)});
        }

        void store(Tx &tx, const Root &root) {
            verify_root(tx, root, Geometry(root.width_));
            node_.store(tx, root.node_);
            height_ = root.height_;
        }

        static auto prepare(Tx &tx, store::FieldSlot<S, StoredRoot> holder, const Root &root) {
            verify_root(tx, root, Geometry(root.width_));
            return std::tuple{holder.member(&StoredRoot::node_).prepare(root.node_),
                              holder.member(&StoredRoot::height_).prepare(Word(root.height_))};
        }
    };

    class Batch {
        using BranchKey = std::pair<std::size_t, std::uint64_t>;
        using LinkKey = std::pair<BranchKey, std::size_t>;

        struct PendingLink {
            NodeRef child;
            std::optional<store::PreparedWrite<S, StoredNodeRef>> write;
        };

        struct PendingBitmap {
            Word bitmap;
            std::optional<store::PreparedWrite<S, Word>> write;
        };

        Tx *tx_;
        Root root_;
        Geometry geometry_;
        enum class Life { preparing, failed, committed };
        Life life_ = Life::preparing;
        std::map<BranchKey, NodeImage> branches_;
        std::map<std::uint64_t, NodeImage> leaves_;
        std::map<LinkKey, PendingLink> links_;
        std::map<std::uint64_t, std::optional<store::PreparedWrite<S, Held>>> entries_;
        std::map<std::pair<std::uint64_t, std::size_t>, PendingBitmap> bitmaps_;

        void require_preparing() const {
            if (life_ != Life::preparing) {
                throw InvalidBatchUse(life_ == Life::failed ? BatchFault::failed_preparation
                                                            : BatchFault::already_committed);
            }
            static_cast<void>(tx_->number());
        }

        BranchKey branch_key(std::size_t level, std::uint64_t index) const noexcept {
            return {level, geometry_.quotient(index, level)};
        }

        NodeImage &branch(const NodeRef &at, BranchKey key) {
            const auto found = branches_.find(key);
            return found != branches_.end()
                       ? found->second
                       : branches_.emplace(key, writable(*tx_, at, key.first, geometry_.shape))
                             .first->second;
        }

        void prepare_child(const NodeImage &plan, LinkKey key, NodeRef child) {
            auto &link = links_[key];
            const auto offset = Shape::child(key.second);
            link.write.emplace(plan.allocation.object.template slot<StoredNodeRef>(
                base::ByteOffset::at(offset)).prepare(child));
            link.child = std::move(child);
        }

        NodeRef child_at(LinkKey key, Bytes branch) const {
            const auto pending = links_.find(key);
            return pending != links_.end()
                       ? pending->second.child
                       : field<StoredNodeRef>(branch, Shape::child(key.second)).load(*tx_);
        }

        bool occupied(std::uint64_t prefix, Bytes leaf, std::size_t slot) const {
            const auto pending = bitmaps_.find({prefix, slot / bitmap_bits});
            return pending == bitmaps_.end() ? present(leaf, slot)
                                             : (pending->second.bitmap.value() & bit(slot)) != 0;
        }

        NodeRef path(std::size_t level, const NodeRef &at, std::uint64_t index, const Value &value,
                     bool deleting) {
            const auto slot = geometry_.slot(index, level);
            if (level == 1) {
                const auto prefix = geometry_.quotient(index, 1);
                auto found = leaves_.find(prefix);
                if (found == leaves_.end()) {
                    found = leaves_.emplace(prefix, writable(*tx_, at, 1, geometry_.shape)).first;
                }
                const auto &plan = found->second;
                const auto word = slot / bitmap_bits;
                const auto at_word = Shape::bitmap(word);
                auto [position, inserted] = bitmaps_.try_emplace({prefix, word});
                auto &bitmap = position->second;
                const auto previous = inserted ? field<Word>(plan.bytes, at_word).value()
                                               : bitmap.bitmap.value();
                bitmap.bitmap = deleting ? previous & ~bit(slot) : previous | bit(slot);
                entries_[index].emplace(plan.allocation.object.template slot<Held>(
                    base::ByteOffset::at(geometry_.shape.entry(slot))).prepare(value));
                bitmap.write.emplace(plan.allocation.object.template slot<Word>(
                    base::ByteOffset::at(at_word)).prepare(bitmap.bitmap));
                return plan.allocation.ref;
            }
            const auto key = branch_key(level, index);
            const auto &plan = branch(at, key);
            const auto child = child_at({key, slot}, plan.bytes);
            const auto updated = path(level - 1, child, index, value, deleting);
            if (child != updated) {
                prepare_child(plan, {key, slot}, updated);
            }
            return plan.allocation.ref;
        }

        bool contains_index(std::uint64_t index) const {
            if (!geometry_.holds(index, root_.height_)) {
                return false;
            }
            auto at = root_.node_;
            for (auto level = root_.height_; level > 1; --level) {
                const auto key = branch_key(level, index);
                const auto plan = branches_.find(key);
                const auto bytes = plan != branches_.end() ? plan->second.bytes
                    : open(*tx_, at, level, geometry_.shape);
                at = child_at({key, geometry_.slot(index, level)}, bytes);
                if (at.is_null()) {
                    return false;
                }
            }
            const auto prefix = geometry_.quotient(index, 1);
            const auto plan = leaves_.find(prefix);
            const auto bytes = plan != leaves_.end() ? plan->second.bytes
                                                    : open(*tx_, at, 1, geometry_.shape);
            return occupied(prefix, bytes, geometry_.slot(index, 1));
        }

      public:
        Batch(Tx &tx, const Root &root) : tx_(&tx), root_(root), geometry_(root.width_) {
            static_cast<void>(tx.number());
            verify_root(tx, root, geometry_);
        }
        Batch(const Batch &) = delete;
        Batch &operator=(const Batch &) = delete;

        void set(Key key, const Value &value) {
            require_preparing();
            try {
                const auto index = base::NumberAccess::raw(key);
                std::size_t needed = 1;
                while (!geometry_.holds(index, needed)) {
                    ++needed;
                }
                if (root_.is_unallocated()) {
                    root_.height_ = needed;
                }
                while (root_.height_ < needed) {
                    ++root_.height_;
                    const auto position = branch_key(root_.height_, 0);
                    const auto &plan = branch(NodeRef::null(), position);
                    prepare_child(plan, {position, 0}, root_.node_);
                    root_.node_ = plan.allocation.ref;
                }
                root_.node_ = path(root_.height_, root_.node_, index, value, false);
            } catch (...) {
                life_ = Life::failed;
                throw;
            }
        }

        bool contains(Key key) const {
            require_preparing();
            return contains_index(base::NumberAccess::raw(key));
        }

        Removal remove(Key key)
            requires requires { { EmptySlot<S, Value>::make() } -> std::same_as<Value>; }
        {
            require_preparing();
            try {
                const auto index = base::NumberAccess::raw(key);
                if (!contains_index(index)) {
                    return Removal::absent;
                }
                root_.node_ = path(root_.height_, root_.node_, index, EmptySlot<S, Value>::make(), true);
                return Removal::removed;
            } catch (...) {
                life_ = Life::failed;
                throw;
            }
        }

        const Root &prepared_root() const {
            require_preparing();
            return root_;
        }

        Location prepared_location(Key key) const {
            require_preparing();
            const auto index = base::NumberAccess::raw(key);
            const auto prefix = geometry_.quotient(index, 1);
            const auto leaf = leaves_.find(prefix);
            const auto slot = geometry_.slot(index, 1);
            if (leaf == leaves_.end() || !occupied(prefix, leaf->second.bytes, slot)) {
                throw InvalidBatchUse(BatchFault::key_not_prepared);
            }
            return {leaf->second.allocation.ref, store::ElementIndex::of(slot)};
        }

        Root commit() && noexcept {
            if (life_ != Life::preparing) {
                std::terminate();
            }
            for (auto &link : links_) {
                std::move(*link.second.write).install();
            }
            for (auto &entry : entries_) {
                std::move(*entry.second).install();
            }
            for (auto &bitmap : bitmaps_) {
                std::move(*bitmap.second.write).install();
            }
            life_ = Life::committed;
            return root_;
        }
    };

    struct Removed { Root root; Removal removal; };

    static Root empty(NodeOptions options) {
        static_cast<void>(Shape(options.node_size));
        return Root(NodeRef::null(), 0, options.node_size);
    }

    static base::ByteCount allocation_size(NodeOptions options) {
        const Shape shape(options.node_size);
        return base::ByteCount::bytes(std::max(shape.branch_bytes, shape.leaf_bytes));
    }

  private:
    template <class View>
    static Bytes find_leaf(const View &view, const Root &root, std::uint64_t index,
                           const Geometry &geometry) {
        static_cast<void>(view.number());
        verify_height(root, geometry);
        if (!geometry.holds(index, root.height_)) {
            if (!root.is_unallocated()) {
                static_cast<void>(open(view, root.node_, root.height_, geometry.shape));
            }
            return {};
        }
        auto at = root.node_;
        for (auto level = root.height_; level > 1; --level) {
            const auto bytes = open(view, at, level, geometry.shape);
            at = field<StoredNodeRef>(bytes, Shape::child(geometry.slot(index, level))).load(view);
            if (at.is_null()) {
                return {};
            }
        }
        return open(view, at, 1, geometry.shape);
    }

    template <class View>
    static std::optional<Value> find_value(const View &view, Bytes leaf, std::size_t slot,
                                           const Shape &shape) {
        if (leaf.empty() || !present(leaf, slot)) {
            return std::nullopt;
        }
        const auto &entry = field<Held>(leaf, shape.entry(slot));
        if constexpr (std::same_as<Held, Value>) {
            return std::optional<Value>(std::in_place, detail::PlainCopy<Value>{entry});
        } else {
            return store::read_held<S, Value>(view, entry);
        }
    }

    template <bool Decode, class View, class Visit>
    static bool visit_node(const View &view, const NodeRef &at, std::size_t level,
                           std::uint64_t prefix, const Geometry &geometry, Visit &visit) {
        const auto bytes = open(view, at, level, geometry.shape);
        if (level == 1) {
            for (std::size_t word = 0; word < geometry.shape.bitmap_words; ++word) {
                auto occupied = field<Word>(bytes, Shape::bitmap(word)).value();
                while (occupied != 0) {
                    const auto slot = word * bitmap_bits +
                                      static_cast<std::size_t>(std::countr_zero(occupied));
                    const auto index = geometry.extend(prefix, level, slot);
                    if constexpr (!Decode) {
                        static_cast<void>(index);
                        return false;
                    } else {
                        const auto key = base::NumberAccess::make<Key>(static_cast<Representation>(index));
                        std::invoke(visit, key, store::read_held<S, Value>(
                            view, field<Held>(bytes, geometry.shape.entry(slot))));
                    }
                    occupied &= occupied - 1;
                }
            }
        } else {
            for (std::size_t slot = 0; slot < geometry.shape.width; ++slot) {
                const auto child = field<StoredNodeRef>(bytes, Shape::child(slot)).load(view);
                if (!child.is_null() && !visit_node<Decode>(view, child, level - 1,
                    geometry.extend(prefix, level, slot), geometry, visit)) {
                    return false;
                }
            }
        }
        return true;
    }

  public:
    template <class View>
    static std::optional<Value> find(const View &view, const Root &root, Key key) {
        const Geometry geometry(root.width_);
        const auto index = base::NumberAccess::raw(key);
        return find_value(view, find_leaf(view, root, index, geometry), geometry.slot(index, 1),
                          geometry.shape);
    }

    class Finger {
        static constexpr std::size_t ways = 8;
        struct Way { std::uint64_t prefix = 0; Bytes leaf{}; bool known = false; };
        Root root_{};
        std::optional<Geometry> geometry_;
        std::array<Way, ways> ways_{};

      public:
        template <class View>
        std::optional<Value> find(const View &view, const Root &root, Key key) {
            static_cast<void>(view.number());
            if (!geometry_ || !(root == root_)) {
                geometry_.emplace(root.width_);
                root_ = root;
                ways_ = {};
            }
            const auto index = base::NumberAccess::raw(key);
            const auto prefix = geometry_->quotient(index, 1);
            auto &way = ways_[static_cast<std::size_t>(prefix) & (ways - 1)];
            if (!way.known || way.prefix != prefix) {
                way = {prefix, find_leaf(view, root, index, *geometry_), true};
            }
            return find_value(view, way.leaf, geometry_->slot(index, 1), geometry_->shape);
        }
    };

    template <class View>
    static store::ReadValue<S, Value> read_at(const View &view, const Location &location,
                                             NodeOptions options) {
        const Shape shape(options.node_size);
        const auto leaf = open(view, location.leaf, 1, shape);
        const auto slot = base::NumberAccess::raw(location.slot);
        if (slot >= shape.width || !present(leaf, static_cast<std::size_t>(slot))) {
            throw base::Damaged(base::Damage::inconsistent);
        }
        return store::read_held<S, Value>(view, field<Held>(leaf, shape.entry(static_cast<std::size_t>(slot))));
    }

    template <class View>
    static store::ReadValue<S, Value> read_at(const View &view, const Location &location) {
        return read_at(view, location, NodeOptions{.node_size = width_of(view)});
    }

    template <class View, class Visit>
    static void for_each(const View &view, const Root &root, Visit &&visit) {
        static_cast<void>(view.number());
        const Geometry geometry(root.width_);
        verify_root(view, root, geometry);
        if (!root.is_unallocated()) {
            static_cast<void>(visit_node<true>(view, root.node_, root.height_, 0, geometry, visit));
        }
    }

    template <class View> static bool is_empty(const View &view, const Root &root) {
        static_cast<void>(view.number());
        const Geometry geometry(root.width_);
        verify_root(view, root, geometry);
        auto ignored = [] {};
        return root.is_unallocated() || visit_node<false>(view, root.node_, root.height_, 0, geometry, ignored);
    }

    static Root set(Tx &tx, const Root &root, Key key, const Value &value) {
        Batch batch(tx, root);
        batch.set(key, value);
        return std::move(batch).commit();
    }

    static Removed remove(Tx &tx, const Root &root, Key key)
        requires requires { { EmptySlot<S, Value>::make() } -> std::same_as<Value>; }
    {
        if (!find(tx, root, key)) {
            return {root, Removal::absent};
        }
        Batch batch(tx, root);
        const auto removal = batch.remove(key);
        return {std::move(batch).commit(), removal};
    }
};

template <store::AllocationStore S, DenseKey Key, store::HeldValue<S> Value, class Width>
using MapForWidth = std::conditional_t<std::same_as<Width, RuntimeWidth>,
                                       RuntimeRadixMap<S, Key, Value>, RadixMap<S, Key, Value, Width>>;

} // namespace gyldan::radix_map
