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

#include "subcircuitFixtures.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

extern "C" {
#include <b64/cencode.h>
}
#include <boost/scope/scope_exit.hpp>
#include <core/serialization/projectFile.hpp>
#include <core/serialization/projectText.hpp>
#include <core/serialization/zipArchive.hpp>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <zip.h>
#include <zlib.h>

using namespace SILICON::core;

using namespace SILICON::project;

namespace {

// RAII wrappers for Libzip C-pointers to prevent test leaks on assertion failures
struct ZipDeleter {
  void operator()(zip_t* z) const noexcept
  {
    if (z)
      zip_discard(z);
  }
};
struct ZipFileDeleter {
  void operator()(zip_file_t* f) const noexcept
  {
    if (f)
      zip_fclose(f);
  }
};
struct ZipSourceDeleter {
  void operator()(zip_source_t* s) const noexcept
  {
    if (s)
      zip_source_free(s);
  }
};

using UniqueZip       = std::unique_ptr<zip_t, ZipDeleter>;
using UniqueZipFile   = std::unique_ptr<zip_file_t, ZipFileDeleter>;
using UniqueZipSource = std::unique_ptr<zip_source_t, ZipSourceDeleter>;

struct FileCleanup {
  std::filesystem::path filename;
  ~FileCleanup() { std::filesystem::remove(filename); }
};

std::filesystem::path tempProjectPath(const std::string_view testName)
{
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::filesystem::temp_directory_path()
         / std::format("silicon_{}_{}.sil", testName, stamp);
}

nlohmann::ordered_json validMetadata()
{
  return nlohmann::ordered_json{{"formatVersion", SILICON::project::FORMAT_VERSION},
                                {"siliconVersion", SILICON_VERSION},
                                {"creationDate", "2026-01-02T03:04:05Z"},
                                {"lastModify", "2026-01-02T03:04:05Z"}};
}

nlohmann::ordered_json validProject()
{
  return nlohmann::ordered_json{{"name", "CPU demo"}, {"description", ""}};
}

void addZipEntry(zip_t* archive, const std::string& name, const std::string_view contents)
{
  // freep=0 implies libzip will not free the buffer. This is safe here because
  // contents strings outlive zip_close() in the test's scope.
  UniqueZipSource source(zip_source_buffer(archive, contents.data(), contents.size(), 0));
  if (!source)
    throw std::runtime_error("zip_source_buffer failed");

  if (zip_file_add(archive, name.c_str(), source.get(),
                   ZIP_FL_OVERWRITE | ZIP_FL_ENC_UTF_8)
      < 0) {
    throw std::runtime_error("zip_file_add failed");
  }

  // Release source ownership to the archive now that it has been successfully added
  std::ignore = source.release();
}

void writeZip(const std::filesystem::path&                            path,
              const std::vector<std::pair<std::string, std::string>>& entries)
{
  int       errorCode = 0;
  UniqueZip archive(
      zip_open(path.string().c_str(), ZIP_CREATE | ZIP_TRUNCATE, &errorCode));
  ASSERT_NE(archive, nullptr);

  for (const auto& [name, contents] : entries) {
    addZipEntry(archive.get(), name, contents);
  }

  // zip_close commits and deletes the pointer.
  // If it fails, RAII will zip_discard. If it passes, we release ownership.
  ASSERT_EQ(zip_close(archive.get()), 0);
  std::ignore = archive.release();
}

std::string readZipEntry(const std::filesystem::path& path, const std::string& entryName)
{
  int       errorCode = 0;
  UniqueZip archive(zip_open(path.string().c_str(), ZIP_RDONLY, &errorCode));
  if (!archive)
    throw std::runtime_error("zip_open failed");

  const zip_int64_t index =
      zip_name_locate(archive.get(), entryName.c_str(), ZIP_FL_ENC_UTF_8);
  if (index < 0)
    throw std::runtime_error(std::format("zip_name_locate failed for {}", entryName));

  zip_stat_t stat;
  zip_stat_init(&stat);
  if (zip_stat_index(archive.get(), static_cast<zip_uint64_t>(index), 0, &stat) != 0)
    throw std::runtime_error("zip_stat_index failed");

  UniqueZipFile file(zip_fopen_index(archive.get(), static_cast<zip_uint64_t>(index), 0));
  if (!file)
    throw std::runtime_error("zip_fopen_index failed");

  std::string contents;
  // C++23 String creation optimization avoiding double-initialization
  contents.resize_and_overwrite(stat.size, [&](char* buf, std::size_t) {
    const auto bytesRead = zip_fread(file.get(), buf, stat.size);
    return static_cast<std::size_t>(std::max<zip_int64_t>(0, bytesRead));
  });

  return contents;
}

void readProjectFileIgnoringResult(const std::filesystem::path& path)
{
  [[maybe_unused]] const auto projectFile = SILICON::project::readProjectFile(path);
}

void expectProjectTextRoundTrip(const ProjectFile& project)
{
  const auto text = encodeProjectText(project);
  testing::Test::RecordProperty("project_text_length", text.size());
  ASSERT_FALSE(text.empty());
  EXPECT_EQ(text.find_first_not_of(
                "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"),
            std::string::npos);

  const auto opened = decodeProjectText(text);
  EXPECT_EQ(opened.metadata.formatVersion, project.metadata.formatVersion);
  EXPECT_EQ(opened.metadata.siliconVersion, project.metadata.siliconVersion);
  EXPECT_EQ(opened.metadata.creationDate, project.metadata.creationDate);
  EXPECT_EQ(opened.metadata.lastModify, project.metadata.lastModify);
  EXPECT_EQ(opened.project.name, project.project.name);
  EXPECT_EQ(opened.project.description, project.project.description);
  ASSERT_EQ(opened.documents.size(), project.documents.size());
  for (const auto& document : project.documents) {
    const auto entry =
        std::ranges::find(opened.documents, document.getPath(), &Document::getPath);
    ASSERT_NE(entry, opened.documents.end());
    ASSERT_EQ(entry->getType(), document.getType());
    if (document.getType() == DocumentType::RawBinary)
      EXPECT_EQ(entry->getContents<std::vector<std::uint8_t>>(),
                document.getContents<std::vector<std::uint8_t>>());
    else
      EXPECT_EQ(entry->getContents(), document.getContents());
  }
}

std::string projectTextForBytes(const std::string_view bytes,
                                bool                   appendTrailingByte = false)
{
  uLongf      compressedSize = compressBound(bytes.size());
  std::string payload(compressedSize + 1, '\0');
  payload.front() = 1;
  if (compress2(reinterpret_cast<Bytef*>(payload.data() + 1), &compressedSize,
                reinterpret_cast<const Bytef*>(bytes.data()), bytes.size(), Z_BEST_SPEED)
      != Z_OK)
    throw std::runtime_error("Cannot compress test data");
  payload.resize(compressedSize + 1);
  if (appendTrailingByte)
    payload.push_back('\0');

  base64_encodestate state;
  base64_init_encodestate(&state);
  state.chars_per_line = 0;
  std::string text(base64_encode_length(payload.size(), &state), '\0');
  const auto  length =
      base64_encode_block(payload.data(), payload.size(), text.data(), &state);
  text.resize(length + base64_encode_blockend(text.data() + length, &state));
  text.resize(text.find_last_not_of('=') + 1);
  std::ranges::replace(text, '+', '-');
  std::ranges::replace(text, '/', '_');
  return text;
}

void expectRejectedProjectText(std::string_view text, std::string_view message)
{
  try {
    const auto project = decodeProjectText(text);
    ADD_FAILURE() << "Accepted invalid project text";
  } catch (const std::runtime_error& error) {
    EXPECT_NE(std::string_view(error.what()).find(message), std::string_view::npos)
        << error.what();
  }
}

}  // namespace

