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
#include <core/flipflops.hpp>
#include <core/io.hpp>
#include <core/simulator.hpp>

#include <functional>
#include <limits>
#include <string>
#include <tuple>
#include <utility>

using namespace SILICON::core;
using namespace SILICON::simulation;
using namespace SILICON::waveform;

namespace {
void expectBusStates(const Bus& bus, std::initializer_list<State> expected)
{
  ASSERT_EQ(bus.size(), expected.size());

  size_t index = 0;
  for (const State state : expected) {
    EXPECT_EQ(bus[index]->getCurrentState(), state) << "Bit " << index;
    ++index;
  }
}

class StringListPropertyTestComponent : public Component {
public:
  explicit StringListPropertyTestComponent(std::string defaultValue = "DOWN")
    : Component({}, {})
  {
    defineStringListProperty("orientation", std::move(defaultValue),
                             {"UP", "DOWN", "LEFT", "RIGHT"});
  }

  std::string_view typeName() const override { return "StringListPropertyTest"; }
  void             simulate(Simulator& sim) override {}
};

class DefaultedInputTestComponent : public Component {
public:
  DefaultedInputTestComponent() : Component({Bus{Wire_ptr{}}}, {})
  {
    defineUnconnectedInputDefault(0, State::HIGH);
  }

  [[nodiscard]] State readInput() const { return inputState(0); }
  std::string_view    typeName() const override { return "DefaultedInputTest"; }
  void                simulate(Simulator&) override {}
};

class CountingNotGate : public NotGate {
public:
  using NotGate::NotGate;

  int simulateCount = 0;

  void simulate(Simulator& sim) override
  {
    ++simulateCount;
    NotGate::simulate(sim);
  }
};

class ContextRecordingComponent : public Component {
public:
  struct Record {
    bool                              initialEvaluation = false;
    std::vector<Bus>                  changedBuses;
    std::vector<std::optional<State>> previousInputStates;
    std::vector<bool>                 changedInputs;
    std::vector<Simulator::EdgeType>  inputEdges;
  };

  explicit ContextRecordingComponent(Bus input) : Component({std::move(input)}, {}) {}

  std::string_view typeName() const override { return "ContextRecording"; }

  void simulate(Simulator&) override { ++legacyCallCount; }

  void simulate(Simulator&, const Context& context) override
  {
    Record record;
    record.initialEvaluation = context.initialEvaluation;
    record.changedBuses      = {context.changedBuses.begin(), context.changedBuses.end()};
    for (const auto& wire : inputs[0]) {
      record.previousInputStates.push_back(context.previousState(wire));
      record.changedInputs.push_back(context.changed(wire));
      record.inputEdges.push_back(Simulator::edgeType(context, wire));
    }
    records.push_back(std::move(record));
  }

  int                 legacyCallCount = 0;
  std::vector<Record> records;
};

class DeltaCycleTestComponent : public Component {
public:
  using Action = std::function<void(Simulator&, DeltaCycleTestComponent&)>;

  DeltaCycleTestComponent(std::vector<Bus> inputs, std::vector<Bus> outputs,
                          Action action)
    : Component(std::move(inputs), std::move(outputs)), action(std::move(action))
  {
  }

  std::string_view typeName() const override { return "DeltaCycleTest"; }
  void             simulate(Simulator& sim) override { action(sim, *this); }

private:
  Action action;
};
}  // namespace

TEST(SimulatorTest, CyclicComponentsReadOneSnapshotPerDeltaCycle)
{
  auto x = std::make_shared<Wire>(State::LOW);
  auto y = std::make_shared<Wire>(State::HIGH);

  std::vector<std::pair<State, State>> xReads;
  std::vector<State>                   yReads;
  auto xDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{x}, Bus{y}}, std::vector<Bus>{Bus{x}},
      [&](Simulator& sim, DeltaCycleTestComponent& self) {
        const auto oldX = x->getCurrentState();
        const auto oldY = y->getCurrentState();
        xReads.emplace_back(oldX, oldY);
        sim.updateWire(x, oldX || oldY, 0, self.weak_from_this());
      });
  auto yDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{x}}, std::vector<Bus>{Bus{y}},
      [&](Simulator& sim, DeltaCycleTestComponent& self) {
        const auto oldX = x->getCurrentState();
        yReads.push_back(oldX);
        sim.updateWire(y, oldX, 0, self.weak_from_this());
      });

  auto      circuit = std::make_shared<Circuit>(Component_set{xDriver, yDriver}, false);
  Simulator simulator(circuit);

  // x' = x OR y and y' = x: the first commit must be (HIGH, LOW), no matter
  // which component the execution plan visits first.
  ASSERT_EQ(xReads.size(), 3);
  ASSERT_EQ(yReads.size(), 3);
  EXPECT_EQ(xReads[0], (std::pair{State::LOW, State::HIGH}));
  EXPECT_EQ(yReads[0], State::LOW);
  EXPECT_EQ(xReads[1], (std::pair{State::HIGH, State::LOW}));
  EXPECT_EQ(yReads[1], State::HIGH);
  EXPECT_EQ(x->getCurrentState(), State::HIGH);
  EXPECT_EQ(y->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, ZeroDelayNorFeedbackReachesDeltaLimitAfterInputToggles)
{
  auto input    = std::make_shared<Wire>(State::LOW);
  auto feedback = std::make_shared<Wire>(State::UNKNOWN);
  auto gate = std::make_shared<NorGate>(std::vector<Wire_ptr>{input, feedback}, feedback);
  gate->setProperty("delay", 0);
  auto      circuit = std::make_shared<Circuit>(Component_set{gate}, false);
  Simulator simulator(circuit);

  // UNKNOWN is a fixed point until the asserted input initializes the feedback.
  EXPECT_EQ(feedback->getCurrentState(), State::UNKNOWN);
  ASSERT_EQ(simulator.setBus(Bus{input}, BusValue{State::HIGH}),
            Simulator::RunResult::Completed);
  EXPECT_EQ(feedback->getCurrentState(), State::LOW);

  // Releasing the input makes this zero-delay self-loop alternate indefinitely.
  try {
    simulator.setBus(Bus{input}, BusValue{State::LOW});
    FAIL() << "Zero-delay NOR feedback must reach the delta cycle limit";
  } catch (const std::runtime_error& error) {
    EXPECT_STREQ(error.what(),
                 "Delta cycle limit exceeded! Unstable zero-delay loop detected.");
  }
  EXPECT_EQ(simulator.getCurrentTime(), 0);
}

TEST(SimulatorTest, IndependentCyclicStepsKeepSeparateStagingBuffers)
{
  auto x = std::make_shared<Wire>(State::LOW);
  auto y = std::make_shared<Wire>(State::HIGH);
  auto u = std::make_shared<Wire>(State::HIGH);
  auto v = std::make_shared<Wire>(State::LOW);

  auto xDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{y}}, std::vector<Bus>{Bus{x}},
      [x, y](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(x, y->getCurrentState(), 0, self.weak_from_this());
      });
  auto yDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{x}}, std::vector<Bus>{Bus{y}},
      [x, y](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(y, x->getCurrentState() || y->getCurrentState(), 0,
                       self.weak_from_this());
      });
  auto uDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{v}}, std::vector<Bus>{Bus{u}},
      [u, v](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(u, v->getCurrentState(), 0, self.weak_from_this());
      });
  auto vDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{u}}, std::vector<Bus>{Bus{v}},
      [u, v](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(v, u->getCurrentState() && v->getCurrentState(), 0,
                       self.weak_from_this());
      });

  auto circuit =
      std::make_shared<Circuit>(Component_set{xDriver, yDriver, uDriver, vDriver}, false);
  Simulator simulator(circuit);

  EXPECT_EQ(x->getCurrentState(), State::HIGH);
  EXPECT_EQ(y->getCurrentState(), State::HIGH);
  EXPECT_EQ(u->getCurrentState(), State::LOW);
  EXPECT_EQ(v->getCurrentState(), State::LOW);
}

