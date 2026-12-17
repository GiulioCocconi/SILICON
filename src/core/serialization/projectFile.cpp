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

#include "projectFile.hpp"
#include "projectArchive.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <format>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

#include <core/serialization/projectText.hpp>

#include <nlohmann/json.hpp>
#include <zip.h>

namespace SILICON::project {
namespace {

  constexpr std::string_view METADATA_PATH = "metadata.json";
  constexpr std::string_view PROJECT_PATH  = "project.json";

  template <auto Fn> struct ZipDeleter {
    template <typename T> void operator()(T* ptr) const noexcept
    {
      if (ptr)
        Fn(ptr);
    }
  };

  using UniqueZip       = std::unique_ptr<zip_t, ZipDeleter<zip_discard>>;
  using UniqueZipFile   = std::unique_ptr<zip_file_t, ZipDeleter<zip_fclose>>;
  using UniqueZipSource = std::unique_ptr<zip_source_t, ZipDeleter<zip_source_free>>;

  [[nodiscard]] std::vector<std::uint8_t> readBytes(zip_t*             archive,
                                                    const std::string& entryName)
  {
    const zip_int64_t entryIndex =
        zip_name_locate(archive, entryName.c_str(), ZIP_FL_ENC_UTF_8);
    if (entryIndex < 0)
      throw std::runtime_error(std::format("Project archive is missing {}", entryName));

    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_stat_index(archive, entryIndex, 0, &stat) != 0)
      throw std::runtime_error(
          std::format("Cannot inspect project archive entry {}", entryName));

    if ((stat.valid & ZIP_STAT_SIZE) == 0)
      throw std::runtime_error(
          std::format("Project archive entry {} has no size", entryName));

    if (stat.size == 0)
      return {};

    UniqueZipFile file(zip_fopen_index(archive, entryIndex, 0));
    if (!file)
      throw std::runtime_error(
          std::format("Cannot read project archive entry {}", entryName));

    std::vector<std::uint8_t> contents(stat.size);
    const auto bytesRead = zip_fread(file.get(), contents.data(), stat.size);
    if (bytesRead < 0 || static_cast<zip_uint64_t>(bytesRead) != stat.size)
      throw std::runtime_error(
          std::format("Cannot read complete project archive entry {}", entryName));

    return contents;
  }

  [[nodiscard]] std::string readEntry(zip_t* archive, const std::string& entryName)
  {
    const auto bytes = readBytes(archive, entryName);
    return bytes.empty()
               ? std::string()
               : std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
  }

  void addEntry(zip_t* archive, const std::string& entryName,
                std::span<const std::uint8_t> contents, bool storeUncompressed = false)
  {
    void* buffer = std::malloc(contents.size());
    if (!buffer && !contents.empty())
      throw std::bad_alloc();

    if (!contents.empty())
      std::memcpy(buffer, contents.data(), contents.size());

    UniqueZipSource source(zip_source_buffer(archive, buffer, contents.size(), 1));
    if (!source) {
      std::free(buffer);
      throw std::runtime_error(std::format("Cannot create zip source for {}", entryName));
    }

    const zip_int64_t index = zip_file_add(archive, entryName.c_str(), source.get(),
                                           ZIP_FL_OVERWRITE | ZIP_FL_ENC_UTF_8);
    if (index < 0)
      throw std::runtime_error(
          std::format("Cannot add {} to project archive", entryName));

    std::ignore = source.release();  // Ownership successfully transferred to libzip

    if (storeUncompressed
        && zip_set_file_compression(archive, index, ZIP_CM_STORE, 0) != 0)
      throw std::runtime_error(std::format("Cannot store {} uncompressed", entryName));
  }

  void addEntry(zip_t* archive, const std::string& entryName, std::string_view contents,
                bool storeUncompressed = false)
  {
    addEntry(archive, entryName,
             std::span<const std::uint8_t>(
                 reinterpret_cast<const std::uint8_t*>(contents.data()), contents.size()),
             storeUncompressed);
  }

