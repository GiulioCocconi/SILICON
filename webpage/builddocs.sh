#!/usr/bin/env bash

#  Copyright (c) 2026. Giulio Cocconi
#
#  This program is free software: you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation, either version 3 of the License, or
#  (at your option) any later version.
#
#  This program is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with this program.  If not, see <http://www.gnu.org/licenses/>.

set -euo pipefail

repo_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cmake -S "$repo_dir" -B "$repo_dir/build/docs" -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_ARCHIVE_OUTPUT_DIRECTORY="$repo_dir/build/docs/lib" \
  -DCMAKE_LIBRARY_OUTPUT_DIRECTORY="$repo_dir/build/docs/lib" \
  -DCMAKE_RUNTIME_OUTPUT_DIRECTORY="$repo_dir/build/docs/bin" \
  -DSILICON_USE_VCPKG=OFF \
  -DSILICON_BUILD_DOCUMENTATION=ON \
  -DSILICON_BUILD_TESTS=OFF \
  -DSILICON_BUILD_BENCHMARKS=OFF
cmake --build "$repo_dir/build/docs" --target "${1:-user_docs}" --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
