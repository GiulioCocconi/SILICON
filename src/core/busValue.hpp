/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#pragma once

#include <algorithm>
#include <compare>
#include <concepts>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <ranges>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <boost/stl_interfaces/iterator_interface.hpp>

#include <core/logicWord.hpp>
#include <core/packedStorage.hpp>
#include <core/state.hpp>

namespace SILICON::core {

namespace detail {
  struct BusValueAccess;
}

/** @brief Controls numerical interpretation of the most-significant logical bit. */
enum class Signedness : bool { UNSIGNED = false, SIGNED = true };

/**
 * @brief LSB-first packed logic value; up to 64 states are stored inline.
 *
 * Mutable elements are proxies, and iterators are random access, not contiguous.
 * Structural changes invalidate proxies and iterators. Access on temporaries
 * returns State values. Writes to separate elements may share a storage word
 * and require external synchronization.
 *
 * Bitwise operations use gate semantics: Z acts as X and E propagates.
 * Bus-to-bus bitwise operations require equal widths and throw
 * std::invalid_argument before modifying the destination if widths differ.
 */
class BusValue {
private:
  detail::PackedStorage storage;

  [[nodiscard]] State readState(const std::size_t index) const noexcept
  {
    return storage.view()[index / detail::wordBits].stateAt(index % detail::wordBits);
  }

  void writeState(const std::size_t index, const State state) noexcept
  {
    const auto view = storage.view();
    const auto word = index / detail::wordBits;
    const auto mask = detail::Word{1} << (index % detail::wordBits);
    for (const auto p : detail::planes) {
      auto& target = view[p][word];
      target       = (target & ~mask) | (detail::stateFill(state, p) & mask);
    }
  }

  void requireSameWidth(const BusValue& other) const
  {
    if (size() != other.size()) {
      throw std::invalid_argument("BusValue operands must have matching bit widths");
    }
  }

  BusValue& transformWords(const BusValue& other, const auto operation)
  {
    requireSameWidth(other);
    const auto target = storage.view();
    const auto source = other.storage.view();
    for (std::size_t word = 0; word < target.size(); ++word)
      target.set(word, operation(target[word], source[word]));
    return *this;
  }

  BusValue& transformWords(const auto operation) noexcept
  {
    const auto target = storage.view();
    for (std::size_t word = 0; word < target.size(); ++word)
      target.set(word, operation(target[word]));
    storage.clearPadding();
    return *this;
  }

  BusValue(const detail::PackedStorage& source, const std::size_t offset,
           const std::size_t length)
    : storage(source, offset, length)
  {
  }

  friend struct detail::BusValueAccess;
  friend struct BusValueStorageTestAccess;

public:
  using value_type      = State;
  using size_type       = std::size_t;
  using difference_type = std::ptrdiff_t;
  using const_reference = State;

  /** @brief Writable element proxy spanning three packed encoding planes. */
  class reference {
  private:
    BusValue* owner;
    size_type index;

  public:
    constexpr reference(BusValue& owner, const size_type index) noexcept
      : owner(&owner), index(index)
    {
    }

    reference(const reference&) = default;

    [[nodiscard]] operator State() const noexcept { return owner->readState(index); }

    const reference& operator=(const State state) const noexcept
    {
      owner->writeState(index, state);
      return *this;
    }

    const reference& operator=(const reference& other) const noexcept
    {
      return *this = static_cast<State>(other);
    }

    friend void swap(const reference a, const reference b) noexcept
    {
      const State previous = a;
      a                    = b;
      b                    = previous;
    }
  };