TEST(ZipArchiveTest, ExtractsFirstFileIntoNewDirectory)
{
  const auto temporary = tempProjectPath("extract_zip");
  ASSERT_TRUE(std::filesystem::create_directory(temporary));
  const boost::scope::scope_exit cleanup([&] {
    std::error_code error;
    std::filesystem::remove_all(temporary, error);
  });
  const auto                     archivePath = temporary / "suite.zip";
  const auto destination = temporary / std::filesystem::path(u8"suite-è");
  ASSERT_TRUE(std::filesystem::create_directory(destination));

  const std::string entry = "license/LICENSE.yosys";
  const std::string contents("license\r\n\0", 10);
  writeZip(archivePath, {{"license/", ""}, {entry, contents}});

  ASSERT_NO_THROW(SILICON::archive::extractZip(archivePath, destination));
  std::ifstream output(destination / entry, std::ios::binary);
  ASSERT_TRUE(output);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(output), {}), contents);
}

TEST(ProjectFileTest, WritesAndReadsProjectArchive)
{
  EXPECT_EQ(SILICON::project::FORMAT_VERSION, 1);
  const auto  path = tempProjectPath("roundtrip");
  FileCleanup cleanup{path};

  SILICON::project::ProjectFile projectFile{
      .metadata  = {.formatVersion  = SILICON::project::FORMAT_VERSION,
                    .siliconVersion = SILICON_VERSION,
                    .creationDate   = "2026-01-02T03:04:05Z",
                    .lastModify     = "2026-01-02T03:05:06Z"},
      .project   = {.name = "CPU demo", .description = "Demo project"},
      .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH),
                     R"({"circuit":{},"visual":{"components":[],"wires":[]}})"}}};

  SILICON::project::writeProjectFile(path, projectFile);

  EXPECT_EQ(readZipEntry(path, "mimetype"), SILICON::project::MIME_TYPE);

  const auto metadataJson = nlohmann::json::parse(readZipEntry(path, "metadata.json"));
  EXPECT_EQ(metadataJson["formatVersion"], SILICON::project::FORMAT_VERSION);
  EXPECT_EQ(metadataJson["siliconVersion"], SILICON_VERSION);
  EXPECT_EQ(metadataJson["creationDate"], "2026-01-02T03:04:05Z");
  EXPECT_EQ(metadataJson["lastModify"], "2026-01-02T03:05:06Z");

  const auto projectJson = nlohmann::json::parse(readZipEntry(path, "project.json"));
  EXPECT_EQ(projectJson["name"], "CPU demo");
  EXPECT_FALSE(projectJson.contains("mainCircuit"));
  EXPECT_EQ(projectJson["description"], "Demo project");

  const auto loaded = SILICON::project::readProjectFile(path);
  EXPECT_EQ(loaded.project.name, "CPU demo");
  ASSERT_EQ(loaded.documents.size(), 1);
  EXPECT_EQ(loaded.documents.front().getPath(), SILICON::project::DEFAULT_CIRCUIT_PATH);
  EXPECT_EQ(loaded.documents.front().getContents(),
            projectFile.documents.front().getContents());
  expectProjectTextRoundTrip(projectFile);
}

