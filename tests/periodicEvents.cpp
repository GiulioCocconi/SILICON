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
#include <core/flipflops.hpp>
#include <core/simulator.hpp>

#include <functional>
#include <limits>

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
