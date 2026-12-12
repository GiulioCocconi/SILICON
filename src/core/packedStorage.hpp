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
#include <memory>
#include <stdexcept>

#include <core/packedBits.hpp>

namespace SILICON::core::detail {
// Owns one allocation shared by three planes, or one inline word per plane.
// Size and the active union member travel together to preserve the 32-byte layout.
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
  [[nodiscard]] auto* plane(this auto& self, const Plane index) noexcept
  {
    return (self.isDynamic() ? self.data.heap.words : self.data.local.data())
           + std::to_underlying(index) * self.capacityWords();
  }
  [[nodiscard]] auto usedPlane(this auto& self, const Plane index) noexcept
  {
    return std::span(self.plane(index), self.usedWords());
  }

private:
  void copyWordsTo(Word* destination, const std::size_t stride) const noexcept
  {
    const auto used = usedWords();
    if (used == 0)
      return;
    if (isDynamic() && data.heap.capacity == used && stride == used) {
      std::copy_n(data.heap.words, used * planeCount, destination);
      return;
    }
    for (const auto p : planes)
      std::copy_n(plane(p), used, destination + std::to_underlying(p) * stride);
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
    if (used == 1)
      return ((plane(Plane::nonBinary)[0] ^ other.plane(Plane::nonBinary)[0])
              | (plane(Plane::special)[0] ^ other.plane(Plane::special)[0])
              | (plane(Plane::value)[0] ^ other.plane(Plane::value)[0]))
             == 0;
    if (isDynamic() && other.isDynamic() && capacityWords() == used
        && other.capacityWords() == used)
      return std::equal(data.heap.words, data.heap.words + used * planeCount,
                        other.data.heap.words);
    for (auto p : planes)
      if (!std::ranges::equal(usedPlane(p), other.usedPlane(p)))
        return false;
    return true;
  }
  // The caller has initialized every logical bit and cleared tail padding.
  void setInitializedSize(std::size_t size) noexcept { count = size; }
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
  void pop_back() { resize(count - 1); }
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
  void clearPadding() noexcept
  {
    if (count != 0 && count % wordBits != 0)
      for (auto p : planes)
        usedPlane(p)[usedWords() - 1] &= tailMask(count);
  }
};
}  // namespace SILICON::core::detail
