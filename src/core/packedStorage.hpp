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
#include <cstddef>
#include <limits>
#include <memory>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <utility>

#include <core/logicWord.hpp>

namespace SILICON::core::detail {
/**
 * @brief Owns three packed planes in one allocation or one inline word per plane.
 * @invariant Active words are initialized and final-word padding is zero.
 * Spare capacity may be uninitialized and is excluded from view().
 */
class PackedStorage {
public:
  using size_type       = std::size_t;
  using difference_type = std::ptrdiff_t;

private:
  struct Heap {
    Word*       words;
    std::size_t capacity;
  };
  union Storage {
    std::array<Word, planeCount> local{};
    Heap                         heap;
  } data;

  // One word per plane holds wordBits states. Sharing the size word with the mode
  // keeps this object at 32 bytes on 64-bit platforms (128 inline bits need 56).
  // max_size() is below the limit of the count field.
  std::size_t count : (std::numeric_limits<std::size_t>::digits - 1) = 0;
  std::size_t dynamic : 1                                            = 0;

public:
  [[nodiscard]] bool isDynamic() const noexcept { return dynamic != 0; }

  static std::size_t wordCount(const std::size_t size)
  {
    if (size > max_size())
      throw std::length_error("BusValue size exceeds packed storage limit");
    return wordsForBits(size);
  }

  [[nodiscard]] std::size_t usedWords() const noexcept { return wordsForBits(count); }

  [[nodiscard]] std::size_t capacityWords() const noexcept
  {
    return isDynamic() ? data.heap.capacity : 1;
  }

  /**
   * @brief Borrows the active words, preserving the owner's constness.
   * @note Structural changes invalidate the view. Mutable callers must keep
   * final-word padding zero; clearPadding() restores it after bulk writes.
   */
  [[nodiscard]] auto view(this auto& self) noexcept
  {
    constexpr bool isConst = std::is_const_v<std::remove_reference_t<decltype(self)>>;
    const auto     words   = self.usedWords();
    return LogicPlanesView<isConst>{std::span(self.plane(Plane::nonBinary), words),
                                    std::span(self.plane(Plane::special), words),
                                    std::span(self.plane(Plane::value), words)};
  }

private:
  [[nodiscard]] auto* plane(this auto& self, const Plane index) noexcept
  {
    return (self.isDynamic() ? self.data.heap.words : self.data.local.data())
           + std::to_underlying(index) * self.capacityWords();
  }
  void copyWordsTo(Word* destination, const std::size_t stride) const noexcept
  {
    const auto used = usedWords();
    if (used == 0)
      return;
    if (isDynamic() && data.heap.capacity == used && stride == used) {
      std::ranges::copy(std::span(data.heap.words, used * planeCount), destination);
      return;
    }
    const auto source = view();
    for (const auto p : planes)
      std::ranges::copy(source[p], destination + std::to_underlying(p) * stride);
  }

  void replaceHeap(Word* replacement, const std::size_t capacity) noexcept;

  void growWords(std::size_t required);
  void reserveWords(std::size_t required)
  {
    if (required > capacityWords())
      growWords(required);
  }

public:
  PackedStorage() noexcept = default;
  ~PackedStorage() { clear(); }
  PackedStorage(const PackedStorage& other) : PackedStorage() { *this = other; }
  /**
   * @brief Copies a checked subrange directly into a new owner's storage.
   * @throws std::out_of_range If [offset, offset + length) exceeds @p source.
   */
  PackedStorage(const PackedStorage& source, const size_type offset,
                const size_type length)
    : PackedStorage()
  {
    if (offset > source.count || length > source.count - offset)
      throw std::out_of_range("BusValue slice interval out of bounds");
    if (length == 0)
      return;

    const auto from = source.view();
    if (length <= wordBits) {
      for (const auto p : planes)
        data.local[std::to_underlying(p)] =
            extract(from[p], offset, length) & tailMask(length);
    } else {
      reserve(length);
      for (const auto p : planes) {
        auto target = std::span(plane(p), wordsForBits(length));
        // copyRange preserves bits outside its range, so initialize the word
        // containing the new padding before its read-modify-write.
        if (length % wordBits != 0)
          target.back() = 0;
        copyRange(from[p], target, offset, 0, length);
      }
    }
    count = length;
  }

