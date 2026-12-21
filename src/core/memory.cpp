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

#include "memory.hpp"

#include <bit>
#include <limits>
#include <stdexcept>
#include <utility>

#include <core/simulator.hpp>
#include <core/wireUtils.hpp>

namespace SILICON::core {
namespace {

  PropertyConstraints geometryConstraints(int minimum, std::optional<int> maximum = {})
  {
    static const auto description =
        std::format("Depth must fit the address space and be at most {} words; "
                    "capacity at most {} bits; total port bits at most {}.",
                    Memory::MaxDepth, Memory::MaxCapacityBits, Memory::MaxPortBits);
    return {.minimum = minimum, .maximum = maximum, .description = description};
  }

  std::size_t bitCount(const std::size_t width, const std::size_t depth)
  {
    if (width == 0 || width > std::numeric_limits<unsigned short>::max() || depth == 0
        || depth > std::numeric_limits<std::size_t>::max() / width)
      throw std::invalid_argument("Memory image geometry is invalid");
    if (depth > Memory::MaxDepth || width * depth > Memory::MaxCapacityBits)
      throw std::invalid_argument(
          "Memory geometry exceeds the supported allocation limit");
    return width * depth;
  }

  void validatePackedBytes(const std::span<const std::uint8_t> bytes,
                           const std::size_t                   capacity)
  {
    if (bytes.size() > capacity / 8 + (capacity % 8 != 0))
      throw std::invalid_argument("Binary document exceeds memory capacity");
    if (capacity % 8 != 0 && bytes.size() == capacity / 8 + 1
        && (bytes.back() >> (capacity % 8)) != 0)
      throw std::invalid_argument(
          "Unused high bits of the final padding byte must be zero");
  }

  [[nodiscard]] std::size_t packedWordCount(const std::size_t bits,
                                            const std::size_t width)
  {
    return bits / width + static_cast<std::size_t>(bits % width != 0);
  }

  [[nodiscard]] unsigned short addressWidthFor(const std::size_t words)
  {
    if (words <= 1)
      return 1;
    return static_cast<unsigned short>(std::bit_width(words - 1));
  }

  // A known high bit beyond size_t cannot name an in-range word.
  [[nodiscard]] bool addressMatches(const BusValue& address, const std::size_t index)
  {
    for (std::size_t bit = 0; bit < address.size(); ++bit) {
      const auto expected =
          bit < std::numeric_limits<std::size_t>::digits && ((index >> bit) & 1) != 0
              ? State::HIGH
              : State::LOW;
      if (SILICON::wireUtils::isKnownBinary(address[bit]) && address[bit] != expected)
        return false;
    }
    return true;
  }

  [[nodiscard]] State addressState(const BusValue& address, std::size_t& index)
  {
    State result   = State::HIGH;
    bool  overflow = false;
    index          = 0;
    for (std::size_t bit = 0; bit < address.size(); ++bit) {
      const auto state = address[bit];
      if (state == State::UNKNOWN || state == State::HIGH_IMPEDANCE)
        result = State::UNKNOWN;
      if (state == State::HIGH) {
        if (bit >= std::numeric_limits<std::size_t>::digits)
          overflow = true;
        else
          index |= std::size_t{1} << bit;
      }
    }
    if (overflow) {
      index = std::numeric_limits<std::size_t>::max();
      return State::HIGH;
    }
    return result;
  }

