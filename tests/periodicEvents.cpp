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
#include <core/circuitDocument.hpp>
#include <core/flipflops.hpp>
#include <core/io.hpp>
#include <core/serialization/component_registration.hpp>
#include <core/serialization/component_registry.hpp>
#include <core/simulationSession.hpp>
#include <core/simulator.hpp>
#include <core/subcircuit.hpp>

#include <cstdio>
#include <functional>
#include <limits>

using namespace SILICON::simulation;

namespace {
class PeriodicProbe : public Component {
public:
  using Action = std::function<void(Simulator&, const Context&)>;
  Action                action;
  std::vector<uint64_t> times;
  std::vector<WakeupId> ids;

  explicit PeriodicProbe(std::vector<Bus> outputs = {})
    : Component({}, std::move(outputs))
  {
  }
  std::string_view typeName() const override { return "PeriodicProbe"; }
  void             simulate(Simulator& sim, const Context& context) override
  {
    if (context.wakeupEvent) {
      EXPECT_FALSE(context.initialEvaluation);
      times.push_back(sim.getCurrentTime());
      ids.push_back(*context.wakeupEvent);
    }
    if (action)
      action(sim, context);
  }
};

struct PeriodicFixture : testing::Test {
  std::shared_ptr<PeriodicProbe> probe = std::make_shared<PeriodicProbe>();
  std::shared_ptr<Circuit>       circuit =
      std::make_shared<Circuit>(Component_set{probe}, false);
  Simulator sim{circuit};
};
}  // namespace

TEST_F(PeriodicFixture, WakeupIsConsumedOnceAtInclusiveDeadline)
{
  const auto id = sim.scheduleWakeup(probe, 4);
  EXPECT_EQ(sim.nextEventTime(), 4);
  EXPECT_TRUE(sim.isWakeupActive(id, probe));
  EXPECT_EQ(sim.run(3), Simulator::RunResult::Completed);
  EXPECT_TRUE(probe->times.empty());
  probe->action = [&](Simulator& simulator, const Context&) {
    EXPECT_FALSE(simulator.isWakeupActive(id, probe));
  };
  EXPECT_EQ(sim.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.run(20), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{4}));
  EXPECT_FALSE(sim.nextEventTime());
}

TEST_F(PeriodicFixture, MultipleWakeupsDispatchInRegistrationOrder)
{
  const auto a = sim.scheduleWakeup(probe, 3);
  const auto b = sim.scheduleWakeup(probe, 3);
  ASSERT_EQ(sim.run(6), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->ids, (std::vector<WakeupId>{a, b}));
}

TEST_F(PeriodicFixture, CancellationDiscardsFutureWakeupsWithoutAdvancingIdleTime)
{
  const auto id = sim.scheduleWakeup(probe, 5);
  sim.cancelWakeup(id);
  sim.cancelWakeup(id);
  EXPECT_FALSE(sim.nextEventTime());
  EXPECT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 0);
  EXPECT_TRUE(probe->times.empty());
}

TEST_F(PeriodicFixture, WakeupCanCancelAnotherDueRegistration)
{
  const auto a  = sim.scheduleWakeup(probe, 2);
  const auto b  = sim.scheduleWakeup(probe, 2);
  probe->action = [=](Simulator& simulator, const Context&) {
    simulator.cancelWakeup(a);
    simulator.cancelWakeup(b);
  };
  EXPECT_EQ(sim.run(10), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->ids, (std::vector<WakeupId>{a}));
}

TEST_F(PeriodicFixture, InvalidRegistrationsAndBudgetsAreRejected)
{
  EXPECT_THROW((void)sim.scheduleWakeup(probe, 0), std::invalid_argument);
  EXPECT_THROW((void)sim.scheduleWakeup({}, 1), std::invalid_argument);
  EXPECT_THROW((void)sim.scheduleWakeup(std::make_shared<PeriodicProbe>(), 1),
               std::invalid_argument);
  EXPECT_THROW((void)sim.runSlice(10, 0), std::invalid_argument);
}

