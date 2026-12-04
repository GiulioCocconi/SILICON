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

#include <functional>
#include <limits>
#include <set>

using namespace SILICON::simulation;

namespace {
class PeriodicProbe : public Component {
public:
  using Action = std::function<void(Simulator&, const Context&)>;
  Action                       action;
  std::vector<uint64_t>        times;
  std::vector<PeriodicEventId> ids;

  explicit PeriodicProbe(std::vector<Bus> outputs = {})
    : Component({}, std::move(outputs))
  {
  }
  std::string_view typeName() const override { return "PeriodicProbe"; }
  void             simulate(Simulator& sim, const Context& context) override
  {
    if (context.periodicEvent) {
      EXPECT_FALSE(context.initialEvaluation);
      times.push_back(sim.getCurrentTime());
      ids.push_back(*context.periodicEvent);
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

TEST_F(PeriodicFixture, DeadlinesAreInclusiveAndSplitRunsPreservePhase)
{
  const auto id = sim.schedulePeriodic(probe, 4, 2);
  EXPECT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{2}));
  EXPECT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{2, 6, 10}));
  EXPECT_EQ(probe->ids, (std::vector<PeriodicEventId>{id, id, id}));
}

TEST_F(PeriodicFixture, MultipleRegistrationsDispatchInRegistrationOrder)
{
  const auto a = sim.schedulePeriodic(probe, 3);
  const auto b = sim.schedulePeriodic(probe, 3);
  ASSERT_EQ(sim.run(6), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{3, 3, 6, 6}));
  EXPECT_EQ(probe->ids, (std::vector<PeriodicEventId>{a, b, a, b}));
}

TEST_F(PeriodicFixture, CancellationDiscardsFutureWakeupsWithoutAdvancingIdleTime)
{
  const auto id = sim.schedulePeriodic(probe, 5);
  sim.cancelPeriodic(id);
  sim.cancelPeriodic(id);
  EXPECT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 0);
  EXPECT_EQ(sim.run(20), Simulator::RunResult::Completed);
  EXPECT_TRUE(probe->times.empty());
}

TEST_F(PeriodicFixture, WakeupCanCancelItselfAndAnotherDueRegistration)
{
  const auto a  = sim.schedulePeriodic(probe, 2);
  const auto b  = sim.schedulePeriodic(probe, 2);
  probe->action = [=](Simulator& simulator, const Context& context) {
    if (context.periodicEvent) {
      simulator.cancelPeriodic(a);
      simulator.cancelPeriodic(b);
    }
  };
  EXPECT_EQ(sim.run(10), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->ids, (std::vector<PeriodicEventId>{a}));
}

TEST_F(PeriodicFixture, InvalidRegistrationsAndBudgetsAreRejected)
{
  EXPECT_THROW((void)sim.schedulePeriodic(probe, 0), std::invalid_argument);
  EXPECT_THROW((void)sim.schedulePeriodic(probe, 1, 0), std::invalid_argument);
  EXPECT_THROW((void)sim.schedulePeriodic({}, 1), std::invalid_argument);
  EXPECT_THROW((void)sim.schedulePeriodic(std::make_shared<PeriodicProbe>(), 1),
               std::invalid_argument);
  EXPECT_THROW((void)sim.runSlice(10, 0), std::invalid_argument);
}

TEST_F(PeriodicFixture, IdleStopsBeforeEntirePeriodicTimestamp)
{
  auto wire = std::make_shared<Wire>(State::LOW);
  (void)sim.schedulePeriodic(probe, 5);
  sim.updateWire(wire, State::HIGH, 5, {});
  EXPECT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 0);
  EXPECT_EQ(wire->getCurrentState(), State::LOW);
  EXPECT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{5}));
}

TEST_F(PeriodicFixture, IdleDrainsEarlierPropagationButLeavesLaterWork)
{
  auto early = std::make_shared<Wire>(State::LOW);
  auto late  = std::make_shared<Wire>(State::LOW);
  (void)sim.schedulePeriodic(probe, 5);
  sim.updateWire(early, State::HIGH, 3, {});
  sim.updateWire(late, State::HIGH, 7, {});
  EXPECT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 3);
  EXPECT_EQ(early->getCurrentState(), State::HIGH);
  EXPECT_EQ(late->getCurrentState(), State::LOW);
  EXPECT_EQ(sim.run(4), Simulator::RunResult::Completed);
  EXPECT_EQ(late->getCurrentState(), State::HIGH);
}

TEST_F(PeriodicFixture, YieldAndCancellationPreservePendingWakeups)
{
  (void)sim.schedulePeriodic(probe, 2);
  EXPECT_EQ(sim.runSlice(8, 1), Simulator::RunResult::Yielded);
  EXPECT_EQ(sim.getCurrentTime(), 2);
  EXPECT_EQ(sim.run(6, [] { return true; }), Simulator::RunResult::Cancelled);
  EXPECT_EQ(sim.getCurrentTime(), 2);
  EXPECT_EQ(sim.runSlice(6, 10), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{2, 4, 6, 8}));
}