  [[nodiscard]] State mergeWrite(const State old, const State data, const State enable)
  {
    if (enable == State::LOW)
      return old;
    if (enable == State::HIGH)
      return data;
    return old == data ? old : State::UNKNOWN;
  }

}  // namespace

MemoryImage::MemoryImage(Bits bits, const std::size_t wordWidth, const std::size_t depth)
  : MemoryImage(std::move(bits), wordWidth, depth, bitCount(wordWidth, depth))
{
}

MemoryImage::MemoryImage(Bits bits, const std::size_t wordWidth, const std::size_t depth,
                         const std::size_t knownPrefixBits)
  : data(std::move(bits)), width(wordWidth), words(depth), knownBits(knownPrefixBits)
{
  if (data.size() != bitCount(width, words) || knownBits > data.size())
    throw std::invalid_argument("Memory image bits do not match its geometry");
}

MemoryImage MemoryImage::fromBytes(const std::span<const std::uint8_t> bytes,
                                   const std::size_t width, const std::size_t depth,
                                   const bool unknownPadding)
{
  const auto count = bitCount(width, depth);
  validatePackedBytes(bytes, count);
  Bits       bits(bytes.begin(), bytes.end());
  const auto known = unknownPadding ? std::min(count, bits.size()) : count;
  bits.resize(count);
  return MemoryImage(std::move(bits), width, depth, known);
}

std::vector<std::uint8_t> MemoryImage::bytes() const
{
  // Unknown tails are not encoded as binary zeroes in project documents.
  std::vector<std::uint8_t> result(data.num_blocks());
  boost::to_block_range(data, result.begin());
  result.resize(knownBits / 8 + (knownBits % 8 != 0));
  if (knownBits % 8 != 0)
    result.back() &= static_cast<std::uint8_t>((1u << (knownBits % 8)) - 1);
  return result;
}

BusValue MemoryImage::word(const std::size_t address) const
{
  BusValue result;
  word(address, result);
  return result;
}

void MemoryImage::word(const std::size_t address, BusValue& result) const
{
  result.assign(width, State::UNKNOWN);
  if (address < words)
    for (std::size_t bit = 0; bit < width; ++bit) {
      const auto index = address * width + bit;
      if (index < knownBits)
        result[bit] = data[index] ? State::HIGH : State::LOW;
    }
}

std::vector<DocumentationConfiguration> Memory::documentationConfigurations() const
{
  return {{"ram",
           "RAM",
           "Writable memory adds a write address, data, per-bit enable mask, and clock.",
           {{"type", std::string("RAM")}}},
          {"rom-two-read-ports",
           "ROM with two read ports",
           "Each read port has an independent address input and data output.",
           {{"readPorts", 2}}},
          {"ram-two-read-ports",
           "RAM with two read ports",
           "Two asynchronous read ports share storage with one synchronous write port.",
           {{"type", std::string("RAM")}, {"readPorts", 2}}}};
}

Memory::Memory()
{
  static const auto typeDefinition = stringPropertyDefinition(
      "type", std::string("ROM"), {"ROM", "RAM"},
      "ROM provides asynchronous reads from a binary document. RAM additionally exposes "
      "a per-bit write mask and rising-edge write clock.");
  defineProperty<typeDefinition>();
  static const auto addressWidthDefinition =
      propertyDefinition("addressWidth", 1,
                         "Address bits per port; normally selects 2^addressWidth words "
                         "unless depthOverride limits the addressable range.",
                         geometryConstraints(1, MaxBusWidth));
  defineProperty<addressWidthDefinition>();
  static const auto dataWidthDefinition =
      propertyDefinition("dataWidth", 8,
                         "Bits stored in each word; also the width of read data, write "
                         "data and the per-bit write mask.",
                         geometryConstraints(1, MaxBusWidth));
  defineProperty<dataWidthDefinition>();
  static const auto readPortsDefinition =
      propertyDefinition("readPorts", 1, "Number of independent asynchronous read ports.",
                         geometryConstraints(1, MaxBusWidth));
  defineProperty<readPortsDefinition>();
  static const PropertyDefinition initializationDefinition{
      .key   = "initialization",
      .label = "initialization",
      .description =
          "RAM powers up UNKNOWN, all LOW, or from a binary document. ROM always uses "
          "binary-document initialization.",
      .type           = PropertyType::String,
      .defaultValue   = std::string(BinaryDocument),
      .acceptedValues = {std::string(Uninitialized), std::string(Zero),
                         std::string(BinaryDocument)},
      .availability   = "Writable RAM; ROM always uses a binary document."};
  defineProperty<initializationDefinition>();
  static const PropertyDefinition binaryContentsDefinition{
      .key   = "binaryContents",
      .label = "binaryContents",
      .description =
          "Binary document providing packed least-significant-bit-first initial words; "
          "selecting a larger document can grow memory geometry.",
      .type         = PropertyType::String,
      .defaultValue = std::string{},
      .availability = "Binary document initialization."};
  defineProperty<binaryContentsDefinition>();
  static const PropertyDefinition paddingDefinition{
      .key   = "padding",
      .label = "padding",
      .description =
          "Fill bits beyond the binary document with LOW or UNKNOWN, including partial "
          "final words.",
      .type           = PropertyType::String,
      .defaultValue   = std::string(Zero),
      .acceptedValues = {std::string(Zero), std::string(Unknown)},
      .availability   = "Binary document initialization."};
  defineProperty<paddingDefinition>();
  static const std::array derived{
      PropertyDefinition{
          .key   = "effectiveDepth",
          .label = "Effective depth",
          .description =
              "Number of addressable words, using depthOverride when nonzero or "
              "2^addressWidth otherwise.",
          .access = PropertyAccess::Derived},
      PropertyDefinition{.key   = "capacity",
                         .label = "Capacity",
                         .description =
                             "Effective depth multiplied by the word width, in bits.",
                         .access = PropertyAccess::Derived},
      PropertyDefinition{
          .key   = "initializationStatus",
          .label = "Initialization status",
          .description =
              "Reason a selected initialization document cannot be used; absent when "
              "initialization is resolved.",
          .type         = PropertyType::String,
          .access       = PropertyAccess::Derived,
          .availability = "An initialization error exists."}};
  defineProperty<derived[0]>();
  defineProperty<derived[1]>();
  defineProperty<derived[2]>();
  static const PropertyDefinition depthOverrideDefinition{
      .key   = "depthOverride",
      .label = "Depth override",
      .description =
          "0 uses 2^addressWidth words; a positive depth must fit the address space.",
      .defaultValue = 0,
      .constraints  = geometryConstraints(0)};
  defineProperty<depthOverrideDefinition>();
  for (const auto key :
       {"type", "readPorts", "addressWidth", "dataWidth", "depthOverride",
        "binaryContents", "initialization", "padding"}) {
    propertyCallbacks[key] = [this, key](const PropertyValue& value) {
      auto next        = properties;
      next.at(key)     = value;
      auto nextContent = content;
      if (std::string_view(key) == "type" && value != properties.at(key)
          && std::get<std::string>(value) == "RAM"
          && std::get<std::string>(next.at("binaryContents")).empty() && !content)
        next.at("initialization") = std::string(Uninitialized);
      if (std::string_view(key) == "binaryContents" && value != properties.at(key)) {
        nextContent.reset();
        next.at("initialization") = std::string(
            std::get<std::string>(value).empty() ? Uninitialized : BinaryDocument);
      }
      const auto geometryEdit = std::string_view(key) == "addressWidth"
                                || std::string_view(key) == "dataWidth"
                                || std::string_view(key) == "depthOverride";
      commit(std::move(next), std::move(nextContent), geometryEdit);
      return properties.at(key);
    };
  }
  reshapeBuses();
}

void Memory::setProperties(const PropertyMap& values)
{
  auto next = properties;
  for (const auto& [key, value] : values) {
    const auto it = properties.find(key);
    if (it == properties.end())
      throw std::invalid_argument("Unknown memory property: " + key);
    next.at(key) = validatedProperty(key, value);
  }
  const auto contents =
      next.at("binaryContents") == properties.at("binaryContents") ? content : nullptr;
  if (!values.contains("initialization") && next.at("type") != properties.at("type")
      && std::get<std::string>(next.at("type")) == "RAM"
      && std::get<std::string>(next.at("binaryContents")).empty() && !contents)
    next.at("initialization") = std::string(Uninitialized);
  // Restore configuration without selecting/resizing a document. External image
  // changes may leave initialization unresolved; execution/export diagnose that.
  commit(std::move(next), contents, false);
}

bool Memory::isPropertyActive(std::string_view key) const
{
  if (!Component::isPropertyActive(key))
    return false;
  if (key == "initialization")
    return isWritable();
  if (key == "binaryContents" || key == "padding")
    return getPropertyValue<std::string>("initialization").value() == BinaryDocument;
  return key != "initializationStatus" || !initializationError().empty();
}

std::optional<PropertyValue> Memory::getProperty(std::string_view key) const
{
  if (key == "effectiveDepth")
    return static_cast<int>(memoryDepth());
  if (key == "capacity")
    return static_cast<int>(capacityBits());
  if (key == "initializationStatus") {
    const auto error = initializationError();
    return error.empty() ? std::nullopt : std::optional<PropertyValue>(error);
  }
  return Component::getProperty(key);
}

int Memory::configuredDataWidth() const
{
  return getPropertyValue<int>("dataWidth").value();
}

unsigned short Memory::addressWidth() const
{
  return static_cast<unsigned short>(getPropertyValue<int>("addressWidth").value());
}

std::size_t Memory::memoryDepth() const noexcept
{
  const auto depth = getPropertyValue<int>("depthOverride").value();
  return depth != 0 ? static_cast<std::size_t>(depth) : std::size_t{1} << addressWidth();
}

std::size_t Memory::capacityBits() const noexcept
{
  return memoryDepth() * static_cast<std::size_t>(configuredDataWidth());
}

void Memory::commit(PropertyMap                                      next,
                    std::shared_ptr<const std::vector<std::uint8_t>> contents,
                    const bool                                       rejectInvalid)
{
  for (auto& [key, value] : next)
    value = validatedProperty(key, value);
  const auto width = std::get<int>(next.at("dataWidth"));
  const auto abits = std::get<int>(next.at("addressWidth"));
  const auto depth = std::get<int>(next.at("depthOverride"));
  if (depth == 0 && abits >= static_cast<int>(std::numeric_limits<std::size_t>::digits))
    throw std::invalid_argument(
        "Derived memory depth overflows; use an explicit depth override");
  const auto count =
      depth != 0 ? static_cast<std::size_t>(depth) : std::size_t{1} << abits;
  const auto capacity = bitCount(width, count);
  if (abits < static_cast<int>(std::numeric_limits<std::size_t>::digits)
      && count > (std::size_t{1} << abits))
    throw std::invalid_argument("Memory depth override exceeds the address space");
  const auto ports   = static_cast<std::size_t>(std::get<int>(next.at("readPorts")));
  const auto perPort = static_cast<std::size_t>(abits) + width;
  if (ports == 0 || ports > MaxPortBits / perPort
      || ports * perPort + abits + 2 * width + 2 > MaxPortBits)
    throw std::invalid_argument("Memory ports exceed the supported allocation limit");

  if (std::get<std::string>(next.at("type")) == "ROM")
    next.at("initialization") = std::string(BinaryDocument);
  const auto& policy  = std::get<std::string>(next.at("initialization"));
  const auto& padding = std::get<std::string>(next.at("padding"));
  std::shared_ptr<const MemoryImage> nextImage;
  if (policy == Zero) {
    nextImage =
        std::make_shared<const MemoryImage>(MemoryImage::Bits(capacity), width, count);
  } else if (policy == BinaryDocument && contents) {
    try {
      nextImage = std::make_shared<const MemoryImage>(
          MemoryImage::fromBytes(*contents, width, count, padding == Unknown));
    } catch (const std::invalid_argument&) {
      if (rejectInvalid)
        throw;
    }
  }
  // Keep property entries stable: Component::setProperty retains an iterator while
  // invoking callbacks. All validation/allocation happens before publishing changes.
  for (auto& [key, value] : next)
    properties.at(key) = std::move(value);
  content = std::move(contents);
  image   = std::move(nextImage);
  reshapeBuses();
}

void Memory::setGeometry(const int width, const int abits, const int depthOverride)
{
  auto next                = properties;
  next.at("dataWidth")     = width;
  next.at("addressWidth")  = abits;
  next.at("depthOverride") = depthOverride;
  commit(std::move(next), content, true);
}

void Memory::setBinaryDocument(std::string                                      slug,
                               std::shared_ptr<const std::vector<std::uint8_t>> contents)
{
  auto next                 = properties;
  next.at("initialization") = std::string(slug.empty() ? Uninitialized : BinaryDocument);
  next.at("binaryContents") = std::move(slug);
  if (std::get<std::string>(next.at("initialization")) == BinaryDocument && contents) {
    if (contents->size() > MaxCapacityBits / 8)
      throw std::invalid_argument(
          "Binary document exceeds the supported allocation limit");
    try {
      validatePackedBytes(*contents, capacityBits());
    } catch (const std::invalid_argument&) {
      const auto words = packedWordCount(contents->size() * 8, configuredDataWidth());
      next.at("addressWidth") =
          static_cast<int>(std::max(addressWidth(), addressWidthFor(words)));
      // A user selection may extend an explicit override; hydration/import never do.
      if (std::get<int>(next.at("depthOverride")) != 0)
        next.at("depthOverride") = static_cast<int>(words);
    }
  }
  commit(std::move(next), std::move(contents), true);
}

void Memory::refreshBinaryContents(
    std::shared_ptr<const std::vector<std::uint8_t>> contents)
{
  commit(properties, std::move(contents), false);
}

std::string Memory::initializationError() const
{
  if (getPropertyValue<std::string>("initialization").value() != BinaryDocument)
    return {};
  if (!content)
    return "Binary initialization document is missing";
  if (!image)
    return "Memory geometry mismatch: binary initialization exceeds capacity or has "
           "nonzero padding bits. Increase address width or select a smaller image.";
  return {};
}

void Memory::validateInitialization() const
{
  if (const auto error = initializationError(); !error.empty())
    throw std::runtime_error(error);
}

void Memory::setMemoryImage(std::shared_ptr<const MemoryImage> nextImage)
{
  if (!nextImage || nextImage->wordWidth() > std::numeric_limits<unsigned short>::max()
      || nextImage->depth() > MaxDepth || nextImage->bits().size() > MaxCapacityBits)
    throw std::invalid_argument("Invalid memory image");
  if (nextImage->knownBitCount() != nextImage->bits().size()
      && nextImage->knownBitCount() % 8 != 0)
    throw std::invalid_argument(
        "Binary initialization requires a byte-aligned known prefix");
  auto next                = properties;
  next.at("dataWidth")     = static_cast<int>(nextImage->wordWidth());
  next.at("depthOverride") = static_cast<int>(nextImage->depth());
  next.at("addressWidth") =
      static_cast<int>(std::max(addressWidth(), addressWidthFor(nextImage->depth())));
  next.at("initialization") = std::string(BinaryDocument);
  next.at("padding")        = std::string(
      nextImage->knownBitCount() == nextImage->bits().size() ? Zero : Unknown);
  auto bytes = std::make_shared<const std::vector<std::uint8_t>>(nextImage->bytes());
  commit(std::move(next), std::move(bytes), true);
  image = std::move(nextImage);
}

bool Memory::isWritable() const
{
  return getPropertyValue<std::string>("type").value() == "RAM";
}

std::size_t Memory::readPortCount() const
{
  return static_cast<std::size_t>(getPropertyValue<int>("readPorts").value());
}

void Memory::reshapeBuses()
{
  const auto       readPorts    = readPortCount();
  const auto       addressBits  = addressWidth();
  const auto       width        = static_cast<unsigned short>(configuredDataWidth());
  const auto       oldReadPorts = outputs.size();
  std::vector<Bus> newInputs(readPorts
                             + (isWritable() ? busIndex(WriteInputs::Clock) + 1 : 0));
  for (std::size_t port = 0; port < readPorts; ++port) {
    auto& address = newInputs[port];
    if (port < oldReadPorts)
      address = inputs[port];
    address.setSize(addressBits);
  }
  if (isWritable()) {
    for (const auto input : {WriteInputs::Address, WriteInputs::Data, WriteInputs::Enable,
                             WriteInputs::Clock}) {
      if (shapedWritable)
        newInputs[writeInputIndex(input)] = inputs[oldReadPorts + busIndex(input)];
    }
    newInputs[writeInputIndex(WriteInputs::Address)].setSize(addressBits);
    newInputs[writeInputIndex(WriteInputs::Data)].setSize(width);
    newInputs[writeInputIndex(WriteInputs::Enable)].setSize(width);
    newInputs[writeInputIndex(WriteInputs::Clock)].setSize(1);
  }
  shapedWritable  = isWritable();
  auto newOutputs = outputs;
  newOutputs.resize(readPorts);
  for (auto& output : newOutputs)
    output.setSize(width);
  // Release runtime storage too when switching a RAM back to ROM.
  words         = MemoryStorage();
  previousWords = std::vector<std::pair<std::size_t, BusValue>>();
  lastWrite     = std::vector<std::size_t>();
  previousWrite = std::vector<std::size_t>();
  ++revision;
  setInputs(newInputs);
  setOutputs(newOutputs);
}

void Memory::initializeWords()
{
  if (!words.empty())
    return;
  const bool    zero = getPropertyValue<std::string>("initialization").value() == Zero;
  MemoryStorage initialized(static_cast<std::size_t>(configuredDataWidth()),
                            memoryDepth(), zero ? State::LOW : State::UNKNOWN);
  if (image && !zero) {
    BusValue value;
    for (std::size_t address = 0; address < initialized.size(); ++address) {
      image->word(address, value);
      initialized.write(address, value);
    }
  }
  words = std::move(initialized);
}

BusValue Memory::readWord(const std::size_t address) const
{
  if (isWritable())
    return words.read(address);
  if (image)
    return image->word(address);
  return BusValue(static_cast<std::size_t>(configuredDataWidth()), State::UNKNOWN);
}

BusValue Memory::contentsSnapshot() const
{
  if (!words.empty())
    return words.bits();
  BusValue result(capacityBits(), State::UNKNOWN);
  if (image)
    for (std::size_t bit = 0; bit < image->knownBitCount(); ++bit)
      result[bit] = image->bits()[bit] ? State::HIGH : State::LOW;
  return result;
}

const std::vector<std::size_t>& Memory::lastWrittenAddresses() const noexcept
{
  return lastWrite;
}

BusValue Memory::read(const BusValue& address) const
{
  std::size_t index  = 0;
  const auto  status = addressState(address, index);
  const auto  width  = static_cast<std::size_t>(configuredDataWidth());
  if (index >= memoryDepth())
    return BusValue(width, State::UNKNOWN);
  if (status == State::HIGH)
    return readWord(index);

  // An out-of-range possibility contributes an unknown word. Check the largest
  // possible address without shifting high bits of imported address buses.
  auto        last        = index;
  std::size_t unknownMask = 0;
  for (std::size_t bit = 0; bit < address.size(); ++bit) {
    if (address[bit] != State::UNKNOWN && address[bit] != State::HIGH_IMPEDANCE)
      continue;
    if (bit >= std::numeric_limits<std::size_t>::digits)
      return BusValue(width, State::UNKNOWN);
    last |= std::size_t{1} << bit;
    unknownMask |= std::size_t{1} << bit;
  }
  if (last >= memoryDepth())
    return BusValue(width, State::UNKNOWN);

  auto result = readWord(index);
  // Enumerate subsets of UNKNOWN bits, keeping the known bits fixed. The empty
  // subset is the word already read above; sparse addresses need no linear scan.
  for (auto subset = unknownMask; subset != 0; subset = (subset - 1) & unknownMask) {
    const auto candidate = index | subset;
    if (!addressMatches(address, candidate))
      continue;
    const auto value = readWord(candidate);
    for (std::size_t bit = 0; bit < width; ++bit)
      result[bit] = mergeWrite(result[bit], value[bit], State::UNKNOWN);
  }
  return result;
}

void Memory::write(const BusValue& address, const BusValue& data, const BusValue& mask,
                   const State clockEnable)
{
  previousWords.clear();
  previousWrite = lastWrite;
  if (clockEnable == State::LOW
      || std::ranges::all_of(mask, [](State bit) { return bit == State::LOW; }))
    return;
  std::size_t index  = 0;
  const auto  status = addressState(address, index);
  if (status == State::HIGH && index >= words.size())
    return;
  const auto first   = status == State::HIGH ? index : 0;
  const auto end     = status == State::HIGH ? index + 1 : words.size();
  bool       written = false;
  for (auto word = first; word < end; ++word) {
    if (status != State::HIGH && !addressMatches(address, word))
      continue;
    if (!written)
      lastWrite.clear();
    written = true;
    lastWrite.push_back(word);
    auto value = words.read(word);
    bool saved = false;
    for (std::size_t bit = 0; bit < value.size(); ++bit) {
      if (mask[bit] == State::LOW)
        continue;
      auto enable = mask[bit] && clockEnable;
      if (status == State::UNKNOWN)
        enable = enable && State::UNKNOWN;
      const auto sampledData = SILICON::wireUtils::normalizeBinaryOrUnknown(data[bit]);
      const auto next        = mergeWrite(value[bit], sampledData, enable);
      if (value[bit] != next && !saved) {
        previousWords.emplace_back(word, value);
        saved = true;
      }
      value[bit] = next;
    }
    if (saved)
      words.write(word, value);
  }
  if (written)
    ++revision;
}

void Memory::simulate(SILICON::simulation::Simulator&     sim,
                      const SILICON::simulation::Context& context)
{
  using Simulator = SILICON::simulation::Simulator;
  validateInitialization();
  if (isWritable()) {
    initializeWords();
    const auto clock  = inputWire(writeInputIndex(WriteInputs::Clock));
    const auto edge   = Simulator::edgeType(context, clock);
    State      enable = State::LOW;
    if (edge == Simulator::EdgeType::RISE)
      enable = State::HIGH;
    else if (edge == Simulator::EdgeType::UNKNOWN) {
      const auto previous = context.previousState(clock);
      const auto current  = inputState(writeInputIndex(WriteInputs::Clock));
      if (previous && SILICON::wireUtils::mayBe(*previous, State::LOW)
          && SILICON::wireUtils::mayBe(current, State::HIGH))
        enable = State::UNKNOWN;
    }
    if (enable != State::LOW) {
      const auto address =
          inputBuses()[writeInputIndex(WriteInputs::Address)].getCurrentValue();
      const auto data =
          inputBuses()[writeInputIndex(WriteInputs::Data)].getCurrentValue();
      const auto mask =
          inputBuses()[writeInputIndex(WriteInputs::Enable)].getCurrentValue();
      if (sim.beginSequentialCapture(weak_from_this(), [this]() noexcept {
            for (auto& [address, value] : previousWords)
              words.write(address, value);
            previousWords.clear();
            lastWrite.swap(previousWrite);
            ++revision;
          }))
        write(address, data, mask, enable);
    }
  }

  // Storage changes immediately, as in Register. Staged output wires keep every
  // same-edge consumer on the old read data until the whole pass has sampled.
  // Recompute on every visit so asynchronous address changes still take effect.
  for (std::size_t port = 0; port < readPortCount(); ++port) {
    const auto value = read(inputBuses()[port].getCurrentValue());
    sim.updateBus(outputBuses()[port], value, 0, weak_from_this());
  }
}

std::vector<PortDescription> Memory::portDescriptions() const
{
  std::vector<PortDescription> result;
  for (unsigned int i = 0; i < readPortCount(); ++i)
    result.push_back({"ADDR", PortDirection::Input, i, addressWidth(),
                      "Asynchronous read address for lane " + std::to_string(i) + "."});
  if (isWritable()) {
    const auto width = static_cast<unsigned int>(configuredDataWidth());
    result.push_back({"ADDR", PortDirection::Input,
                      static_cast<unsigned int>(writeInputIndex(WriteInputs::Address)),
                      addressWidth(), "Synchronous write address."});
    result.push_back({"DATA", PortDirection::Input,
                      static_cast<unsigned int>(writeInputIndex(WriteInputs::Data)),
                      width, "Data to write on the rising clock edge."});
    result.push_back({"WE", PortDirection::Input,
                      static_cast<unsigned int>(writeInputIndex(WriteInputs::Enable)),
                      width, "Active-high write enable mask, one bit per data bit."});
    result.push_back({"clk", PortDirection::Input,
                      static_cast<unsigned int>(writeInputIndex(WriteInputs::Clock)), 1,
                      "Rising-edge write clock."});
  }
  for (unsigned int i = 0; i < readPortCount(); ++i)
    result.push_back({"DATA", PortDirection::Output, i,
                      static_cast<unsigned int>(configuredDataWidth()),
                      "Asynchronously read word; unknown address bits merge possible "
                      "words bit by bit. Read lane "
                          + std::to_string(i) + "."});
  return result;
}

}  // namespace SILICON::core