TEST_F(PeriodicFixture, SettleDrainsWakeupsAndDelayedPropagation)
{
  auto wire = std::make_shared<Wire>(State::LOW);
  (void)sim.scheduleWakeup(probe, 5);
  sim.updateWire(wire, State::HIGH, 7, {});
  EXPECT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 7);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{5}));
}

TEST_F(PeriodicFixture, SelfSchedulingSlicesYieldWithoutStepLimit)
{
  probe->action = [&](Simulator& simulator, const Context&) {
    (void)simulator.scheduleWakeup(probe, 1);
  };
  (void)sim.scheduleWakeup(probe, 1);
  const auto oldLimit = Simulator::getMaxSimulationSteps();
  Simulator::setMaxSimulationSteps(2);
  const auto result = sim.runSlice(std::nullopt, 10);
  Simulator::setMaxSimulationSteps(oldLimit);
  EXPECT_EQ(result, Simulator::RunResult::Yielded);
  EXPECT_EQ(sim.getCurrentTime(), 10);
  EXPECT_EQ(sim.runSlice(10, 1, [] { return true; }), Simulator::RunResult::Cancelled);
  EXPECT_EQ(sim.getCurrentTime(), 10);
  EXPECT_EQ(sim.runSlice(10, 10), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 20);
}

TEST_F(PeriodicFixture, BoundedRunsAndSettlingRetainStepLimits)
{
  probe->action = [&](Simulator& simulator, const Context&) {
    (void)simulator.scheduleWakeup(probe, 1);
  };
  (void)sim.scheduleWakeup(probe, 1);
  const auto oldLimit = Simulator::getMaxSimulationSteps();
  Simulator::setMaxSimulationSteps(2);
  const auto bounded  = sim.run(4);
  const auto settling = sim.runUntilIdle();
  Simulator::setMaxSimulationSteps(oldLimit);
  EXPECT_EQ(bounded, Simulator::RunResult::StepLimitReached);
  EXPECT_EQ(settling, Simulator::RunResult::StepLimitReached);
  EXPECT_EQ(sim.getCurrentTime(), 4);
}

TEST_F(PeriodicFixture, TimeOverflowIsRejected)
{
  constexpr auto max = std::numeric_limits<uint64_t>::max();
  EXPECT_EQ(sim.run(max - 1), Simulator::RunResult::Completed);
  EXPECT_THROW((void)sim.run(2), std::overflow_error);
  EXPECT_THROW((void)sim.scheduleWakeup(probe, 2), std::overflow_error);
  auto wire = std::make_shared<Wire>(State::LOW);
  EXPECT_THROW(sim.updateWire(wire, State::HIGH, 2, {}), std::overflow_error);
  (void)sim.scheduleWakeup(probe, 1);
  EXPECT_EQ(sim.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{max}));
  EXPECT_FALSE(sim.nextEventTime());
}

TEST(PeriodicEvents, SimultaneousWakeupsReadOneSnapshotAndTraceSettledOutputs)
{
  auto      a      = std::make_shared<Wire>(State::LOW);
  auto      b      = std::make_shared<Wire>(State::HIGH);
  auto      first  = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{a}});
  auto      second = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{b}});
  Simulator sim(std::make_shared<Circuit>(Component_set{first, second}, false));
  first->action = [&](Simulator& simulator, const Context&) {
    simulator.updateWire(a, b->getCurrentState(), 0, first);
  };
  second->action = [&](Simulator& simulator, const Context&) {
    simulator.updateWire(b, a->getCurrentState(), 0, second);
  };
  (void)sim.scheduleWakeup(first, 1);
  (void)sim.scheduleWakeup(second, 1);
  sim.setTraceBuses({{"a", Bus{a}}, {"b", Bus{b}}});
  std::vector<std::pair<uint64_t, std::vector<BusValue>>> trace;
  sim.setTraceSink([&](uint64_t time, const std::vector<BusValue>& values) {
    trace.emplace_back(time, values);
  });
  ASSERT_EQ(sim.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(a->getCurrentState(), State::HIGH);
  EXPECT_EQ(b->getCurrentState(), State::LOW);
  EXPECT_EQ(trace.back(),
            (std::pair{uint64_t{1}, std::vector<BusValue>{{State::HIGH}, {State::LOW}}}));
}