  template <typename F> void enumerateZipEntries(zip_t* archive, F&& callback)
  {
    const zip_int64_t count = zip_get_num_entries(archive, 0);
    if (count < 0)
      throw std::runtime_error("Cannot inspect project archive entries");

    for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i) {
      if (const char* name = zip_get_name(archive, i, ZIP_FL_ENC_UTF_8))
        callback(std::string_view{name});
    }
  }

  void validateUniqueArchiveEntries(zip_t* archive)
  {
    std::vector<std::string> names;
    enumerateZipEntries(archive,
                        [&](const std::string_view name) { names.emplace_back(name); });
    std::ranges::sort(names);
    if (std::ranges::adjacent_find(names) != names.end())
      throw std::runtime_error("Project archive contains duplicate entries");
  }

  template <typename T>
  [[nodiscard]] T requireField(const nlohmann::json& obj, std::string_view key,
                               std::string_view entryName)
  {
    try {
      return obj.at(key).get<T>();
    } catch (const nlohmann::json::exception&) {
      throw std::runtime_error(
          std::format("{}.{} is missing or of the wrong type", entryName, key));
    }
  }

  [[nodiscard]] bool isDocumentRoot(const std::string_view path)
  {
    return std::ranges::any_of(DOCUMENT_TYPE_INFO, [&](const DocumentTypeInfo& info) {
      return path == info.root;
    });
  }

  [[nodiscard]] std::vector<std::string> documentEntries(zip_t* archive)
  {
    std::vector<std::string> entries;
    enumerateZipEntries(archive, [&](const std::string_view name) {
      if (name == "mimetype" || name == METADATA_PATH || name == PROJECT_PATH)
        return;

      if (name.ends_with('/')) {
        if (isDocumentRoot(name))
          return;
        throw std::runtime_error(
            std::format("Project archive contains invalid directory entry {}", name));
      }

      if (!documentTypeForPath(name))
        throw std::runtime_error(
            std::format("Project archive contains invalid entry {}", name));

      entries.emplace_back(name);
    });

    std::ranges::sort(entries, [](const std::string& left, const std::string& right) {
      const auto leftType  = *documentTypeForPath(left);
      const auto rightType = *documentTypeForPath(right);
      return leftType == rightType ? left < right : leftType < rightType;
    });
    return entries;
  }

  void validateDocuments(const std::vector<Document>& documents)
  {
    std::vector<std::string_view> paths;
    paths.reserve(documents.size());

    bool hasCircuit = false;

    for (const auto& document : documents) {
      paths.push_back(document.getPath());
      if (document.getType() != DocumentType::Circuit)
        continue;

      hasCircuit = true;
    }

    std::ranges::sort(paths);
    if (std::ranges::adjacent_find(paths) != paths.end())
      throw std::runtime_error("Project archive contains duplicate document entries");

    if (!hasCircuit)
      throw std::runtime_error("Project archive must contain at least one circuit entry");
  }

  [[nodiscard]] ProjectMetadata parseMetadata(zip_t* archive)
  {
    const auto json =
        nlohmann::json::parse(readEntry(archive, std::string(METADATA_PATH)));
    ProjectMetadata metadata{
        .formatVersion = requireField<int>(json, "formatVersion", METADATA_PATH),
        .siliconVersion =
            requireField<std::string>(json, "siliconVersion", METADATA_PATH),
        .creationDate = requireField<std::string>(json, "creationDate", METADATA_PATH),
        .lastModify   = requireField<std::string>(json, "lastModify", METADATA_PATH)};

    if (metadata.formatVersion != FORMAT_VERSION)
      throw std::runtime_error(std::format(
          "Unsupported Silicon project format version {}", metadata.formatVersion));

    return metadata;
  }

  [[nodiscard]] ProjectInfo parseProjectInfo(zip_t* archive)
  {
    const auto json =
        nlohmann::json::parse(readEntry(archive, std::string(PROJECT_PATH)));
    if (!json.is_object() || json.size() != 2 || !json.contains("name")
        || !json.contains("description"))
      throw std::runtime_error("project.json must contain only name and description");
    return ProjectInfo{.name = requireField<std::string>(json, "name", PROJECT_PATH),
                       .description =
                           requireField<std::string>(json, "description", PROJECT_PATH)};
  }

  [[nodiscard]] nlohmann::ordered_json metadataToJson(const ProjectMetadata& m)
  {
    return {{"formatVersion", m.formatVersion},
            {"siliconVersion", m.siliconVersion},
            {"creationDate", m.creationDate},
            {"lastModify", m.lastModify}};
  }

  [[nodiscard]] nlohmann::ordered_json projectInfoToJson(const ProjectInfo& p)
  {
    return {{"name", p.name}, {"description", p.description}};
  }

  [[nodiscard]] ProjectFile readArchive(zip_t* archive)
  {
    validateUniqueArchiveEntries(archive);
    if (readEntry(archive, "mimetype") != MIME_TYPE)
      throw std::runtime_error("Silicon project archive has an unexpected mimetype");

    auto metadata = parseMetadata(archive);
    auto project  = parseProjectInfo(archive);

    const auto            documentPaths = documentEntries(archive);
    std::vector<Document> documents;
    documents.reserve(documentPaths.size());
    for (const auto& documentPath : documentPaths) {
      if (documentTypeForPath(documentPath) == DocumentType::RawBinary)
        documents.emplace_back(documentPath, readBytes(archive, documentPath));
      else
        documents.emplace_back(documentPath, readEntry(archive, documentPath));
    }

    validateDocuments(documents);
    return ProjectFile{.metadata  = std::move(metadata),
                       .project   = std::move(project),
                       .documents = std::move(documents)};
  }

  void writeEntries(zip_t* archive, const ProjectFile& projectFile,
                    bool storeUncompressed)
  {
    addEntry(archive, "mimetype", MIME_TYPE, true);
    addEntry(archive, std::string(METADATA_PATH),
             metadataToJson(projectFile.metadata).dump(2), storeUncompressed);
    addEntry(archive, std::string(PROJECT_PATH),
             projectInfoToJson(projectFile.project).dump(2), storeUncompressed);

    for (const auto& document : projectFile.documents) {
      if (document.getType() == DocumentType::RawBinary)
        addEntry(archive, document.getPath(),
                 document.getContents<std::vector<std::uint8_t>>(), storeUncompressed);
      else
        addEntry(archive, document.getPath(), document.getContents(), storeUncompressed);
    }
  }

  void finishArchive(UniqueZip& archive)
  {
    if (zip_close(archive.get()) != 0)
      throw std::runtime_error("Cannot finalize Silicon project archive");
    std::ignore = archive.release();
  }

}  // namespace

