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

#include <core/state.hpp>

namespace SILICON::core {

enum class Signedness : bool;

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
  struct Heap {
    std::uint64_t* words;
    std::size_t    capacity;
  };
  union Storage {
    std::array<std::uint64_t, 3> local{};
    Heap                         heap;
  } storage;

  // One word per plane holds 64 states. Sharing the size word with the mode
  // keeps this object at 32 bytes on 64-bit platforms (128 inline bits need 56).
  // max_size() is below the limit of the count field.
  std::size_t count : (std::numeric_limits<std::size_t>::digits - 1) = 0;
  std::size_t dynamic : 1                                            = 0;

  [[nodiscard]] bool isDynamic() const noexcept { return dynamic != 0; }

  static std::size_t wordCount(const std::size_t size)
  {
    if (size > max_size())
      throw std::length_error("BusValue size exceeds packed storage limit");
    return size / 64 + (size % 64 != 0);
  }

  [[nodiscard]] std::size_t usedWords() const noexcept
  {
    return count / 64 + (count % 64 != 0);
  }

  [[nodiscard]] std::size_t capacityWords() const noexcept
  {
    return isDynamic() ? storage.heap.capacity : 1;
  }
  [[nodiscard]] auto* plane(this auto& self, const std::size_t index) noexcept
  {
    return (self.isDynamic() ? self.storage.heap.words : self.storage.local.data())
           + index * self.capacityWords();
  }

  [[nodiscard]] auto* nonBinaryPlane(this auto& self) noexcept { return self.plane(0); }
  [[nodiscard]] auto* specialPlane(this auto& self) noexcept { return self.plane(1); }
  [[nodiscard]] auto* valuePlane(this auto& self) noexcept { return self.plane(2); }

  void copyWordsTo(std::uint64_t* destination, const std::size_t stride) const noexcept
  {
    const auto used = usedWords();
    if (used == 0)
      return;
    if (isDynamic() && storage.heap.capacity == used && stride == used) {
      std::copy_n(storage.heap.words, used * 3, destination);
      return;
    }
    for (std::size_t p = 0; p < 3; ++p)
      std::copy_n(plane(p), used, destination + p * stride);
  }

  void replaceHeap(std::uint64_t* replacement, const std::size_t capacity) noexcept
  {
    if (isDynamic())
      delete[] storage.heap.words;
    storage.heap = {replacement, capacity};
    dynamic      = 1;
  }

  void reserveWords(const std::size_t required)
  {
    if (required <= capacityWords())
      return;
    auto replacement = std::make_unique_for_overwrite<std::uint64_t[]>(required * 3);
    copyWordsTo(replacement.get(), required);
    replaceHeap(replacement.release(), required);
  }

  [[nodiscard]] State read(const std::size_t index) const noexcept
  {
    const auto word = index / 64;
    const auto bit  = index % 64;
    return static_cast<State>(((plane(0)[word] >> bit) & 1) << 2
                              | ((plane(1)[word] >> bit) & 1) << 1
                              | ((plane(2)[word] >> bit) & 1));
  }

  void write(const std::size_t index, const State state) noexcept
  {
    const auto word = index / 64;
    const auto mask = std::uint64_t{1} << (index % 64);
    for (std::size_t p = 0; p < 3; ++p) {
      auto& target = plane(p)[word];
      target =
          (target & ~mask) | ((std::to_underlying(state) & (1u << (2 - p))) ? mask : 0);
    }
  }

  [[nodiscard]] static std::uint64_t tailMask(const std::size_t size) noexcept
  {
    return size % 64 == 0 ? ~std::uint64_t{0} : (std::uint64_t{1} << (size % 64)) - 1;
  }

  void clearPadding() noexcept
  {
    if (count != 0 && count % 64 != 0)
      for (std::size_t p = 0; p < 3; ++p)
        plane(p)[usedWords() - 1] &= tailMask(count);
  }

  void requireSameWidth(const BusValue& other) const
  {
    if (count != other.count)
      throw std::invalid_argument("BusValue logical operand widths must match");
  }

  // Read at most 64 bits. Only touch the second word if the logical range
  // crosses it, so even the final partial storage word needs no sentinel.
  [[nodiscard]] static std::uint64_t packedChunk(const std::uint64_t* source,
                                                 const std::size_t    offset,
                                                 const std::size_t    length) noexcept
  {
    const auto shift = offset % 64;
    auto       value = source[offset / 64] >> shift;
    if (length > 64 - shift)
      value |= source[offset / 64 + 1] << (64 - shift);
    return value;
  }