TEST(SimulatorTest, CancelledCyclicPassDiscardsStagedWrites)
{
  auto trigger = std::make_shared<Wire>(State::LOW);
  auto x       = std::make_shared<Wire>(State::LOW);
  auto y       = std::make_shared<Wire>(State::LOW);
  int  writes  = 0;

  auto xDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{trigger}, Bus{y}}, std::vector<Bus>{Bus{x}},
      [&](Simulator& sim, DeltaCycleTestComponent& self) {
        if (trigger->getCurrentState() == State::HIGH) {
          ++writes;
          sim.updateWire(x, State::HIGH, 0, self.weak_from_this());
        }
      });
  auto yDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{x}}, std::vector<Bus>{Bus{y}},
      [&](Simulator& sim, DeltaCycleTestComponent& self) {
        if (trigger->getCurrentState() == State::HIGH) {
          ++writes;
          sim.updateWire(y, State::HIGH, 0, self.weak_from_this());
        }
      });

  auto      circuit = std::make_shared<Circuit>(Component_set{xDriver, yDriver}, false);
  Simulator simulator(circuit);
  EXPECT_EQ(
      simulator.setBus(Bus{trigger}, BusValue{State::HIGH}, [&]() { return writes > 0; }),
      Simulator::RunResult::Cancelled);
  EXPECT_EQ(x->getCurrentState(), State::LOW);
  EXPECT_EQ(y->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{trigger}, BusValue{State::LOW}),
            Simulator::RunResult::Completed);
  EXPECT_EQ(x->getCurrentState(), State::LOW);
  EXPECT_EQ(simulator.setBus(Bus{trigger}, BusValue{State::HIGH}),
            Simulator::RunResult::Completed);
  EXPECT_EQ(x->getCurrentState(), State::HIGH);
  EXPECT_EQ(y->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, CyclicConflictingDriversResolveToUnknown)
{
  auto x = std::make_shared<Wire>(State::LOW);
  auto y = std::make_shared<Wire>(State::LOW);

  auto first = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{y}}, std::vector<Bus>{Bus{x}},
      [x](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(x, State::HIGH, 0, self.weak_from_this());
      });
  auto second = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{x}}, std::vector<Bus>{Bus{x}, Bus{y}},
      [x, y](Simulator& sim, DeltaCycleTestComponent& self) {
        // This write equals the initial value, but still conflicts with first.
        sim.updateWire(x, State::LOW, 0, self.weak_from_this());
        sim.updateWire(y, State::HIGH, 0, self.weak_from_this());
      });

  x->forceSetCurrentState(State::LOW, second);
  auto      circuit = std::make_shared<Circuit>(Component_set{first, second}, false);
  Simulator simulator(circuit);

  EXPECT_EQ(x->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(y->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, RepeatedCyclicWritesByOneSourceKeepItsLastValue)
{
  auto x = std::make_shared<Wire>(State::LOW);
  auto y = std::make_shared<Wire>(State::LOW);

  auto xDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{y}}, std::vector<Bus>{Bus{x}},
      [x](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(x, State::LOW, 0, self.weak_from_this());
        sim.updateWire(x, State::HIGH, 0, self.weak_from_this());
      });
  auto yDriver = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{x}}, std::vector<Bus>{Bus{y}},
      [x, y](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(y, x->getCurrentState(), 0, self.weak_from_this());
      });

  auto      circuit = std::make_shared<Circuit>(Component_set{xDriver, yDriver}, false);
  Simulator simulator(circuit);
  EXPECT_EQ(x->getCurrentState(), State::HIGH);
  EXPECT_EQ(y->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, PositiveDelayInsideSccUsesEventQueue)
{
  auto x = std::make_shared<Wire>(State::LOW);
  auto y = std::make_shared<Wire>(State::LOW);

  auto immediate = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{y}}, std::vector<Bus>{Bus{x}},
      [x, y](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(x, !y->getCurrentState(), 0, self.weak_from_this());
      });
  auto delayed = std::make_shared<DeltaCycleTestComponent>(
      std::vector<Bus>{Bus{x}}, std::vector<Bus>{Bus{y}},
      [x, y](Simulator& sim, DeltaCycleTestComponent& self) {
        sim.updateWire(y, x->getCurrentState(), 5, self.weak_from_this());
      });

  auto      circuit = std::make_shared<Circuit>(Component_set{immediate, delayed}, false);
  Simulator simulator(circuit);
  EXPECT_EQ(x->getCurrentState(), State::HIGH);
  EXPECT_EQ(y->getCurrentState(), State::LOW);
  EXPECT_EQ(simulator.run(4), Simulator::RunResult::Completed);
  EXPECT_EQ(y->getCurrentState(), State::LOW);
  EXPECT_EQ(simulator.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(y->getCurrentState(), State::HIGH);
  EXPECT_EQ(x->getCurrentState(), State::LOW);
}

TEST(ConstantComponentTest, DrivesAndResizesBinaryBusValue)
{
  Bus  output(4);
  auto constant = std::make_shared<ConstantComponent>(output, busValueFromBits("10X1"));
  auto circuit  = std::make_shared<Circuit>(Component_set{constant}, false);

  Simulator simulator(circuit);
  ASSERT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);
  expectBusStates(output, {State::HIGH, State::UNKNOWN, State::LOW, State::HIGH});

  constant->setProperty("size", 6);
  EXPECT_EQ(constant->outputBuses()[0].size(), 6);
  EXPECT_EQ(constant->getPropertyValue<BusValue>("value"), busValueFromBits("0010X1"));
  constant->setProperty("value", BusValue{State::UNKNOWN});
  EXPECT_EQ(constant->getPropertyValue<BusValue>("value"), BusValue(6, State::UNKNOWN));
  EXPECT_THROW(constant->setProperty("value", BusValue{}), std::invalid_argument);
}

TEST(DummyBusInputComponentTest, ResizesValuesWithoutIntegerConversion)
{
  auto input = std::make_shared<DummyBusInputComponent>(Bus(4), "input");

  input->setBusValue(busValueFromBits("1"));
  EXPECT_EQ(input->outputBuses()[0].getCurrentValue(), busValueFromBits("0001"));

  input->setProperty("size", 70);
  const BusValue wide(70, State::HIGH);
  input->setBusValue(wide);
  EXPECT_EQ(input->outputBuses()[0].getCurrentValue(), wide);
}

TEST(BusValueArithmeticTest, AddsKnownAndFourStateValues)
{
  EXPECT_EQ(busValueFromBits("0011") + busValueFromBits("0101"),
            busValueFromBits("01000"));
  EXPECT_EQ(busValueFromBits("1111") + busValueFromBits("0001"),
            busValueFromBits("10000"));
  EXPECT_EQ(busValueFromBits("11") + busValueFromBits("0001"), busValueFromBits("00100"));

  EXPECT_EQ(BusValue{State::UNKNOWN} + BusValue{State::LOW}, busValueFromBits("0X"));
  EXPECT_EQ(BusValue{State::HIGH_IMPEDANCE} + BusValue{State::LOW},
            busValueFromBits("0X"));
}

TEST(BusValueArithmeticTest, TwosComplementUsesFourStateOperators)
{
  EXPECT_EQ(twosComplement(busValueFromBits("0010")), busValueFromBits("1110"));
  EXPECT_EQ(twosComplement(BusValue{State::UNKNOWN}), BusValue{State::UNKNOWN});
  EXPECT_EQ(twosComplement(BusValue{State::HIGH_IMPEDANCE}), BusValue{State::UNKNOWN});
  EXPECT_EQ(twosComplement(busValueFromBits("0X")), busValueFromBits("XX"));
  EXPECT_EQ(twosComplement(busValueFromBits("0Z")), busValueFromBits("XX"));
}

TEST(BusValueArithmeticTest, DivisionPreservesOperandWidths)
{
  const auto expectDivision = [](const std::string& dividend, const std::string& divisor,
                                 const std::string& quotient,
                                 const std::string& remainder) {
    const auto [actualQuotient, actualRemainder] =
        divide(busValueFromBits(dividend), busValueFromBits(divisor));
    EXPECT_EQ(actualQuotient, busValueFromBits(quotient));
    EXPECT_EQ(actualRemainder, busValueFromBits(remainder));
  };

  expectDivision("001101", "011", "000100", "001");
  expectDivision("11", "00101", "00", "00011");
  expectDivision("0000", "1", "0000", "0");
  expectDivision("1111", "1", "1111", "0");
  expectDivision("1111", "0011", "0101", "0000");
  expectDivision("1", "1", "1", "0");
}

TEST(BusValueArithmeticTest, DivisionSupportsArbitraryPrecision)
{
  const BigInt divisor   = (BigInt{1} << 100) + 3;
  const BigInt quotient  = (BigInt{1} << 130) + 5;
  const BigInt remainder = (BigInt{1} << 80) + 7;
  const BigInt dividend  = divisor * quotient + remainder;

  const auto [actualQuotient, actualRemainder] =
      divide(busValueFromInteger(dividend, 256), busValueFromInteger(divisor, 128));
  EXPECT_EQ(actualQuotient, busValueFromInteger(quotient, 256));
  EXPECT_EQ(actualRemainder, busValueFromInteger(remainder, 128));
}

TEST(BusValueArithmeticTest, DivisionPropagatesNonBinaryOperands)
{
  for (const auto& [dividend, divisor, state] :
       {std::tuple{"00X1", "01", State::UNKNOWN},
        std::tuple{"0011", "0X", State::UNKNOWN},
        std::tuple{"00Z1", "0X", State::UNKNOWN},
        std::tuple{"00X1", "0Z", State::UNKNOWN}}) {
    const auto a                     = busValueFromBits(dividend);
    const auto b                     = busValueFromBits(divisor);
    const auto [quotient, remainder] = divide(a, b);
    EXPECT_EQ(quotient, BusValue(a.size(), state));
    EXPECT_EQ(remainder, BusValue(b.size(), state));
  }
}

TEST(BusValueArithmeticTest, DivisionRejectsEmptyOperandsAndZeroDivisors)
{
  const auto one = busValueFromBits("1");
  EXPECT_THROW((void)(divide(BusValue{}, one)), std::invalid_argument);
  EXPECT_THROW((void)(divide(one, BusValue{})), std::invalid_argument);
  EXPECT_THROW((void)(divide(BusValue{}, BusValue{})), std::invalid_argument);
  EXPECT_THROW((void)(divide(one, busValueFromBits("0000"))), std::invalid_argument);
  EXPECT_THROW((void)(divide(busValueFromBits("X"), busValueFromBits("0"))),
               std::invalid_argument);
  EXPECT_THROW((void)(divide(busValueFromBits("Z"), busValueFromBits("0"))),
               std::invalid_argument);
}

TEST(LogicTest, And)
{
  auto a = std::make_shared<Wire>(State::UNKNOWN);
  auto b = std::make_shared<Wire>(State::UNKNOWN);
  auto o = std::make_shared<Wire>();

  auto      g    = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  auto      circ = std::make_shared<Circuit>(Component_set{g});
  Simulator sim(circ);
  sim.run(20);  // Process initial zero-delay and gate evaluations

  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN)
      << "AND(UNKNOWN, UNKNOWN) = " << to_str(o->getCurrentState());

  // Using simulateBus to evaluate the upstream cone for non-standard states
  b->forceSetCurrentState(State::HIGH);
  sim.simulateBus(Bus{o});
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN)
      << "AND(UNKNOWN, HIGH) = " << to_str(o->getCurrentState());

  b->forceSetCurrentState(State::LOW);
  sim.simulateBus(Bus{o});
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW)
      << "AND(UNKNOWN, LOW) = " << to_str(o->getCurrentState());

  // Using setBus to reactively propagate inputs through the forward subgraph
  sim.setBus(Bus{a}, valueFor(Bus{a}, 0));  // LOW
  sim.setBus(Bus{b}, valueFor(Bus{b}, 0));  // LOW
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW)
      << "AND(LOW, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{a}, valueFor(Bus{a}, 1));  // HIGH
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW)
      << "AND(HIGH, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{b}, valueFor(Bus{b}, 1));  // HIGH
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::HIGH)
      << "AND(HIGH, HIGH) = " << to_str(o->getCurrentState());
}