std::string currentUtcTimestamp()
{
  const auto now =
      std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  return std::format("{:%Y-%m-%dT%H:%M:%SZ}", now);
}

ProjectMetadata metadataForNewFile()
{
  const auto now = currentUtcTimestamp();
  return {.formatVersion  = FORMAT_VERSION,
          .siliconVersion = SILICON_VERSION,
          .creationDate   = now,
          .lastModify     = now};
}

ProjectFile readProjectFile(const std::filesystem::path& path)
{
  int       errorCode = 0;
  UniqueZip archive(zip_open(path.string().c_str(), ZIP_RDONLY, &errorCode));
  if (!archive)
    throw std::runtime_error(
        std::format("Cannot open Silicon project archive: ZIP error code {}", errorCode));

  return readArchive(archive.get());
}

void writeProjectFile(const std::filesystem::path& path, const ProjectFile& projectFile)
{
  validateDocuments(projectFile.documents);

  int       errorCode = 0;
  UniqueZip archive(
      zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &errorCode));
  if (!archive) {
    throw std::runtime_error(std::format(
        "Cannot create Silicon project archive, ZIP error code: {}", errorCode));
  }

  writeEntries(archive.get(), projectFile, false);
  finishArchive(archive);
}

namespace detail {

  std::string writeStoredProjectArchive(const ProjectFile& projectFile)
  {
    validateDocuments(projectFile.documents);

    // Reject large documents before copying their contents into the archive.
    std::size_t remaining = MAX_PROJECT_TEXT_ARCHIVE_BYTES;
    for (const auto& document : projectFile.documents) {
      const auto size = document.getType() == DocumentType::RawBinary
                            ? document.getContents<std::vector<std::uint8_t>>().size()
                            : document.getContents().size();
      if (size > remaining)
        throw std::runtime_error("The project exceeds the text export size limit");
      remaining -= size;
    }

    UniqueZipSource source(zip_source_buffer_create(nullptr, 0, 0, nullptr));
    if (!source)
      throw std::runtime_error("Cannot allocate the shared project archive");
    UniqueZip archive(zip_open_from_source(source.get(), ZIP_CREATE, nullptr));
    if (!archive)
      throw std::runtime_error("Cannot create the shared project archive");
    zip_source_keep(source.get());  // Read the result after the archive closes.

    writeEntries(archive.get(), projectFile, true);
    finishArchive(archive);

    zip_stat_t stat;
    zip_stat_init(&stat);
    if (zip_source_stat(source.get(), &stat) != 0 || (stat.valid & ZIP_STAT_SIZE) == 0)
      throw std::runtime_error("Cannot inspect the shared project archive");
    if (stat.size > MAX_PROJECT_TEXT_ARCHIVE_BYTES)
      throw std::runtime_error("The project exceeds the text export size limit");
    if (zip_source_open(source.get()) != 0)
      throw std::runtime_error("Cannot open the shared project archive");

    std::string bytes(stat.size, '\0');
    const auto  bytesRead = zip_source_read(source.get(), bytes.data(), bytes.size());
    if (bytesRead != static_cast<zip_int64_t>(bytes.size())
        || zip_source_close(source.get()) != 0)
      throw std::runtime_error("Cannot read the shared project archive");
    return bytes;
  }

