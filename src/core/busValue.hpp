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
#include <array>
#include <compare>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <memory>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <boost/stl_interfaces/iterator_interface.hpp>
#include <boost/stl_interfaces/reverse_iterator.hpp>

#include <core/logicWord.hpp>
#include <core/packedStorage.hpp>
#include <core/state.hpp>

namespace SILICON::core {

namespace detail {
  struct BusValueAccess;
}

/**
 * @brief LSB-first logic value with non-binary, special and value bitplanes.
 *
 * Mutable elements are proxies, not State references. Iterators are random
 * access but not contiguous. Structural changes invalidate iterators/proxies.
 * Writes to different elements may share a word and require external synchronization.
 * Element access on temporaries returns State values to avoid dangling proxies.
 * Up to 64 states are inline; larger values share one allocation across all planes.
 * Shrinking into the inline range releases heap storage; reserve() can retain a
 * larger allocation while growing a small value.
 */
class BusValue {
private:
  detail::PackedStorage storage;

  [[nodiscard]] State readState(const std::size_t index) const noexcept
  {
    const auto word = index / detail::wordBits;
    const auto bit  = index % detail::wordBits;
    return detail::decodeState(storage.plane(detail::Plane::nonBinary)[word],
                               storage.plane(detail::Plane::special)[word],
                               storage.plane(detail::Plane::value)[word], bit);
  }

  void writeState(const std::size_t index, const State state) noexcept
  {
    const auto word = index / detail::wordBits;
    const auto mask = detail::Word{1} << (index % detail::wordBits);
    for (auto p : detail::planes) {
      auto& target = storage.plane(p)[word];
      target       = (target & ~mask) | (detail::stateFill(state, p) & mask);
    }
  }

  detail::LogicWord readLogicWord(std::size_t word) const noexcept
  {
    return {storage.plane(detail::Plane::nonBinary)[word],
            storage.plane(detail::Plane::special)[word],
            storage.plane(detail::Plane::value)[word]};
  }
  void writeLogicWord(std::size_t word, detail::LogicWord value) noexcept
  {
    storage.plane(detail::Plane::nonBinary)[word] = value.nonBinary;
    storage.plane(detail::Plane::special)[word]   = value.special;
    storage.plane(detail::Plane::value)[word]     = value.value;
  }
  [[nodiscard]] detail::ConstLogicPlanes readPlanes() const noexcept
  {
    return {storage.usedPlane(detail::Plane::nonBinary),
            storage.usedPlane(detail::Plane::special),
            storage.usedPlane(detail::Plane::value)};
  }
  void requireSameWidth(const BusValue& other) const
  {
    if (size() != other.size())
      throw std::invalid_argument("BusValue logical operand widths must match");
  }
  void copyRangeTo(BusValue& destination, std::size_t sourceOffset,
                   std::size_t destinationOffset, std::size_t length) const noexcept
  {
    for (auto p : detail::planes)
      detail::copyRange(storage.usedPlane(p), destination.storage.usedPlane(p),
                        sourceOffset, destinationOffset, length);
  }

  friend struct detail::BusValueAccess;
  friend struct BusValueStorageTestAccess;

public:
  using value_type      = State;
  using size_type       = std::size_t;
  using difference_type = std::ptrdiff_t;
  using const_reference = State;

  class reference {
  private:
    BusValue* owner;
    size_type index;

  public:
    reference(BusValue& owner, const size_type index) noexcept
      : owner(&owner), index(index)
    {
    }
    reference(const reference&) = default;

    operator State() const noexcept { return owner->readState(index); }

    // Const assignment also allows writes through temporary iterator proxies.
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

  // Boost also derives the iterator traits, including the legacy input category
  // required when dereferencing returns a value or proxy rather than an lvalue.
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

    Iterator(Owner* owner, const std::ptrdiff_t position) noexcept
      : owner(owner), position(position)
    {
    }

  public:
    Iterator() = default;

    template <bool OtherConst>
      requires(IsConst && !OtherConst)
    Iterator(const Iterator<OtherConst>& other) noexcept
      : owner(other.owner), position(other.position)
    {
    }

    auto operator*() const noexcept { return (*owner)[static_cast<size_type>(position)]; }
    Iterator& operator+=(const difference_type offset) noexcept
    {
      position += offset;
      return *this;
    }
    template <bool OtherConst>
    difference_type operator-(const Iterator<OtherConst>& other) const noexcept
    {
      return position - other.position;
    }
    template <bool OtherConst>
    bool operator==(const Iterator<OtherConst>& other) const noexcept
    {
      return owner == other.owner && position == other.position;
    }
    template <bool OtherConst>
    std::strong_ordering operator<=>(const Iterator<OtherConst>& other) const noexcept
    {
      return position <=> other.position;
    }
    friend State iter_move(const Iterator& iterator) noexcept
    {
      return static_cast<State>(*iterator);
    }
  };