  // Copy disjoint packed ranges without decoding states. Preserve the partial
  // destination words and copy the interior in bulk. The unaligned interior
  // uses a constant shift so the compiler can vectorize it. Callers check bounds.
  void copyRangeTo(BusValue& destination, const std::size_t sourceOffset,
                   const std::size_t destinationOffset,
                   const std::size_t length) const noexcept
  {
    if (length == 0)
      return;
    const auto shift       = destinationOffset % 64;
    const auto head        = shift == 0 ? 0 : std::min(length, 64 - shift);
    const auto whole       = (length - head) / 64;
    const auto tail        = (length - head) % 64;
    const auto from        = sourceOffset + head;
    const auto to          = destinationOffset + head;
    const auto sourceShift = from % 64;
    for (std::size_t p = 0; p < 3; ++p) {
      const auto* source = plane(p);
      auto*       target = destination.plane(p);
      if (head != 0) {
        const auto mask = tailMask(head) << shift;
        auto&      word = target[destinationOffset / 64];
        word =
            (word & ~mask) | ((packedChunk(source, sourceOffset, head) << shift) & mask);
      }
      const auto* input  = source + from / 64;
      auto*       output = target + to / 64;
      if (sourceShift == 0) {
        if (whole == 1)
          *output = *input;
        else
          std::copy_n(input, whole, output);
      } else {
        for (std::size_t word = 0; word < whole; ++word)
          output[word] =
              (input[word] >> sourceShift) | (input[word + 1] << (64 - sourceShift));
      }
      if (tail != 0) {
        const auto mask = tailMask(tail);
        output[whole]   = (output[whole] & ~mask)
                        | (packedChunk(source, from + whole * 64, tail) & mask);
      }
    }
  }

  // Fill a newly exposed tail, preserving only the existing low bits. Entire
  // new words are overwritten, so this also works with uninitialized storage.
  void fillTail(const std::size_t first, const std::size_t last,
                const State state) noexcept
  {
    if (first == last)
      return;
    const auto firstWord = first / 64;
    const auto lastWord  = (last - 1) / 64;
    const auto firstMask = ~std::uint64_t{0} << (first % 64);
    for (std::size_t p = 0; p < 3; ++p) {
      auto*      target = plane(p);
      const auto fill = (std::to_underlying(state) & (1u << (2 - p))) ? ~std::uint64_t{0}
                                                                      : std::uint64_t{0};
      if (first % 64 != 0)
        target[firstWord] = (target[firstWord] & ~firstMask) | (fill & firstMask);
      else
        target[firstWord] = fill;
      if (firstWord != lastWord)
        std::fill(target + firstWord + 1, target + lastWord + 1, fill);
      target[lastWord] &= tailMask(last);
    }
  }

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

    operator State() const noexcept { return owner->read(index); }

