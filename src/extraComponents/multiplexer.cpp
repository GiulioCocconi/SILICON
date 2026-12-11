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

#include "multiplexer.hpp"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <core/simulator.hpp>

namespace SILICON::extra {
using namespace SILICON::core;

namespace {

  constexpr int MaxSelectionSize = 15;

  const auto selectionSizeDefinition =
      propertyDefinition("selectionSize", 1, "Number of selector bits.",
                         {.minimum = 1, .maximum = MaxSelectionSize});
  const auto busSizeDefinition =
      propertyDefinition("busSize", 1, "Width of each data lane in bits.",
                         {.minimum = 1, .maximum = MaxBusWidth});

  // Converts an N-bit selection bus into the width of a packed one-bit mux/demux bus.
  unsigned short dataWidthForSelectionSize(const int selectionSize)
  {
    return static_cast<unsigned short>(1u << selectionSize);
  }

  // Converts an N-bit selection bus into the number of exposed data/output buses.
  std::size_t dataBusCountForSelectionSize(const int selectionSize)
  {
    return std::size_t{1} << selectionSize;
  }

  std::size_t multiplexerDataBusCount(int                                selectionSize,
                                      const std::vector<unsigned short>& table)
  {
    return table.empty() ? dataBusCountForSelectionSize(selectionSize)
                         : static_cast<std::size_t>(*std::ranges::max_element(table)) + 1;
  }

  void validateSelectionBus(const Component& component, const Bus& selection)
  {
    (void)component.propertyDeclaration("selectionSize")
        .normalize(static_cast<int>(selection.size()));
  }

  struct MuxShapeProperties {
    int selectionSize;
    int busSize;
  };

  MuxShapeProperties
  checkedShapeProperties(const Component& component, const std::string_view componentName,
                         const std::optional<int> selectionSizeOverride = std::nullopt,
                         const std::optional<int> busSizeOverride       = std::nullopt)
  {
    // Property callbacks validate one changed value at a time; reshaping needs the
    // candidate value paired with the component's current value for the other axis.
    const int selectionSize = selectionSizeOverride.value_or(
        component.getPropertyValue<int>("selectionSize").value_or(1));
    const int rawBusSize =
        busSizeOverride.value_or(component.getPropertyValue<int>("busSize").value_or(1));
    const int busSize =
        std::get<int>(component.propertyDeclaration("busSize").normalize(rawBusSize));

    (void)component.propertyDeclaration("selectionSize").normalize(selectionSize);
    return {selectionSize, busSize};
  }

  void applyShape(Component& component, std::vector<Bus> inputs, std::vector<Bus> outputs)
  {
    // Keep input/output replacement paired so property reshapes cannot update only
    // one side of the component topology.
    // Note: setInputs/setOutputs take std::vector<Bus>&, so we pass lvalues directly
    component.setInputs(inputs);
    component.setOutputs(outputs);
  }

  template <typename InputStateForBit>
  State selectedIndexFromSelection(InputStateForBit     inputStateForBit,
                                   const unsigned short selectionSize,
                                   std::size_t&         selectedIndex)
  {
    // Selection bits are little-endian: bit 0 contributes the low bit of the index.
    // UNKNOWN/ERROR short-circuit because the selected lane cannot be known.
    selectedIndex = 0;
    for (unsigned short bit = 0; bit < selectionSize; ++bit) {
      const State selectionBit = inputStateForBit(bit);
      if (selectionBit == State::ERROR)
        return State::ERROR;
      if (selectionBit == State::UNKNOWN || selectionBit == State::HIGH_IMPEDANCE)
        return State::UNKNOWN;
      if (selectionBit == State::HIGH)
        selectedIndex |= std::size_t{1} << bit;
    }

    return State::LOW;
  }

  template <typename UpdateOutputBit>
  void updateAllOutputs(const std::size_t outputSize, UpdateOutputBit updateOutputBit,
                        const State state)
  {
    for (unsigned short bit = 0; bit < outputSize; ++bit)
      updateOutputBit(bit, state);
  }

  template <typename UpdateOutputBit>
  void updateAllOutputBuses(const std::vector<Bus>& outputs,
                            UpdateOutputBit updateOutputBit, const State state)
  {
    // Used by multi-bus demux paths where a single state must fan out over every
    // bit of every destination bus.
    for (std::size_t output = 0; output < outputs.size(); ++output)
      updateAllOutputs(
          outputs[output].size(),
          [output, &updateOutputBit](const unsigned short bit, const State bitState) {
            updateOutputBit(output, bit, bitState);
          },
          state);
  }