TEST(ProjectFileTest, RejectsObsoleteProjectFields)
{
  const auto  path = tempProjectPath("obsolete_project_field");
  FileCleanup cleanup{path};
  auto        project  = validProject();
  project["codeFiles"] = nlohmann::ordered_json::array();
  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"metadata.json", validMetadata().dump(2)},
                  {"project.json", project.dump(2)},
                  {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, WritesAndReadsProjectArchiveWithMultipleCircuits)
{
  const auto  path = tempProjectPath("multi_circuit_roundtrip");
  FileCleanup cleanup{path};

  const std::string mainJson =
      R"({"circuit":{"name":"Main"},"visual":{"components":[],"wires":[]}})";
  const std::string controllerJson =
      R"({"circuit":{"name":"Controller"},"visual":{"components":[],"wires":[]}})";

  SILICON::project::ProjectFile projectFile{
      .metadata  = {.formatVersion  = SILICON::project::FORMAT_VERSION,
                    .siliconVersion = SILICON_VERSION,
                    .creationDate   = "2026-01-02T03:04:05Z",
                    .lastModify     = "2026-01-02T03:05:06Z"},
      .project   = {.name = "CPU demo", .description = "Demo project"},
      .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), mainJson},
                    {"circuits/controller.json", controllerJson}}};

  SILICON::project::writeProjectFile(path, projectFile);

  EXPECT_EQ(readZipEntry(path, SILICON::project::DEFAULT_CIRCUIT_PATH), mainJson);
  EXPECT_EQ(readZipEntry(path, "circuits/controller.json"), controllerJson);

  const auto loaded = SILICON::project::readProjectFile(path);
  ASSERT_EQ(loaded.documents.size(), 2);
  const auto mainIt = std::ranges::find(
      loaded.documents, std::string(SILICON::project::DEFAULT_CIRCUIT_PATH),
      &SILICON::project::Document::getPath);
  const auto controllerIt =
      std::ranges::find(loaded.documents, std::string("circuits/controller.json"),
                        &SILICON::project::Document::getPath);
  ASSERT_NE(mainIt, loaded.documents.end());
  ASSERT_NE(controllerIt, loaded.documents.end());
  EXPECT_EQ(mainIt->getContents(), mainJson);
  EXPECT_EQ(controllerIt->getContents(), controllerJson);
  expectProjectTextRoundTrip(projectFile);
}

