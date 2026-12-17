#include "projectText.hpp"
#include "projectArchive.hpp"
#include "projectFile.hpp"

#include <algorithm>
#include <array>
#include <memory>
#include <stdexcept>

extern "C" {
#include <b64/cdecode.h>
#include <b64/cencode.h>
}
#include <zlib.h>

namespace SILICON::project {
namespace {

  constexpr std::string_view BASE64URL =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
  constexpr char TEXT_VERSION = 1;

  std::string encodeBase64Url(std::string_view bytes)
  {
    base64_encodestate state;
    base64_init_encodestate(&state);
    state.chars_per_line = 0;
    std::string encoded(base64_encode_length(bytes.size(), &state), '\0');
    const auto  length =
        base64_encode_block(bytes.data(), bytes.size(), encoded.data(), &state);
    encoded.resize(length + base64_encode_blockend(encoded.data() + length, &state));
    encoded.resize(encoded.find_last_not_of('=') + 1);
    std::ranges::replace(encoded, '+', '-');
    std::ranges::replace(encoded, '/', '_');
    return encoded;
  }

  std::string decodeBase64Url(std::string_view encoded)
  {
    const auto remainder = encoded.size() % 4;
    if (encoded.empty() || remainder == 1
        || encoded.find_first_not_of(BASE64URL) != std::string_view::npos)
      throw std::runtime_error("Invalid Base64URL in the project text");

    std::string standard(encoded);
    std::ranges::replace(standard, '-', '+');
    std::ranges::replace(standard, '_', '/');
    const auto lastSextet = base64_decode_value(standard.back());
    if ((remainder == 2 && (lastSextet & 15) != 0)
        || (remainder == 3 && (lastSextet & 3) != 0))
      throw std::runtime_error("Invalid Base64URL in the project text");

    base64_decodestate state;
    base64_init_decodestate(&state);
    std::string bytes(base64_decode_maxlength(standard.size()), '\0');
    bytes.resize(
        base64_decode_block(standard.data(), standard.size(), bytes.data(), &state));
    return bytes;
  }

  std::string inflateArchive(std::string_view compressed)
  {
    if (compressed.empty())
      throw std::runtime_error("The project text contains no compressed data");

    z_stream stream{};
    if (inflateInit(&stream) != Z_OK)
      throw std::runtime_error("Cannot initialize project text decompression");
    const std::unique_ptr<z_stream, decltype(&inflateEnd)> cleanup(&stream, inflateEnd);
    stream.next_in  = reinterpret_cast<Bytef*>(const_cast<char*>(compressed.data()));
    stream.avail_in = static_cast<uInt>(compressed.size());

    std::string                 archive;
    std::array<char, 16 * 1024> chunk{};
    int                         status;
    do {
      stream.next_out  = reinterpret_cast<Bytef*>(chunk.data());
      stream.avail_out = static_cast<uInt>(chunk.size());
      status           = inflate(&stream, Z_NO_FLUSH);
      if (status != Z_OK && status != Z_STREAM_END)
        throw std::runtime_error("Cannot decompress the project text");

      const auto written = chunk.size() - stream.avail_out;
      if (written > MAX_PROJECT_TEXT_ARCHIVE_BYTES - archive.size())
        throw std::runtime_error("The project text exceeds the decompression limit");
      archive.append(chunk.data(), written);
    } while (status != Z_STREAM_END);

    if (stream.avail_in != 0)
      throw std::runtime_error("The project text contains trailing compressed data");
    return archive;
  }

}  // namespace

std::string encodeProjectText(const ProjectFile& projectFile)
{
  if (projectFile.metadata.formatVersion != FORMAT_VERSION)
    throw std::runtime_error(
        "Cannot export a project with an unsupported format version");
  const auto archive = detail::writeStoredProjectArchive(projectFile);

  uLongf      compressedSize = compressBound(static_cast<uLong>(archive.size()));
  std::string payload(compressedSize + 1, '\0');
  payload.front() = TEXT_VERSION;
  if (compress2(reinterpret_cast<Bytef*>(payload.data() + 1), &compressedSize,
                reinterpret_cast<const Bytef*>(archive.data()),
                static_cast<uLong>(archive.size()), Z_BEST_COMPRESSION)
      != Z_OK)
    throw std::runtime_error("Cannot compress the project text");
  if (compressedSize > MAX_PROJECT_TEXT_COMPRESSED_BYTES)
    throw std::runtime_error("The project exceeds the text export size limit");
  payload.resize(compressedSize + 1);
  return encodeBase64Url(payload);
}

ProjectFile decodeProjectText(std::string_view text)
{
  if (text.size() > MAX_PROJECT_TEXT_LENGTH)
    throw std::runtime_error("The project text exceeds the compressed size limit");

  const auto payload = decodeBase64Url(text);
  if (payload.front() != TEXT_VERSION)
    throw std::runtime_error("Unsupported project text version");

  return detail::readStoredProjectArchive(
      inflateArchive(std::string_view(payload).substr(1)));
}

}  // namespace SILICON::project