  PackedStorage& operator=(const PackedStorage& other)
  {
    if (this == &other)
      return *this;
    const auto used = other.usedWords();
    if (other.count <= wordBits) {
      std::array<Word, planeCount> local{};
      other.copyWordsTo(local.data(), 1);
      clear();
      data.local = local;
    } else if (used <= capacityWords()) {
      other.copyWordsTo(data.heap.words, capacityWords());
    } else {
      // Do not copy or initialize the old destination when it will be replaced.
      auto replacement = std::make_unique_for_overwrite<Word[]>(used * planeCount);
      other.copyWordsTo(replacement.get(), used);
      replaceHeap(replacement.release(), used);
    }
    count = other.count;
    return *this;
  }

  PackedStorage(PackedStorage&& other) noexcept : PackedStorage()
  {
    *this = std::move(other);
  }
  PackedStorage& operator=(PackedStorage&& other) noexcept
  {
    if (this != &other) {
      clear();
      data          = other.data;
      count         = other.count;
      dynamic       = other.dynamic;
      other.data    = Storage{};
      other.count   = 0;
      other.dynamic = 0;
    }
    return *this;
  }
  [[nodiscard]] static constexpr size_type max_size() noexcept
  {
    return std::min(std::numeric_limits<size_type>::max() / planeCount,
                    static_cast<size_type>(std::numeric_limits<difference_type>::max()));
  }
  [[nodiscard]] size_type size() const noexcept { return count; }
  [[nodiscard]] bool      empty() const noexcept { return count == 0; }

  bool operator==(const PackedStorage& other) const noexcept
  {
    if (count != other.count)
      return false;
    const auto used = usedWords();
    if (used == 0)
      return true;
    const auto left  = view();
    const auto right = other.view();
    if (used == 1) {
      const auto a = left[std::size_t{0}];
      const auto b = right[std::size_t{0}];
      return ((a.nonBinary ^ b.nonBinary) | (a.special ^ b.special) | (a.value ^ b.value))
             == 0;
    }
    if (isDynamic() && other.isDynamic() && capacityWords() == used
        && other.capacityWords() == used)
      return std::ranges::equal(std::span(data.heap.words, used * planeCount),
                                std::span(other.data.heap.words, used * planeCount));
    return std::ranges::all_of(
        planes, [&](const auto p) { return std::ranges::equal(left[p], right[p]); });
  }

  /**
   * @brief Replaces a range without changing size, padding, or surrounding states.
   * Self-replacement at offset zero is valid and leaves the value unchanged.
   * @throws std::out_of_range If @p source does not fit starting at @p offset.
   */
  void replace(const size_type offset, const PackedStorage& source)
  {
    if (offset > count || source.count > count - offset)
      throw std::out_of_range("BusValue replacement exceeds container bounds");
    if (this == &source)
      return;
    const auto from = source.view();
    const auto to   = view();
    for (const auto p : planes)
      copyRange(from[p], to[p], 0, offset, source.count);
  }

  void reserve(const size_type size) { reserveWords(wordCount(size)); }
  void resize(const size_type size, const State fill = State::LOW)
  {
    const auto required = wordCount(size);
    if (size == count)
      return;
    if (size < count && size <= wordBits && isDynamic()) {
      std::array<Word, planeCount> local{};
      if (size != 0)
        for (const auto p : planes)
          local[std::to_underlying(p)] = plane(p)[0] & tailMask(size);
      clear();
      data.local = local;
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
  void clear() noexcept
  {
    if (isDynamic())
      delete[] data.heap.words;
    data    = Storage{};
    count   = 0;
    dynamic = 0;
  }
  void assign(const size_type size, const State state)
  {
    if (size <= wordBits && isDynamic())
      clear();
    reserve(size);
    fillTail(0, size, state);
    count = size;
  }

private:
  void fillTail(std::size_t first, std::size_t last, State state) noexcept
  {
    for (auto p : planes)
      detail::fillTail(std::span(plane(p), capacityWords()), first, last,
                       stateFill(state, p));
  }

public:
  /** @brief Restores zero padding after writes through a mutable view. */
  void clearPadding() noexcept
  {
    if (count != 0 && count % wordBits != 0) {
      const auto target = view();
      const auto mask   = tailMask(count);
      for (const auto p : planes)
        target[p].back() &= mask;
    }
  }
};
}  // namespace SILICON::core::detail