  using iterator               = Iterator<false>;
  using const_iterator         = Iterator<true>;
  using reverse_iterator       = boost::stl_interfaces::reverse_iterator<iterator>;
  using const_reverse_iterator = boost::stl_interfaces::reverse_iterator<const_iterator>;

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
      for (; first != last; ++first)
        push_back(static_cast<State>(*first));
    }
  }

  ~BusValue()                              = default;
  BusValue(const BusValue&)                = default;
  BusValue& operator=(const BusValue&)     = default;
  BusValue(BusValue&&) noexcept            = default;
  BusValue& operator=(BusValue&&) noexcept = default;
  BusValue& operator=(const std::initializer_list<State> states)
  {
    assign(states);
    return *this;
  }

  [[nodiscard]] static constexpr size_type max_size() noexcept
  {
    return detail::PackedStorage::max_size();
  }
  [[nodiscard]] size_type size() const noexcept { return storage.size(); }
  [[nodiscard]] bool      empty() const noexcept { return storage.size() == 0; }

  // Only mutable lvalues produce proxies; const& also accepts temporaries.
  State     operator[](const size_type index) const& noexcept { return readState(index); }
  reference operator[](const size_type index) & noexcept { return {*this, index}; }
  auto      at(this auto&& self, const size_type index)
  {
    if (index >= self.storage.size())
      throw std::out_of_range("BusValue index out of range");
    return std::forward_like<decltype(self)>(self)[index];
  }
  auto front(this auto&& self) noexcept
  {
    return std::forward_like<decltype(self)>(self)[0];
  }
  auto back(this auto&& self) noexcept
  {
    return std::forward_like<decltype(self)>(self)[self.storage.size() - 1];
  }

  auto begin(this auto&& self) noexcept
  {
    return Iterator<std::is_const_v<std::remove_reference_t<decltype(self)>>>{&self, 0};
  }
  auto end(this auto&& self) noexcept
  {
    return self.begin() + static_cast<difference_type>(self.storage.size());
  }
  auto rbegin(this auto&& self) noexcept
  {
    return boost::stl_interfaces::make_reverse_iterator(self.end());
  }
  auto rend(this auto&& self) noexcept
  {
    return boost::stl_interfaces::make_reverse_iterator(self.begin());
  }
  const_iterator         cbegin() const noexcept { return begin(); }
  const_iterator         cend() const noexcept { return end(); }
  const_reverse_iterator crbegin() const noexcept { return rbegin(); }
  const_reverse_iterator crend() const noexcept { return rend(); }

  void reserve(size_type size) { storage.reserve(size); }
  void resize(size_type size, State fill = State::LOW) { storage.resize(size, fill); }
  void push_back(State state) { storage.push_back(state); }
  void pop_back() { storage.pop_back(); }
  void clear() noexcept { storage.clear(); }
  void assign(size_type size, State state) { storage.assign(size, state); }
  template <std::input_iterator Input, std::sentinel_for<Input> Sentinel>
    requires std::convertible_to<std::iter_reference_t<Input>, State>
  void assign(Input first, Sentinel last)
  {
    BusValue replacement(first, last);
    swap(replacement);
  }
  void assign(const std::initializer_list<State> states)
  {
    assign(states.begin(), states.end());
  }
  void swap(BusValue& other) noexcept
  {
    if (this == &other)
      return;
    BusValue previous(std::move(other));
    other = std::move(*this);
    *this = std::move(previous);
  }
  friend void swap(BusValue& a, BusValue& b) noexcept { a.swap(b); }

  /** Copy an LSB-first subrange, retaining all three encoding bits per state. */
  [[nodiscard]] BusValue slice(const size_type offset, const size_type length) const
  {
    if (offset > storage.size() || length > storage.size() - offset)
      throw std::out_of_range("BusValue slice out of range");
    BusValue result;
    if (length == 0)
      return result;
    result.reserve(length);
    result.storage.setInitializedSize(length);
    if (length <= detail::wordBits) {
      for (auto p : detail::planes)
        result.storage.usedPlane(p)[0] =
            detail::extract(storage.usedPlane(p), offset, length)
            & detail::tailMask(length);
    } else {
      // Interior words are overwritten in bulk. Initialize only the partial
      // tail, whose high padding bits the range copy deliberately preserves.
      if (length % detail::wordBits != 0)
        for (auto p : detail::planes)
          result.storage.usedPlane(p)[result.storage.usedWords() - 1] = 0;
      copyRangeTo(result, offset, 0, length);
    }
    return result;
  }

  /** Replace a subrange without allocation or changing bits outside it. */
  void replace(const size_type offset, const BusValue& value)
  {
    if (offset > storage.size() || value.size() > storage.size() - offset)
      throw std::out_of_range("BusValue replacement out of range");
    // The only valid self-replacement covers the whole value at offset zero.
    if (this != &value)
      value.copyRangeTo(*this, 0, offset, value.size());
  }

  /** Elementwise logic; binary operands must have equal widths.
   *  Compound operations reuse storage and support aliasing. All five
   *  defined State encodings have logical semantics.
   */
  BusValue& operator&=(const BusValue& other)
  {
    requireSameWidth(other);
    for (size_type word = 0; word < storage.usedWords(); ++word)
      writeLogicWord(word, readLogicWord(word) & other.readLogicWord(word));
    return *this;
  }
  /** Broadcast a state across the bus without constructing a mask value. */
  BusValue& operator&=(const State state) noexcept
  {
    for (size_type word = 0; word < storage.usedWords(); ++word)
      writeLogicWord(word, (readLogicWord(word) & detail::LogicWord::fromState(state)));
    storage.clearPadding();
    return *this;
  }
  BusValue& operator|=(const BusValue& other)
  {
    requireSameWidth(other);
    for (size_type word = 0; word < storage.usedWords(); ++word)
      writeLogicWord(word, readLogicWord(word) | other.readLogicWord(word));
    return *this;
  }
  BusValue& operator^=(const BusValue& other)
  {
    requireSameWidth(other);
    for (size_type word = 0; word < storage.usedWords(); ++word)
      writeLogicWord(word, readLogicWord(word) ^ other.readLogicWord(word));
    return *this;
  }
  BusValue& invert() noexcept
  {
    for (size_type word = 0; word < storage.usedWords(); ++word)
      writeLogicWord(word, readLogicWord(word).inverted());
    storage.clearPadding();
    return *this;
  }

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

  bool operator==(const BusValue& other) const noexcept
  {
    return storage == other.storage;
  }
  std::strong_ordering operator<=>(const BusValue& other) const noexcept
  {
    return std::lexicographical_compare_three_way(begin(), end(), other.begin(),
                                                  other.end());
  }

  /** True when every state is LOW or HIGH; true for an empty value. */
  [[nodiscard]] bool isBinary() const noexcept
  {
    const auto planes = readPlanes();
    for (size_type word = 0; word < planes.size(); ++word)
      if (planes[detail::Plane::nonBinary][word] != 0)
        return false;
    return true;
  }

  /** True when every state is exactly LOW; true for an empty value. */
  [[nodiscard]] bool isZero() const noexcept
  {
    const auto planes = readPlanes();
    for (size_type word = 0; word < planes.size(); ++word)
      if ((planes[detail::Plane::nonBinary][word] | planes[detail::Plane::special][word]
           | planes[detail::Plane::value][word])
          != 0)
        return false;
    return true;
  }

  [[nodiscard]] bool hasUnknowns() const noexcept
  {
    const auto planes = readPlanes();
    for (size_type word = 0; word < planes.size(); ++word)
      if (planes[word].unknownOrFloating() != 0)
        return true;
    return false;
  }

  [[nodiscard]] bool hasHighImpedance() const noexcept
  {
    const auto planes = readPlanes();
    for (size_type word = 0; word < planes.size(); ++word)
      if (planes[word].highImpedance() != 0)
        return true;
    return false;
  }

  [[nodiscard]] bool hasErrors() const noexcept
  {
    const auto planes = readPlanes();
    for (size_type word = 0; word < planes.size(); ++word)
      if (planes[word].errors() != 0)
        return true;
    return false;
  }
};

namespace detail {

  // Narrow internal access for value-level operations that work on packed words.
  struct BusValueAccess {
    [[nodiscard]] static ConstLogicPlanes planes(const BusValue& value) noexcept
    {
      return {value.storage.usedPlane(Plane::nonBinary),
              value.storage.usedPlane(Plane::special),
              value.storage.usedPlane(Plane::value)};
    }
    [[nodiscard]] static LogicPlanes planes(BusValue& value) noexcept
    {
      return {value.storage.usedPlane(Plane::nonBinary),
              value.storage.usedPlane(Plane::special),
              value.storage.usedPlane(Plane::value)};
    }
    static void clearPadding(BusValue& value) noexcept { value.storage.clearPadding(); }
  };

}  // namespace detail

}  // namespace SILICON::core