    // Const assignment also allows writes through temporary iterator proxies.
    const reference& operator=(const State state) const noexcept
    {
      owner->write(index, state);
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

  ~BusValue() { clear(); }

  BusValue(const BusValue& other) : BusValue() { *this = other; }
  BusValue& operator=(const BusValue& other)
  {
    if (this == &other)
      return *this;
    const auto used = other.usedWords();
    if (other.count <= 64) {
      std::array<std::uint64_t, 3> local{};
      other.copyWordsTo(local.data(), 1);
      clear();
      storage.local = local;
    } else if (used <= capacityWords()) {
      other.copyWordsTo(storage.heap.words, capacityWords());
    } else {
      // Do not copy or initialize the old destination when it will be replaced.
      auto replacement = std::make_unique_for_overwrite<std::uint64_t[]>(used * 3);
      other.copyWordsTo(replacement.get(), used);
      replaceHeap(replacement.release(), used);
    }
    count = other.count;
    return *this;
  }
  BusValue(BusValue&& other) noexcept : BusValue() { *this = std::move(other); }
  BusValue& operator=(BusValue&& other) noexcept
  {
    if (this != &other) {
      clear();
      storage       = other.storage;
      count         = other.count;
      dynamic       = other.dynamic;
      other.storage = Storage{};
      other.count   = 0;
      other.dynamic = 0;
    }
    return *this;
  }
  BusValue& operator=(const std::initializer_list<State> states)
  {
    assign(states);
    return *this;
  }

  [[nodiscard]] static constexpr size_type max_size() noexcept
  {
    return std::min(std::numeric_limits<size_type>::max() / 3,
                    static_cast<size_type>(std::numeric_limits<difference_type>::max()));
  }
  [[nodiscard]] size_type size() const noexcept { return count; }
  [[nodiscard]] bool      empty() const noexcept { return count == 0; }

  // Only mutable lvalues produce proxies; const& also accepts temporaries.
  State     operator[](const size_type index) const& noexcept { return read(index); }
  reference operator[](const size_type index) & noexcept { return {*this, index}; }
  auto      at(this auto&& self, const size_type index)
  {
    if (index >= self.count)
      throw std::out_of_range("BusValue index out of range");
    return std::forward_like<decltype(self)>(self)[index];
  }
  auto front(this auto&& self) noexcept
  {
    return std::forward_like<decltype(self)>(self)[0];
  }
  auto back(this auto&& self) noexcept
  {
    return std::forward_like<decltype(self)>(self)[self.count - 1];
  }

  auto begin(this auto&& self) noexcept
  {
    return Iterator<std::is_const_v<std::remove_reference_t<decltype(self)>>>{&self, 0};
  }
  auto end(this auto&& self) noexcept
  {
    return self.begin() + static_cast<difference_type>(self.count);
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

  void reserve(const size_type size) { reserveWords(wordCount(size)); }
  void resize(const size_type size, const State fill = State::LOW)
  {
    const auto required = wordCount(size);
    if (size == count)
      return;
    if (size < count && size <= 64 && isDynamic()) {
      std::array<std::uint64_t, 3> local{};
      if (size != 0)
        for (size_type p = 0; p < 3; ++p)
          local[p] = plane(p)[0] & tailMask(size);
      clear();
      storage.local = local;
    } else if (size > count) {
      if (required > capacityWords())
        reserveWords(
            std::max(required, std::min(wordCount(max_size()), capacityWords() * 2)));
      fillTail(count, size, fill);
    }
    count = size;
    clearPadding();
  }
  void push_back(const State state)
  {
    if (count == max_size())
      throw std::length_error("BusValue size exceeds packed storage limit");
    resize(count + 1, state);
  }
  void pop_back() { resize(count - 1); }
  void clear() noexcept
  {
    if (isDynamic())
      delete[] storage.heap.words;
    storage = Storage{};
    count   = 0;
    dynamic = 0;
  }
  void assign(const size_type size, const State state)
  {
    if (size <= 64 && isDynamic())
      clear();
    reserve(size);
    fillTail(0, size, state);
    count = size;
  }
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
    if (offset > count || length > count - offset)
      throw std::out_of_range("BusValue slice out of range");
    BusValue result;
    if (length == 0)
      return result;
    result.reserve(length);
    result.count = length;
    if (length <= 64) {
      for (size_type p = 0; p < 3; ++p)
        result.plane(p)[0] = packedChunk(plane(p), offset, length) & tailMask(length);
    } else {
      // Interior words are overwritten in bulk. Initialize only the partial
      // tail, whose high padding bits the range copy deliberately preserves.
      if (length % 64 != 0)
        for (size_type p = 0; p < 3; ++p)
          result.plane(p)[result.usedWords() - 1] = 0;
      copyRangeTo(result, offset, 0, length);
    }
    return result;
  }

  /** Replace a subrange without allocation or changing bits outside it. */
  void replace(const size_type offset, const BusValue& value)
  {
    if (offset > count || value.size() > count - offset)
      throw std::out_of_range("BusValue replacement out of range");
    // The only valid self-replacement covers the whole value at offset zero.
    if (this != &value)
      value.copyRangeTo(*this, 0, offset, value.size());
  }

  /** Elementwise four-state logic; binary operands must have equal widths.
   *  Compound operations reuse storage and support aliasing. Only the four
   *  defined State encodings have logical semantics.
   */
  BusValue& operator&=(const BusValue& other)
  {
    requireSameWidth(other);
    for (size_type word = 0; word < usedWords(); ++word) {
      const auto errors = (nonBinaryPlane()[word] & ~specialPlane()[word])
                          | (other.nonBinaryPlane()[word] & ~other.specialPlane()[word]);
      const auto lows = ~(nonBinaryPlane()[word] | valuePlane()[word])
                        | ~(other.nonBinaryPlane()[word] | other.valuePlane()[word]);
      // LOW suppresses UNKNOWN, but ERROR always wins.
      const auto unknowns =
          (specialPlane()[word] | other.specialPlane()[word]) & ~(errors | lows);
      const auto highs       = valuePlane()[word] & other.valuePlane()[word];
      nonBinaryPlane()[word] = errors | unknowns;
      specialPlane()[word]   = unknowns;
      valuePlane()[word]     = highs;
    }
    return *this;
  }
  /** Broadcast a state across the bus without constructing a mask value. */
  BusValue& operator&=(const State state) noexcept
  {
    if (state == State::HIGH)
      return *this;
    const auto forcedErrors = state == State::ERROR ? ~std::uint64_t{0} : 0;
    for (size_type word = 0; word < usedWords(); ++word) {
      const auto errors = forcedErrors | (nonBinaryPlane()[word] & ~specialPlane()[word]);
      const auto unknowns    = state == State::UNKNOWN
                                   ? (specialPlane()[word] | valuePlane()[word]) & ~errors
                                   : 0;
      nonBinaryPlane()[word] = errors | unknowns;
      specialPlane()[word]   = unknowns;
      valuePlane()[word]     = 0;
    }
    clearPadding();
    return *this;
  }
  BusValue& operator|=(const BusValue& other)
  {
    requireSameWidth(other);
    for (size_type word = 0; word < usedWords(); ++word) {
      const auto errors = (nonBinaryPlane()[word] & ~specialPlane()[word])
                          | (other.nonBinaryPlane()[word] & ~other.specialPlane()[word]);
      const auto highs = (valuePlane()[word] | other.valuePlane()[word]) & ~errors;
      // HIGH suppresses UNKNOWN, but ERROR always wins.
      const auto unknowns =
          (specialPlane()[word] | other.specialPlane()[word]) & ~(errors | highs);
      nonBinaryPlane()[word] = errors | unknowns;
      specialPlane()[word]   = unknowns;
      valuePlane()[word]     = highs;
    }
    return *this;
  }
  BusValue& operator^=(const BusValue& other)
  {
    requireSameWidth(other);
    for (size_type word = 0; word < usedWords(); ++word) {
      const auto errors = (nonBinaryPlane()[word] & ~specialPlane()[word])
                          | (other.nonBinaryPlane()[word] & ~other.specialPlane()[word]);
      const auto unknowns = (specialPlane()[word] | other.specialPlane()[word]) & ~errors;
      const auto highs    = (valuePlane()[word] ^ other.valuePlane()[word])
                         & ~(nonBinaryPlane()[word] | other.nonBinaryPlane()[word]);
      nonBinaryPlane()[word] = errors | unknowns;
      specialPlane()[word]   = unknowns;
      valuePlane()[word]     = highs;
    }
    return *this;
  }
  BusValue& invert() noexcept
  {
    for (size_type word = 0; word < usedWords(); ++word)
      valuePlane()[word] = ~(nonBinaryPlane()[word] | valuePlane()[word]);
    clearPadding();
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
    if (count != other.count)
      return false;
    const auto used = usedWords();
    if (used == 0)
      return true;
    if (used == 1)
      return ((nonBinaryPlane()[0] ^ other.nonBinaryPlane()[0])
              | (specialPlane()[0] ^ other.specialPlane()[0])
              | (valuePlane()[0] ^ other.valuePlane()[0]))
             == 0;
    if (isDynamic() && other.isDynamic() && storage.heap.capacity == used
        && other.storage.heap.capacity == used)
      return std::equal(storage.heap.words, storage.heap.words + used * 3,
                        other.storage.heap.words);
    for (size_type p = 0; p < 3; ++p)
      if (!std::equal(plane(p), plane(p) + used, other.plane(p)))
        return false;
    return true;
  }
  std::strong_ordering operator<=>(const BusValue& other) const noexcept
  {
    return std::lexicographical_compare_three_way(begin(), end(), other.begin(),
                                                  other.end());
  }

  /** True when every state is LOW or HIGH; true for an empty value. */
  [[nodiscard]] bool isBinary() const noexcept
  {
    const auto used = usedWords();
    for (size_type word = 0; word < used; ++word)
      if (nonBinaryPlane()[word] != 0)
        return false;
    return true;
  }

  [[nodiscard]] bool hasUnknowns() const noexcept
  {
    const auto used = usedWords();
    for (size_type word = 0; word < used; ++word)
      if ((nonBinaryPlane()[word] & specialPlane()[word] & ~valuePlane()[word]) != 0)
        return true;
    return false;
  }

  [[nodiscard]] bool hasErrors() const noexcept
  {
    const auto used = usedWords();
    for (size_type word = 0; word < used; ++word)
      if ((nonBinaryPlane()[word] & ~specialPlane()[word] & ~valuePlane()[word]) != 0)
        return true;
    return false;
  }

  // Storage is private; focused tests inspect its layout without exposing words as API.
  friend struct BusValueStorageTestAccess;
  friend struct BusValueIntegerAccess;
  friend BusValue              operator+(const BusValue&, const BusValue&);
  friend BusValue              twosComplement(const BusValue&);
  friend BusValue              shift(const BusValue&, std::ptrdiff_t, Signedness);
  friend std::partial_ordering compare(const BusValue&, const BusValue&, Signedness);
  friend std::pair<BusValue, BusValue> divide(const BusValue&, const BusValue&,
                                              Signedness);
};

}  // namespace SILICON::core