TEST_F(PeriodicFixture, StepLimitRemainsEffective)
{
  const auto oldLimit = Simulator::getMaxSimulationSteps();
  Simulator::setMaxSimulationSteps(2);
  (void)sim.schedulePeriodic(probe, 1);
  const auto result = sim.run(4);
  Simulator::setMaxSimulationSteps(oldLimit);
  EXPECT_EQ(result, Simulator::RunResult::StepLimitReached);
  EXPECT_EQ(sim.getCurrentTime(), 2);
  EXPECT_EQ(sim.run(2), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{1, 2, 3, 4}));
}

TEST_F(PeriodicFixture, UnpacedSlicesYieldAndResumeAtTheNextEvent)
{
  const auto id = sim.schedulePeriodic(probe, 1000000000);
  EXPECT_EQ(sim.runSlice(std::nullopt, 2), Simulator::RunResult::Yielded);
  EXPECT_EQ(sim.getCurrentTime(), 2000000000);
  EXPECT_EQ(sim.runSlice(std::nullopt, 1, [] { return true; }),
            Simulator::RunResult::Cancelled);
  EXPECT_EQ(sim.getCurrentTime(), 2000000000);
  EXPECT_EQ(sim.runSlice(std::nullopt, 1), Simulator::RunResult::Yielded);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{1000000000, 2000000000, 3000000000}));
  sim.cancelPeriodic(id);
  EXPECT_EQ(sim.runSlice(std::nullopt, 1), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 3000000000);
  EXPECT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(sim.getCurrentTime(), 3000000005);
}

TEST_F(PeriodicFixture, UnpacedSlicesRespectStepLimits)
{
  const auto oldLimit = Simulator::getMaxSimulationSteps();
  Simulator::setMaxSimulationSteps(2);
  (void)sim.schedulePeriodic(probe, 1);
  const auto result = sim.runSlice(std::nullopt, 10);
  Simulator::setMaxSimulationSteps(oldLimit);
  EXPECT_EQ(result, Simulator::RunResult::StepLimitReached);
  EXPECT_EQ(sim.getCurrentTime(), 2);
}

TEST_F(PeriodicFixture, TimeOverflowIsRejectedAndRecurrenceRetiresAtBoundary)
{
  constexpr auto max = std::numeric_limits<uint64_t>::max();
  EXPECT_EQ(sim.run(max - 1), Simulator::RunResult::Completed);
  EXPECT_THROW((void)sim.run(2), std::overflow_error);
  EXPECT_THROW((void)sim.schedulePeriodic(probe, 2), std::overflow_error);
  auto wire = std::make_shared<Wire>(State::LOW);
  EXPECT_THROW(sim.updateWire(wire, State::HIGH, 2, {}), std::overflow_error);
  (void)sim.schedulePeriodic(probe, 2, 1);
  EXPECT_EQ(sim.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(probe->times, (std::vector<uint64_t>{max}));
  EXPECT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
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
  (void)sim.schedulePeriodic(first, 1);
  (void)sim.schedulePeriodic(second, 1);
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
    if (context.periodicEvent)
      simulator.updateWire(clock, !clock->getCurrentState(), 0, driver);
  };
  (void)sim.schedulePeriodic(driver, 5);
  sim.updateWire(data, State::HIGH, 5, {});
  ASSERT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(q->getCurrentState(), State::HIGH);
}

class ClockComponentTest : public testing::Test {
protected:
  static void SetUpTestSuite() { registerAllComponents(ComponentRegistry::instance()); }
};