TEST(PeriodicEvents, DelayedDataAndPeriodicClockAreAppliedBeforeSequentialCapture)
{
  auto data   = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>();
  auto driver = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{clock}});
  auto ff     = std::make_shared<DFlipFlop>(data, clock, Wire_ptr{}, Wire_ptr{}, q,
                                            std::make_shared<Wire>());
  ff->setProperty("propagationDelay", 0);
  ff->setProperty("setupTime", 0);
  ff->setProperty("holdTime", 0);
  Simulator sim(std::make_shared<Circuit>(Component_set{driver, ff}, false));
  driver->action = [&](Simulator& simulator, const Context& context) {
    if (context.wakeupEvent) {
      simulator.updateWire(clock, !clock->getCurrentState(), 0, driver);
      (void)simulator.scheduleWakeup(driver, 5);
    }
  };
  (void)sim.scheduleWakeup(driver, 5);
  sim.updateWire(data, State::HIGH, 5, {});
  ASSERT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
}

TEST(PeriodicEvents, WaveformDataAtClockEdgeSettlesBeforeSequentialCapture)
{
  auto data   = std::make_shared<Wire>(State::LOW);
  auto clock  = std::make_shared<Wire>(State::LOW);
  auto q      = std::make_shared<Wire>();
  auto driver = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{clock}});
  auto ff     = std::make_shared<DFlipFlop>(data, clock, Wire_ptr{}, Wire_ptr{}, q,
                                            std::make_shared<Wire>());
  ff->setProperty("propagationDelay", 0);
  ff->setProperty("setupTime", 0);
  ff->setProperty("holdTime", 0);
  Simulator sim(std::make_shared<Circuit>(Component_set{driver, ff}, false));
  driver->action = [&](Simulator& simulator, const Context& context) {
    if (context.wakeupEvent) {
      simulator.updateWire(clock, !clock->getCurrentState(), 0, driver);
      (void)simulator.scheduleWakeup(driver, 5);
    }
  };
  (void)sim.scheduleWakeup(driver, 5);
  const std::vector<Sample> samples{{5, {{State::HIGH}}}, {15, {{State::LOW}}}};
  const std::vector<Simulator::WaveformInputDriver> inputs{{Bus{data}, {}}};
  ASSERT_EQ(sim.simulateWaveform(5, samples, inputs), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 5);
  EXPECT_EQ(sim.nextEventTime(), 10);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
  ASSERT_EQ(sim.simulateWaveform(15, std::span(samples).subspan(1), inputs),
            Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::LOW);
}

TEST(PeriodicEvents, SimultaneousSourcesResolveEqualAndConflictingWrites)
{
  for (const auto firstValue : {State::LOW, State::HIGH}) {
    for (const auto secondValue : {State::LOW, State::HIGH}) {
      auto      wire = std::make_shared<Wire>(State::LOW);
      auto      a    = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{wire}});
      auto      b    = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{wire}});
      Simulator sim(std::make_shared<Circuit>(Component_set{a, b}, false));
      a->action = [&](Simulator& simulator, const Context& context) {
        if (context.wakeupEvent)
          simulator.updateWire(wire, firstValue, 0, a);
      };
      b->action = [&](Simulator& simulator, const Context& context) {
        if (context.wakeupEvent)
          simulator.updateWire(wire, secondValue, 0, b);
      };
      (void)sim.scheduleWakeup(a, 5);
      (void)sim.scheduleWakeup(b, 5);
      ASSERT_EQ(sim.run(5), Simulator::RunResult::Completed);
      EXPECT_EQ(wire->getCurrentState(),
                firstValue == secondValue ? firstValue : State::UNKNOWN);
    }
  }
}