TEST(ProjectFileTest, RejectsEntriesCollidingWithCircuitNamespace)
{
  const auto  path = tempProjectPath("nested_circuit_entry");
  FileCleanup cleanup{path};

  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"metadata.json", validMetadata().dump(2)},
                  {"project.json", validProject().dump(2)},
                  {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                  {"circuits/nested/controller.json", "{}"}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, WritesAndReadsMultipleCircuitDocuments)
{
  const auto        path = tempProjectPath("mixed_documents");
  FileCleanup       cleanup{path};
  const std::string mainJson = R"({"circuit":{"name":"Main"}})";
  const std::string subJson  = R"({"circuit":{"name":"Adder"}})";

  SILICON::project::ProjectFile projectFile{
      .metadata  = {.formatVersion  = SILICON::project::FORMAT_VERSION,
                    .siliconVersion = SILICON_VERSION,
                    .creationDate   = "2026-01-02T03:04:05Z",
                    .lastModify     = "2026-01-02T03:05:06Z"},
      .project   = {.name = "Mixed", .description = ""},
      .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), mainJson},
                    {"circuits/adder.json", subJson}}};

  SILICON::project::writeProjectFile(path, projectFile);
  EXPECT_EQ(readZipEntry(path, "circuits/adder.json"), subJson);

  const auto loaded = SILICON::project::readProjectFile(path);
  ASSERT_EQ(loaded.documents.size(), 2);
  EXPECT_TRUE(std::ranges::all_of(loaded.documents, [](const auto& document) {
    return document.getType() == SILICON::project::DocumentType::Circuit;
  }));
}

TEST(ProjectFileTest, RoundTripsCodeDocuments)
{
  const auto        path = tempProjectPath("code_files");
  FileCleanup       cleanup{path};
  const std::string mainJson = R"({"circuit":{"name":"Main"}})";
  const std::string source = "module adder(input a, output y); assign y = a; endmodule\n";
  const std::string isaSource = "arch RV32 = { endianness = Little; };\n";

  SILICON::project::ProjectFile projectFile{
      .metadata  = SILICON::project::metadataForNewFile(),
      .project   = {.name = "Code", .description = ""},
      .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), mainJson},
                    {"code/adder.v", source},
                    {"code/control.v", "module control; endmodule\n"},
                    {"isa/rv32/instr_format.sisl", isaSource}}};

  SILICON::project::writeProjectFile(path, projectFile);
  EXPECT_EQ(readZipEntry(path, "code/adder.v"), source);
  EXPECT_EQ(readZipEntry(path, "isa/rv32/instr_format.sisl"), isaSource);
  const auto projectJson = nlohmann::json::parse(readZipEntry(path, "project.json"));
  EXPECT_FALSE(projectJson.contains("codeFiles"));

  const auto loaded = SILICON::project::readProjectFile(path);
  ASSERT_EQ(loaded.documents.size(), 4);
  EXPECT_EQ(loaded.documents[1].getType(), SILICON::project::DocumentType::Verilog);
  EXPECT_EQ(loaded.documents[1].getContents(), source);
  EXPECT_EQ(loaded.documents[3].getType(), SILICON::project::DocumentType::Sisl);
  EXPECT_EQ(loaded.documents[3].getContents(), isaSource);
  expectProjectTextRoundTrip(projectFile);
}