TEST(SimulatorTest, CancelledRunCanResumePendingEvents)
{
  auto a = std::make_shared<Wire>(State::HIGH);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto o = std::make_shared<Wire>();

  auto       gate    = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  auto       circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator  simulator(circuit);
  const auto stateBeforeCancellation = o->getCurrentState();

  EXPECT_EQ(simulator.run(20, []() { return true; }), Simulator::RunResult::Cancelled);
  EXPECT_EQ(o->getCurrentState(), stateBeforeCancellation);

  EXPECT_EQ(simulator.run(20), Simulator::RunResult::Completed);
  EXPECT_EQ(o->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, CancellationStopsBusPropagation)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto o = std::make_shared<Wire>();

  auto      gate    = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{a}, valueFor(Bus{a}, 1), []() { return true; }),
            Simulator::RunResult::Cancelled);
  EXPECT_EQ(a->getCurrentState(), State::LOW);
}

TEST(SimulatorTest, PassesSimulationContextToComponents)
{
  auto lowBit  = std::make_shared<Wire>(State::LOW);
  auto highBit = std::make_shared<Wire>(State::LOW);
  Bus  input{lowBit, highBit};

  auto      recorder = std::make_shared<ContextRecordingComponent>(input);
  auto      circuit  = std::make_shared<Circuit>(Component_set{recorder});
  Simulator simulator(circuit);

  ASSERT_EQ(recorder->records.size(), 1);
  EXPECT_TRUE(recorder->records[0].initialEvaluation);
  EXPECT_TRUE(recorder->records[0].changedBuses.empty());
  EXPECT_EQ(recorder->legacyCallCount, 0);

  EXPECT_EQ(simulator.setBus(input, valueFor(input, 1)), Simulator::RunResult::Completed);

  ASSERT_EQ(recorder->records.size(), 2);
  EXPECT_FALSE(recorder->records[1].initialEvaluation);
  ASSERT_EQ(recorder->records[1].changedBuses.size(), 1);
  ASSERT_EQ(recorder->records[1].changedBuses[0].size(), 2);
  EXPECT_EQ(recorder->records[1].changedBuses[0][0], lowBit);
  EXPECT_EQ(recorder->records[1].changedBuses[0][1], highBit);
  ASSERT_EQ(recorder->records[1].previousInputStates.size(), 2);
  ASSERT_TRUE(recorder->records[1].previousInputStates[0].has_value());
  ASSERT_TRUE(recorder->records[1].previousInputStates[1].has_value());
  EXPECT_EQ(*recorder->records[1].previousInputStates[0], State::LOW);
  EXPECT_EQ(*recorder->records[1].previousInputStates[1], State::LOW);
  EXPECT_EQ(recorder->records[1].changedInputs, (std::vector<bool>{true, false}));
  EXPECT_EQ(recorder->records[1].inputEdges,
            (std::vector<Simulator::EdgeType>{Simulator::EdgeType::RISE,
                                              Simulator::EdgeType::NO_CHANGE}));

  EXPECT_EQ(simulator.setBus(input, valueFor(input, 0)), Simulator::RunResult::Completed);

  ASSERT_EQ(recorder->records.size(), 3);
  EXPECT_EQ(recorder->records[2].inputEdges,
            (std::vector<Simulator::EdgeType>{Simulator::EdgeType::FALL,
                                              Simulator::EdgeType::NO_CHANGE}));
}

TEST(SimulatorTest, DelayedEventBatchCapturesPreviousStateBeforeApplyingEvents)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto x = std::make_shared<Wire>(State::UNKNOWN);
  auto y = std::make_shared<Wire>(State::UNKNOWN);

  auto xDriver = std::make_shared<NotGate>(a, x);
  auto yDriver = std::make_shared<NotGate>(b, y);
  xDriver->setProperty("delay", 5);
  yDriver->setProperty("delay", 5);

  auto recorder = std::make_shared<ContextRecordingComponent>(Bus{x, y});
  auto circuit  = std::make_shared<Circuit>(Component_set{xDriver, yDriver, recorder});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.run(5), Simulator::RunResult::Completed);

  ASSERT_GE(recorder->records.size(), 2);
  const auto& delayedRecord = recorder->records.back();
  EXPECT_FALSE(delayedRecord.initialEvaluation);
  ASSERT_EQ(delayedRecord.previousInputStates.size(), 2);
  ASSERT_TRUE(delayedRecord.previousInputStates[0].has_value());
  ASSERT_TRUE(delayedRecord.previousInputStates[1].has_value());
  EXPECT_EQ(*delayedRecord.previousInputStates[0], State::UNKNOWN);
  EXPECT_EQ(*delayedRecord.previousInputStates[1], State::UNKNOWN);
  EXPECT_EQ(delayedRecord.changedInputs, (std::vector<bool>{true, true}));
  EXPECT_EQ(delayedRecord.inputEdges,
            (std::vector<Simulator::EdgeType>{Simulator::EdgeType::UNKNOWN,
                                              Simulator::EdgeType::UNKNOWN}));
  EXPECT_EQ(x->getCurrentState(), State::HIGH);
  EXPECT_EQ(y->getCurrentState(), State::LOW);
}

TEST(SimulatorTest, SimulatesInternalInputWaveform)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::LOW);
  auto o = std::make_shared<Wire>();

  auto      gate    = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  const std::vector<Sample> inputSnapshots{
      {0, {busValueFromBits("0"), busValueFromBits("0")}},
      {3, {busValueFromBits("1"), busValueFromBits("1")}},
  };
  const std::vector<Simulator::WaveformInputDriver> inputDrivers{
      {Bus{a}, {}},
      {Bus{b}, {}},
  };

  EXPECT_EQ(simulator.simulateWaveform(10, inputSnapshots, inputDrivers),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.getCurrentTime(), 10);
  EXPECT_EQ(o->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, WaveformInputSampleCapturesPreviousWireStates)
{
  auto lowBit  = std::make_shared<Wire>(State::LOW);
  auto highBit = std::make_shared<Wire>(State::LOW);
  Bus  input{lowBit, highBit};

  auto      recorder = std::make_shared<ContextRecordingComponent>(input);
  auto      circuit  = std::make_shared<Circuit>(Component_set{recorder});
  Simulator simulator(circuit);

  const std::vector<Sample> inputSnapshots{{0, {busValueFromBits("01")}}};
  const std::vector<Simulator::WaveformInputDriver> inputDrivers{{input, {}}};

  EXPECT_EQ(simulator.simulateWaveform(1, inputSnapshots, inputDrivers),
            Simulator::RunResult::Completed);

  ASSERT_EQ(recorder->records.size(), 2);
  const auto& sampleRecord = recorder->records[1];
  EXPECT_FALSE(sampleRecord.initialEvaluation);
  ASSERT_EQ(sampleRecord.previousInputStates.size(), 2);
  ASSERT_TRUE(sampleRecord.previousInputStates[0].has_value());
  ASSERT_TRUE(sampleRecord.previousInputStates[1].has_value());
  EXPECT_EQ(*sampleRecord.previousInputStates[0], State::LOW);
  EXPECT_EQ(*sampleRecord.previousInputStates[1], State::LOW);
  EXPECT_EQ(sampleRecord.changedInputs, (std::vector<bool>{true, false}));
  EXPECT_EQ(sampleRecord.inputEdges,
            (std::vector<Simulator::EdgeType>{Simulator::EdgeType::RISE,
                                              Simulator::EdgeType::NO_CHANGE}));
}

TEST(SimulatorTest, WaveformDoesNotPropagateWhenNormalizedValueIsUnchanged)
{
  auto lowBit  = std::make_shared<Wire>(State::HIGH);
  auto highBit = std::make_shared<Wire>(State::LOW);
  Bus  input{lowBit, highBit};

  auto      recorder = std::make_shared<ContextRecordingComponent>(input);
  auto      circuit  = std::make_shared<Circuit>(Component_set{recorder});
  Simulator simulator(circuit);
  ASSERT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);
  const auto recordsBeforeSample = recorder->records.size();

  const std::vector<Sample> inputSnapshots{{0, {busValueFromBits("1")}}};
  const std::vector<Simulator::WaveformInputDriver> inputDrivers{{input, {}}};

  EXPECT_EQ(simulator.simulateWaveform(1, inputSnapshots, inputDrivers),
            Simulator::RunResult::Completed);
  EXPECT_EQ(recorder->records.size(), recordsBeforeSample);
  EXPECT_EQ(input.getCurrentValue(), busValueFromBits("01"));
}

TEST(SimulatorTest, UpdateBusRequiresExactWidthForImmediateAndDelayedValues)
{
  Bus       bus(3);
  auto      circuit = std::make_shared<Circuit>();
  Simulator simulator(circuit);

  EXPECT_THROW(simulator.updateBus(bus, busValueFromBits("1"), 0, {}),
               std::invalid_argument);

  simulator.updateBus(bus, busValueFromBits("001"), 0, {});
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("001"));

  EXPECT_THROW(simulator.updateBus(bus, busValueFromBits("10"), 3, {}),
               std::invalid_argument);

  simulator.updateBus(bus, busValueFromBits("010"), 3, {});
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("001"));
  EXPECT_EQ(simulator.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("001"));
  EXPECT_EQ(simulator.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("010"));
}