  bool propagatesAsBusState(const State state)
  {
    // ERROR and UNKNOWN describe the whole selected value, not just one data bit.
    return state == State::ERROR || state == State::UNKNOWN;
  }

  std::size_t multiplexerSelectionInputIndex(const std::vector<Bus>& inputs)
  {
    // Every mux stores one bus per selectable lane and appends the selector.
    return inputs.empty() ? 0 : inputs.size() - 1;
  }

  std::size_t demultiplexerSelectionInputIndex(const int busSize)
  {
    // Demux input count is stable, but this helper mirrors the mux shape helpers
    // and keeps bus-size-dependent selection lookup in one place.
    return busSize == 1 ? std::to_underlying(Demultiplexer::Inputs::Selection) : 1;
  }

  std::vector<Bus> resizedPorts(const std::vector<Bus>& currentPorts,
                                const std::size_t       portCount,
                                const unsigned short    portWidth)
  {
    // Preserve existing wire identities where possible so resizing does not discard
    // established connections for ports that still exist after the shape change.
    std::vector<Bus> newPorts(portCount);
    for (std::size_t port = 0; port < portCount; ++port) {
      if (port < currentPorts.size())
        newPorts[port] = currentPorts[port];
      newPorts[port].setSize(portWidth);
    }
    return newPorts;
  }

  std::vector<Bus> shapedMultiplexerInputs(const std::vector<Bus>& currentInputs,
                                           const int selectionSize, const int busSize,
                                           const std::vector<unsigned short>& table)
  {
    // The canonical shape is one equally-sized bus per lane followed by the
    // selector. Preserve existing lane wires and the final selector where possible.
    Bus selectionBus;
    if (!currentInputs.empty())
      selectionBus = currentInputs.back();
    const std::size_t dataBusCount = multiplexerDataBusCount(selectionSize, table);
    std::vector<Bus>  newInputs(dataBusCount + 1);

    const std::size_t oldDataBusCount =
        currentInputs.empty() ? 0 : currentInputs.size() - 1;
    const std::size_t lanesToCopy = std::min(dataBusCount, oldDataBusCount);

    for (std::size_t i = 0; i < lanesToCopy; ++i) {
      newInputs[i] = currentInputs[i];
    }
    for (std::size_t i = 0; i < dataBusCount; ++i) {
      newInputs[i].setSize(static_cast<unsigned short>(busSize));
    }

    newInputs[dataBusCount] = std::move(selectionBus);
    newInputs[dataBusCount].setSize(static_cast<unsigned short>(selectionSize));

    return newInputs;
  }

  std::vector<Bus> shapedMultiplexerOutputs(const std::vector<Bus>& currentOutputs,
                                            const int               busSize)
  {
    // A mux always has one output bus; busSize only changes its width.
    auto newOutputs = currentOutputs;
    if (newOutputs.empty())
      newOutputs.resize(1);
    newOutputs[std::to_underlying(Multiplexer::Outputs::Out)].setSize(
        static_cast<unsigned short>(busSize));
    return newOutputs;
  }

  std::vector<Bus> shapedDemultiplexerInputs(const std::vector<Bus>& currentInputs,
                                             const int selectionSize, const int busSize)
  {
    // A demux always has data plus selection inputs; busSize changes only the data
    // width while selectionSize changes only the selector width.
    auto newInputs = currentInputs;
    if (newInputs.size() < 2)
      newInputs.resize(2);
    newInputs[std::to_underlying(Demultiplexer::Inputs::Data)].setSize(
        static_cast<unsigned short>(busSize));
    newInputs[demultiplexerSelectionInputIndex(busSize)].setSize(
        static_cast<unsigned short>(selectionSize));
    return newInputs;
  }

  std::size_t demultiplexerOutputCount(int selectionSize, int busSize)
  {
    return busSize == 1 ? 1 : dataBusCountForSelectionSize(selectionSize);
  }

  unsigned short demultiplexerOutputWidth(int selectionSize, int busSize)
  {
    return busSize == 1 ? dataWidthForSelectionSize(selectionSize)
                        : static_cast<unsigned short>(busSize);
  }