TEST_F(ClockComponentTest, AsymmetricDurationsAndInitialLevels)
{
  for (const bool initialHigh : {false, true}) {
    auto wire  = std::make_shared<Wire>();
    auto clock = std::make_shared<ClockComponent>(wire);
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

TEST_F(ClockComponentTest, ConfigurationRejectsNonpositiveDurations)
{
  ClockComponent clock;
  EXPECT_THROW(clock.setProperty("highTime", 0), std::invalid_argument);
  EXPECT_THROW(clock.setProperty("lowTime", -1), std::invalid_argument);
  EXPECT_EQ(clock.getPropertyValue<int>("highTime"), 5);
  EXPECT_EQ(clock.getPropertyValue<int>("lowTime"), 5);
}

TEST_F(ClockComponentTest, SavedConfigurationAndFreshSessionsRestartClock)
{
  auto wire  = std::make_shared<Wire>();
  auto clock = std::make_shared<ClockComponent>(wire);
  clock->setProperties({{"name", std::string("clk2")},
                        {"portOrientation", std::string("UP")},
                        {"highTime", 2},
                        {"lowTime", 3},
                        {"initialHigh", true}});
  Circuit source(Component_set{clock}, false);
  auto    circuit = std::make_shared<Circuit>(
      deserializeCircuitDocument(source.serialize(), ComponentRegistry::instance()));
  const auto restored = circuit->getComponentToVertex().begin()->first;
  EXPECT_EQ(restored->typeName(), ClockComponent::Type);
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
  EXPECT_EQ(fresh.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(fresh.getCurrentTime(), 0);
  EXPECT_EQ(fresh.runSlice(5, 1), Simulator::RunResult::Yielded);
  EXPECT_EQ(fresh.getCurrentTime(), 2);
}

TEST_F(ClockComponentTest, LegacyClocksReceiveStableNamesAndDistinctBoundaryIdentities)
{
  const std::string document = R"({"components":[
    {"id":0,"type":"ClockComponent","properties":{},"outputs":[[10]]},
    {"id":1,"type":"DummyInputComponent","portId":1,
     "properties":{"name":"clk1"},"outputs":[[11]]},
    {"id":2,"type":"ClockComponent","outputs":[[12]]}
  ]})";
  const auto&       registry = ComponentRegistry::instance();
  const auto        circuit  = Circuit::deserialize(document, registry);
  const auto        ports    = circuit.getInputPorts();
  const auto        reloaded = Circuit::deserialize(document, registry).getInputPorts();
  const auto        roundTrip =
      Circuit::deserialize(circuit.serialize(), registry).getInputPorts();
  ASSERT_EQ(ports.size(), 3);
  ASSERT_EQ(reloaded.size(), ports.size());
  ASSERT_EQ(roundTrip.size(), ports.size());
  std::set<std::string> names;
  std::set<uint64_t>    ids;
  for (std::size_t i = 0; i < ports.size(); ++i) {
    names.insert(ports[i].name);
    ids.insert(ports[i].id);
    EXPECT_EQ(reloaded[i].id, ports[i].id);
    EXPECT_EQ(reloaded[i].name, ports[i].name);
    EXPECT_EQ(roundTrip[i].id, ports[i].id);
    EXPECT_EQ(roundTrip[i].name, ports[i].name);
  }
  EXPECT_EQ(names, (std::set<std::string>{"clk", "clk1", "clk2"}));
  EXPECT_EQ(ids.size(), ports.size());
  EXPECT_FALSE(ids.contains(0));
}

TEST_F(ClockComponentTest, NestedClockBoundariesUseTheExternalClock)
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
  auto clock     = std::make_shared<ClockComponent>(innerWire);
  auto inverted  = std::make_shared<Wire>();
  auto inverter  = std::make_shared<NotGate>(innerWire, inverted);
  inverter->setProperty("delay", 0);
  auto output   = std::make_shared<DummyOutputComponent>(Bus{inverted}, "out");
  resolver.leaf = Circuit(Component_set{clock, inverter, output}, false).serialize();
  auto leaf     = std::make_shared<SubcircuitComponent>(&resolver);
  leaf->setProperty("slug", std::string("leaf"));
  auto nestedWire = std::make_shared<Wire>();
  auto nestedInputWire = std::make_shared<Wire>();
  auto nestedInput = std::make_shared<DummyInputComponent>(Bus{nestedInputWire}, "clk");
  leaf->setInput(0, Bus{nestedInputWire});
  leaf->setOutput(0, Bus{nestedWire});
  auto nestedOutput = std::make_shared<DummyOutputComponent>(Bus{nestedWire}, "out");
  resolver.nested =
      Circuit(Component_set{nestedInput, leaf, nestedOutput}, false).serialize();
  auto first        = std::make_shared<SubcircuitComponent>(&resolver);
  auto second       = std::make_shared<SubcircuitComponent>(&resolver);
  first->setProperty("slug", std::string("nested"));
  second->setProperty("slug", std::string("nested"));
  auto a = std::make_shared<Wire>();
  auto b = std::make_shared<Wire>();
  auto externalWire  = std::make_shared<Wire>();
  auto externalClock = std::make_shared<ClockComponent>(externalWire);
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

TEST_F(ClockComponentTest, ClockDoesNotEvaluateUnrelatedComponents)
{
  auto clock        = std::make_shared<ClockComponent>(std::make_shared<Wire>());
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
  auto wire = std::make_shared<Wire>(State::LOW);
  auto source = std::make_shared<PeriodicProbe>(std::vector<Bus>{Bus{wire}});
  Simulator sim(std::make_shared<Circuit>(Component_set{source}, false));
  source->action = [&](Simulator& simulator, const Context& context) {
    if (!context.periodicEvent)
      return;
    simulator.updateWire(wire, State::HIGH, 0, source);
    simulator.updateWire(wire, State::LOW, 1, source);
  };
  (void)sim.schedulePeriodic(source, 5);
  ASSERT_EQ(sim.run(5), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::HIGH);
  ASSERT_EQ(sim.run(1), Simulator::RunResult::Completed);
  EXPECT_EQ(wire->getCurrentState(), State::LOW);
}

TEST_F(ClockComponentTest, FullEvaluationPreservesPhaseAndDoesNotDuplicateWakeups)
{
  auto wire = std::make_shared<Wire>();
  auto clock = std::make_shared<ClockComponent>(wire);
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