TEST(SimulatorTest, DelayedGateRejectsShortInputPulse)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto o = std::make_shared<Wire>(State::LOW);

  auto gate = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  gate->setProperty("delay", 10);

  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{a}, valueFor(Bus{a}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{a}, valueFor(Bus{a}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(20), Simulator::RunResult::Completed);

  EXPECT_EQ(o->getCurrentState(), State::LOW);
}

TEST(SimulatorTest, DelayedGateReplacesPendingTransition)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto o = std::make_shared<Wire>(State::UNKNOWN);

  auto gate = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  gate->setProperty("delay", 10);

  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{a}, valueFor(Bus{a}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN);

  EXPECT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(o->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, DelayedGateReevaluationDoesNotPostponePendingTransition)
{
  auto input    = std::make_shared<Wire>(State::LOW);
  auto inverted = std::make_shared<Wire>(State::UNKNOWN);
  auto output   = std::make_shared<Wire>(State::UNKNOWN);

  auto notGate = std::make_shared<CountingNotGate>(input, inverted);
  notGate->setProperty("delay", 2);

  auto andGate =
      std::make_shared<AndGate>(std::vector<Wire_ptr>{input, inverted}, output);
  andGate->setProperty("delay", 5);

  auto      circuit = std::make_shared<Circuit>(Component_set{notGate, andGate});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(inverted->getCurrentState(), State::HIGH);
  EXPECT_EQ(output->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notGate->simulateCount, 1);

  EXPECT_EQ(simulator.run(3), Simulator::RunResult::Completed);
  EXPECT_EQ(output->getCurrentState(), State::LOW);
  EXPECT_EQ(notGate->simulateCount, 1);
}

TEST(SimulatorTest, ClockAndDelayedInverseSettleLowAndRejectShortPulses)
{
  auto input    = std::make_shared<Wire>(State::UNKNOWN);
  auto inverted = std::make_shared<Wire>(State::UNKNOWN);
  auto output   = std::make_shared<Wire>(State::UNKNOWN);

  auto clock = std::make_shared<Clock>(input);
  clock->setProperty("initialHigh", false);
  clock->setProperty("lowTime", 5);
  clock->setProperty("highTime", 5);

  auto notGate = std::make_shared<NotGate>(input, inverted);
  notGate->setProperty("delay", 2);
  auto andGate =
      std::make_shared<AndGate>(std::vector<Wire_ptr>{input, inverted}, output);
  andGate->setProperty("delay", 5);

  auto      circuit = std::make_shared<Circuit>(Component_set{clock, notGate, andGate});
  Simulator simulator(circuit);

  ASSERT_EQ(simulator.run(4), Simulator::RunResult::Completed);
  EXPECT_EQ(output->getCurrentState(), State::UNKNOWN);

  // The initial LOW commits at t=5, and subsequent two-unit HIGH pulses
  // must be rejected by the AND gate's five-unit inertial delay.
  for (int time = 5; time <= 35; ++time) {
    ASSERT_EQ(simulator.run(1), Simulator::RunResult::Completed);
    EXPECT_EQ(output->getCurrentState(), State::LOW) << "At time " << time;
  }
}

TEST(SimulatorTest, ForwardPropagationDoesNotRescheduleIndependentDelayedBranch)
{
  auto a1 = std::make_shared<Wire>(State::HIGH);
  auto b1 = std::make_shared<Wire>(State::HIGH);
  auto o1 = std::make_shared<Wire>(State::UNKNOWN);

  auto a2 = std::make_shared<Wire>(State::HIGH);
  auto b2 = std::make_shared<Wire>(State::HIGH);
  auto o2 = std::make_shared<Wire>(State::UNKNOWN);

  auto first = std::make_shared<AndGate>(std::vector<Wire_ptr>{a1, b1}, o1);
  first->setProperty("delay", 10);

  auto second = std::make_shared<AndGate>(std::vector<Wire_ptr>{a2, b2}, o2);
  second->setProperty("delay", 10);

  auto      circuit = std::make_shared<Circuit>(Component_set{first, second});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{a1}, valueFor(Bus{a1}, 0)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(o1->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(o2->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, RunUntilIdlePropagatesThroughLongDelayChain)
{
  auto a = std::make_shared<Wire>(State::HIGH);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto c = std::make_shared<Wire>(State::HIGH);
  auto w = std::make_shared<Wire>(State::UNKNOWN);
  auto o = std::make_shared<Wire>(State::UNKNOWN);

  auto first = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, w);
  first->setProperty("delay", 50);

  auto second = std::make_shared<AndGate>(std::vector<Wire_ptr>{w, c}, o);
  second->setProperty("delay", 50);

  auto      circuit = std::make_shared<Circuit>(Component_set{first, second});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.getCurrentTime(), 100);
  EXPECT_EQ(o->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, RunUntilIdleStopsAtStepLimitForDelayedFeedback)
{
  const auto previousMaxSimulationSteps = Simulator::getMaxSimulationSteps();
  Simulator::setMaxSimulationSteps(3);

  auto wire = std::make_shared<Wire>(State::LOW);
  auto gate = std::make_shared<NotGate>(wire, wire);
  gate->setProperty("delay", 1);

  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.runUntilIdle(), Simulator::RunResult::StepLimitReached);
  EXPECT_EQ(simulator.getCurrentTime(), 3);

  Simulator::setMaxSimulationSteps(previousMaxSimulationSteps);
}

TEST(FlipFlopTest, DFlipFlopCapturesOnPositiveEdge)
{
  auto d      = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);
  EXPECT_EQ(notQ->getCurrentState(), State::HIGH);
}

TEST(FlipFlopTest, DFlipFlopCapturesOnNegativeEdge)
{
  auto d      = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::HIGH);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);
  flipFlop->setProperty("triggerEdge", std::string("NET"));

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);
  EXPECT_EQ(notQ->getCurrentState(), State::HIGH);
}

TEST(FlipFlopTest, EFlipFlopHonorsEnable)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto enable = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<EFlipFlop>(d, enable, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);
  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{enable}, valueFor(Bus{enable}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{enable}, valueFor(Bus{enable}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);
}

TEST(FlipFlopTest, DLatchIsTransparentWhileEnabledAndHoldsWhileDisabled)
{
  auto d      = std::make_shared<Wire>(State::LOW);
  auto enable = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto latch = std::make_shared<DLatch>(d, enable, q, notQ);
  latch->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{latch});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);

  EXPECT_EQ(simulator.setBus(Bus{enable}, valueFor(Bus{enable}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);
  EXPECT_EQ(notQ->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.setBus(Bus{enable}, valueFor(Bus{enable}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);
  EXPECT_EQ(notQ->getCurrentState(), State::HIGH);
}

TEST(FlipFlopTest, DLatchUnknownEnableInvalidatesStoredState)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto enable = std::make_shared<Wire>(State::HIGH);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto latch = std::make_shared<DLatch>(d, enable, q, notQ);
  latch->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{latch});
  Simulator simulator(circuit);
  ASSERT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);
  ASSERT_EQ(q->getCurrentState(), State::HIGH);

  enable->setCurrentState(State::UNKNOWN, {});
  const std::array changedBuses{Bus{enable}};
  latch->simulate(simulator,
                  Context{false, changedBuses, {{enable->getId(), State::HIGH}}});
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);
}

TEST(FlipFlopTest, DLatchPropagationDelayDefersTransparentUpdates)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto enable = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto latch = std::make_shared<DLatch>(d, enable, q, notQ);
  EXPECT_EQ(latch->getPropertyValue<int>("propagationDelay"), 5);
  EXPECT_THROW(latch->setProperty("propagationDelay", -1), std::invalid_argument);

  auto      circuit = std::make_shared<Circuit>(Component_set{latch});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{enable}, valueFor(Bus{enable}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(simulator.run(4), Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(simulator.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);
}

TEST(FlipFlopTest, JKFlipFlopImplementsTruthTable)
{
  auto j      = std::make_shared<Wire>(State::LOW);
  auto k      = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<JKFlipFlop>(j, k, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{j}, valueFor(Bus{j}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{k}, valueFor(Bus{k}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{j}, valueFor(Bus{j}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{k}, valueFor(Bus{k}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{k}, valueFor(Bus{k}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{j}, valueFor(Bus{j}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);
  EXPECT_EQ(notQ->getCurrentState(), State::HIGH);
}

TEST(FlipFlopTest, AsyncClearAndPresetOverrideInputs)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);
  EXPECT_EQ(notQ->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{preset}, valueFor(Bus{preset}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);
}

TEST(FlipFlopTest, UnconnectedAsyncControlsDefaultInactive)
{
  auto d     = std::make_shared<Wire>(State::HIGH);
  auto clock = std::make_shared<Wire>(State::LOW);
  auto q     = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ  = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, Wire_ptr{}, Wire_ptr{}, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);
  EXPECT_EQ(
      flipFlop->unconnectedInputDefault(std::to_underlying(DFlipFlop::Inputs::Clear)),
      State::LOW);
  EXPECT_EQ(
      flipFlop->unconnectedInputDefault(std::to_underlying(DFlipFlop::Inputs::Preset)),
      State::LOW);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);
}

TEST(FlipFlopTest, UnconnectedAsyncControlsRemainInactiveAfterClearingWires)
{
  auto d     = std::make_shared<Wire>(State::HIGH);
  auto clock = std::make_shared<Wire>(State::LOW);
  auto q     = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ  = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(Wire_ptr{}, Wire_ptr{}, Wire_ptr{},
                                              Wire_ptr{}, Wire_ptr{}, Wire_ptr{});
  flipFlop->setProperty("propagationDelay", 0);
  flipFlop->clearWires();
  flipFlop->setInput(std::to_underlying(DFlipFlop::Inputs::D), Bus{d}, true);
  flipFlop->setInput(std::to_underlying(DFlipFlop::Inputs::Clock), Bus{clock}, true);
  flipFlop->setOutput(0, Bus{q});
  flipFlop->setOutput(1, Bus{notQ});

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);
}

TEST(FlipFlopTest, UnknownDataCapturesAsUnknown)
{
  auto d      = std::make_shared<Wire>(State::UNKNOWN);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::LOW);
  auto notQ   = std::make_shared<Wire>(State::HIGH);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);
}

TEST(FlipFlopTest, ZeroPropagationDelayUpdatesImmediately)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);
}

