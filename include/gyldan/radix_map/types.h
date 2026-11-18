#pragma once
#include <bit>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <gyldan/base/error.h>
#include <gyldan/base/number.h>

namespace gyldan::radix_map {
template <class Key>
concept DenseKey = base::UnsignedTypedNumber<Key>;
enum class LevelFault { above_highest, below_leaf };
enum class WidthFault { not_a_power_of_two, too_small };
enum class BatchFault { failed_preparation, already_committed, key_not_prepared };

template <class Reason> class Refused : public std::logic_error {
    Reason reason_;

  public:
    explicit Refused(Reason reason)
        : std::logic_error("radix-map argument refused"), reason_(reason) {}

    Reason fault() const noexcept {
        return reason_;
    }
};

using InvalidLevel = Refused<LevelFault>;
using InvalidWidth = Refused<WidthFault>;
using InvalidBatchUse = Refused<BatchFault>;
enum class Removal { removed, absent };

class NodeWidth : public base::TypedNumber<NodeWidth, std::uint64_t> {
  public:
    static constexpr NodeWidth entries(std::uint64_t count) {
        if (count < 2) {
            throw InvalidWidth(WidthFault::too_small);
        }
        if (!std::has_single_bit(count)) {
            throw InvalidWidth(WidthFault::not_a_power_of_two);
        }
        return NodeWidth(count);
    }

    static constexpr NodeWidth standard() noexcept {
        return NodeWidth(64);
    }

  private:
    friend struct base::NumberAccess;

    constexpr explicit NodeWidth(std::uint64_t count) noexcept : TypedNumber(count) {}

    static constexpr NodeWidth from_representation(std::uint64_t count) {
        return entries(count);
    }
};

struct Width2 {
    static constexpr NodeWidth value = NodeWidth::entries(2);
};

struct Width4 {
    static constexpr NodeWidth value = NodeWidth::entries(4);
};

struct Width64 {
    static constexpr NodeWidth value = NodeWidth::standard();
};

struct Width8 {
    static constexpr NodeWidth value = NodeWidth::entries(8);
};

struct Width16 {
    static constexpr NodeWidth value = NodeWidth::entries(16);
};

// Alpha directory layout policy. Rebuild/replay data when changing this width.
using DirectoryWidth = Width64;

template <DenseKey Key, class Width>
class MapLevel : public base::TypedNumber<MapLevel<Key, Width>, std::uint64_t> {
    using Self = MapLevel;
    static constexpr auto width = base::NumberAccess::raw(Width::value);
    static_assert(width >= 2 && std::has_single_bit(width));
    static constexpr unsigned digit_bits = static_cast<unsigned>(std::countr_zero(width));
    static constexpr unsigned key_bits =
        static_cast<unsigned>(std::numeric_limits<typename Key::representation>::digits);

  public:
    static constexpr Self none() noexcept {
        return Self(0);
    }

    static constexpr Self leaf() noexcept {
        return Self(1);
    }

    static constexpr Self highest() noexcept {
        return Self((key_bits + digit_bits - 1) / digit_bits);
    }

    constexpr bool is_none() const noexcept {
        return this->raw() == 0;
    }

    constexpr bool is_leaf() const noexcept {
        return this->raw() == 1;
    }

    constexpr Self above() const {
        if (*this == highest()) {
            throw InvalidLevel(LevelFault::above_highest);
        }
        return Self(this->raw() + 1);
    }

    constexpr Self below() const {
        if (this->raw() <= 1) {
            throw InvalidLevel(LevelFault::below_leaf);
        }
        return Self(this->raw() - 1);
    }

  private:
    friend struct base::NumberAccess;

    constexpr explicit MapLevel(std::uint64_t value) noexcept
        : base::TypedNumber<Self, std::uint64_t>(value) {}

    static constexpr Self from_representation(std::uint64_t value) {
        if (value > base::NumberAccess::raw(highest())) {
            throw base::Damaged(base::Damage::invalid_value);
        }
        return Self(value);
    }
};
} // namespace gyldan::radix_map
