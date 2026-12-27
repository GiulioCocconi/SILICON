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

#include "zipArchive.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <format>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

#ifdef _WIN32
  #include <fcntl.h>
  #include <io.h>
  #include <sys/stat.h>
#endif

namespace SILICON::archive {
namespace {
  using detail::UniqueZip;
  using detail::UniqueZipFile;

  UniqueZip openZip(const std::filesystem::path& path)
  {
#ifdef _WIN32
    detail::UniqueZipSource source(
        zip_source_win32w_create(path.c_str(), 0, -1, nullptr));
    if (!source)
      throw std::runtime_error("Cannot open the ZIP file");
    UniqueZip archive(
        zip_open_from_source(source.get(), ZIP_RDONLY | ZIP_CHECKCONS, nullptr));
    if (archive)
      (void)source.release();
#else
    UniqueZip archive(zip_open(path.c_str(), ZIP_RDONLY | ZIP_CHECKCONS, nullptr));
#endif
    if (!archive)
      throw std::runtime_error("Cannot read the ZIP archive");
    return archive;
  }

  bool isDeviceName(std::string_view component)
  {
    auto base = component.substr(0, component.find('.'));
    while (base.ends_with(' '))
      base.remove_suffix(1);
    std::string upper(base);
    std::ranges::transform(upper, upper.begin(), [](char character) {
      return character >= 'a' && character <= 'z'
                 ? static_cast<char>(character - 'a' + 'A')
                 : character;
    });

    if (upper == "CON" || upper == "PRN" || upper == "AUX" || upper == "NUL"
        || upper == "CONIN$" || upper == "CONOUT$")
      return true;
    if (!upper.starts_with("COM") && !upper.starts_with("LPT"))
      return false;
    const auto suffix = std::string_view(upper).substr(3);
    return (suffix.size() == 1 && suffix.front() >= '0' && suffix.front() <= '9')
           || suffix == "\xc2\xb9" || suffix == "\xc2\xb2" || suffix == "\xc2\xb3";
  }

  std::filesystem::path safeEntryPath(std::string_view name)
  {
    if (name.ends_with('/'))
      name.remove_suffix(1);

    // Check components before conversion so Windows separators, drives, devices
    // and alternate data streams cannot be interpreted as filesystem paths.
    for (std::size_t start = 0;;) {
      const auto end       = name.find('/', start);
      const auto component = name.substr(start, end - start);
      if (component.empty() || component.back() == '.' || component.back() == ' '
          || component.find_first_of("\\:<>\"|?*") != std::string_view::npos
          || std::ranges::any_of(component, [](unsigned char ch) { return ch < 0x20; })
          || isDeviceName(component))
        throw std::runtime_error(std::format("Unsafe ZIP entry path '{}'", name));
      if (end == std::string_view::npos)
        break;
      start = end + 1;
    }

    return std::filesystem::path(std::u8string(name.begin(), name.end()));
  }

  std::FILE* openNewFile(const std::filesystem::path& path)
  {
#ifdef _WIN32
    // The MSVCRT used by MinGW does not support fopen's exclusive mode.
    const auto descriptor = _wopen(
        path.c_str(), _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY, _S_IREAD | _S_IWRITE);
    if (descriptor == -1)
      return nullptr;

    auto* file = _fdopen(descriptor, "wb");
    if (!file) {
      const auto error = errno;
      _close(descriptor);
      errno = error;
    }
    return file;
#else
    return std::fopen(path.c_str(), "wbx");
#endif
  }

  void extractFile(zip_t* archive, zip_uint64_t index, std::string_view name,
                   const std::filesystem::path& path, std::stop_token stop)
  {
    UniqueZipFile input(zip_fopen_index(archive, index, 0));
    if (!input)
      throw std::runtime_error(std::format("Cannot open ZIP entry '{}'", name));

    const auto closeFile = [](std::FILE* file) { std::fclose(file); };
    std::unique_ptr<std::FILE, decltype(closeFile)> output(openNewFile(path), closeFile);
    if (!output) {
      const std::error_code error(errno, std::generic_category());
      throw std::system_error(error,
                              std::format("Cannot create file for ZIP entry '{}'", name));
    }

    std::array<char, 65536> buffer;
    while (!stop.stop_requested()) {
      const auto size = zip_fread(input.get(), buffer.data(), buffer.size());
      if (size < 0)
        throw std::runtime_error(std::format("Cannot read ZIP entry '{}': {}", name,
                                             zip_file_strerror(input.get())));
      if (size == 0)
        break;
      const auto bytes = static_cast<std::size_t>(size);
      if (std::fwrite(buffer.data(), 1, bytes, output.get()) != bytes)
        throw std::runtime_error(std::format("Cannot write ZIP entry '{}'", name));
    }
    if (std::fclose(output.release()) != 0)
      throw std::runtime_error(std::format("Cannot finish writing ZIP entry '{}'", name));
  }
}  // namespace

void extractZip(const std::filesystem::path& path, const std::filesystem::path& directory,
                std::stop_token stop)
{
  if (!std::filesystem::is_directory(directory) || !std::filesystem::is_empty(directory))
    throw std::runtime_error("ZIP extraction requires an existing, empty directory");

  const auto archive = openZip(path);
  const auto count   = zip_get_num_entries(archive.get(), 0);
  if (count < 0)
    throw std::runtime_error("Cannot list ZIP archive entries");

  for (zip_uint64_t index = 0;
       index < static_cast<zip_uint64_t>(count) && !stop.stop_requested(); ++index) {
    const auto* entry = zip_get_name(archive.get(), index, ZIP_FL_ENC_UTF_8);
    if (!entry)
      throw std::runtime_error("Cannot read ZIP entry name");

    const std::string_view name(entry);
    const auto             destination = directory / safeEntryPath(name);
    if (name.ends_with('/')) {
      std::filesystem::create_directories(destination);
    } else {
      std::filesystem::create_directories(destination.parent_path());
      extractFile(archive.get(), index, name, destination, stop);
    }
  }
}

}  // namespace SILICON::archive