TEST(PeriodicEvents, RepeatedWritesFromOneSourceKeepItsLastValue)
{
  auto      wire   = std::make_shared<Wire>(State::LOW);
  auto      source = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{wire}});
  Simulator sim(std::make_shared<Circuit>(Component_set{source}, false));
  source->action = [&](Simulator& simulator, const Context& context) {
    if (context.wakeupEvent) {
      simulator.updateWire(wire, State::LOW, 0, source);
      simulator.updateWire(wire, State::HIGH, 0, source);
    }
  };
  (void)sim.scheduleWakeup(source, 5);
  ASSERT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
}

class ClockTest : public testing::Test {
protected:
  static void SetUpTestSuite() { registerAllComponents(ComponentRegistry::instance()); }
};

TEST_F(ClockTest, AsymmetricDurationsAndInitialLevels)
{
  for (const bool initialHigh : {false, true}) {
    auto wire  = std::make_shared<Wire>();
    auto clock = std::make_shared<Clock>(wire);
    clock->setProperties({{"highTime", 2}, {"lowTime", 3}, {"initialHigh", initialHigh}});
    Simulator sim(std::make_shared<Circuit>(Component_set{clock}, false));
    EXPECT_EQ(wire->getCurrentState(), initialHigh ? State::HIGH : State::LOW);
    std::vector<std::pair<uint64_t, State>> samples;
    sim.setTraceBuses({{"clk", Bus{wire}}});
    sim.setTraceSink([&](uint64_t time, const std::vector<BusValue>& values) {
      samples.emplace_back(time, values[0][0]);
    });
    ASSERT_EQ(sim.run(10), Simulator::RunResult::Completed);
    const auto first     = initialHigh ? 2 : 3;
    const auto nextState = initialHigh ? State::LOW : State::HIGH;
    const auto initial   = initialHigh ? State::HIGH : State::LOW;
    const std::vector<std::pair<uint64_t, State>> expected{{0, initial},
                                                           {first, nextState},
                                                           {5, initial},
                                                           {first + 5, nextState},
                                                           {10, initial}};
    EXPECT_EQ(samples, expected);
  }
}

TEST_F(ClockTest, ConfigurationRejectsNonpositiveDurations)
{
  Clock clock;
  EXPECT_THROW(clock.setProperty("highTime", 0), std::invalid_argument);
  EXPECT_THROW(clock.setProperty("lowTime", -1), std::invalid_argument);
  EXPECT_EQ(clock.getPropertyValue<int>("highTime"), 5);
  EXPECT_EQ(clock.getPropertyValue<int>("lowTime"), 5);
}

TEST_F(ClockTest, SavedConfigurationAndFreshSessionsRestartClock)
{
  auto wire  = std::make_shared<Wire>();
  auto clock = std::make_shared<Clock>(wire);
  clock->setProperties({{"name", std::string("clk2")},
                        {"portOrientation", std::string("UP")},
                        {"highTime", 2},
                        {"lowTime", 3},
                        {"initialHigh", true}});
  Circuit source(Component_set{clock}, false);
  auto    circuit = std::make_shared<Circuit>(
      deserializeCircuitDocument(source.serialize(), ComponentRegistry::instance()));
  const auto restored = circuit->getComponentToVertex().begin()->first;
  EXPECT_EQ(restored->typeName(), Clock::Type);
  EXPECT_EQ(restored->getProperties(), clock->getProperties());
  const auto ports = circuit->getInputPorts();
  ASSERT_EQ(ports.size(), 1);
  EXPECT_EQ(ports[0].name, "clk2");
  EXPECT_EQ(ports[0].id, clock->portId());
  const auto output = restored->outputBuses()[0][0];
  {
    Session session(circuit);
    ASSERT_EQ(session.run(2), Simulator::RunResult::Completed);
    EXPECT_EQ(output->getCurrentState(), State::LOW);
  }
  Session fresh(circuit);
  EXPECT_EQ(fresh.getCurrentTime(), 0);
  EXPECT_EQ(output->getCurrentState(), State::HIGH);
  EXPECT_EQ(fresh.nextEventTime(), 2);
  EXPECT_EQ(fresh.runSlice(5, 1), Simulator::RunResult::Yielded);
  EXPECT_EQ(fresh.getCurrentTime(), 2);
}