TEST(ProjectFileTest, RoundTripsRawBinaryDocumentsByteForByte)
{
  const auto                      path = tempProjectPath("binary_files");
  FileCleanup                     cleanup{path};
  const std::vector<std::uint8_t> raw{0, 1, 0x7F, 0x80, 0xFF};
  SILICON::project::ProjectFile   projectFile{
        .metadata  = SILICON::project::metadataForNewFile(),
        .project   = {.name = "Binary", .description = ""},
        .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                      {"bin/firmware", raw}}};

  SILICON::project::writeProjectFile(path, projectFile);
  const auto loaded = SILICON::project::readProjectFile(path);
  ASSERT_EQ(loaded.documents.size(), 2);
  EXPECT_EQ(loaded.documents[1].getType(), SILICON::project::DocumentType::RawBinary);
  EXPECT_EQ(loaded.documents[1].getContents<std::vector<std::uint8_t>>(), raw);
  expectProjectTextRoundTrip(projectFile);
}

TEST(ProjectTextTest, RejectsMalformedText)
{
  for (const auto text : {"", "A", "AQ==", "A+", "A/", "A%51", "AQ\n", "AR", "AQB"}) {
    SCOPED_TRACE(text);
    expectRejectedProjectText(text, "Invalid Base64URL");
  }
}

TEST(ProjectTextTest, RoundTripsAnAndGateSubcircuit)
{
  const ProjectFile project{
      .metadata  = metadataForNewFile(),
      .project   = {.name = "AND gate", .description = ""},
      .documents = {{"circuits/and-subcircuit.json", andSubcircuitDocument()}}};
  expectProjectTextRoundTrip(project);
}

TEST(ProjectTextTest, RejectsUnsupportedVersions)
{
  expectRejectedProjectText("Ag", "Unsupported project text version");
}

TEST(ProjectTextTest, RejectsBadCompressedStreams)
{
  expectRejectedProjectText("AQ", "no compressed data");
  expectRejectedProjectText("AAAA", "Unsupported project text version");
  expectRejectedProjectText("AQAA", "Cannot decompress");
  expectRejectedProjectText("AXja", "Cannot decompress");
  expectRejectedProjectText(projectTextForBytes("not a ZIP archive", true),
                            "trailing compressed data");
}

TEST(ProjectTextTest, BoundsTheEncodedInput)
{
  const std::string text(MAX_PROJECT_TEXT_LENGTH + 1, 'A');
  expectRejectedProjectText(text, "compressed size limit");
}

TEST(ProjectTextTest, EnforcesTheDecompressionBoundary)
{
  std::string bytes(MAX_PROJECT_TEXT_ARCHIVE_BYTES, '\0');
  expectRejectedProjectText(projectTextForBytes(bytes),
                            "Cannot open the shared project archive");
  bytes.push_back('\0');
  expectRejectedProjectText(projectTextForBytes(bytes), "decompression limit");
}

TEST(ProjectTextTest, RejectsOversizedProjectsDuringEncoding)
{
  const ProjectFile project{
      .metadata  = metadataForNewFile(),
      .project   = {},
      .documents = {
          {DEFAULT_CIRCUIT_PATH, "{}"},
          {"bin/rom", std::vector<std::uint8_t>(MAX_PROJECT_TEXT_ARCHIVE_BYTES, 0)}}};
  EXPECT_THROW((void)encodeProjectText(project), std::runtime_error);
}

