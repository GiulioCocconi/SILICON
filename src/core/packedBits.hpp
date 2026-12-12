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
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <utility>

#include <core/state.hpp>

namespace SILICON::core::detail {

using Word                            = std::uint64_t;
inline constexpr std::size_t wordBits = std::numeric_limits<Word>::digits;
inline constexpr Word        allBits  = ~Word{0};

/** @brief Broadcasts a state's bit in the given plane across a storage word. */
[[nodiscard]] constexpr Word stateFill(const State state, const Plane plane) noexcept
{
  return (std::to_underlying(state) & planeMask(plane)) ? allBits : Word{0};
}

/**
 * @brief Reconstructs a state at a bit position across the three storage planes.
 * @pre bit is less than wordBits.
 */
[[nodiscard]] constexpr State decodeState(const Word nonBinary, const Word special,
                                          const Word        value,
                                          const std::size_t bit) noexcept
{
  const auto bitAt = [bit](const Word word, const Plane plane) noexcept -> unsigned {
    return static_cast<unsigned>((word >> bit) & 1) * planeMask(plane);
  };

  return static_cast<State>(bitAt(nonBinary, Plane::nonBinary)
                            | bitAt(special, Plane::special)
                            | bitAt(value, Plane::value));
}

/**
 * @brief Masks the valid bits in the final word of a bit vector.
 * @return All bits set when size is a multiple of wordBits.
 */
[[nodiscard]] constexpr Word tailMask(const std::size_t size) noexcept
{
  const auto remainder = size % wordBits;
  return remainder == 0 ? allBits : (Word{1} << remainder) - 1;
}

/** @brief Returns the minimum number of storage words for size logical bits. */
[[nodiscard]] constexpr std::size_t wordsForBits(const std::size_t size) noexcept
{
  return (size / wordBits) + static_cast<std::size_t>(size % wordBits != 0);
}

/**
 * @brief Extracts a bit window, including windows crossing a word boundary.
 * @pre The window is within source and 1 <= length <= wordBits.
 * @return The window in the low bits; unused high bits are unspecified.
 */
[[nodiscard]] constexpr Word extract(const std::span<const Word> source,
                                     const std::size_t           offset,
                                     const std::size_t           length) noexcept
{
  const auto wordIndex = offset / wordBits;
  const auto bitShift  = offset % wordBits;

  // Read the primary word aligned to the right.
  auto value = source[wordIndex] >> bitShift;

  // If the requested window extends past the current word, pull in the remaining bits
  // from the next word to form an unbroken bit stream.
  if (length > wordBits - bitShift) {
    value |= source[wordIndex + 1] << (wordBits - bitShift);
  }
  return value;
}

/**
 * @brief Copies a bit slice while preserving bits outside the destination range.
 * @param source Source storage words.
 * @param target Destination storage words.
 * @param sourceOffset First source bit.
 * @param destinationOffset First destination bit.
 * @param length Number of bits to copy.
 * @pre The ranges are disjoint and within their respective spans.
 */
inline void copyRange(const std::span<const Word> source, std::span<Word> target,
                      const std::size_t sourceOffset, const std::size_t destinationOffset,
                      const std::size_t length) noexcept
{
  if (length == 0) {
    return;
  }

  // Phase 1: Sub-word Head
  // If destinationOffset is not word-aligned, write only enough bits to advance
  // the destination pointer to the start of the next full word boundary.
  const auto dstShift   = destinationOffset % wordBits;
  const auto headBits   = dstShift == 0 ? 0 : std::min(length, wordBits - dstShift);
  const auto wholeWords = (length - headBits) / wordBits;
  const auto tailBits   = (length - headBits) % wordBits;

  const auto fromBit  = sourceOffset + headBits;
  const auto toBit    = destinationOffset + headBits;
  const auto srcShift = fromBit % wordBits;

  if (headBits != 0) {
    const auto mask = tailMask(headBits) << dstShift;
    auto&      dest = target[destinationOffset / wordBits];
    const auto bits = (extract(source, sourceOffset, headBits) << dstShift) & mask;
    dest            = (dest & ~mask) | bits;
  }

  const auto* input  = source.data() + (fromBit / wordBits);
  auto*       output = target.data() + (toBit / wordBits);

  // Phase 2: Whole Words Body
  // If source and destination happen to share the same bit alignment, we can bypass
  // bit-shifting entirely and use native word-aligned block copies.
  if (srcShift == 0) {
    std::copy_n(input, wholeWords, output);
  } else {
    // Unaligned transfer: stitch adjacent source words together (funnel shift).
    for (std::size_t i = 0; i < wholeWords; ++i) {
      output[i] = (input[i] >> srcShift) | (input[i + 1] << (wordBits - srcShift));
    }
  }

  // Phase 3: Sub-word Tail
  // Write the remaining fractional bits into the destination word without overwriting
  // pre-existing bits that lie beyond the copy region.
  if (tailBits != 0) {
    const auto mask = tailMask(tailBits);
    const auto bits = extract(source, fromBit + wholeWords * wordBits, tailBits) & mask;
    output[wholeWords] = (output[wholeWords] & ~mask) | bits;
  }
}

/**
 * @brief Fills [first, last), preserving the prefix and clearing final-word padding.
 * @param target Destination storage words.
 * @param first First bit to fill.
 * @param last One past the last logical bit.
 * @param fill Broadcast fill pattern (zero or allBits).
 * @pre The interval is within target.
 */
inline void fillTail(std::span<Word> target, const std::size_t first,
                     const std::size_t last, const Word fill) noexcept
{
  if (first >= last) {
    return;
  }

  const auto firstWord = first / wordBits;
  const auto lastWord  = (last - 1) / wordBits;
  const auto headMask  = allBits << (first % wordBits);

  // Apply fill pattern to the beginning word, protecting lower existing bits.
  if (first % wordBits != 0) {
    target[firstWord] = (target[firstWord] & ~headMask) | (fill & headMask);
  } else {
    target[firstWord] = fill;
  }

  // Fill all complete words lying between boundary words.
  if (firstWord != lastWord) {
    std::fill(target.data() + firstWord + 1, target.data() + lastWord + 1, fill);
  }

  // Mask off any padding bits extending past `last`.
  target[lastWord] &= tailMask(last);
}

/**
 * @brief Shifts all storage planes, copying the source when amount is zero.
 * @param source Source planes.
 * @param target Destination planes, initialized by the caller.
 * @param amount Positive for right shifts; negative for left shifts.
 * @param filler State shifted into the high bits during a right shift.
 * @param size Logical bit width shared by source and target.
 * @pre Each plane contains wordsForBits(size) words.
 * @note Left shifts leave whole vacated words untouched and zero-fill vacated
 * bits within shifted words. The caller must clear destination padding afterward.
 */
template <typename SourcePlanes, typename TargetPlanes>
void shiftPlanes(const SourcePlanes& source, TargetPlanes& target,
                 const std::ptrdiff_t amount, const State filler,
                 const std::size_t size) noexcept
{
  if (size == 0) {
    return;
  }

  // Safe magnitude computation avoiding undefined signed integer overflow on PTRDIFF_MIN.
  const auto distance   = amount < 0 ? static_cast<std::size_t>(-(amount + 1)) + 1
                                     : static_cast<std::size_t>(amount);
  const auto wordOffset = distance / wordBits;
  const auto bitOffset  = distance % wordBits;

  // Performs a right shift on a single plane.
  // Data shifts from higher indices into lower indices.
  auto shiftRight = [&](std::span<const Word> src, std::span<Word> dst,
                        const Word extension) {
    const auto words = src.size();

    // Source accessor:
    // 1. Replaces out-of-bounds reads with the plane's state extension pattern.
    // 2. Erases uninitialized padding in the source's most-significant word with
    //    `extension` bits before those bits shift downward into visible positions.
    auto readSourcePadded = [&](const std::size_t idx) -> Word {
      if (idx >= words) {
        return extension;
      }
      auto word = src[idx];
      if (idx == words - 1) {
        word |= (extension & ~tailMask(size));
      }
      return word;
    };

    // Funnel shift adjacent source words down into the target.
    for (std::size_t w = 0; w < words; ++w) {
      Word val = readSourcePadded(w + wordOffset) >> bitOffset;
      if (bitOffset != 0) {
        val |= readSourcePadded(w + wordOffset + 1) << (wordBits - bitOffset);
      }
      dst[w] = val;
    }
  };

  // Performs a left shift on a single plane.
  // Data shifts from lower indices into higher indices.
  // Destination words below `wordOffset` are untouched, assuming the caller has
  // initialized them to zero or filler.
  auto shiftLeft = [&](std::span<const Word> src, std::span<Word> dst) {
    const auto words = src.size();

    for (std::size_t w = wordOffset; w < words; ++w) {
      Word val = src[w - wordOffset] << bitOffset;
      if (bitOffset != 0 && w > wordOffset) {
        val |= src[w - wordOffset - 1] >> (wordBits - bitOffset);
      }
      dst[w] = val;
    }
  };

  // Iterate over all planes defined for the logical representation.
  [&]<std::size_t... Is>(std::index_sequence<Is...>) {
    auto applyOnePlane = [&](auto idxConstant) {
      constexpr std::size_t index = idxConstant;
      constexpr Plane       plane = planes[index];

      const std::span<const Word> src{source[plane].data(), source[plane].size()};
      const std::span<Word>       dst{target[plane].data(), target[plane].size()};

      if (amount > 0) {
        shiftRight(src, dst, stateFill(filler, plane));
      } else {
        shiftLeft(src, dst);
      }
    };

    (applyOnePlane(std::integral_constant<std::size_t, Is>{}), ...);
  }(std::make_index_sequence<planes.size()>{});
}

}  // namespace SILICON::core::detail