TEST_F(ClockTest, NestedClockBoundariesUseTheExternalClock)
{
  class Resolver : public CircuitResolver {
  public:
    std::string          leaf;
    std::string          nested;
    SubcircuitDefinition resolve(std::string_view slug) const override
    {
      return parseCircuitDocument(slug == "leaf" ? leaf : nested,
                                  ComponentRegistry::instance(), this);
    }
  } resolver;
  auto innerWire = std::make_shared<Wire>();
  auto clock     = std::make_shared<Clock>(innerWire);
  auto inverted  = std::make_shared<Wire>();
  auto inverter  = std::make_shared<NotGate>(innerWire, inverted);
  inverter->setProperty("delay", 0);
  auto output   = std::make_shared<DummyOutputComponent>(Bus{inverted}, "out");
  resolver.leaf = Circuit(Component_set{clock, inverter, output}, false).serialize();
  auto leaf     = std::make_shared<SubcircuitComponent>(&resolver);
  leaf->setProperty("slug", std::string("leaf"));
  auto nestedWire      = std::make_shared<Wire>();
  auto nestedInputWire = std::make_shared<Wire>();
  auto nestedInput = std::make_shared<DummyInputComponent>(Bus{nestedInputWire}, "clk");
  leaf->setInput(0, Bus{nestedInputWire});
  leaf->setOutput(0, Bus{nestedWire});
  auto nestedOutput = std::make_shared<DummyOutputComponent>(Bus{nestedWire}, "out");
  resolver.nested =
      Circuit(Component_set{nestedInput, leaf, nestedOutput}, false).serialize();
  auto first  = std::make_shared<SubcircuitComponent>(&resolver);
  auto second = std::make_shared<SubcircuitComponent>(&resolver);
  first->setProperty("slug", std::string("nested"));
  second->setProperty("slug", std::string("nested"));
  auto a             = std::make_shared<Wire>();
  auto b             = std::make_shared<Wire>();
  auto externalWire  = std::make_shared<Wire>();
  auto externalClock = std::make_shared<Clock>(externalWire);
  externalClock->setProperties({{"highTime", 2}, {"lowTime", 3}});
  first->setInput(0, Bus{externalWire});
  second->setInput(0, Bus{externalWire});
  first->setOutput(0, Bus{a});
  second->setOutput(0, Bus{b});
  Session session(
      std::make_shared<Circuit>(Component_set{externalClock, first, second}, false), {},
      &resolver);
  EXPECT_EQ(a->getCurrentState(), State::HIGH);
  EXPECT_EQ(b->getCurrentState(), State::HIGH);
  ASSERT_EQ(session.run(3), Simulator::RunResult::Completed);
  EXPECT_EQ(a->getCurrentState(), State::LOW);
  EXPECT_EQ(b->getCurrentState(), State::LOW);
  ASSERT_EQ(session.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(a->getCurrentState(), State::HIGH);
  EXPECT_EQ(b->getCurrentState(), State::HIGH);
}

TEST_F(ClockTest, ClockDoesNotEvaluateUnrelatedComponents)
{
  auto clock        = std::make_shared<Clock>(std::make_shared<Wire>());
  auto unrelated    = std::make_shared<PeriodicProbe>();
  int  count        = 0;
  unrelated->action = [&](Simulator&, const Context&) { ++count; };
  Simulator sim(std::make_shared<Circuit>(Component_set{clock, unrelated}, false));
  ASSERT_EQ(count, 1);
  EXPECT_EQ(sim.run(50), Simulator::RunResult::Completed);
  EXPECT_EQ(count, 1);
}

TEST(PeriodicEvents, DelayedWriteAfterStagedWriteUsesTheCommittedLevel)
{
  auto      wire   = std::make_shared<Wire>(State::LOW);
  auto      source = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{wire}});
  Simulator sim(std::make_shared<Circuit>(Component_set{source}, false));
  source->action = [&](Simulator& simulator, const Context& context) {
    if (!context.wakeupEvent)
      return;
    simulator.updateWire(wire, State::HIGH, 0, source);
    simulator.updateWire(wire, State::LOW, 1, source);
  };
  (void)sim.scheduleWakeup(source, 5);
  ASSERT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
  ASSERT_EQ(sim.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::LOW);
}