  template <bool IsConst>
  class Iterator : public boost::stl_interfaces::iterator_interface<
                       std::random_access_iterator_tag, State,
                       std::conditional_t<IsConst, State, BusValue::reference>, void> {
  private:
    using Owner             = std::conditional_t<IsConst, const BusValue, BusValue>;
    Owner*         owner    = nullptr;
    std::ptrdiff_t position = 0;

    friend class BusValue;
    template <bool> friend class Iterator;

    constexpr Iterator(Owner* owner, const std::ptrdiff_t position) noexcept
      : owner(owner), position(position)
    {
    }

  public:
    Iterator() = default;

    template <bool OtherConst>
      requires(IsConst && !OtherConst)
    constexpr Iterator(const Iterator<OtherConst>& other) noexcept
      : owner(other.owner), position(other.position)
    {
    }

    [[nodiscard]] auto operator*() const noexcept
    {
      return (*owner)[static_cast<size_type>(position)];
    }

    Iterator& operator+=(const difference_type offset) noexcept
    {
      position += offset;
      return *this;
    }

    template <bool OtherConst>
    [[nodiscard]] constexpr difference_type
    operator-(const Iterator<OtherConst>& other) const noexcept
    {
      return position - other.position;
    }

    template <bool OtherConst>
    [[nodiscard]] constexpr bool
    operator==(const Iterator<OtherConst>& other) const noexcept
    {
      return owner == other.owner && position == other.position;
    }

    template <bool OtherConst>
    [[nodiscard]] constexpr std::strong_ordering
    operator<=>(const Iterator<OtherConst>& other) const noexcept
    {
      return position <=> other.position;
    }

    [[nodiscard]] friend constexpr State iter_move(const Iterator& iterator) noexcept
    {
      return static_cast<State>(*iterator);
    }
  };

  using iterator       = Iterator<false>;
  using const_iterator = Iterator<true>;

  BusValue() noexcept = default;

  explicit BusValue(const size_type size, const State fill = State::LOW) : BusValue()
  {
    assign(size, fill);
  }

  BusValue(const std::initializer_list<State> states)
    : BusValue(states.begin(), states.end())
  {
  }

  template <std::input_iterator Input, std::sentinel_for<Input> Sentinel>
    requires std::convertible_to<std::iter_reference_t<Input>, State>
  BusValue(Input first, Sentinel last) : BusValue()
  {
    if constexpr (std::sized_sentinel_for<Sentinel, Input>) {
      resize(static_cast<size_type>(last - first));
      std::ranges::copy(first, last, iterator{this, 0});
    } else {
      for (; first != last; ++first) {
        push_back(static_cast<State>(*first));
      }
    }
  }

  [[nodiscard]] static constexpr size_type max_size() noexcept
  {
    return detail::PackedStorage::max_size();
  }

  [[nodiscard]] size_type size() const noexcept { return storage.size(); }
  [[nodiscard]] bool      empty() const noexcept { return storage.size() == 0; }

  // --- Element Access via C++23 Deducing This ---

  [[nodiscard]] State operator[](const size_type index) const& noexcept
  {
    return readState(index);
  }

  [[nodiscard]] reference operator[](const size_type index) & noexcept
  {
    return {*this, index};
  }

  decltype(auto) front(this auto&& self) noexcept
  {
    return std::forward_like<decltype(self)>(self)[0];
  }

  decltype(auto) back(this auto&& self) noexcept
  {
    return std::forward_like<decltype(self)>(self)[self.storage.size() - 1];
  }

  // --- Iterators ---

  auto begin(this auto&& self) noexcept
  {
    using Self = decltype(self);
    return Iterator<std::is_const_v<std::remove_reference_t<Self>>>{&self, 0};
  }

  auto end(this auto&& self) noexcept
  {
    return self.begin() + static_cast<difference_type>(self.storage.size());
  }

  // --- Storage Management ---

  void reserve(const size_type size) { storage.reserve(size); }
  void resize(const size_type size, const State fill = State::LOW)
  {
    storage.resize(size, fill);
  }
  void push_back(const State state) { storage.push_back(state); }
  void clear() noexcept { storage.clear(); }
  void assign(const size_type size, const State state) { storage.assign(size, state); }

  /**
   * @brief Extracts an independent packed subrange, retaining all encoding bits.
   * @throws std::out_of_range If [offset, offset + length) exceeds size().
   */
  [[nodiscard]] BusValue slice(const size_type offset, const size_type length) const
  {
    return BusValue(storage, offset, length);
  }

  /**
   * @brief Replaces value.size() states starting at @p offset without resizing.
   * @throws std::out_of_range If @p value does not fit starting at @p offset.
   */
  void replace(const size_type offset, const BusValue& value)
  {
    storage.replace(offset, value.storage);
  }