TEST(FlipFlopTest, ZeroDelayChainCapturesFromPreEdgeSnapshot)
{
  auto d      = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);

  auto q0    = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ0 = std::make_shared<Wire>(State::UNKNOWN);
  auto q1    = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ1 = std::make_shared<Wire>(State::UNKNOWN);
  auto q2    = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ2 = std::make_shared<Wire>(State::UNKNOWN);

  auto ff0 = std::make_shared<DFlipFlop>(d, clock, clear, preset, q0, notQ0);
  auto ff1 = std::make_shared<DFlipFlop>(q0, clock, clear, preset, q1, notQ1);
  auto ff2 = std::make_shared<DFlipFlop>(q1, clock, clear, preset, q2, notQ2);
  for (const auto& flipFlop : {ff0, ff1, ff2})
    flipFlop->setProperty("propagationDelay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{ff0, ff1, ff2});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q0->getCurrentState(), State::LOW);
  EXPECT_EQ(q1->getCurrentState(), State::LOW);
  EXPECT_EQ(q2->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(q0->getCurrentState(), State::HIGH);
  EXPECT_EQ(q1->getCurrentState(), State::LOW);
  EXPECT_EQ(q2->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(q0->getCurrentState(), State::HIGH);
  EXPECT_EQ(q1->getCurrentState(), State::HIGH);
  EXPECT_EQ(q2->getCurrentState(), State::LOW);
}

TEST(FlipFlopTest, ZeroDelayChainSamplesPreEdgeCombinationalValue)
{
  auto d      = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);

  auto q0    = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ0 = std::make_shared<Wire>(State::UNKNOWN);
  auto invQ0 = std::make_shared<Wire>(State::UNKNOWN);
  auto q1    = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ1 = std::make_shared<Wire>(State::UNKNOWN);

  auto ff0      = std::make_shared<DFlipFlop>(d, clock, clear, preset, q0, notQ0);
  auto inverter = std::make_shared<NotGate>(q0, invQ0);
  auto ff1      = std::make_shared<DFlipFlop>(invQ0, clock, clear, preset, q1, notQ1);

  ff0->setProperty("propagationDelay", 0);
  ff1->setProperty("propagationDelay", 0);
  inverter->setProperty("delay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{ff0, inverter, ff1});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q0->getCurrentState(), State::LOW);
  EXPECT_EQ(invQ0->getCurrentState(), State::HIGH);
  EXPECT_EQ(q1->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(q0->getCurrentState(), State::HIGH);
  EXPECT_EQ(invQ0->getCurrentState(), State::LOW);
  EXPECT_EQ(q1->getCurrentState(), State::HIGH);
}

TEST(FlipFlopTest, DefaultPropagationDelayDefersOutputUpdates)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  EXPECT_EQ(flipFlop->getPropertyValue<int>("propagationDelay").value_or(-1), 5);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);

  EXPECT_EQ(simulator.run(4), Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);

  EXPECT_EQ(simulator.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  EXPECT_EQ(notQ->getCurrentState(), State::LOW);
}

TEST(FlipFlopTest, SetupViolationCapturesUnknown)
{
  auto d      = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);
  flipFlop->setProperty("setupTime", 3);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(10), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);
}

TEST(FlipFlopTest, HoldViolationInvalidatesLatchedState)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<DFlipFlop>(d, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);
  flipFlop->setProperty("holdTime", 3);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{d}, valueFor(Bus{d}, 0)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);
}

TEST(FlipFlopTest, EnabledFlipFlopAppliesSetupTimeToEnable)
{
  auto d      = std::make_shared<Wire>(State::HIGH);
  auto enable = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<EFlipFlop>(d, enable, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);
  flipFlop->setProperty("setupTime", 4);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clear}, valueFor(Bus{clear}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);

  EXPECT_EQ(simulator.run(10), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{enable}, valueFor(Bus{enable}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(3), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);
}

TEST(FlipFlopTest, JKFlipFlopAppliesHoldTimeToInputs)
{
  auto j      = std::make_shared<Wire>(State::HIGH);
  auto k      = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto clear  = std::make_shared<Wire>(State::LOW);
  auto preset = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>(State::UNKNOWN);
  auto notQ   = std::make_shared<Wire>(State::UNKNOWN);

  auto flipFlop = std::make_shared<JKFlipFlop>(j, k, clock, clear, preset, q, notQ);
  flipFlop->setProperty("propagationDelay", 0);
  flipFlop->setProperty("holdTime", 5);

  auto      circuit = std::make_shared<Circuit>(Component_set{flipFlop});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.setBus(Bus{clock}, valueFor(Bus{clock}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);

  EXPECT_EQ(simulator.run(4), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{k}, valueFor(Bus{k}, 1)),
            Simulator::RunResult::Completed);

  EXPECT_EQ(q->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(notQ->getCurrentState(), State::UNKNOWN);
}

TEST(FlipFlopTest, TimingPropertiesAreValidated)
{
  auto flipFlop = std::make_shared<DFlipFlop>();

  EXPECT_THROW(flipFlop->setProperty("propagationDelay", -1), std::invalid_argument);
  EXPECT_THROW(flipFlop->setProperty("setupTime", -1), std::invalid_argument);
  EXPECT_THROW(flipFlop->setProperty("holdTime", -1), std::invalid_argument);
  EXPECT_THROW(flipFlop->setProperty("triggerEdge", std::string("BOTH")),
               std::invalid_argument);
}

TEST(SimulatorTest, CurrentTimestampSettlingLeavesDelayedPropagationPending)
{
  auto input        = std::make_shared<Wire>(State::LOW);
  auto intermediate = std::make_shared<Wire>(State::UNKNOWN);
  auto output       = std::make_shared<Wire>(State::UNKNOWN);
  auto first        = std::make_shared<NotGate>(input, intermediate);
  auto second       = std::make_shared<NotGate>(intermediate, output);
  first->setProperty("delay", 5);
  second->setProperty("delay", 5);
  auto      circuit = std::make_shared<Circuit>(Component_set{first, second});
  Simulator simulator(circuit);

  EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.getCurrentTime(), 0);
  EXPECT_EQ(intermediate->getCurrentState(), State::UNKNOWN);
  EXPECT_EQ(output->getCurrentState(), State::UNKNOWN);

  ASSERT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(intermediate->getCurrentState(), State::HIGH);
  EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.getCurrentTime(), 5);
  EXPECT_EQ(output->getCurrentState(), State::UNKNOWN);
  ASSERT_EQ(simulator.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(output->getCurrentState(), State::LOW);

  ASSERT_EQ(simulator.setBus(Bus{input}, BusValue{State::HIGH}),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(0, [] { return true; }), Simulator::RunResult::Cancelled);
  EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.getCurrentTime(), 10);
  EXPECT_EQ(output->getCurrentState(), State::LOW);
  ASSERT_EQ(simulator.run(10), Simulator::RunResult::Completed);
  EXPECT_EQ(output->getCurrentState(), State::HIGH);
}

TEST(SimulatorTest, CurrentTimestampSettlingPreservesClocklessOscillationAcrossSlices)
{
  auto wire = std::make_shared<Wire>(State::LOW);
  auto gate = std::make_shared<NotGate>(wire, wire);
  gate->setProperty("delay", 5);
  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  for (uint64_t tick = 0; tick < 8; ++tick) {
    const auto state = tick % 2 == 0 ? State::LOW : State::HIGH;
    EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
    EXPECT_EQ(simulator.getCurrentTime(), tick * 5);
    EXPECT_EQ(wire->getCurrentState(), state);

    // A paced slice stops before the transition's deadline.
    ASSERT_EQ(simulator.runSlice(4, 1), Simulator::RunResult::Completed);
    EXPECT_EQ(wire->getCurrentState(), state);
    EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
    EXPECT_EQ(simulator.getCurrentTime(), tick * 5 + 4);
    ASSERT_EQ(simulator.runSlice(1, 1), Simulator::RunResult::Completed);
    EXPECT_EQ(wire->getCurrentState(), !state);
  }

  // Maximum-speed slices yield with the next oscillation still pending.
  EXPECT_EQ(simulator.runSlice(std::nullopt, 3), Simulator::RunResult::Yielded);
  EXPECT_EQ(simulator.getCurrentTime(), 55);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
  EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.getCurrentTime(), 55);
  ASSERT_EQ(simulator.runSlice(5, 1), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::LOW);
}

