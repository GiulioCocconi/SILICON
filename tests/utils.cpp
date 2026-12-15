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

#include "tests.hpp"
#include <core/circuit.hpp>
#include <core/simulator.hpp>
#include <extraComponents/utils.hpp>

using namespace SILICON::core;
using namespace SILICON::extra;
using namespace SILICON::simulation;
using namespace SILICON::waveform;

TEST(UtilsTest, WireMergerCase)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::HIGH);

  auto bus = Bus(2);

  auto      wm   = std::make_shared<WireMerger>(std::vector<Bus>{{a}, {b}}, bus);
  auto      circ = std::make_shared<Circuit>(Component_set{wm});
  Simulator sim(circ);
  sim.run(20);

  sim.setBus(Bus{a}, valueFor(Bus{a}, 1));
  sim.run(20);

  EXPECT_EQ(bus.getCurrentValue(), valueFor(bus, 3));
}

TEST(UtilsTest, WireMergerSimulatesConstructorSuppliedWideOutput)
{
  const Bus input(4);
  const Bus output(4);

  auto merger = std::make_shared<WireMerger>(
      std::vector<Bus>{{input[0]}, {input[1]}, {input[2]}, {input[3]}}, output);

  EXPECT_EQ(merger->getPropertyValue<int>("size"), 4);
  ASSERT_EQ(merger->outputBuses()[0], output);

  auto      circuit = std::make_shared<Circuit>(Component_set{merger});
  Simulator sim(circuit);

  sim.setBus(input, valueFor(input, 13));  // 0b1101
  sim.run(20);

  EXPECT_EQ(output.getCurrentValue(), valueFor(output, 13));
}

TEST(UtilsTest, WireMergerEditorInputsAcceptSingleBitConnections)
{
  auto merger = std::make_shared<WireMerger>(std::vector<Bus>{}, Bus());

  for (const int size : {2, 4}) {
    merger->setProperty("size", size);
    merger->clearWires();
    ASSERT_EQ(merger->inputBuses().size(), size);
    for (int bit = 0; bit < size; ++bit) {
      EXPECT_EQ(merger->inputBuses()[bit].size(), 1);
      EXPECT_NO_THROW(merger->setInput(bit, Bus(1), true));
      EXPECT_THROW(merger->setInput(bit, Bus(2), true), std::runtime_error);
    }
    EXPECT_EQ(merger->outputBuses()[0].size(), size);
  }
}

TEST(UtilsTest, WireMergerInitializesEmptyInputWidths)
{
  WireMerger merger(std::vector<Bus>(2), Bus(2));

  for (unsigned int bit = 0; bit < 2; ++bit) {
    EXPECT_EQ(merger.inputBuses()[bit].size(), 1);
    EXPECT_NO_THROW(merger.setInput(bit, Bus(1), true));
  }
}

TEST(UtilsTest, WireMergerDistinguishesFloatingAndMissingInputs)
{
  for (const bool clearWires : {false, true}) {
    auto merger = std::make_shared<WireMerger>(std::vector<Bus>{}, Bus());
    if (clearWires)
      merger->clearWires();

    const Bus input{std::make_shared<Wire>(State::UNKNOWN)};
    merger->setInput(1, input, true);
    const Bus output(2);
    merger->setOutput(0, output);

    auto      circuit = std::make_shared<Circuit>(Component_set{merger});
    Simulator sim(circuit);
    sim.run(20);

    EXPECT_EQ(output[0]->getCurrentState(),
              clearWires ? State::UNKNOWN : State::HIGH_IMPEDANCE);
    EXPECT_EQ(output[1]->getCurrentState(), State::UNKNOWN);
  }
}

TEST(UtilsTest, WireSplitterSimulatesConstructorSuppliedWideInput)
{
  const Bus              input(4);
  const std::vector<Bus> outputs{Bus(1), Bus(1), Bus(1), Bus(1)};
  auto                   splitter = std::make_shared<WireSplitter>(input, outputs);

  EXPECT_EQ(splitter->getPropertyValue<int>("size"), 4);
  ASSERT_EQ(splitter->inputBuses()[0], input);
  ASSERT_EQ(splitter->outputBuses(), outputs);

  auto      circuit = std::make_shared<Circuit>(Component_set{splitter});
  Simulator sim(circuit);
  sim.setBus(input, valueFor(input, 13));  // 0b1101
  sim.run(20);

  for (unsigned int bit = 0; bit < outputs.size(); ++bit)
    EXPECT_EQ(outputs[bit][0]->getCurrentState(), input[bit]->getCurrentState());
}

TEST(UtilsTest, WireSplitterEditorOutputsCarryIndependentBits)
{
  for (const int size : {2, 4}) {
    auto splitter = std::make_shared<WireSplitter>(Bus(), std::vector<Bus>{});
    splitter->setProperty("size", size);
    const Bus input(size);
    splitter->setInput(0, input, true);
    EXPECT_THROW(splitter->setInput(0, Bus(1), true), std::runtime_error);
    ASSERT_EQ(splitter->outputBuses().size(), size);

    auto      circuit = std::make_shared<Circuit>(Component_set{splitter});
    Simulator sim(circuit);
    sim.setBus(input, valueFor(input, 2));
    sim.run(20);

    for (int bit = 0; bit < size; ++bit) {
      ASSERT_EQ(splitter->outputBuses()[bit].size(), 1);
      EXPECT_EQ(splitter->outputBuses()[bit][0]->getCurrentState(),
                bit == 1 ? State::HIGH : State::LOW);
    }
  }
}

TEST(UtilsTest, GroupedPortsValidateConfigurationWithoutLosingConnections)
{
  WireSplitter splitter;
  splitter.setProperty("size", 8);
  splitter.setProperty("slices", std::string("0:4,4:4,2:4"));
  splitter.setSize(8);
  const auto outputs = splitter.outputBuses();
  EXPECT_THROW(splitter.setProperty("slices", std::string("7:2")), std::invalid_argument);
  EXPECT_THROW(splitter.setProperty("slices", std::string("0:0")), std::invalid_argument);
  EXPECT_THROW(splitter.setProperty("slices", std::string("0:4,")),
               std::invalid_argument);
  EXPECT_THROW(splitter.setProperty("size", 4), std::invalid_argument);
  EXPECT_EQ(splitter.outputBuses(), outputs);
  splitter.setSize(8);
  EXPECT_EQ(splitter.outputBuses(), outputs);

  WireMerger merger;
  merger.setProperty("size", 8);
  merger.setProperty("widths", std::string("4,4"));
  merger.setSize(8);
  const auto inputs = merger.inputBuses();
  EXPECT_THROW(merger.setProperty("widths", std::string("4,3")), std::invalid_argument);
  EXPECT_THROW(merger.setProperty("widths", std::string("0,8")), std::invalid_argument);
  EXPECT_THROW(merger.setProperty("widths", std::string("4,4,")), std::invalid_argument);
  EXPECT_THROW(merger.setProperty("size", 4), std::invalid_argument);
  EXPECT_EQ(merger.inputBuses(), inputs);
  merger.setSize(8);
  EXPECT_EQ(merger.inputBuses(), inputs);
}
