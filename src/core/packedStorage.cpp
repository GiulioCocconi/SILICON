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

#include <core/packedStorage.hpp>
namespace SILICON::core::detail {

void PackedStorage::replaceHeap(Word* replacement, const std::size_t capacity) noexcept
{
  if (isDynamic())
    delete[] data.heap.words;
  data.heap = {replacement, capacity};
  dynamic   = 1;
}
void PackedStorage::growWords(const std::size_t required)
{
  auto replacement = std::make_unique_for_overwrite<Word[]>(required * planeCount);
  copyWordsTo(replacement.get(), required);
  replaceHeap(replacement.release(), required);
}

}  // namespace SILICON::core::detail
