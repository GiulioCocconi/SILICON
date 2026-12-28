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

#ifndef __EMSCRIPTEN__
  #include <filesystem>
  #include <stop_token>
#endif

#include <zip.h>

namespace SILICON::archive {

#ifndef __EMSCRIPTEN__
/**
 * @brief Extracts a ZIP archive into an existing, empty directory.
 *
 * Files are streamed to disk. Archive paths must be relative and may only
 * create regular files and directories. The caller owns cleanup of the
 * destination if extraction fails or a stop is requested.
 *
 * @throws std::runtime_error if the ZIP cannot be read or an entry is unsafe.
 * @throws std::filesystem::filesystem_error if a directory cannot be created or
 * inspected.
 */
void extractZip(const std::filesystem::path& path, const std::filesystem::path& directory,
                std::stop_token stop = {});
#endif

namespace detail {
  template <auto Close> struct ZipDeleter {
    template <typename T> void operator()(T* ptr) const noexcept
    {
      if (ptr)
        Close(ptr);
    }
  };

  using UniqueZip       = std::unique_ptr<zip_t, ZipDeleter<zip_discard>>;
  using UniqueZipFile   = std::unique_ptr<zip_file_t, ZipDeleter<zip_fclose>>;
  using UniqueZipSource = std::unique_ptr<zip_source_t, ZipDeleter<zip_source_free>>;
}  // namespace detail

}  // namespace SILICON::archive