TEST(ProjectTextTest, RejectsInvalidProjectArchives)
{
  expectRejectedProjectText(projectTextForBytes("not a ZIP archive"),
                            "Cannot open the shared project archive");

  const auto  path = tempProjectPath("invalid_project_text");
  FileCleanup cleanup{path};
  writeZip(path, {{"mimetype", "unrelated archive"}});
  std::ifstream file(path, std::ios::binary);
  ASSERT_TRUE(file);
  const std::string bytes(std::istreambuf_iterator<char>{file}, {});
  expectRejectedProjectText(projectTextForBytes(bytes), "unexpected mimetype");
}

TEST(ProjectTextTest, RejectsNestedCompression)
{
  const auto        path = tempProjectPath("nested_compression");
  FileCleanup       cleanup{path};
  const ProjectFile project{
      .metadata  = metadataForNewFile(),
      .project   = {},
      .documents = {{DEFAULT_CIRCUIT_PATH, "{}"},
                    {"bin/rom", std::vector<std::uint8_t>(32 * 1024, 0)}}};
  writeProjectFile(path, project);
  EXPECT_EQ(readProjectFile(path).documents.size(), 2);

  std::ifstream file(path, std::ios::binary);
  ASSERT_TRUE(file);
  const std::string bytes(std::istreambuf_iterator<char>{file}, {});
  expectRejectedProjectText(projectTextForBytes(bytes), "invalid entry");
}

TEST(ProjectFileTest, RejectsNonDocumentEntries)
{
  const auto  assetPath = tempProjectPath("asset_entry");
  FileCleanup assetCleanup{assetPath};
  writeZip(assetPath, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                       {"metadata.json", validMetadata().dump(2)},
                       {"project.json", validProject().dump(2)},
                       {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                       {"notes/readme.txt", "preserved"}});
  EXPECT_THROW(readProjectFileIgnoringResult(assetPath), std::runtime_error);

  const auto  collisionPath = tempProjectPath("asset_namespace_collision");
  FileCleanup collisionCleanup{collisionPath};
  writeZip(collisionPath, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                           {"metadata.json", validMetadata().dump(2)},
                           {"project.json", validProject().dump(2)},
                           {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                           {"code/adder.sv", "unsupported"}});
  EXPECT_THROW(readProjectFileIgnoringResult(collisionPath), std::runtime_error);

  const auto  oldSislPath = tempProjectPath("old_sisl_entry");
  FileCleanup oldSislCleanup{oldSislPath};
  writeZip(oldSislPath, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                         {"metadata.json", validMetadata().dump(2)},
                         {"project.json", validProject().dump(2)},
                         {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                         {"code/rv32.isa", "arch rv32 = {};"}});
  EXPECT_THROW(readProjectFileIgnoringResult(oldSislPath), std::runtime_error);
}

TEST(ProjectFileTest, RejectsInvalidEntriesInsideCodeNamespace)
{
  for (const auto& entry :
       {std::string("code/nested/adder.v"), std::string("code/../adder.v")}) {
    const auto  path = tempProjectPath("invalid_code_path");
    FileCleanup cleanup{path};
    writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                    {"metadata.json", validMetadata().dump(2)},
                    {"project.json", validProject().dump(2)},
                    {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                    {entry, "module adder; endmodule"}});
    EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
  }
}