TEST_F(ClockTest, FullEvaluationPreservesPhaseAndDoesNotDuplicateWakeups)
{
  auto      wire  = std::make_shared<Wire>();
  auto      clock = std::make_shared<Clock>(wire);
  Simulator sim(std::make_shared<Circuit>(Component_set{clock}, false));
  EXPECT_EQ(sim.simulateBus(Bus{wire}), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.simulateBus(Bus{wire}), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.run(3), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
  EXPECT_EQ(sim.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
  EXPECT_EQ(sim.run(3), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::LOW);
}

TEST_F(PeriodicFixture, UnchangedWakeupsAndTimeAdvancementDoNotSample)
{
  auto wire = std::make_shared<Wire>(State::LOW);
  sim.setTraceBuses({{"signal", Bus{wire}}});
  std::vector<uint64_t> times;
  sim.setTraceSink([&](uint64_t time, const auto&) { times.push_back(time); });
  (void)sim.scheduleWakeup(probe, 5);
  ASSERT_EQ(sim.run(100), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 100);
  EXPECT_EQ(times, (std::vector<uint64_t>{0}));
  ASSERT_EQ(sim.setBus(Bus{wire}, {State::HIGH}), Simulator::RunResult::Completed);
  EXPECT_EQ(times, (std::vector<uint64_t>{0, 100}));
}

TEST_F(PeriodicFixture, NextEventSkipsSupersededDelayedWrites)
{
  auto wire = std::make_shared<Wire>(State::LOW);
  sim.updateWire(wire, State::HIGH, 3, {});
  sim.updateWire(wire, State::UNKNOWN, 5, {});
  EXPECT_EQ(sim.nextEventTime(), 5);
  EXPECT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_FALSE(sim.nextEventTime());
}

TEST_F(ClockTest, RunToSettleRejectsAutonomousComponentsBeforeEvaluation)
{
  auto wire    = std::make_shared<Wire>(State::UNKNOWN);
  auto clock   = std::make_shared<Clock>(wire);
  auto circuit = std::make_shared<Circuit>(Component_set{clock}, false);
  EXPECT_THROW((void)Session(circuit, {}, nullptr, ExecutionMode::RunToSettle),
               std::invalid_argument);
  EXPECT_EQ(wire->getCurrentState(), State::UNKNOWN);
  EXPECT_NO_THROW((void)Session(circuit, {}, nullptr, ExecutionMode::Continuous));
}

TEST_F(PeriodicFixture, WakeupOwnershipCannotBeClaimedByAnotherComponent)
{
  const auto id    = sim.scheduleWakeup(probe, 2);
  const auto other = std::make_shared<PeriodicProbe>();
  EXPECT_FALSE(sim.isWakeupActive(id, other));
  EXPECT_TRUE(sim.isWakeupActive(id, probe));
  sim.cancelWakeup(id);
  EXPECT_FALSE(sim.isWakeupActive(id, probe));
  EXPECT_FALSE(sim.nextEventTime());
}

TEST_F(PeriodicFixture, UnchangedWakeupAtWindowEndAdvancesFstTime)
{
  const std::string filename = "test_unchanged_wakeup_window.fst";
  auto              wire     = std::make_shared<Wire>(State::LOW);
  sim.setTraceBuses({{"signal", Bus{wire}}});
  sim.enableFstTracing(filename);
  int samples = 0;
  sim.setTraceSink([&](uint64_t, const auto&) { ++samples; });
  samples = 0;
  (void)sim.scheduleWakeup(probe, 5);
  ASSERT_EQ(sim.runSlice(5, 1), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 5);
  EXPECT_EQ(samples, 0);
  sim.setFstWriter(nullptr);
  {
    SILICON::waveform::fst::Reader reader(filename);
    EXPECT_EQ(reader.getEndTime(), 5);
  }
  std::remove(filename.c_str());
}
