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

#include "arithmetic.hpp"

#include <core/busValueArithmetic.hpp>
#include <core/simulator.hpp>
#include <core/wireUtils.hpp>

#include <algorithm>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <tuple>
#include <utility>
#include <variant>

namespace SILICON::extra {
using namespace SILICON::core;

std::vector<DocumentationConfiguration> Extender::documentationConfigurations() const
{
  return {{"narrowing",
           "Narrowing",
           "High input bits are discarded. Signed and unsigned modes share this layout "
           "and produce the same retained low bits.",
           {{"inSize", 8}, {"outSize", 4}}}};
}

Extender::Extender()
{
  static const auto inSizeDefinition = propertyDefinition(
      "inSize", 4,
      "Input word length before high-bit truncation or extension to outSize.",
      {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<inSizeDefinition>();
  static const auto outSizeDefinition =
      propertyDefinition("outSize", 8,
                         "Result word length; larger widths add high bits according to "
                         "mode, smaller widths discard high input bits.",
                         {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<outSizeDefinition>();
  static const auto modeDefinition = stringPropertyDefinition(
      "mode", std::string(UNSIGNED_MODE),
      {std::string(UNSIGNED_MODE), std::string(SIGNED_MODE)},
      "Unsigned extension fills new high bits with LOW; signed extension repeats the "
      "input sign bit. Narrower outputs discard high bits.");
  defineProperty<modeDefinition>();

  setPropertyCallback("inSize", [this](const PropertyValue& value) {
    const int width = std::get<int>(value);
    if (!inputs.empty())
      setInputSize(width);
    return value;
  });
  setPropertyCallback("outSize", [this](const PropertyValue& value) {
    const int width = std::get<int>(value);
    if (!outputs.empty())
      setOutputSize(width);
    return value;
  });
}

Extender::Extender(Bus in, Bus out, std::string mode) : Extender()
{
  if (in.size() == 0 || out.size() == 0)
    throw std::invalid_argument("Extender buses must not be empty");

  setProperty("inSize", static_cast<int>(in.size()));
  setProperty("outSize", static_cast<int>(out.size()));
  setProperty("mode", mode);
  inputs  = {std::move(in)};
  outputs = {std::move(out)};
}

int Extender::setInputSize(const int width)
{
  if (!propertyDeclaration("inSize").constraints.contains(width))
    return getPropertyValue<int>("inSize").value_or(4);

  auto newInputs = getInputs();
  if (newInputs.empty())
    newInputs.resize(1);
  newInputs[0].setSize(static_cast<unsigned short>(width));
  setInputs(newInputs);
  return width;
}

int Extender::setOutputSize(const int width)
{
  if (!propertyDeclaration("outSize").constraints.contains(width))
    return getPropertyValue<int>("outSize").value_or(8);

  auto newOutputs = getOutputs();
  if (newOutputs.empty())
    newOutputs.resize(1);
  newOutputs[0].setSize(static_cast<unsigned short>(width));
  setOutputs(newOutputs);
  return width;
}

void Extender::simulate(SILICON::simulation::Simulator& sim)
{
  if (inputs.size() != 1 || outputs.size() != 1 || inputs[0].size() == 0)
    return;

  auto value = inputs[0].getCurrentValue();

  const bool signedMode =
      getPropertyValue<std::string>("mode").value_or(std::string(UNSIGNED_MODE))
      == SIGNED_MODE;

  const State extension = signedMode ? value.back() : State::LOW;
  value = wireUtils::normalizeBusValue(value, outputs[0].size(), extension);

  sim.updateBus(outputs[0], value, 0, weak_from_this());
}
Complementer::Complementer()
{
  defineProperty<ZeroDelayProperty>();
  static const auto sizeDefinition = propertyDefinition(
      "size", 4, "Operand and result width; negation is computed modulo 2^size.",
      {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<sizeDefinition>();

  setPropertyCallback("size", [this](const PropertyValue& value) {
    const int size = std::get<int>(value);

    if (!inputs.empty() && !outputs.empty())
      setSize(size);

    return value;
  });
}

Complementer::Complementer(Bus in, Bus out) : Complementer()
{
  if (in.size() == 0 || in.size() != out.size())
    throw std::invalid_argument(
        "Complementer: input bus width must match non-empty output bus width");

  setProperty("size", static_cast<int>(in.size()));
  inputs  = {std::move(in)};
  outputs = {std::move(out)};
}

int Complementer::setSize(const int width)
{
  if (!propertyDeclaration("size").constraints.contains(width))
    return getPropertyValue<int>("size").value_or(4);

  auto newInputs = getInputs();
  if (newInputs.empty())
    newInputs.resize(1);
  newInputs[0].setSize(static_cast<unsigned short>(width));
  setInputs(newInputs);

  auto newOutputs = getOutputs();
  if (newOutputs.empty())
    newOutputs.resize(1);
  newOutputs[0].setSize(static_cast<unsigned short>(width));
  setOutputs(newOutputs);

  return width;
}

void Complementer::simulate(SILICON::simulation::Simulator& sim)
{
  if (inputs.size() != 1 || outputs.size() != 1 || inputs[0].size() != outputs[0].size())
    return;

  const int  propagationDelay = getPropertyValue<int>("delay").value_or(0);
  const auto complement       = twosComplement(inputs[0].getCurrentValue());
  sim.updateBus(outputs[0], complement, propagationDelay, weak_from_this());
}

HalfAdder::HalfAdder()
{
  static const auto delayDefinition =
      propertyDefinition("delay", 2, PropagationDelayDescription, {.minimum = 0});
  defineProperty<delayDefinition>();
}

HalfAdder::HalfAdder(std::array<Wire_ptr, 2> inputWires, Wire_ptr sum, Wire_ptr cout)
  : HalfAdder()
{
  inputs  = {{std::move(inputWires[busIndex(Inputs::A)])},
             {std::move(inputWires[busIndex(Inputs::B)])}};
  outputs = {{std::move(sum)}, {std::move(cout)}};
}

void HalfAdder::simulate(SILICON::simulation::Simulator& sim)
{
  if (outputBusSize(Outputs::Sum) == 0 || outputBusSize(Outputs::Cout) == 0)
    return;

  const State a                = inputState(Inputs::A);
  const State b                = inputState(Inputs::B);
  const int   propagationDelay = getPropertyValue<int>("delay").value_or(0);

  sim.updateWire(outputWire(Outputs::Sum), a ^ b, propagationDelay, weak_from_this());
  sim.updateWire(outputWire(Outputs::Cout), a && b, propagationDelay, weak_from_this());
}

FullAdder::FullAdder()
{
  static const auto delayDefinition =
      propertyDefinition("delay", 3, PropagationDelayDescription, {.minimum = 0});
  defineProperty<delayDefinition>();
}

FullAdder::FullAdder(std::array<Wire_ptr, 2> inputWires, Wire_ptr cin, Wire_ptr sum,
                     Wire_ptr cout)
  : FullAdder()
{
  inputs  = {{std::move(inputWires[busIndex(Inputs::A)])},
             {std::move(inputWires[busIndex(Inputs::B)])},
             {std::move(cin)}};
  outputs = {{std::move(sum)}, {std::move(cout)}};
}

void FullAdder::simulate(SILICON::simulation::Simulator& sim)
{
  if (outputBusSize(Outputs::Sum) == 0 || outputBusSize(Outputs::Cout) == 0)
    return;

  const State a                = inputState(Inputs::A);
  const State b                = inputState(Inputs::B);
  const State cin              = inputState(Inputs::Cin);
  const State sum              = a ^ b ^ cin;
  const State cout             = (a && b) || (cin && (a ^ b));
  const int   propagationDelay = getPropertyValue<int>("delay").value_or(0);

  sim.updateWire(outputWire(Outputs::Sum), sum, propagationDelay, weak_from_this());
  sim.updateWire(outputWire(Outputs::Cout), cout, propagationDelay, weak_from_this());
}

AdderNBits::AdderNBits()
{
  static const auto delayDefinition =
      propertyDefinition("delay", 5, PropagationDelayDescription, {.minimum = 0});
  defineProperty<delayDefinition>();
  static const auto sizeDefinition =
      propertyDefinition("size", 4,
                         "Width of both addends and the low sum bits; unsigned overflow "
                         "is emitted separately on carry out.",
                         {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<sizeDefinition>();

  setPropertyCallback("size", [this](const PropertyValue& value) {
    const int size = std::get<int>(value);

    if (!inputs.empty() && !outputs.empty())
      setSize(size);

    return value;
  });
}

AdderNBits::AdderNBits(std::array<Bus, 2> inputBuses, Bus sum, Wire_ptr cout)
  : AdderNBits()
{
  if (inputBuses[busIndex(Inputs::A)].size() != sum.size()
      || inputBuses[busIndex(Inputs::B)].size() != sum.size()) {
    throw std::invalid_argument("AdderNBits: input bus width must match sum bus width");
  }

  inputs  = {inputBuses[busIndex(Inputs::A)], inputBuses[busIndex(Inputs::B)]};
  outputs = {sum, {std::move(cout)}};
  setProperty("size", static_cast<int>(sum.size()));
}

int AdderNBits::setSize(const int width)
{
  if (width < *propertyDeclaration("size").constraints.minimum)
    return getPropertyValue<int>("size").value_or(4);

  auto newInputs = getInputs();
  if (newInputs.size() < 2)
    newInputs.resize(2);
  newInputs[busIndex(Inputs::A)].setSize(static_cast<unsigned short>(width));
  newInputs[busIndex(Inputs::B)].setSize(static_cast<unsigned short>(width));
  setInputs(newInputs);

  auto newOutputs = getOutputs();
  if (newOutputs.size() < 2)
    newOutputs.resize(2);
  newOutputs[busIndex(Outputs::Sum)].setSize(static_cast<unsigned short>(width));
  if (newOutputs[busIndex(Outputs::Cout)].size() != 1)
    newOutputs[busIndex(Outputs::Cout)].setSize(1);
  setOutputs(newOutputs);

  return width;
}

void AdderNBits::simulate(SILICON::simulation::Simulator& sim)
{
  if (outputBusSize(Outputs::Sum) == 0 || outputBusSize(Outputs::Cout) == 0)
    return;

  const auto propagationDelay = getPropertyValue<int>("delay").value_or(0);
  const auto sumWidth         = outputBusSize(Outputs::Sum);

  auto result = inputs[busIndex(Inputs::A)].getCurrentValue()
                + inputs[busIndex(Inputs::B)].getCurrentValue();

  const State carry = result[sumWidth];
  result.resize(sumWidth);

  sim.updateBus(outputs[busIndex(Outputs::Sum)], result, propagationDelay,
                weak_from_this());

  sim.updateWire(outputWire(Outputs::Cout), carry, propagationDelay, weak_from_this());
}

Shifter::Shifter()
{
  defineProperty<ZeroDelayProperty>();
  static const auto sizeDefinition = propertyDefinition(
      "size", 4, "Retained word length; bits shifted past either edge are discarded.",
      {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<sizeDefinition>([this](const PropertyValue& value) {
    const int width = std::get<int>(value);
    if (!inputs.empty() && !outputs.empty())
      setSize(width);
    return value;
  });
  static const auto amountSizeDefinition =
      propertyDefinition("amountSize", 4, "Unsigned shift amount width in bits.",
                         {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<amountSizeDefinition>([this](const PropertyValue& value) {
    const int width = std::get<int>(value);
    if (inputs.size() == 2)
      setAmountSize(width);
    return value;
  });
  static const auto modeDefinition = stringPropertyDefinition(
      "mode", std::string(RIGHT_MODE), {std::string(LEFT_MODE), std::string(RIGHT_MODE)},
      "Select left or right shift. Vacated bits are LOW, except signed right shifts "
      "repeat the sign bit.");
  defineProperty<modeDefinition>();
  static const auto signedDefinition = propertyDefinition(
      "signed", false,
      "Use sign extension for right shifts; left shifts always insert LOW bits.");
  defineProperty<signedDefinition>();
}

Shifter::Shifter(Bus value, Bus amount, Bus result) : Shifter()
{
  if (value.size() == 0 || amount.size() == 0 || result.size() != value.size())
    throw std::invalid_argument("Shifter: value and result must have the same non-zero "
                                "width, and amount must be non-empty");
  inputs  = {std::move(value), std::move(amount)};
  outputs = {std::move(result)};
  setProperty("size", static_cast<int>(outputs[0].size()));
  setProperty("amountSize", static_cast<int>(inputs[1].size()));
}

int Shifter::setSize(const int width)
{
  if (!propertyDeclaration("size").constraints.contains(width))
    return getPropertyValue<int>("size").value_or(4);
  auto newInputs = getInputs();
  if (newInputs.size() < 2)
    newInputs.resize(2);
  newInputs[0].setSize(static_cast<unsigned short>(width));
  setInputs(newInputs);
  auto newOutputs = getOutputs();
  if (newOutputs.empty())
    newOutputs.resize(1);
  newOutputs[0].setSize(static_cast<unsigned short>(width));
  setOutputs(newOutputs);
  return width;
}

int Shifter::setAmountSize(const int width)
{
  if (!propertyDeclaration("amountSize").constraints.contains(width))
    return getPropertyValue<int>("amountSize").value_or(4);
  auto newInputs = getInputs();
  if (newInputs.size() < 2)
    newInputs.resize(2);
  newInputs[1].setSize(static_cast<unsigned short>(width));
  setInputs(newInputs);
  return width;
}

void Shifter::simulate(SILICON::simulation::Simulator& sim)
{
  if (inputs.size() != 2 || outputs.size() != 1 || inputs[0].size() == 0
      || inputs[1].size() == 0 || outputs[0].size() != inputs[0].size())
    return;

  const BusValue value  = inputs[0].getCurrentValue();
  const BusValue amount = inputs[1].getCurrentValue();
  BusValue       result;
  if (std::ranges::find(amount, State::ERROR) != amount.end()) {
    result.assign(value.size(), State::ERROR);
  } else if (amount.hasUnknowns()) {
    result.assign(value.size(), State::UNKNOWN);
  } else {
    // Saturate before conversion so even a very wide amount cannot overflow.
    std::size_t count = 0;
    for (std::size_t bit = amount.size(); bit-- > 0;) {
      count = std::min(value.size(), count * 2 + (amount[bit] == State::HIGH));
    }
    const bool left =
        getPropertyValue<std::string>("mode").value_or(std::string(RIGHT_MODE))
        == LEFT_MODE;
    const auto signedness = getPropertyValue<bool>("signed").value_or(false)
                                ? Signedness::SIGNED
                                : Signedness::UNSIGNED;
    result                = shift(value,
                   left ? -static_cast<ptrdiff_t>(count) : static_cast<ptrdiff_t>(count),
                                  signedness);
  }
  sim.updateBus(outputs[0], result, getPropertyValue<int>("delay").value_or(0),
                weak_from_this());
}

namespace {

  const auto signedDefinition = propertyDefinition(
      "signed", false,
      "When true, interpret operands as signed two's-complement numbers; "
      "when false, interpret them as unsigned numbers. The pin layout is unchanged.");
  int resizeBinaryArithmetic(Component& component, const int width,
                             const std::size_t outputCount)
  {
    if (!component.propertyDeclaration("size").constraints.contains(width))
      return component.getPropertyValue<int>("size").value_or(4);
    auto inputs = component.getInputs();
    inputs.resize(2);
    for (auto& bus : inputs)
      bus.setSize(static_cast<unsigned short>(width));
    component.setInputs(inputs);
    auto outputs = component.getOutputs();
    outputs.resize(outputCount);
    for (auto& bus : outputs)
      bus.setSize(static_cast<unsigned short>(width));
    component.setOutputs(outputs);
    return width;
  }
}  // namespace

Multiplier::Multiplier()
{
  defineProperty<ZeroDelayProperty>();
  static const auto sizeDefinition =
      propertyDefinition("size", 4,
                         "Width of both factors and the retained low product bits; "
                         "higher product bits are discarded.",
                         {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<sizeDefinition>([this](const PropertyValue& value) {
    const int width = std::get<int>(value);
    if (!inputs.empty() && !outputs.empty())
      setSize(width);
    return value;
  });
  defineProperty<signedDefinition>();
}

Multiplier::Multiplier(std::array<Bus, 2> inputBuses, Bus product) : Multiplier()
{
  const auto width = inputBuses[0].size();
  if (width == 0 || inputBuses[1].size() != width || product.size() != width)
    throw std::invalid_argument(
        "Multiplier: all buses must have the same non-zero width");
  inputs  = {std::move(inputBuses[0]), std::move(inputBuses[1])};
  outputs = {std::move(product)};
  setProperty("size", static_cast<int>(width));
}

int Multiplier::setSize(const int width)
{
  return resizeBinaryArithmetic(*this, width, 1);
}

Divider::Divider()
{
  defineProperty<ZeroDelayProperty>();
  static const auto sizeDefinition =
      propertyDefinition("size", 4, "Width of dividend, divisor, quotient and remainder.",
                         {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<sizeDefinition>([this](const PropertyValue& value) {
    const int width = std::get<int>(value);
    if (!inputs.empty() && !outputs.empty())
      setSize(width);
    return value;
  });
  static const auto signedDefinition = propertyDefinition(
      "signed", false,
      "When true, use signed division: truncate toward zero and give the remainder "
      "the dividend sign. When false, use unsigned division. The pin layout is "
      "unchanged. Division by zero drives UNKNOWN on both outputs.");
  defineProperty<signedDefinition>();
}

Divider::Divider(std::array<Bus, 2> inputBuses, Bus quotient, Bus remainder) : Divider()
{
  const auto width = inputBuses[0].size();
  if (width == 0 || inputBuses[1].size() != width || quotient.size() != width
      || remainder.size() != width)
    throw std::invalid_argument("Divider: all buses must have the same non-zero width");
  inputs  = {std::move(inputBuses[0]), std::move(inputBuses[1])};
  outputs = {std::move(quotient), std::move(remainder)};
  setProperty("size", static_cast<int>(width));
}

int Divider::setSize(const int width)
{
  return resizeBinaryArithmetic(*this, width, 2);
}

void Multiplier::simulate(SILICON::simulation::Simulator& sim)
{
  if (inputs.size() != 2 || outputs.size() != 1 || inputs[0].size() == 0
      || inputs[1].size() != inputs[0].size() || outputs[0].size() != inputs[0].size())
    return;
  const auto sign = getPropertyValue<bool>("signed").value_or(false)
                        ? Signedness::SIGNED
                        : Signedness::UNSIGNED;
  const auto product =
      multiply(inputs[0].getCurrentValue(), inputs[1].getCurrentValue(), sign);
  sim.updateBus(outputs[0], wireUtils::normalizeBusValue(product, outputs[0].size()),
                getPropertyValue<int>("delay").value_or(0), weak_from_this());
}

void Divider::simulate(SILICON::simulation::Simulator& sim)
{
  if (inputs.size() != 2 || outputs.size() != 2 || inputs[0].size() == 0
      || inputs[1].size() != inputs[0].size() || outputs[0].size() != inputs[0].size()
      || outputs[1].size() != inputs[0].size())
    return;
  const auto dividend = inputs[0].getCurrentValue();
  const auto divisor  = inputs[1].getCurrentValue();
  BusValue   quotient, remainder;
  if (std::ranges::all_of(divisor, [](State state) { return state == State::LOW; })) {
    quotient.assign(outputs[0].size(), State::UNKNOWN);
    remainder.assign(outputs[1].size(), State::UNKNOWN);
  } else {
    const auto sign               = getPropertyValue<bool>("signed").value_or(false)
                                        ? Signedness::SIGNED
                                        : Signedness::UNSIGNED;
    std::tie(quotient, remainder) = divide(dividend, divisor, sign);
  }
  const auto delay = getPropertyValue<int>("delay").value_or(0);
  sim.updateBus(outputs[0], quotient, delay, weak_from_this());
  sim.updateBus(outputs[1], remainder, delay, weak_from_this());
}

Comparator::Comparator()
{
  defineProperty<ZeroDelayProperty>([this](const PropertyValue& value) {
    this->propagationDelay = static_cast<uint64_t>(std::get<int>(value));
    return value;
  });

  static const auto sizeDefinition =
      propertyDefinition("size", 4,
                         "Width of both compared operands; signed comparison treats the "
                         "highest bit as the sign.",
                         {.minimum = 1, .maximum = MaxBusWidth});
  defineProperty<sizeDefinition>([this](const PropertyValue& value) {
    const int size = std::get<int>(value);

    if (!inputs.empty() && !outputs.empty())
      setSize(size);

    return value;
  });

  static const auto modeDefinition = stringPropertyDefinition(
      "mode", "==", {"==", "<", "<=", ">", ">="},
      "Relation to evaluate between a and b. An indeterminate comparison drives UNKNOWN; "
      "an ERROR operand drives ERROR.");
  defineProperty<modeDefinition>();
  defineProperty<signedDefinition>();
}

Comparator::Comparator(std::array<Bus, 2> inputBuses, Wire_ptr output) : Comparator()
{
  if (inputBuses[0].size() == 0 || inputBuses[0].size() != inputBuses[1].size())
    throw std::invalid_argument(
        "Comparator: input buses must have the same non-zero width");

  this->inputs  = {std::move(inputBuses[0]), std::move(inputBuses[1])};
  this->outputs = {{std::move(output)}};

  const int size = static_cast<int>(inputs[0].size());
  setProperty("size", size);
}

void Comparator::simulate(SILICON::simulation::Simulator& sim)
{
  const BusValue a = inputs[0].getCurrentValue();
  const BusValue b = inputs[1].getCurrentValue();

  const auto setOutput = [this, &sim](const State s) {
    sim.updateWire(outputs[0][0], s, propagationDelay, weak_from_this());
  };

  const auto isError = [](const BusValue& value) {
    return std::ranges::any_of(value,
                               [](const State state) { return state == State::ERROR; });
  };

  if (isError(a) || isError(b)) {
    setOutput(State::ERROR);
    return;
  }

  const auto isSigned      = getPropertyValue<bool>("signed").value_or(false);
  const auto compareResult = compare(a, b, static_cast<Signedness>(isSigned));

  if (compareResult == std::partial_ordering::unordered) {
    setOutput(State::UNKNOWN);
    return;
  }

  const auto checkForOrdering = [compareResult](std::string_view mode) {
    const auto modeWantEquivalent = {"==", "<=", ">="};
    const auto modeWantLess       = {"<", "<="};
    const auto modeWantGreat      = {">", ">="};

    // clang-format off
    if ((std::ranges::contains(modeWantEquivalent, mode) && compareResult == std::partial_ordering::equivalent) ||
      (std::ranges::contains(modeWantLess, mode) && compareResult == std::partial_ordering::less) ||
      (std::ranges::contains(modeWantGreat, mode) && compareResult == std::partial_ordering::greater))
      return State::HIGH;

    return State::LOW;
  };
  // clang-format on

  const auto mode = getPropertyValue<std::string>("mode").value_or("==");
  setOutput(checkForOrdering(mode));
}

int Comparator::setSize(const int width)
{
  if (width < *propertyDeclaration("size").constraints.minimum)
    return getPropertyValue<int>("size").value_or(4);

  auto newInputs = inputs;
  if (inputs.size() < 2)
    newInputs.resize(2);

  newInputs[0].setSize(width);
  newInputs[1].setSize(width);

  this->inputs = newInputs;

  return width;
}

std::vector<PortDescription> Extender::portDescriptions() const
{
  return {{"n", PortDirection::Input, 0,
           static_cast<unsigned int>(getPropertyValue<int>("inSize").value()),
           "Input number, least-significant bit first; high bits are discarded when "
           "narrowing."},
          {"o", PortDirection::Output, 0,
           static_cast<unsigned int>(getPropertyValue<int>("outSize").value()),
           "Resized number; added high bits follow the selected extension mode."}};
}

std::vector<PortDescription> Complementer::portDescriptions() const
{
  const auto width = static_cast<unsigned int>(getPropertyValue<int>("size").value());
  return {
      {"n", PortDirection::Input, 0, width,
       "Number to negate modulo 2^size, least-significant bit first."},
      {"o", PortDirection::Output, 0, width,
       "Two's-complement negation; overflow beyond the configured width is discarded."}};
}

std::vector<PortDescription> HalfAdder::portDescriptions() const
{
  return {{"a", PortDirection::Input, busIndex(Inputs::A), 1, "First addend bit."},
          {"b", PortDirection::Input, busIndex(Inputs::B), 1, "Second addend bit."},
          {"sum", PortDirection::Output, busIndex(Outputs::Sum), 1,
           "Sum modulo the data width."},
          {"cout", PortDirection::Output, busIndex(Outputs::Cout), 1,
           "Carry out of the most-significant bit."}};
}

std::vector<PortDescription> FullAdder::portDescriptions() const
{
  return {{"a", PortDirection::Input, busIndex(Inputs::A), 1, "First addend bit."},
          {"b", PortDirection::Input, busIndex(Inputs::B), 1, "Second addend bit."},
          {"cin", PortDirection::Input, busIndex(Inputs::Cin), 1,
           "Carry bit added to the two addends."},
          {"sum", PortDirection::Output, busIndex(Outputs::Sum), 1,
           "Sum modulo the data width."},
          {"cout", PortDirection::Output, busIndex(Outputs::Cout), 1,
           "Carry out of the most-significant bit."}};
}

std::vector<PortDescription> AdderNBits::portDescriptions() const
{
  const auto width = static_cast<unsigned int>(getPropertyValue<int>("size").value());
  return {{"a", PortDirection::Input, busIndex(Inputs::A), width,
           "First addend, least-significant bit first."},
          {"b", PortDirection::Input, busIndex(Inputs::B), width,
           "Second addend, least-significant bit first."},
          {"sum", PortDirection::Output, busIndex(Outputs::Sum), width,
           "Sum modulo the data width."},
          {"cout", PortDirection::Output, busIndex(Outputs::Cout), 1,
           "Carry out of the most-significant bit."}};
}

std::vector<PortDescription> Shifter::portDescriptions() const
{
  const auto width = static_cast<unsigned int>(getPropertyValue<int>("size").value());
  return {
      {"value", PortDirection::Input, busIndex(Inputs::Value), width, "Value to shift."},
      {"amount", PortDirection::Input, busIndex(Inputs::Amount),
       static_cast<unsigned int>(getPropertyValue<int>("amountSize").value()),
       "Unsigned shift distance; distances at least the value width discard all original "
       "bits."},
      {"result", PortDirection::Output, busIndex(Outputs::Result), width,
       "Fixed-width shifted value; signed right shifts fill vacated bits with the input "
       "sign."}};
}

std::vector<PortDescription> Multiplier::portDescriptions() const
{
  const auto width = static_cast<unsigned int>(getPropertyValue<int>("size").value());
  return {{"a", PortDirection::Input, busIndex(Inputs::A), width,
           "First factor, interpreted according to signed."},
          {"b", PortDirection::Input, busIndex(Inputs::B), width,
           "Second factor, interpreted according to signed."},
          {"product", PortDirection::Output, busIndex(Outputs::Product), width,
           "Least-significant data-width bits of the product."}};
}

std::vector<PortDescription> Divider::portDescriptions() const
{
  const auto width = static_cast<unsigned int>(getPropertyValue<int>("size").value());
  return {{"a", PortDirection::Input, busIndex(Inputs::A), width,
           "Dividend, interpreted according to signed."},
          {"b", PortDirection::Input, busIndex(Inputs::B), width,
           "Divisor; zero produces UNKNOWN quotient and remainder."},
          {"div", PortDirection::Output, busIndex(Outputs::Div), width,
           "Quotient truncated toward zero."},
          {"mod", PortDirection::Output, busIndex(Outputs::Mod), width,
           "Remainder with the dividend sign."}};
}

std::vector<PortDescription> Comparator::portDescriptions() const
{
  const auto width = static_cast<unsigned int>(getPropertyValue<int>("size").value());
  return {
      {"a", PortDirection::Input, 0, width, "Left operand of the selected relation."},
      {"b", PortDirection::Input, 1, width, "Right operand of the selected relation."},
      {"o", PortDirection::Output, 0, 1, "HIGH when the selected comparison is true."}};
}

}  // namespace SILICON::extra