TEST(ProjectFileTest, RejectsLegacySubcircuitPathBeforeCreatingArchive)
{
  const auto                    path = tempProjectPath("nested_subcircuit");
  FileCleanup                   cleanup{path};
  SILICON::project::ProjectFile projectFile{
      .metadata  = SILICON::project::metadataForNewFile(),
      .project   = {.name = "Invalid", .description = ""},
      .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"}}};

  EXPECT_THROW(projectFile.documents.emplace_back("subcircuits/adder.json", "{}"),
               std::invalid_argument);
}

TEST(ProjectFileTest, RejectsLegacySubcircuitArchiveEntries)
{
  const auto  path = tempProjectPath("nested_subcircuit_entry");
  FileCleanup cleanup{path};

  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"metadata.json", validMetadata().dump(2)},
                  {"project.json", validProject().dump(2)},
                  {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                  {"subcircuits/adder.json", "{}"}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, RejectsDuplicateDocumentPathsBeforeCreatingArchive)
{
  const auto                    path = tempProjectPath("duplicate_document_paths");
  FileCleanup                   cleanup{path};
  SILICON::project::ProjectFile projectFile{
      .metadata  = SILICON::project::metadataForNewFile(),
      .project   = {.name = "Invalid", .description = ""},
      .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                    {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"}}};

  EXPECT_THROW(SILICON::project::writeProjectFile(path, projectFile), std::runtime_error);
  EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(ProjectFileTest, RejectsDuplicateCircuitNamesBeforeCreatingArchive)
{
  const auto                    path = tempProjectPath("duplicate_subcircuit_slugs");
  FileCleanup                   cleanup{path};
  SILICON::project::ProjectFile projectFile{
      .metadata  = SILICON::project::metadataForNewFile(),
      .project   = {.name = "Invalid", .description = ""},
      .documents = {{std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"},
                    {"circuits/adder.json", "{}"},
                    {"circuits/adder.json", "{}"}}};

  EXPECT_THROW(SILICON::project::writeProjectFile(path, projectFile), std::runtime_error);
  EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(ProjectFileTest, RejectsWrongMimetype)
{
  const auto  path = tempProjectPath("wrong_mimetype");
  FileCleanup cleanup{path};

  writeZip(path, {{"mimetype", "application/octet-stream"},
                  {"metadata.json", validMetadata().dump(2)},
                  {"project.json", validProject().dump(2)},
                  {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, RejectsRawJsonFile)
{
  const auto  path = tempProjectPath("raw_json");
  FileCleanup cleanup{path};

  std::ofstream file(path);
  file << R"({"circuit":{},"visual":{}})";
  file.close();

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, RejectsMissingProjectJson)
{
  const auto  path = tempProjectPath("missing_project");
  FileCleanup cleanup{path};

  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"metadata.json", validMetadata().dump(2)},
                  {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, RejectsMissingMetadataJson)
{
  const auto  path = tempProjectPath("missing_metadata");
  FileCleanup cleanup{path};

  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"project.json", validProject().dump(2)},
                  {std::string(SILICON::project::DEFAULT_CIRCUIT_PATH), "{}"}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, RejectsProjectWithoutCircuits)
{
  const auto  path = tempProjectPath("missing_circuit");
  FileCleanup cleanup{path};

  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"metadata.json", validMetadata().dump(2)},
                  {"project.json", validProject().dump(2)}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, RejectsObsoleteMainCircuitField)
{
  const auto  path = tempProjectPath("obsolete_main_circuit");
  FileCleanup cleanup{path};

  auto project           = validProject();
  project["mainCircuit"] = "circuits/main.json";

  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"metadata.json", validMetadata().dump(2)},
                  {"project.json", project.dump(2)},
                  {"circuits/main.json", "{}"}});

  EXPECT_THROW(readProjectFileIgnoringResult(path), std::runtime_error);
}

TEST(ProjectFileTest, AcceptsOrdinaryCircuitNamedMain)
{
  const auto  path = tempProjectPath("ordinary_main");
  FileCleanup cleanup{path};

  writeZip(path, {{"mimetype", std::string(SILICON::project::MIME_TYPE)},
                  {"metadata.json", validMetadata().dump(2)},
                  {"project.json", validProject().dump(2)},
                  {"circuits/main.json", "{}"}});

  const auto loaded = readProjectFile(path);
  ASSERT_EQ(loaded.documents.size(), 1);
  EXPECT_EQ(loaded.documents.front().getPath(), "circuits/main.json");
}