TEST(SimulatorTest, CurrentTimestampSettlingKeepsZeroDelayChangesAtTheCurrentTime)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto o = std::make_shared<Wire>(State::UNKNOWN);

  auto gate = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  gate->setProperty("delay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  std::vector<Sample> samples;
  auto appendSnapshot = [&samples](uint64_t time, std::vector<BusValue> values) {
    if (!samples.empty() && samples.back().time == time) {
      samples.back().values = std::move(values);
      return;
    }
    samples.push_back({time, std::move(values)});
  };

  simulator.setTraceBuses({{"input", Bus{a}}, {"output", Bus{o}}});
  simulator.setTraceSink([&](uint64_t time, const std::vector<BusValue>& values) {
    appendSnapshot(time, values);
  });

  EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{a}, valueFor(Bus{a}, 1)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.getCurrentTime(), 0);
  ASSERT_EQ(samples.size(), 1U);
  EXPECT_EQ(samples[0].values,
            (std::vector<BusValue>{busValueFromBits("1"), busValueFromBits("1")}));

  // Only scheduler advancement creates a new timestamp.
  EXPECT_EQ(simulator.run(3), Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.setBus(Bus{a}, valueFor(Bus{a}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(simulator.run(0), Simulator::RunResult::Completed);

  EXPECT_EQ(simulator.getCurrentTime(), 3);
  ASSERT_EQ(samples.size(), 2U);
  EXPECT_EQ(samples[0].time, 0);
  EXPECT_EQ(samples[1].time, 3);
  EXPECT_EQ(samples[1].values,
            (std::vector<BusValue>{busValueFromBits("0"), busValueFromBits("0")}));
}

TEST(SimulatorTest, WaveformAppliesSameTimestampInputsTogether)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::LOW);
  auto o = std::make_shared<Wire>(State::LOW);

  auto gate = std::make_shared<XorGate>(std::array<Wire_ptr, 2>{a, b}, o);
  gate->setProperty("delay", 0);

  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  std::vector<BusValue> tracedValues;
  simulator.setTraceBuses({{"xor", Bus{o}}});
  simulator.setTraceSink([&](uint64_t, const std::vector<BusValue>& values) {
    if (!values.empty())
      tracedValues.push_back(values[0]);
  });
  tracedValues.clear();

  const std::vector<Sample> inputSnapshots{
      {0, {busValueFromBits("0"), busValueFromBits("0")}},
      {3, {busValueFromBits("1"), busValueFromBits("1")}},
  };
  const std::vector<Simulator::WaveformInputDriver> inputDrivers{
      {Bus{a}, {}},
      {Bus{b}, {}},
  };

  EXPECT_EQ(simulator.simulateWaveform(5, inputSnapshots, inputDrivers),
            Simulator::RunResult::Completed);
  EXPECT_EQ(o->getCurrentState(), State::LOW);
  EXPECT_TRUE(std::ranges::none_of(tracedValues, [](const BusValue& value) {
    return value == busValueFromBits("1");
  }));
}

TEST(LogicTest, Nand)
{
  auto a = std::make_shared<Wire>(State::HIGH);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto o = std::make_shared<Wire>();

  auto      g    = std::make_shared<NandGate>(std::vector<Wire_ptr>{a, b}, o);
  auto      circ = std::make_shared<Circuit>(Component_set{g});
  Simulator sim(circ);
  sim.run(20);

  EXPECT_EQ(o->getCurrentState(), State::LOW);

  sim.setBus(Bus{b}, valueFor(Bus{b}, 0));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::HIGH);
}

TEST(LogicTest, Or)
{
  auto a = std::make_shared<Wire>(State::UNKNOWN);
  auto b = std::make_shared<Wire>(State::UNKNOWN);
  auto o = std::make_shared<Wire>();

  auto      g    = std::make_shared<OrGate>(std::vector<Wire_ptr>{a, b}, o);
  auto      circ = std::make_shared<Circuit>(Component_set{g});
  Simulator sim(circ);
  sim.run(20);

  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN)
      << "OR(UNKNOWN, UNKNOWN) = " << to_str(o->getCurrentState());

  b->forceSetCurrentState(State::HIGH);
  sim.simulateBus(Bus{o});
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::HIGH)
      << "OR(UNKNOWN, HIGH) = " << to_str(o->getCurrentState());

  b->forceSetCurrentState(State::LOW);
  sim.simulateBus(Bus{o});
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN)
      << "OR(UNKNOWN, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{a}, valueFor(Bus{a}, 0));
  sim.setBus(Bus{b}, valueFor(Bus{b}, 0));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW)
      << "OR(LOW, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{a}, valueFor(Bus{a}, 1));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::HIGH)
      << "OR(HIGH, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{b}, valueFor(Bus{b}, 1));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::HIGH)
      << "OR(HIGH, HIGH) = " << to_str(o->getCurrentState());
}

TEST(LogicTest, Nor)
{
  auto a = std::make_shared<Wire>(State::LOW);
  auto b = std::make_shared<Wire>(State::LOW);
  auto o = std::make_shared<Wire>();

  auto      g    = std::make_shared<NorGate>(std::vector<Wire_ptr>{a, b}, o);
  auto      circ = std::make_shared<Circuit>(Component_set{g});
  Simulator sim(circ);
  sim.run(20);

  EXPECT_EQ(o->getCurrentState(), State::HIGH);

  sim.setBus(Bus{a}, valueFor(Bus{a}, 1));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW);
}

TEST(LogicTest, Xor)
{
  auto a = std::make_shared<Wire>(State::UNKNOWN);
  auto b = std::make_shared<Wire>(State::UNKNOWN);
  auto o = std::make_shared<Wire>();

  auto      g    = std::make_shared<XorGate>(std::array<Wire_ptr, 2>{a, b}, o);
  auto      circ = std::make_shared<Circuit>(Component_set{g});
  Simulator sim(circ);
  sim.run(20);

  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN)
      << "XOR(UNKNOWN, UNKNOWN) = " << to_str(o->getCurrentState());

  b->forceSetCurrentState(State::HIGH);
  sim.simulateBus(Bus{o});
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN)
      << "XOR(UNKNOWN, HIGH) = " << to_str(o->getCurrentState());

  b->forceSetCurrentState(State::LOW);
  sim.simulateBus(Bus{o});
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::UNKNOWN)
      << "XOR(UNKNOWN, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{a}, valueFor(Bus{a}, 0));
  sim.setBus(Bus{b}, valueFor(Bus{b}, 0));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW)
      << "XOR(LOW, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{a}, valueFor(Bus{a}, 1));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::HIGH)
      << "XOR(HIGH, LOW) = " << to_str(o->getCurrentState());

  sim.setBus(Bus{b}, valueFor(Bus{b}, 1));
  sim.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW)
      << "XOR(HIGH, HIGH) = " << to_str(o->getCurrentState());
}

TEST(LogicTest, CircuitEditing1)
{
  auto a = std::make_shared<Wire>(State::HIGH);
  auto b = std::make_shared<Wire>(State::LOW);
  auto o = std::make_shared<Wire>();

  {
    auto      g = std::make_shared<XorGate>(std::array<Wire_ptr, 2>{a, b}, o);
    auto      c = std::make_shared<Circuit>(Component_set{g});
    Simulator sim(c);
    sim.run(20);
    EXPECT_EQ(o->getCurrentState(), State::HIGH);
  }

  {
    auto      g = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
    auto      c = std::make_shared<Circuit>(Component_set{g});
    Simulator sim(c);
    sim.run(20);
    EXPECT_EQ(o->getCurrentState(), State::LOW);
  }

  {
    b->forceSetCurrentState(State::HIGH);
    auto      g = std::make_shared<OrGate>(std::vector<Wire_ptr>{a, b}, o);
    auto      c = std::make_shared<Circuit>(Component_set{g});
    Simulator sim(c);
    sim.run(20);
    EXPECT_EQ(o->getCurrentState(), State::HIGH);
  }
}

TEST(LogicTest, CircuitEditing2)
{
  auto a = std::make_shared<Wire>(State::HIGH);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto c = std::make_shared<Wire>(State::HIGH);

  auto o = std::make_shared<Wire>();

  auto      ag   = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  auto      circ = std::make_shared<Circuit>(Component_set{ag});
  Simulator sim(circ);
  sim.run(20);

  std::vector<Bus> newInputs = {{c}, {b}};
  ag->setInputs(newInputs);

  // Dynamic topology alters require instantiating a fresh graph configuration
  auto      circ2 = std::make_shared<Circuit>(Component_set{ag});
  Simulator sim2(circ2);
  sim2.run(20);

  a->forceSetCurrentState(State::UNKNOWN);  // Should not influence the gate anymore

  EXPECT_EQ(o->getCurrentState(), State::HIGH);

  sim2.setBus(Bus{c}, valueFor(Bus{c}, 0));
  sim2.run(20);
  EXPECT_EQ(o->getCurrentState(), State::LOW);
}

TEST(LogicTest, TopologyEditUsesNewSimulator)
{
  auto a = std::make_shared<Wire>(State::HIGH);
  auto b = std::make_shared<Wire>(State::HIGH);
  auto c = std::make_shared<Wire>(State::HIGH);
  auto o = std::make_shared<Wire>(State::UNKNOWN);

  auto gate = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);
  gate->setProperty("delay", 0);

  {
    auto      circuit = std::make_shared<Circuit>(Component_set{gate});
    Simulator simulator(circuit);

    EXPECT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);
    EXPECT_EQ(o->getCurrentState(), State::HIGH);
  }

  std::vector<Bus> newInputs = {{c}, {b}};
  gate->setInputs(newInputs);

  auto      circuit = std::make_shared<Circuit>(Component_set{gate});
  Simulator simulator(circuit);

  a->forceSetCurrentState(State::LOW);
  EXPECT_EQ(simulator.setBus(Bus{c}, valueFor(Bus{c}, 0)),
            Simulator::RunResult::Completed);
  EXPECT_EQ(o->getCurrentState(), State::LOW);
}

TEST(LogicTest, BusSettingReading)
{
  auto a = Bus(4);
  for (int i = 0; i <= 0b1111; i++) {
    (void)a.forceSetCurrentValue(valueFor(a, static_cast<std::uint64_t>(i)));
    EXPECT_EQ(a.getCurrentValue(), valueFor(a, static_cast<std::uint64_t>(i)));
  }
}

TEST(LogicTest, BusSettingReadingAtUnsignedIntWidth)
{
  Bus bus(std::numeric_limits<unsigned int>::digits);

  EXPECT_FALSE(
      bus.forceSetCurrentValue(valueFor(bus, std::numeric_limits<unsigned int>::max())));
  EXPECT_EQ(bus.getCurrentValue(),
            valueFor(bus, std::numeric_limits<unsigned int>::max()));

  EXPECT_FALSE(bus.setCurrentValue(valueFor(bus, 0), {}));
  EXPECT_EQ(bus.getCurrentValue(), valueFor(bus, 0));
}