  ProjectFile readStoredProjectArchive(std::string_view bytes)
  {
    if (bytes.size() > MAX_PROJECT_TEXT_ARCHIVE_BYTES)
      throw std::runtime_error("The project text exceeds the decompression limit");

    UniqueZipSource source(
        zip_source_buffer_create(bytes.data(), bytes.size(), 0, nullptr));
    if (!source)
      throw std::runtime_error("Cannot allocate the shared project archive");
    UniqueZip archive(
        zip_open_from_source(source.get(), ZIP_RDONLY | ZIP_CHECKCONS, nullptr));
    if (!archive)
      throw std::runtime_error("Cannot open the shared project archive");
    std::ignore = source.release();  // Ownership transferred to the archive.

    const auto count = zip_get_num_entries(archive.get(), 0);
    if (count < 0)
      throw std::runtime_error("Cannot inspect the shared project archive");

    std::size_t remaining = bytes.size();
    for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i) {
      zip_stat_t stat;
      zip_stat_init(&stat);
      constexpr auto required = ZIP_STAT_SIZE | ZIP_STAT_COMP_SIZE | ZIP_STAT_COMP_METHOD
                                | ZIP_STAT_ENCRYPTION_METHOD;
      if (zip_stat_index(archive.get(), i, 0, &stat) != 0
          || (stat.valid & required) != required || stat.comp_method != ZIP_CM_STORE
          || stat.encryption_method != ZIP_EM_NONE || stat.comp_size != stat.size
          || stat.size > remaining)
        throw std::runtime_error("The shared project archive contains an invalid entry");
      remaining -= stat.size;
    }

    return readArchive(archive.get());
  }

}  // namespace detail
}  // namespace SILICON::project