  std::vector<Bus> shapedDemultiplexerOutputs(const std::vector<Bus>& currentOutputs,
                                              const int selectionSize, const int busSize)
  {
    if (busSize == 1) {
      // Single-bit demuxes expose the selectable destinations as bits of one bus.
      auto newOutputs = currentOutputs;
      newOutputs.resize(1);
      newOutputs[std::to_underlying(Demultiplexer::Outputs::Out)].setSize(
          demultiplexerOutputWidth(selectionSize, busSize));
      return newOutputs;
    }

    const std::size_t outputBusCount = demultiplexerOutputCount(selectionSize, busSize);
    // Multi-bit demuxes expose one output bus per selectable destination.
    return resizedPorts(currentOutputs, outputBusCount,
                        demultiplexerOutputWidth(selectionSize, busSize));
  }
}  // namespace

std::vector<DocumentationConfiguration> Multiplexer::documentationConfigurations() const
{
  return {{"bus",
           "Bus lanes",
           "Each selector value chooses one complete input word. With an empty selection "
           "table, there are 2^selectionSize data inputs.",
           {{"busSize", 4}}},
          {"remapped",
           "Remapped selector values",
           "The selection table maps four selector values to two data inputs: "
           "0 and 3 select i0; 1 and 2 select i1. Repeated indices share a data pin.",
           {{"selectionSize", 2}, {"selectionTable", std::string("0,1,1,0")}}},
          {"remapped-bus",
           "Remapped bus lanes",
           "Remapping also supports complete words, with one data pin per distinct "
           "input lane in the table.",
           {{"busSize", 4},
            {"selectionSize", 2},
            {"selectionTable", std::string("0,1,1,0")}}}};
}

std::vector<DocumentationConfiguration> Demultiplexer::documentationConfigurations() const
{
  return {
      {"bus",
       "Bus destinations",
       "Single-bit mode packs destinations into one output bus. Multi-bit mode "
       "exposes 2^selectionSize separate output words. Unselected destinations are LOW.",
       {{"busSize", 4}}}};
}

Multiplexer::Multiplexer()
{
  defineProperty<selectionSizeDefinition>();
  defineProperty<busSizeDefinition>();
  defineProperty<ZeroDelayProperty>();
  static const auto selectionTableDefinition = propertyDefinition(
      "selectionTable", std::string{},
      "Comma-separated data lane indices, one per selector value; empty uses "
      "consecutive lanes.",
      {.description =
           "Nonempty tables must contain 2^selectionSize indices and reference a "
           "contiguous set of data lanes starting at zero."});
  defineProperty<selectionTableDefinition>();

  setPropertyCallback("selectionSize", [this](const PropertyValue& value) {
    const int selectionSize = std::get<int>(value);
    if (!selectionTable.empty()
        && selectionTable.size() != dataBusCountForSelectionSize(selectionSize))
      throw std::invalid_argument(
          "Clear the multiplexer selectionTable before changing selectionSize");

    if (!inputs.empty() && !outputs.empty())
      setSelectionSize(selectionSize);

    return value;
  });

  setPropertyCallback("busSize", [this](const PropertyValue& value) {
    const int busSize = std::get<int>(value);

    if (!inputs.empty() && !outputs.empty())
      setBusSize(busSize);

    return value;
  });

  setPropertyCallback("selectionTable", [this](const PropertyValue& value) {
    return setSelectionTable(std::get<std::string>(value));
  });
}

Multiplexer::Multiplexer(Bus data, Bus selection, Wire_ptr output) : Multiplexer()
{
  validateSelectionBus(*this, selection);

  const auto expectedDataWidth =
      dataWidthForSelectionSize(static_cast<int>(selection.size()));
  if (data.size() != expectedDataWidth)
    throw std::invalid_argument("Multiplexer data bus width must be 2^selection width");

  inputs.reserve(static_cast<std::size_t>(expectedDataWidth) + 1);
  for (unsigned short lane = 0; lane < expectedDataWidth; ++lane)
    inputs.emplace_back(Bus{data[lane]});
  inputs.emplace_back(std::move(selection));
  outputs = {{std::move(output)}};
  setProperty("selectionSize", static_cast<int>(inputs.back().size()));
  setProperty("busSize", 1);
}

int Multiplexer::setSelectionSize(const int selectionSize)
{
  const auto shape = checkedShapeProperties(*this, "Multiplexer", selectionSize);
  if (!selectionTable.empty()
      && selectionTable.size() != dataBusCountForSelectionSize(selectionSize))
    throw std::invalid_argument(
        "Clear the multiplexer selectionTable before changing selectionSize");
  applyShape(*this,
             shapedMultiplexerInputs(getInputs(), shape.selectionSize, shape.busSize,
                                     selectionTable),
             shapedMultiplexerOutputs(getOutputs(), shape.busSize));

  return selectionSize;
}

int Multiplexer::setBusSize(const int busSize)
{
  const auto shape = checkedShapeProperties(*this, "Multiplexer", std::nullopt, busSize);
  applyShape(*this,
             shapedMultiplexerInputs(getInputs(), shape.selectionSize, shape.busSize,
                                     selectionTable),
             shapedMultiplexerOutputs(getOutputs(), shape.busSize));

  return busSize;
}

std::string Multiplexer::setSelectionTable(const std::string& specification)
{
  const auto laneCount =
      dataBusCountForSelectionSize(getPropertyValue<int>("selectionSize").value_or(1));
  std::vector<unsigned short> parsed;
  std::string_view            text = specification;
  while (!text.empty()) {
    const auto   comma = text.find(',');
    const auto   item  = text.substr(0, comma);
    unsigned int index = 0;
    const auto [end, error] =
        std::from_chars(item.data(), item.data() + item.size(), index);
    if (item.empty() || error != std::errc{} || end != item.data() + item.size()
        || index >= laneCount || parsed.size() >= laneCount)
      throw std::invalid_argument("Invalid multiplexer selectionTable data-port index");
    parsed.push_back(static_cast<unsigned short>(index));
    if (comma == std::string_view::npos)
      break;
    text.remove_prefix(comma + 1);
    if (text.empty())
      throw std::invalid_argument("Multiplexer selectionTable has a trailing comma");
  }
  if (!parsed.empty()) {
    if (parsed.size() != laneCount)
      throw std::invalid_argument(
          "Multiplexer selectionTable must cover every selector value");
    std::vector<bool> seen(static_cast<std::size_t>(*std::ranges::max_element(parsed))
                           + 1);
    for (const auto index : parsed)
      seen[index] = true;
    if (std::ranges::find(seen, false) != seen.end())
      throw std::invalid_argument(
          "Multiplexer selectionTable data-port indices must be contiguous from zero");
  }
  selectionTable = std::move(parsed);
  if (!inputs.empty() && !outputs.empty())
    setSelectionSize(getPropertyValue<int>("selectionSize").value_or(1));
  return specification;
}

void Multiplexer::simulate(SILICON::simulation::Simulator& sim)
{
  if (outputBuses().empty() || outputBusSize(Outputs::Out) == 0)
    return;

  // Note: Consider caching delay, busSize, and selectionSize in class members via
  // setPropertyCallback to avoid hash map lookups on the simulation hot path.
  const std::size_t selectionIndex = multiplexerSelectionInputIndex(inputBuses());
  const auto        selectionSize =
      inputBuses().size() > selectionIndex ? inputBuses()[selectionIndex].size() : 0;
  const std::size_t laneCount = selectionIndex;
  const int         delay     = getPropertyValue<int>("delay").value_or(0);

  if (selectionSize == 0 || laneCount == 0) {
    updateAllOutputs(
        outputBusSize(Outputs::Out),
        [this, &sim, delay](const unsigned short bit, const State state) {
          sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
        },
        State::ERROR);
    return;
  }

  std::size_t selectedIndex  = 0;
  const State selectionState = selectedIndexFromSelection(
      [this, selectionIndex](const unsigned short bit) {
        return inputState(static_cast<unsigned int>(selectionIndex), bit);
      },
      selectionSize, selectedIndex);

  if (propagatesAsBusState(selectionState)) {
    // Ambiguous selection means every output bit is ambiguous; no data lane can
    // be chosen deterministically.
    updateAllOutputs(
        outputBusSize(Outputs::Out),
        [this, &sim, delay](const unsigned short bit, const State state) {
          sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
        },
        selectionState);
    return;
  }

  if (!selectionTable.empty())
    selectedIndex =
        selectedIndex < selectionTable.size() ? selectionTable[selectedIndex] : laneCount;

  for (unsigned short bit = 0; bit < outputBusSize(Outputs::Out); ++bit) {
    const State selectedState =
        selectedIndex < laneCount && bit < inputBuses()[selectedIndex].size()
            ? inputState(static_cast<unsigned int>(selectedIndex), bit)
            : State::ERROR;
    sim.updateWire(outputWire(Outputs::Out, bit), selectedState, delay, weak_from_this());
  }
}

Demultiplexer::Demultiplexer()
{
  defineProperty<selectionSizeDefinition>();
  defineProperty<busSizeDefinition>();
  defineProperty<ZeroDelayProperty>();

  setPropertyCallback("selectionSize", [this](const PropertyValue& value) {
    const int selectionSize = std::get<int>(value);

    if (!inputs.empty() && !outputs.empty())
      setSelectionSize(selectionSize);

    return value;
  });

  setPropertyCallback("busSize", [this](const PropertyValue& value) {
    const int busSize = std::get<int>(value);

    if (!inputs.empty() && !outputs.empty())
      setBusSize(busSize);

    return value;
  });
}

Demultiplexer::Demultiplexer(Bus data, Bus selection, Bus output) : Demultiplexer()
{
  validateSelectionBus(*this, selection);
  if (data.size() != 1)
    throw std::invalid_argument("Demultiplexer data bus must be single-bit");

  const auto expectedOutputWidth =
      dataWidthForSelectionSize(static_cast<int>(selection.size()));
  if (output.size() != expectedOutputWidth)
    throw std::invalid_argument(
        "Demultiplexer output bus width must be 2^selection width");

  inputs  = {std::move(data), std::move(selection)};
  outputs = {std::move(output)};
  setProperty("selectionSize",
              static_cast<int>(inputs[busIndex(Inputs::Selection)].size()));
  setProperty("busSize", 1);
}

int Demultiplexer::setSelectionSize(const int selectionSize)
{
  const auto shape = checkedShapeProperties(*this, "Demultiplexer", selectionSize);
  applyShape(
      *this, shapedDemultiplexerInputs(getInputs(), shape.selectionSize, shape.busSize),
      shapedDemultiplexerOutputs(getOutputs(), shape.selectionSize, shape.busSize));

  return selectionSize;
}

int Demultiplexer::setBusSize(const int busSize)
{
  const auto shape =
      checkedShapeProperties(*this, "Demultiplexer", std::nullopt, busSize);
  applyShape(
      *this, shapedDemultiplexerInputs(getInputs(), shape.selectionSize, shape.busSize),
      shapedDemultiplexerOutputs(getOutputs(), shape.selectionSize, shape.busSize));

  return busSize;
}

void Demultiplexer::simulate(SILICON::simulation::Simulator& sim)
{
  if (outputBuses().empty())
    return;

  const int         busSize        = getPropertyValue<int>("busSize").value_or(1);
  const std::size_t selectionIndex = demultiplexerSelectionInputIndex(busSize);
  const auto        selectionSize =
      inputBuses().size() > selectionIndex ? inputBuses()[selectionIndex].size() : 0;
  const int delay = getPropertyValue<int>("delay").value_or(0);

  if (selectionSize == 0) {
    if (busSize == 1) {
      updateAllOutputs(
          outputBusSize(Outputs::Out),
          [this, &sim, delay](const unsigned short bit, const State state) {
            sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
          },
          State::ERROR);
    } else {
      // With no usable selection bus, every bit of every destination bus is invalid.
      updateAllOutputBuses(
          outputBuses(),
          [this, &sim, delay](const std::size_t output, const unsigned short bit,
                              const State state) {
            sim.updateWire(outputWire(output, bit), state, delay, weak_from_this());
          },
          State::ERROR);
    }
    return;
  }

  std::size_t selectedIndex  = 0;
  const State selectionState = selectedIndexFromSelection(
      [this, selectionIndex](const unsigned short bit) {
        return inputState(static_cast<unsigned int>(selectionIndex), bit);
      },
      selectionSize, selectedIndex);

  if (propagatesAsBusState(selectionState)) {
    if (busSize == 1) {
      updateAllOutputs(
          outputBusSize(Outputs::Out),
          [this, &sim, delay](const unsigned short bit, const State state) {
            sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
          },
          selectionState);
    } else {
      // UNKNOWN/ERROR selection fans out to every destination because no single
      // selected output can be trusted.
      updateAllOutputBuses(
          outputBuses(),
          [this, &sim, delay](const std::size_t output, const unsigned short bit,
                              const State state) {
            sim.updateWire(outputWire(output, bit), state, delay, weak_from_this());
          },
          selectionState);
    }
    return;
  }

  if (busSize == 1) {
    const State dataState = inputState(Inputs::Data);
    for (unsigned short bit = 0; bit < outputBusSize(Outputs::Out); ++bit) {
      const State outputState =
          static_cast<std::size_t>(bit) == selectedIndex ? dataState : State::LOW;
      sim.updateWire(outputWire(Outputs::Out, bit), outputState, delay, weak_from_this());
    }
    return;
  }

  // Loop unswitched to prevent checking equality during hot bitwise iteration
  for (std::size_t output = 0; output < outputBuses().size(); ++output) {
    if (output == selectedIndex) {
      for (unsigned short bit = 0; bit < outputBuses()[output].size(); ++bit) {
        sim.updateWire(outputWire(output, bit), inputState(Inputs::Data, bit), delay,
                       weak_from_this());
      }
    } else {
      for (unsigned short bit = 0; bit < outputBuses()[output].size(); ++bit) {
        sim.updateWire(outputWire(output, bit), State::LOW, delay, weak_from_this());
      }
    }
  }
}

Decoder::Decoder()
{
  defineProperty<selectionSizeDefinition>();
  defineProperty<ZeroDelayProperty>();

  setPropertyCallback("selectionSize", [this](const PropertyValue& value) {
    const int selectionSize = std::get<int>(value);

    if (!inputs.empty() && !outputs.empty())
      setSelectionSize(selectionSize);

    return value;
  });
}

Decoder::Decoder(Bus enable, Bus selection, Bus output) : Decoder()
{
  validateSelectionBus(*this, selection);
  if (enable.size() != 1)
    throw std::invalid_argument("Decoder enable bus must be single-bit");

  const auto expectedOutputWidth =
      dataWidthForSelectionSize(static_cast<int>(selection.size()));
  if (output.size() != expectedOutputWidth)
    throw std::invalid_argument("Decoder output bus width must be 2^selection width");

  inputs  = {std::move(enable), std::move(selection)};
  outputs = {std::move(output)};
  setProperty("selectionSize",
              static_cast<int>(inputs[busIndex(Inputs::Selection)].size()));
}

int Decoder::setSelectionSize(const int selectionSize)
{
  (void)propertyDeclaration("selectionSize").normalize(selectionSize);

  auto newInputs = getInputs();
  if (newInputs.size() < 2)
    newInputs.resize(2);
  if (newInputs[busIndex(Inputs::Enable)].size() != 1)
    newInputs[busIndex(Inputs::Enable)].setSize(1);
  newInputs[busIndex(Inputs::Selection)].setSize(
      static_cast<unsigned short>(selectionSize));

  auto newOutputs = getOutputs();
  if (newOutputs.empty())
    newOutputs.resize(1);
  newOutputs[busIndex(Outputs::Out)].setSize(dataWidthForSelectionSize(selectionSize));

  applyShape(*this, newInputs, newOutputs);

  return selectionSize;
}

void Decoder::simulate(SILICON::simulation::Simulator& sim)
{
  if (outputBusSize(Outputs::Out) == 0)
    return;

  const auto  selectionSize = inputBuses().size() > busIndex(Inputs::Selection)
                                  ? inputBuses()[busIndex(Inputs::Selection)].size()
                                  : 0;
  const int   delay         = getPropertyValue<int>("delay").value_or(0);
  const State enable        = inputState(Inputs::Enable);

  if (propagatesAsBusState(enable) || enable == State::HIGH_IMPEDANCE) {
    updateAllOutputs(
        outputBusSize(Outputs::Out),
        [this, &sim, delay](const unsigned short bit, const State state) {
          sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
        },
        enable == State::HIGH_IMPEDANCE ? State::UNKNOWN : enable);
    return;
  }

  if (selectionSize == 0) {
    updateAllOutputs(
        outputBusSize(Outputs::Out),
        [this, &sim, delay](const unsigned short bit, const State state) {
          sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
        },
        State::ERROR);
    return;
  }

  if (enable == State::LOW) {
    updateAllOutputs(
        outputBusSize(Outputs::Out),
        [this, &sim, delay](const unsigned short bit, const State state) {
          sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
        },
        State::LOW);
    return;
  }

  std::size_t selectedIndex  = 0;
  const State selectionState = selectedIndexFromSelection(
      [this](const unsigned short bit) { return inputState(Inputs::Selection, bit); },
      selectionSize, selectedIndex);

  if (propagatesAsBusState(selectionState)) {
    updateAllOutputs(
        outputBusSize(Outputs::Out),
        [this, &sim, delay](const unsigned short bit, const State state) {
          sim.updateWire(outputWire(Outputs::Out, bit), state, delay, weak_from_this());
        },
        selectionState);
    return;
  }

  for (unsigned short bit = 0; bit < outputBusSize(Outputs::Out); ++bit) {
    const State outputState =
        (static_cast<std::size_t>(bit) == selectedIndex) ? State::HIGH : State::LOW;
    sim.updateWire(outputWire(Outputs::Out, bit), outputState, delay, weak_from_this());
  }
}

std::vector<PortDescription> Multiplexer::portDescriptions() const
{
  const auto shape = checkedShapeProperties(*this, "Multiplexer");
  const auto count = multiplexerDataBusCount(shape.selectionSize, selectionTable);
  std::vector<PortDescription> result;
  for (unsigned int i = 0; i < count; ++i)
    result.push_back({std::format("i{}", i), PortDirection::Input, i,
                      static_cast<unsigned int>(shape.busSize),
                      "Selectable data lane " + std::to_string(i) + "."});
  result.push_back(
      {"s", PortDirection::Input, static_cast<unsigned int>(count),
       static_cast<unsigned int>(shape.selectionSize),
       "Unsigned data lane selector; selectionTable remaps indices when configured."});
  result.push_back({"o", PortDirection::Output, busIndex(Outputs::Out),
                    static_cast<unsigned int>(shape.busSize), "Selected input lane."});
  return result;
}

std::vector<PortDescription> Demultiplexer::portDescriptions() const
{
  const auto                   shape = checkedShapeProperties(*this, "Demultiplexer");
  std::vector<PortDescription> result{
      {"i", PortDirection::Input, busIndex(Inputs::Data),
       static_cast<unsigned int>(shape.busSize),
       "Data routed to the selected destination."},
      {"s", PortDirection::Input, busIndex(Inputs::Selection),
       static_cast<unsigned int>(shape.selectionSize), "Unsigned destination selector."}};
  const auto count = demultiplexerOutputCount(shape.selectionSize, shape.busSize);
  const auto width = demultiplexerOutputWidth(shape.selectionSize, shape.busSize);
  for (unsigned int i = 0; i < count; ++i)
    result.push_back(
        {count == 1 ? "o" : std::format("o{}", i), PortDirection::Output, i,
         static_cast<unsigned int>(width),
         "Selected destination receives data; unselected destinations are LOW."});
  return result;
}

std::vector<PortDescription> Decoder::portDescriptions() const
{
  const auto size = getPropertyValue<int>("selectionSize").value();
  return {{"en", PortDirection::Input, busIndex(Inputs::Enable), 1,
           "Active-high decoding enable."},
          {"s", PortDirection::Input, busIndex(Inputs::Selection),
           static_cast<unsigned int>(size),
           "Unsigned index of the output bit to assert."},
          {"o", PortDirection::Output, busIndex(Outputs::Out),
           dataWidthForSelectionSize(size),
           "One-hot decoded output; all LOW when disabled."}};
}

void Multiplexer::setProperties(const PropertyMap& values)
{
  // Validate syntax and dependent dimensions without touching connected buses.
  Multiplexer candidate;
  auto        next = properties;
  for (const auto& [key, value] : values)
    next.insert_or_assign(key, validatedProperty(key, value));
  const auto table = next.at("selectionTable");
  next.erase("selectionTable");
  candidate.Component::setProperties(next);
  candidate.setProperty("selectionTable", table);
  properties.swap(candidate.properties);
  selectionTable.swap(candidate.selectionTable);
  if (!inputs.empty() && !outputs.empty())
    setSelectionSize(getPropertyValue<int>("selectionSize").value());
}
}  // namespace SILICON::extra