  BusValue& operator&=(const BusValue& other)
  {
    return transformWords(other, [](auto a, auto b) { return a & b; });
  }

  BusValue& operator&=(const State state) noexcept
  {
    const auto operand = detail::LogicWord::fromState(state);
    return transformWords([operand](auto word) { return word & operand; });
  }

  BusValue& operator|=(const BusValue& other)
  {
    return transformWords(other, [](auto a, auto b) { return a | b; });
  }

  BusValue& operator^=(const BusValue& other)
  {
    return transformWords(other, [](auto a, auto b) { return a ^ b; });
  }

  BusValue& invert() noexcept
  {
    return transformWords([](auto word) { return word.inverted(); });
  }

  // --- Non-Member Logic Operators ---

  [[nodiscard]] friend BusValue operator&(BusValue lhs, const BusValue& rhs)
  {
    lhs &= rhs;
    return lhs;
  }

  [[nodiscard]] friend BusValue operator&(BusValue lhs, const State rhs) noexcept
  {
    lhs &= rhs;
    return lhs;
  }

  [[nodiscard]] friend BusValue operator|(BusValue lhs, const BusValue& rhs)
  {
    lhs |= rhs;
    return lhs;
  }

  [[nodiscard]] friend BusValue operator^(BusValue lhs, const BusValue& rhs)
  {
    lhs ^= rhs;
    return lhs;
  }

  [[nodiscard]] friend BusValue operator!(BusValue value) noexcept
  {
    value.invert();
    return value;
  }

  [[nodiscard]] bool operator==(const BusValue& other) const noexcept
  {
    return storage == other.storage;
  }

  /**
   * @brief Orders the LSB-first State sequences lexicographically.
   * @note Use compare() for numerical ordering.
   */
  [[nodiscard]] std::strong_ordering operator<=>(const BusValue& other) const noexcept
  {
    return std::lexicographical_compare_three_way(begin(), end(), other.begin(),
                                                  other.end());
  }

  // --- Signal Classifications ---

  /** @brief True when every state is LOW or HIGH; true for an empty value. */
  [[nodiscard]] bool isBinary() const noexcept
  {
    const auto planes = storage.view();
    return std::ranges::all_of(planes[detail::Plane::nonBinary],
                               [](const auto word) { return word == 0; });
  }

  /** @brief True when every state is LOW; true for an empty value. */
  [[nodiscard]] bool isZero() const noexcept
  {
    const auto planes = storage.view();
    return std::ranges::all_of(std::views::iota(size_type{0}, planes.size()),
                               [planes](const auto word) {
                                 return (planes[detail::Plane::nonBinary][word]
                                         | planes[detail::Plane::special][word]
                                         | planes[detail::Plane::value][word])
                                        == 0;
                               });
  }

  /** @brief True for any UNKNOWN or HIGH_IMPEDANCE state; excludes ERROR. */
  [[nodiscard]] bool hasUnknowns() const noexcept
  {
    const auto planes = storage.view();
    return std::ranges::any_of(
        std::views::iota(size_type{0}, planes.size()),
        [planes](const auto word) { return planes[word].unknownOrFloating() != 0; });
  }

  [[nodiscard]] bool hasHighImpedance() const noexcept
  {
    const auto planes = storage.view();
    return std::ranges::any_of(
        std::views::iota(size_type{0}, planes.size()),
        [planes](const auto word) { return planes[word].highImpedance() != 0; });
  }

  [[nodiscard]] bool hasErrors() const noexcept
  {
    const auto planes = storage.view();
    return std::ranges::any_of(
        std::views::iota(size_type{0}, planes.size()),
        [planes](const auto word) { return planes[word].errors() != 0; });
  }
};

namespace detail {

  /**
   * @brief Internal access to the active packed planes.
   * @note Bulk writers must clear final-word padding before publishing a value.
   */
  struct BusValueAccess {
    [[nodiscard]] static auto planes(auto& value) noexcept
    {
      return value.storage.view();
    }

    static void clearPadding(BusValue& value) noexcept { value.storage.clearPadding(); }
  };

}  // namespace detail

}  // namespace SILICON::core
