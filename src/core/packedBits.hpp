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
#include <core/state.hpp>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>
namespace SILICON::core::detail {
using Word                              = std::uint64_t;
inline constexpr std::size_t wordBits   = std::numeric_limits<Word>::digits;
inline constexpr std::size_t planeCount = 3;
inline constexpr Word        allBits    = ~Word{0};
enum class Plane : std::size_t { nonBinary, special, value };
inline constexpr std::array planes{Plane::nonBinary, Plane::special, Plane::value};
inline constexpr std::array statePlaneMasks{Word{nonBinaryStateBit},
                                            Word{specialStateBit}, Word{valueStateBit}};

constexpr Word planeMask(const Plane plane) noexcept
{
  return statePlaneMasks[std::to_underlying(plane)];
}
constexpr Word stateFill(const State state, const Plane plane) noexcept
{
  return (std::to_underlying(state) & planeMask(plane)) ? allBits : 0;
}
constexpr State decodeState(const Word nonBinary, const Word special, const Word value,
                            const std::size_t bit) noexcept
{
  return static_cast<State>(((nonBinary >> bit) & 1) * planeMask(Plane::nonBinary)
                            | ((special >> bit) & 1) * planeMask(Plane::special)
                            | ((value >> bit) & 1) * planeMask(Plane::value));
}
[[nodiscard]] inline Word tailMask(const std::size_t size) noexcept
{
  return size % wordBits == 0 ? ~Word{0} : (Word{1} << (size % wordBits)) - 1;
}

// Number of storage words required for a logical bit width.
[[nodiscard]] constexpr std::size_t wordsForBits(const std::size_t size) noexcept
{
  return size / wordBits + (size % wordBits != 0);
}

// Read at most wordBits bits. Only touch the second word if the logical range
// crosses it, so even the final partial storage word needs no sentinel.
[[nodiscard]] inline Word extract(const std::span<const Word> source,
                                  const std::size_t           offset,
                                  const std::size_t           length) noexcept
{
  const auto shift = offset % wordBits;
  auto       value = source[offset / wordBits] >> shift;
  if (length > wordBits - shift)
    value |= source[offset / wordBits + 1] << (wordBits - shift);
  return value;
}

// Source and destination ranges must be disjoint and within their spans.
inline void copyRange(std::span<const Word> source, std::span<Word> target,
                      std::size_t sourceOffset, std::size_t destinationOffset,
                      std::size_t length) noexcept
{
  if (length == 0)
    return;
  const auto shift       = destinationOffset % wordBits;
  const auto head        = shift == 0 ? 0 : std::min(length, wordBits - shift);
  const auto whole       = (length - head) / wordBits;
  const auto tail        = (length - head) % wordBits;
  const auto from        = sourceOffset + head;
  const auto to          = destinationOffset + head;
  const auto sourceShift = from % wordBits;

  if (head != 0) {
    const auto mask = tailMask(head) << shift;
    auto&      word = target[destinationOffset / wordBits];
    word = (word & ~mask) | ((extract(source, sourceOffset, head) << shift) & mask);
  }
  const auto* input  = source.data() + from / wordBits;
  auto*       output = target.data() + to / wordBits;
  if (sourceShift == 0) {
    if (whole == 1)
      *output = *input;
    else
      std::copy_n(input, whole, output);
  } else {
    for (std::size_t word = 0; word < whole; ++word)
      output[word] =
          (input[word] >> sourceShift) | (input[word + 1] << (wordBits - sourceShift));
  }
  if (tail != 0) {
    const auto mask = tailMask(tail);
    output[whole] =
        (output[whole] & ~mask) | (extract(source, from + whole * wordBits, tail) & mask);
  }
}

// Initialize an exposed tail; only existing low bits are preserved.
inline void fillTail(std::span<Word> target, std::size_t first, std::size_t last,
                     Word fill) noexcept
{
  if (first == last)
    return;
  const auto firstWord = first / wordBits;
  const auto lastWord  = (last - 1) / wordBits;
  const auto firstMask = ~Word{0} << (first % wordBits);
  if (first % wordBits != 0)
    target[firstWord] = (target[firstWord] & ~firstMask) | (fill & firstMask);
  else
    target[firstWord] = fill;
  if (firstWord != lastWord)
    std::fill(target.data() + firstWord + 1, target.data() + lastWord + 1, fill);
  target[lastWord] &= tailMask(last);
}

// Source and target expose the three planes of one logical value. The caller
// initializes the result and clears its padding after the shift.
template <typename SourcePlanes, typename TargetPlanes>
void shiftPlanes(const SourcePlanes& source, TargetPlanes& target,
                 const std::ptrdiff_t amount, const State filler,
                 const std::size_t size) noexcept
{
  const auto distance   = amount < 0 ? static_cast<std::size_t>(-(amount + 1)) + 1
                                     : static_cast<std::size_t>(amount);
  const auto wordOffset = distance / wordBits;
  const auto bitOffset  = distance % wordBits;
  const auto shiftOne   = [&](const Word* sourcePlane, Word* targetPlane,
                            const std::size_t words, const Word extension) {
    if (amount > 0) {
      const auto sourceWord = [&](const std::size_t word) {
        if (word >= words)
          return extension;
        auto bits = sourcePlane[word];
        if (word == words - 1)
          bits |= extension & ~tailMask(size);
        return bits;
      };
      for (std::size_t word = 0; word < words; ++word) {
        targetPlane[word] = sourceWord(word + wordOffset) >> bitOffset;
        if (bitOffset != 0)
          targetPlane[word] |= sourceWord(word + wordOffset + 1)
                               << (wordBits - bitOffset);
      }
    } else {
      for (std::size_t word = wordOffset; word < words; ++word) {
        targetPlane[word] = sourcePlane[word - wordOffset] << bitOffset;
        if (bitOffset != 0 && word > wordOffset)
          targetPlane[word] |=
              sourcePlane[word - wordOffset - 1] >> (wordBits - bitOffset);
      }
    }
  };
  [&]<std::size_t... Index>(std::index_sequence<Index...>) {
    (shiftOne(source[planes[Index]].data(), target[planes[Index]].data(),
              source[planes[Index]].size(), stateFill(filler, planes[Index])),
     ...);
  }(std::make_index_sequence<planes.size()>{});
}
}  // namespace SILICON::core::detail