TEST(LogicTest, BusAssignmentsNormalizeWidthAndReportMeaningfulOverflow)
{
  Bus bus(4);

  EXPECT_FALSE(bus.forceSetCurrentValue(BusValue{State::HIGH}));
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("0001"));

  EXPECT_FALSE(bus.forceSetCurrentValue(busValueFromBits("000001")));
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("0001"));

  EXPECT_TRUE(bus.forceSetCurrentValue(busValueFromBits("100001")));
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("0001"));

  EXPECT_TRUE(bus.forceSetCurrentValue(busValueFromBits("X00001")));
  EXPECT_EQ(bus.getCurrentValue(), busValueFromBits("0001"));
}

TEST(LogicTest, DisconnectedBusStateQueriesDoNotDereferenceNullWires)
{
  Bus bus{Wire_ptr{}};

  EXPECT_TRUE(bus.hasHighImpedance());
  EXPECT_TRUE(bus.hasUnknowns());
  EXPECT_EQ(formatValue(bus.getCurrentValue(), BusValueFormat::Raw), "Z");

  bus.setSize(2);
  EXPECT_TRUE(bus.hasHighImpedance());
  EXPECT_TRUE(bus.hasUnknowns());
  EXPECT_EQ(formatValue(bus.getCurrentValue(), BusValueFormat::Raw), "ZZ");
}

TEST(LogicTest, GateBitwiseDefaultsAndValidation)
{
  auto a = std::make_shared<Wire>();
  auto b = std::make_shared<Wire>();
  auto o = std::make_shared<Wire>();

  auto gate = std::make_shared<AndGate>(std::vector<Wire_ptr>{a, b}, o);

  EXPECT_EQ(gate->getPropertyValue<bool>("bitwise"), false);
  EXPECT_EQ(gate->getPropertyValue<int>("size"), 1);
  EXPECT_EQ(gate->getInputs()[0].size(), 1);
  EXPECT_EQ(gate->getInputs()[1].size(), 1);
  EXPECT_EQ(gate->getOutputs()[0].size(), 1);

  EXPECT_THROW(gate->setProperty("size", 0), std::invalid_argument);
  EXPECT_THROW(gate->setProperty("size", -2), std::invalid_argument);

  auto notGate = std::make_shared<NotGate>(a, o);
  EXPECT_FALSE(notGate->getProperty("bitwise").has_value());
  EXPECT_EQ(notGate->getPropertyValue<int>("size"), 1);
  EXPECT_THROW(notGate->setProperty("size", 0), std::invalid_argument);
  EXPECT_THROW(notGate->setProperty("size", -2), std::invalid_argument);

  notGate->setProperty("size", 4);
  EXPECT_EQ(notGate->inputBuses()[0].size(), 4);
  EXPECT_EQ(notGate->outputBuses()[0].size(), 4);
}

TEST(LogicTest, GateBitwiseReshapesIO)
{
  auto gate = std::make_shared<OrGate>(
      std::vector<Wire_ptr>{std::make_shared<Wire>(), std::make_shared<Wire>()},
      std::make_shared<Wire>());

  gate->setProperty("size", 4);
  ASSERT_EQ(gate->inputBuses().size(), 1);
  EXPECT_EQ(gate->inputBuses()[0].size(), 4);
  EXPECT_EQ(gate->outputBuses()[0].size(), 1);

  gate->setProperty("bitwise", true);
  ASSERT_EQ(gate->inputBuses().size(), 2);
  EXPECT_EQ(gate->inputBuses()[0].size(), 4);
  EXPECT_EQ(gate->inputBuses()[1].size(), 4);
  EXPECT_EQ(gate->outputBuses()[0].size(), 4);

  gate->setProperty("size", 2);
  EXPECT_EQ(gate->inputBuses()[0].size(), 2);
  EXPECT_EQ(gate->inputBuses()[1].size(), 2);
  EXPECT_EQ(gate->outputBuses()[0].size(), 2);

  gate->setProperty("bitwise", false);
  ASSERT_EQ(gate->inputBuses().size(), 1);
  EXPECT_EQ(gate->inputBuses()[0].size(), 2);
  EXPECT_EQ(gate->outputBuses()[0].size(), 1);

  gate->setProperty("size", 1);
  ASSERT_EQ(gate->inputBuses().size(), 2);
  EXPECT_EQ(gate->inputBuses()[0].size(), 1);
  EXPECT_EQ(gate->inputBuses()[1].size(), 1);
  EXPECT_EQ(gate->outputBuses()[0].size(), 1);
}

TEST(LogicTest, ReductionGatesMatchSeparateScalarInputs)
{
  const std::vector<std::function<std::shared_ptr<Gate>()>> factories{
      [] { return std::make_shared<AndGate>(); },
      [] { return std::make_shared<OrGate>(); },
      [] { return std::make_shared<NandGate>(); },
      [] { return std::make_shared<NorGate>(); },
      [] { return std::make_shared<XorGate>(); },
  };
  // Exhaust all four-state combinations.
  const State states[]{State::LOW, State::HIGH, State::UNKNOWN, State::HIGH_IMPEDANCE};
  for (const auto& makeGate : factories) {
    for (unsigned pattern = 0; pattern < 64; ++pattern) {
      auto reduction = makeGate();
      reduction->setInputs({Bus(1), Bus(1)});
      reduction->setOutputs({Bus(1)});
      reduction->setProperty("size", 3);
      auto scalar = makeGate();
      scalar->setInputs({Bus(1), Bus(1), Bus(1)});
      scalar->setOutputs({Bus(1)});
      for (unsigned bit = 0; bit < 3; ++bit) {
        const auto state = states[(pattern >> (2 * bit)) & 3];
        reduction->inputBuses()[0][bit]->forceSetCurrentState(state);
        scalar->inputBuses()[bit][0]->forceSetCurrentState(state);
      }
      auto circuit = std::make_shared<Circuit>(Component_set{reduction, scalar}, false);
      Simulator sim(circuit);
      ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
      EXPECT_EQ(reduction->outputBuses()[0][0]->getCurrentState(),
                scalar->outputBuses()[0][0]->getCurrentState())
          << reduction->typeName() << " pattern " << pattern;
    }
  }
}

TEST(LogicTest, AndBitwiseSimulation)
{
  auto gate = std::make_shared<AndGate>(
      std::vector<Wire_ptr>{std::make_shared<Wire>(), std::make_shared<Wire>()},
      std::make_shared<Wire>());
  gate->setProperty("size", 4);
  gate->setProperty("bitwise", true);

  auto      circ = std::make_shared<Circuit>(Component_set{gate});
  Simulator sim(circ);
  sim.setBus(gate->getInputs()[0], valueFor(gate->getInputs()[0], 0b1101));
  sim.setBus(gate->getInputs()[1], valueFor(gate->getInputs()[1], 0b1011));
  sim.run(20);

  expectBusStates(gate->getOutputs()[0],
                  {State::HIGH, State::LOW, State::LOW, State::HIGH});
}

TEST(LogicTest, OrBitwiseSimulation)
{
  auto gate = std::make_shared<OrGate>(
      std::vector<Wire_ptr>{std::make_shared<Wire>(), std::make_shared<Wire>()},
      std::make_shared<Wire>());
  gate->setProperty("size", 4);
  gate->setProperty("bitwise", true);

  auto      circ = std::make_shared<Circuit>(Component_set{gate});
  Simulator sim(circ);
  sim.setBus(gate->getInputs()[0], valueFor(gate->getInputs()[0], 0b0101));
  sim.setBus(gate->getInputs()[1], valueFor(gate->getInputs()[1], 0b1010));
  sim.run(20);

  expectBusStates(gate->getOutputs()[0],
                  {State::HIGH, State::HIGH, State::HIGH, State::HIGH});
}

TEST(LogicTest, NandBitwiseSimulation)
{
  auto gate = std::make_shared<NandGate>(
      std::vector<Wire_ptr>{std::make_shared<Wire>(), std::make_shared<Wire>()},
      std::make_shared<Wire>());
  gate->setProperty("size", 4);
  gate->setProperty("bitwise", true);

  auto      circ = std::make_shared<Circuit>(Component_set{gate});
  Simulator sim(circ);
  sim.setBus(gate->getInputs()[0], valueFor(gate->getInputs()[0], 0b1101));
  sim.setBus(gate->getInputs()[1], valueFor(gate->getInputs()[1], 0b1011));
  sim.run(20);

  expectBusStates(gate->getOutputs()[0],
                  {State::LOW, State::HIGH, State::HIGH, State::LOW});
}

TEST(LogicTest, NorBitwiseSimulation)
{
  auto gate = std::make_shared<NorGate>(
      std::vector<Wire_ptr>{std::make_shared<Wire>(), std::make_shared<Wire>()},
      std::make_shared<Wire>());
  gate->setProperty("size", 4);
  gate->setProperty("bitwise", true);

  auto      circ = std::make_shared<Circuit>(Component_set{gate});
  Simulator sim(circ);
  sim.setBus(gate->getInputs()[0], valueFor(gate->getInputs()[0], 0b0101));
  sim.setBus(gate->getInputs()[1], valueFor(gate->getInputs()[1], 0b1000));
  sim.run(20);

  expectBusStates(gate->getOutputs()[0],
                  {State::LOW, State::HIGH, State::LOW, State::LOW});
}

TEST(LogicTest, XorBitwiseSimulationMapsNonBinaryInputsToUnknownPerBit)
{
  auto gate = std::make_shared<XorGate>(
      std::array<Wire_ptr, 2>{std::make_shared<Wire>(), std::make_shared<Wire>()},
      std::make_shared<Wire>());
  gate->setProperty("size", 4);
  gate->setProperty("bitwise", true);

  auto inputs = gate->getInputs();
  inputs[0][0]->forceSetCurrentState(State::LOW);
  inputs[1][0]->forceSetCurrentState(State::HIGH);
  inputs[0][1]->forceSetCurrentState(State::HIGH);
  inputs[1][1]->forceSetCurrentState(State::HIGH);
  inputs[0][2]->forceSetCurrentState(State::UNKNOWN);
  inputs[1][2]->forceSetCurrentState(State::LOW);
  inputs[0][3]->forceSetCurrentState(State::HIGH_IMPEDANCE);
  inputs[1][3]->forceSetCurrentState(State::HIGH);

  auto      circ = std::make_shared<Circuit>(Component_set{gate});
  Simulator sim(circ);
  sim.run(20);

  expectBusStates(gate->getOutputs()[0],
                  {State::HIGH, State::LOW, State::UNKNOWN, State::UNKNOWN});
}

TEST(LogicTest, NotGateSimulatesVectorAndLogicalInputs)
{
  auto vectorNot =
      std::make_shared<NotGate>(std::make_shared<Wire>(), std::make_shared<Wire>());
  vectorNot->setProperty("size", 4);
  vectorNot->inputBuses()[0][0]->forceSetCurrentState(State::LOW);
  vectorNot->inputBuses()[0][1]->forceSetCurrentState(State::HIGH);
  vectorNot->inputBuses()[0][2]->forceSetCurrentState(State::UNKNOWN);
  vectorNot->inputBuses()[0][3]->forceSetCurrentState(State::HIGH_IMPEDANCE);

  auto logicalNot =
      std::make_shared<NotGate>(std::make_shared<Wire>(), std::make_shared<Wire>());
  logicalNot->setInputs({Bus(3)});
  logicalNot->inputBuses()[0][0]->forceSetCurrentState(State::LOW);
  logicalNot->inputBuses()[0][1]->forceSetCurrentState(State::LOW);
  logicalNot->inputBuses()[0][2]->forceSetCurrentState(State::LOW);

  auto unknownLogicalNot =
      std::make_shared<NotGate>(std::make_shared<Wire>(), std::make_shared<Wire>());
  unknownLogicalNot->setInputs({Bus(2)});
  unknownLogicalNot->inputBuses()[0][0]->forceSetCurrentState(State::LOW);
  unknownLogicalNot->inputBuses()[0][1]->forceSetCurrentState(State::UNKNOWN);

  auto circuit = std::make_shared<Circuit>(
      Component_set{vectorNot, logicalNot, unknownLogicalNot}, false);
  Simulator simulator(circuit);
  ASSERT_EQ(simulator.runUntilIdle(), Simulator::RunResult::Completed);

  expectBusStates(vectorNot->outputBuses()[0],
                  {State::HIGH, State::LOW, State::UNKNOWN, State::UNKNOWN});
  expectBusStates(logicalNot->outputBuses()[0], {State::HIGH});
  expectBusStates(unknownLogicalNot->outputBuses()[0], {State::UNKNOWN});
}

// --- Component Property Tests --------------------------------------------------------

TEST(ComponentTest, SetAndGetIntProperty)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {}) { defineProperty("value", 10); }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c = std::make_shared<TestComponent>();

  auto prop = c->getProperty("value");
  ASSERT_TRUE(prop.has_value());
  EXPECT_EQ(std::get<int>(*prop), 10);

  c->setProperty("value", 20);
  prop = c->getProperty("value");
  EXPECT_EQ(std::get<int>(*prop), 20);
}

TEST(ComponentTest, UnconnectedInputMayDeclareDefaultState)
{
  DefaultedInputTestComponent component;
  EXPECT_EQ(component.unconnectedInputDefault(0), State::HIGH);
  EXPECT_EQ(component.readInput(), State::HIGH);

  auto low = std::make_shared<Wire>(State::LOW);
  component.setInput(0, Bus{low});
  EXPECT_EQ(component.readInput(), State::LOW);
}

TEST(ComponentTest, SetAndGetIntPropertyTemplated)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {}) { defineProperty("value", 10); }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c = std::make_shared<TestComponent>();

  auto prop = c->getPropertyValue<int>("value");
  ASSERT_TRUE(prop.has_value());
  EXPECT_EQ(*prop, 10);

  c->setPropertyValue<int>("value", 20);
  prop = c->getPropertyValue<int>("value");
  EXPECT_EQ(*prop, 20);
}

TEST(ComponentTest, SetAndGetBoolProperty)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {}) { defineProperty("enabled", false); }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c = std::make_shared<TestComponent>();

  auto prop = c->getProperty("enabled");
  ASSERT_TRUE(prop.has_value());
  EXPECT_EQ(std::get<bool>(*prop), false);

  c->setProperty("enabled", true);
  prop = c->getProperty("enabled");
  EXPECT_EQ(std::get<bool>(*prop), true);
}

TEST(ComponentTest, SetAndGetStringProperty)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {})
    {
      defineProperty("name", std::string("default"));
    }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c = std::make_shared<TestComponent>();

  auto prop = c->getProperty("name");
  ASSERT_TRUE(prop.has_value());
  EXPECT_EQ(std::get<std::string>(*prop), "default");

  c->setProperty("name", std::string("custom"));
  prop = c->getProperty("name");
  EXPECT_EQ(std::get<std::string>(*prop), "custom");
}

TEST(ComponentTest, SetAndGetBusValueProperty)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {}) { defineProperty("value", BusValue{State::LOW}); }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator&) override {}
  };

  auto       component = std::make_shared<TestComponent>();
  const auto value     = busValueFromBits("10X1");
  component->setProperty("value", value);
  EXPECT_EQ(component->getPropertyValue<BusValue>("value"), value);
  EXPECT_THROW(component->setProperty("value", std::string("10X1")),
               std::invalid_argument);
}

TEST(ComponentTest, SetAndGetStringListProperty)
{
  auto c = std::make_shared<StringListPropertyTestComponent>();

  auto prop = c->getPropertyValue<std::string>("orientation");
  ASSERT_TRUE(prop.has_value());
  EXPECT_EQ(*prop, "DOWN");

  const auto definitions = c->propertyDefinitions();
  const auto options =
      std::ranges::find(definitions, "orientation", &PropertyDefinition::key);
  ASSERT_NE(options, definitions.end());
  EXPECT_EQ((*options).acceptedValues.size(), 4);

  c->setProperty("orientation", std::string("LEFT"));
  EXPECT_EQ(c->getPropertyValue<std::string>("orientation").value(), "LEFT");
}

TEST(ComponentTest, StringListPropertyRejectsInvalidValues)
{
  auto c = std::make_shared<StringListPropertyTestComponent>();

  EXPECT_THROW(c->setProperty("orientation", std::string("DIAGONAL")),
               std::invalid_argument);
  EXPECT_EQ(c->getPropertyValue<std::string>("orientation").value(), "DOWN");
}

TEST(ComponentTest, StringListPropertyRejectsInvalidDefault)
{
  EXPECT_THROW((void)std::make_shared<StringListPropertyTestComponent>("DIAGONAL"),
               std::invalid_argument);
}

TEST(ComponentTest, StringListPropertyRejectsInvalidCallbackResult)
{
  auto c = std::make_shared<StringListPropertyTestComponent>();

  EXPECT_THROW(
      c->setPropertyCallback(
          "orientation", [](const PropertyValue&) { return std::string("DIAGONAL"); }),
      std::invalid_argument);
  EXPECT_EQ(c->getPropertyValue<std::string>("orientation").value(), "DOWN");
}

TEST(ComponentTest, GetPropertyNotFound)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {}) { defineProperty("value", 10); }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c = std::make_shared<TestComponent>();

  auto prop = c->getProperty("nonexistent");
  EXPECT_FALSE(prop.has_value());
}

TEST(ComponentTest, SetPropertyTypeMismatch)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {}) { defineProperty("value", 10); }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c = std::make_shared<TestComponent>();

  EXPECT_THROW(c->setProperty("value", std::string("wrong type")), std::invalid_argument);
}

TEST(ComponentTest, SetPropertyUndefined)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {}) {}
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c = std::make_shared<TestComponent>();

  EXPECT_THROW(c->setProperty("undefined", 10), std::invalid_argument);
}

TEST(ComponentTest, GetProperties)
{
  struct TestComponent : public Component {
    TestComponent() : Component({}, {})
    {
      defineProperty("intVal", 5);
      defineProperty("boolVal", true);
      defineProperty("strVal", std::string("hello"));
    }
    std::string_view typeName() const override { return "TestComponent"; }
    void             simulate(Simulator& sim) override {}
  };

  auto c     = std::make_shared<TestComponent>();
  auto props = c->getProperties();

  EXPECT_EQ(props.size(), 3);
  EXPECT_EQ(std::get<int>(props.at("intVal")), 5);
  EXPECT_EQ(std::get<bool>(props.at("boolVal")), true);
  EXPECT_EQ(std::get<std::string>(props.at("strVal")), "hello");
}

TEST(ComponentTest, ReadOnlyStoredPropertyRejectsSingleAndCompoundEdits)
{
  class ReadOnlyComponent : public Component {
  public:
    ReadOnlyComponent()
    {
      static const auto definition = [] {
        auto value   = propertyDefinition("identifier", std::string("device"),
                                          "Immutable device identifier.");
        value.access = PropertyAccess::ReadOnly;
        return value;
      }();
      defineProperty(definition);
    }
    std::string_view typeName() const override { return "ReadOnlyTest"; }
    void             simulate(Simulator&) override {}
  } component;
  const auto definitions = component.propertyDefinitions();
  ASSERT_EQ(definitions.size(), 1u);
  EXPECT_EQ(definitions[0].access, PropertyAccess::ReadOnly);
  EXPECT_EQ(definitions[0].defaultValue, PropertyValue{std::string("device")});
  EXPECT_THROW(component.setProperty("identifier", std::string("changed")),
               std::invalid_argument);
  EXPECT_THROW(component.setProperties({{"identifier", std::string("changed")}}),
               std::invalid_argument);
  EXPECT_EQ(component.getPropertyValue<std::string>("identifier"), "device");
  EXPECT_TRUE(component.getProperties().contains("identifier"));
}
