/* Copyright (c) 2026. Giulio Cocconi. GPL-3.0-or-later. */
#include "tests.hpp"

#include <core/circuitDocument.hpp>
#include <core/gates.hpp>
#include <core/io.hpp>
#include <core/serialization/component_registration.hpp>
#include <core/simulationSession.hpp>
#include <core/simulator.hpp>
#include <core/subcircuit.hpp>
#include <core/wireUtils.hpp>
#include <extraComponents/multiplexer.hpp>
#include <functional>

using namespace SILICON::core;
using namespace SILICON::simulation;

namespace {
constexpr State L = State::LOW, H = State::HIGH, X = State::UNKNOWN,
                Z = State::HIGH_IMPEDANCE, E = State::ERROR;
constexpr std::array states{L, H, X, Z, E};
// Rows and columns: 0, 1, X, Z, E.
constexpr State resolution[5][5] = {
    {L, X, X, L, E}, {X, H, X, H, E}, {X, X, X, X, E}, {L, H, X, Z, E}, {E, E, E, E, E}};

ComponentRegistry& registeredComponents()
{
  static const bool registered = [] {
    registerAllComponents(ComponentRegistry::instance());
    return true;
  }();
  (void)registered;
  return ComponentRegistry::instance();
}

class Probe : public Component {
public:
  using Action = std::function<void(Simulator&, const Context&)>;
  Action action;
  int    calls      = 0;
  bool   sequential = false;
  Probe(std::vector<Bus> inputs = {}, std::vector<Bus> outputs = {})
    : Component(std::move(inputs), std::move(outputs))
  {
  }
  std::string_view typeName() const override { return "ZProbe"; }
  bool             usesStagedSequentialOutputs() const override { return sequential; }
  void             simulate(Simulator& sim, const Context& context) override
  {
    ++calls;
    if (action)
      action(sim, context);
  }
};

struct Drivers {
  Bus                    net{1};
  std::shared_ptr<Probe> a =
      std::make_shared<Probe>(std::vector<Bus>{}, std::vector<Bus>{net});
  std::shared_ptr<Probe> b =
      std::make_shared<Probe>(std::vector<Bus>{}, std::vector<Bus>{net});
  std::shared_ptr<Probe> c =
      std::make_shared<Probe>(std::vector<Bus>{}, std::vector<Bus>{net});
  std::shared_ptr<Circuit> circuit =
      std::make_shared<Circuit>(Component_set{a, b, c}, false);
};
}  // namespace

TEST(HighImpedance, ScalarLogicUsesUnknownSemantics)
{
  EXPECT_EQ(!Z, X);
  EXPECT_EQ(stateToChar(Z), 'Z');
  EXPECT_EQ(stateFromChar('z'), Z);
  EXPECT_EQ(to_str(Z), "HIGH_IMPEDANCE");
  for (const auto state : states) {
    EXPECT_EQ(Z && state, X && state);
    EXPECT_EQ(state && Z, state && X);
    EXPECT_EQ(Z || state, X || state);
    EXPECT_EQ(state || Z, state || X);
    EXPECT_EQ(Z ^ state, X ^ state);
    EXPECT_EQ(state ^ Z, state ^ X);
  }
}

TEST(HighImpedance, TriBufferHandlesEveryDataAndEnableStateWithoutDelay)
{
  auto input  = std::make_shared<Wire>();
  auto enable = std::make_shared<Wire>();
  auto output = std::make_shared<Wire>();
  auto gate   = std::make_shared<TriBuffer>(input, enable, output);
  EXPECT_EQ(gate->getPropertyValue<int>("delay"), 0);
  EXPECT_EQ(gate->propertyDeclaration("delay").defaultValue, PropertyValue(0));
  auto      circuit = std::make_shared<Circuit>(Component_set{gate}, false);
  Simulator sim(circuit);
  for (const auto data : states)
    for (const auto enabled : states) {
      SCOPED_TRACE((std::string{stateToChar(data), stateToChar(enabled)}));
      input->forceSetCurrentState(data);
      enable->forceSetCurrentState(enabled);
      gate->simulate(sim);
      const auto expected = enabled == L ? Z : enabled == H ? data : enabled == E ? E : X;
      EXPECT_EQ(output->getCurrentState(), expected);
      EXPECT_EQ(sim.getCurrentTime(), 0);
    }
}

TEST(HighImpedance, TriBuffersReleaseSharedBusAndRecoverFromContention)
{
  auto a = std::make_shared<TriBuffer>(std::make_shared<Wire>(), std::make_shared<Wire>(),
                                       std::make_shared<Wire>());
  auto b = std::make_shared<TriBuffer>(std::make_shared<Wire>(), std::make_shared<Wire>(),
                                       std::make_shared<Wire>());
  a->setProperty("size", 3);
  b->setProperty("size", 3);
  const Bus net = a->outputBuses()[0];
  b->setOutputs({net});
  ASSERT_EQ(a->inputBuses()[1].size(), 1);
  auto      circuit = std::make_shared<Circuit>(Component_set{a, b}, false);
  Simulator sim(circuit);
  sim.setBus(a->inputBuses()[0], BusValue{H, L, X});
  sim.setBus(b->inputBuses()[0], BusValue{L, L, H});
  sim.setBus(a->inputBuses()[1], BusValue{L});
  sim.setBus(b->inputBuses()[1], BusValue{L});
  ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(net.getCurrentValue(), (BusValue{Z, Z, Z}));
  sim.setBus(a->inputBuses()[1], BusValue{H});
  ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(net.getCurrentValue(), (BusValue{H, L, X}));
  sim.setBus(b->inputBuses()[1], BusValue{H});
  ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(net.getCurrentValue(), (BusValue{X, L, X}));
  sim.setBus(a->inputBuses()[1], BusValue{L});
  ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(net.getCurrentValue(), (BusValue{L, L, H}));
  sim.setBus(b->inputBuses()[1], BusValue{L});
  ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(net.getCurrentValue(), (BusValue{Z, Z, Z}));
}

TEST(HighImpedance, TriBufferHonorsConfiguredDelay)
{
  auto input  = std::make_shared<Wire>();
  auto enable = std::make_shared<Wire>();
  auto output = std::make_shared<Wire>();
  input->forceSetCurrentState(H);
  enable->forceSetCurrentState(H);
  auto gate = std::make_shared<TriBuffer>(input, enable, output);
  gate->setProperty("delay", 4);
  auto      circuit = std::make_shared<Circuit>(Component_set{gate}, false);
  Simulator sim(circuit);
  ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(output->getCurrentState(), H);
  EXPECT_EQ(sim.getCurrentTime(), 4);
  sim.setBus(gate->inputBuses()[1], BusValue{L});
  ASSERT_EQ(sim.runUntilIdle(), Simulator::RunResult::Completed);
  EXPECT_EQ(output->getCurrentState(), Z);
  EXPECT_EQ(sim.getCurrentTime(), 8);
}

TEST(HighImpedance, ResolvesAllPairsAndTriplesInEitherOrder)
{
  Drivers f;
  for (std::size_t a = 0; a < states.size(); ++a)
    for (std::size_t b = 0; b < states.size(); ++b)
      for (std::size_t c = 0; c < states.size(); ++c) {
        auto       expected = resolution[a][b];
        const auto row      = std::ranges::find(states, expected) - states.begin();
        expected            = resolution[row][c];
        for (const bool reverse : {false, true}) {
          f.net[0]->clearDrivers();
          f.net[0]->setCurrentState(states[a], reverse ? f.c : f.a);
          f.net[0]->setCurrentState(states[b], f.b);
          f.net[0]->setCurrentState(states[c], reverse ? f.a : f.c);
          EXPECT_EQ(f.net[0]->getCurrentState(), expected);
        }
      }
}

TEST(HighImpedance, FloatingResetCopyAndAttributedForce)
{
  Drivers f;
  EXPECT_EQ(Wire{}.getCurrentState(), Z);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{Z});
  f.net[0]->setCurrentState(H, f.a);
  f.net[0]->forceSetCurrentState(L, f.b);
  EXPECT_EQ(f.net[0]->getCurrentState(), X);
  Wire copy = *f.net[0];
  copy.setCurrentState(Z, f.b);
  EXPECT_EQ(copy.getCurrentState(), H);
  EXPECT_EQ(f.net[0]->getCurrentState(), X);
  Wire assigned;
  assigned = copy;
  assigned.setCurrentState(Z, f.a);
  EXPECT_EQ(assigned.getCurrentState(), Z);
  f.net[0]->forceSetCurrentState(L);
  EXPECT_FALSE(f.net[0]->hasDrivers());
  EXPECT_FALSE(f.net[0]->getDriverState(f.a));
  f.net[0]->setCurrentState(H, f.c);
  EXPECT_EQ(f.net[0]->getCurrentState(), H);
  f.net[0]->clearDrivers();
  EXPECT_EQ(f.net[0]->getCurrentState(), Z);
}

TEST(HighImpedance, ImmediateContentionRecoversWithoutEvaluatingOtherDrivers)
{
  Drivers   f;
  Simulator sim(f.circuit);
  sim.updateWire(f.net[0], L, 0, f.a);
  sim.updateWire(f.net[0], H, 0, f.b);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{X});
  // The write equals the resolved value but must update a's contribution.
  sim.updateWire(f.net[0], X, 0, f.a);
  sim.updateWire(f.net[0], Z, 0, f.b);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{X});
  sim.updateWire(f.net[0], L, 0, f.a);
  sim.updateWire(f.net[0], H, 0, f.b);
  sim.updateWire(f.net[0], Z, 0, f.b);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{L});
  EXPECT_EQ(f.a->calls, 1);
  EXPECT_EQ(f.b->calls, 1);
  sim.updateWire(f.net[0], Z, 0, f.a);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{Z});
}

TEST(HighImpedance, EqualWritesAreRememberedBySetBus)
{
  Drivers   f;
  Simulator sim(f.circuit);
  sim.setBus(f.net, BusValue{H}, f.a);
  sim.setBus(f.net, BusValue{H}, f.b);
  sim.setBus(f.net, BusValue{Z}, f.a);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{H});
  sim.setBus(f.net, BusValue{Z}, f.b);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{Z});
  // An omitted source is one independent external driver.
  sim.setBus(f.net, BusValue{L});
  sim.setBus(f.net, BusValue{H}, f.a);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{X});
  sim.setBus(f.net, BusValue{Z});
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{H});
}

TEST(HighImpedance, HiddenChangesDoNotNotifyConsumersButStillRecover)
{
  Drivers f;
  auto    consumer = std::make_shared<Probe>(std::vector<Bus>{f.net});
  f.circuit        = std::make_shared<Circuit>(Component_set{f.a, f.b, consumer}, false);
  Simulator sim(f.circuit);
  sim.setBus(f.net, BusValue{L}, f.a);
  sim.setBus(f.net, BusValue{H}, f.b);
  const auto calls = consumer->calls;
  sim.setBus(f.net, BusValue{X}, f.a);
  EXPECT_EQ(consumer->calls, calls);
  sim.setBus(f.net, BusValue{Z}, f.b);
  EXPECT_EQ(consumer->calls, calls);
  sim.setBus(f.net, BusValue{H}, f.a);
  EXPECT_EQ(consumer->calls, calls + 1);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{H});
}

TEST(HighImpedance, DelayedUpdatesUseDriverStateAndKeepInertialDeadlines)
{
  Drivers   f;
  Simulator sim(f.circuit);
  sim.updateWire(f.net[0], L, 0, f.a);
  sim.updateWire(f.net[0], H, 0, f.b);
  sim.updateWire(f.net[0], X, 5, f.a);
  EXPECT_EQ(sim.nextEventTime(), 5);
  sim.run(2);
  sim.updateWire(f.net[0], X, 5, f.a);
  EXPECT_EQ(sim.nextEventTime(), 5);
  sim.run(3);
  sim.updateWire(f.net[0], Z, 0, f.b);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{X});
  sim.updateWire(f.net[0], L, 0, f.a);
  sim.updateWire(f.net[0], H, 0, f.b);
  // Although the net is X, this unchanged individual drive cancels its pending event.
  sim.updateWire(f.net[0], H, 4, f.a);
  sim.updateWire(f.net[0], L, 4, f.a);
  EXPECT_FALSE(sim.nextEventTime());
  sim.updateWire(f.net[0], Z, 3, f.b);
  sim.run(3);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{L});
  EXPECT_EQ(f.a->calls, 1);
}

TEST(HighImpedance, SimultaneousDelayedDriverHandoffHasNoGlitch)
{
  Drivers   f;
  Simulator sim(f.circuit);
  sim.setBus(f.net, BusValue{H}, f.a);
  std::vector<State> samples;
  sim.setTraceBuses({{"net", f.net}});
  sim.setTraceSink([&](uint64_t, const std::vector<BusValue>& values) {
    samples.push_back(values[0][0]);
  });
  sim.updateWire(f.net[0], Z, 5, f.a);
  sim.updateWire(f.net[0], H, 5, f.b);
  sim.updateWire(f.net[0], H, 5, f.c);
  sim.run(5);
  EXPECT_EQ(samples, (std::vector<State>{H}));
  EXPECT_EQ(f.net[0]->getDriverState(f.c), H);
  sim.setBus(f.net, BusValue{Z}, f.b);
  EXPECT_EQ(f.net.getCurrentValue(), BusValue{H});
}

TEST(HighImpedance, CyclicStagingRetainsEveryDriverAndLastWrite)
{
  Bus                                   net(1);
  std::array<std::shared_ptr<Probe>, 3> drivers;
  std::array<State, 3>                  values{H, H, L};
  Component_set                         components;
  for (std::size_t i = 0; i < drivers.size(); ++i) {
    drivers[i] = std::make_shared<Probe>(std::vector<Bus>{net}, std::vector<Bus>{net});
    drivers[i]->action = [&, i](Simulator& sim, const Context&) {
      sim.updateWire(net[0], E, 0, drivers[i]);
      sim.updateWire(net[0], values[i], 0, drivers[i]);
    };
    components.insert(drivers[i]);
  }
  Simulator sim(std::make_shared<Circuit>(components, false));
  EXPECT_EQ(net.getCurrentValue(), BusValue{X});
  for (std::size_t i = 0; i < drivers.size(); ++i)
    EXPECT_EQ(net[0]->getDriverState(drivers[i]), values[i]);
  values[2] = Z;
  sim.simulateBus(net);
  EXPECT_EQ(net.getCurrentValue(), BusValue{H});
}

TEST(HighImpedance, SequentialCommitResolvesEveryDriverFromOneSnapshot)
{
  Bus                                   trigger{1}, net{1};
  std::array<std::shared_ptr<Probe>, 3> drivers;
  std::array<State, 3>                  values{H, H, L};
  Component_set                         components;
  for (std::size_t i = 0; i < drivers.size(); ++i) {
    drivers[i] =
        std::make_shared<Probe>(std::vector<Bus>{trigger}, std::vector<Bus>{net});
    drivers[i]->sequential = true;
    drivers[i]->action     = [&, i](Simulator& sim, const Context& context) {
      if (context.changed(trigger[0]))
        sim.updateWire(net[0], values[i], 0, drivers[i]);
    };
    components.insert(drivers[i]);
  }
  Simulator sim(std::make_shared<Circuit>(components, false));
  sim.setBus(trigger, BusValue{H});
  EXPECT_EQ(net.getCurrentValue(), BusValue{X});
  values[0] = X;  // equal to the resolved net; still a driver change
  sim.setBus(trigger, BusValue{L});
  EXPECT_EQ(net[0]->getDriverState(drivers[0]), X);
  values = {H, Z, Z};
  sim.setBus(trigger, BusValue{H});
  EXPECT_EQ(net.getCurrentValue(), BusValue{H});
}

TEST(HighImpedance, WaveformSamplesCommitSharedInputsTogether)
{
  Drivers   f;
  Simulator sim(f.circuit);
  sim.setBus(f.net, BusValue{H}, f.a);
  const std::array<Simulator::WaveformInputDriver, 3> inputs{
      {{f.net, f.a}, {f.net, f.b}, {f.net, f.c}}};
  using SILICON::waveform::Sample;
  const std::array<Sample, 3> snapshots{{{0, {BusValue{H}, BusValue{Z}, BusValue{Z}}},
                                         {5, {BusValue{Z}, BusValue{H}, BusValue{H}}},
                                         {10, {BusValue{Z}, BusValue{Z}, BusValue{Z}}}}};
  std::vector<std::pair<uint64_t, State>> samples;
  sim.setTraceBuses({{"net", f.net}});
  sim.setTraceSink([&](uint64_t time, const std::vector<BusValue>& values) {
    samples.emplace_back(time, values[0][0]);
  });
  sim.simulateWaveform(10, snapshots, inputs);
  EXPECT_EQ(samples, (std::vector<std::pair<uint64_t, State>>{{0, H}, {10, Z}}));
}

TEST(HighImpedance, NativeSerializationAndSessionRestartPreserveIndependentInputs)
{
  auto& registry = registeredComponents();
  Bus   net(3);
  auto  a = std::make_shared<DummyBusInputComponent>(net, "a");
  auto  b = std::make_shared<DummyBusInputComponent>(net, "b");
  a->setBusValue(busValueFromBits("1Z0"));
  b->setBusValue(busValueFromBits("Z11"));
  auto constant = std::make_shared<ConstantComponent>(Bus(5), busValueFromBits("01XZ1"));
  auto circuit  = std::make_shared<Circuit>(Component_set{a, b, constant}, false);
  const auto json = circuit->serialize();
  EXPECT_EQ(Circuit::deserialize(json, registry).serialize(), json);
  for (int restart = 0; restart < 2; ++restart) {
    Session session(circuit);
    EXPECT_EQ(net.getCurrentValue(), busValueFromBits("11X"));
    session.setBus(net, BusValue(3, Z), b);
    EXPECT_EQ(net.getCurrentValue(), busValueFromBits("1Z0"));
    session.setBus(net, busValueFromBits("Z11"), b);
  }
}

TEST(HighImpedance, RawValuesAndEditableScalarZFillTheBus)
{
  EXPECT_EQ(busValueFromBits("01xZe"), (BusValue{E, Z, X, H, L}));
  EXPECT_EQ(formatValue(busValueFromBits("01XZE"), BusValueFormat::Hex), "01XZE");
  EXPECT_EQ(resizeParsedValue(valueFromStr("z"), 129), BusValue(129, Z));
  ConstantComponent constant(Bus(65), BusValue{Z});
  EXPECT_EQ(constant.getPropertyValue<BusValue>("value"), BusValue(65, Z));
}

TEST(HighImpedance, ArithmeticTreatsZAsXAcrossPackedBoundaries)
{
  for (const std::size_t width : {1, 63, 64, 65, 129}) {
    auto z         = BusValue(width, L);
    auto x         = z;
    z.back()       = Z;
    x.back()       = X;
    const auto one = SILICON::wireUtils::normalizeBusValue(BusValue{H}, width);
    EXPECT_EQ(z + one, x + one);
    EXPECT_EQ(twosComplement(z), twosComplement(x));
    for (const auto sign : {Signedness::UNSIGNED, Signedness::SIGNED}) {
      EXPECT_EQ(compare(z, one, sign), compare(x, one, sign));
      EXPECT_EQ(multiply(z, one, sign), multiply(x, one, sign));
      EXPECT_EQ(divide(z, one, sign), divide(x, one, sign));
    }
  }
}

TEST(HighImpedance, KnownMuxSelectionPreservesZData)
{
  Bus       data(2), selection(1);
  auto      output = std::make_shared<Wire>();
  auto      mux = std::make_shared<SILICON::extra::Multiplexer>(data, selection, output);
  Simulator sim(std::make_shared<Circuit>(Component_set{mux}));
  sim.setBus(data, busValueFromBits("1Z"));
  sim.setBus(selection, BusValue{L});
  sim.runUntilIdle();
  EXPECT_EQ(output->getCurrentState(), Z);
  sim.setBus(selection, BusValue{Z});
  sim.runUntilIdle();
  EXPECT_EQ(output->getCurrentState(), X);
}

TEST(HighImpedance, NestedDriversResolveWithParentAndRestartWithoutStaleContributions)
{
  (void)registeredComponents();
  class Resolver final : public CircuitResolver {
  public:
    SubcircuitDefinition definition;
    SubcircuitDefinition resolve(std::string_view) const override { return definition; }
  } resolver;
  Bus  childNet(1), net(1);
  auto high           = std::make_shared<ConstantComponent>(childNet, BusValue{H});
  auto released       = std::make_shared<ConstantComponent>(childNet, BusValue{Z});
  resolver.definition = {
      Circuit(Component_set{high, released}, false), {}, {{"q", childNet}}};
  auto child = std::make_shared<SubcircuitComponent>(&resolver);
  child->setProperty("slug", std::string("child"));
  child->setOutputs({net});
  auto low     = std::make_shared<ConstantComponent>(net, BusValue{L});
  auto circuit = std::make_shared<Circuit>(Component_set{child, low}, false);
  {
    Session session(circuit, {}, &resolver);
    EXPECT_EQ(net.getCurrentValue(), BusValue{X});
  }
  low->setProperty("value", BusValue{Z});
  {
    Session session(circuit, {}, &resolver);
    EXPECT_EQ(net.getCurrentValue(), BusValue{H});
  }
  high->setProperty("value", BusValue{Z});
  {
    Session session(circuit, {}, &resolver);
    EXPECT_EQ(net.getCurrentValue(), BusValue{Z});
  }
}

TEST(HighImpedance, ExpiredSourcesDoNotContendWithReplacementOrAnonymousDrivers)
{
  Wire wire;
  auto old = std::make_shared<Probe>();
  wire.setCurrentState(H, old);
  old.reset();
  auto replacement = std::make_shared<Probe>();
  wire.setCurrentState(L, replacement);
  EXPECT_EQ(wire.getCurrentState(), L);
  wire.setCurrentState(H, {});
  EXPECT_EQ(wire.getCurrentState(), X);
  replacement.reset();
  wire.setCurrentState(H, {});
  EXPECT_EQ(wire.getCurrentState(), H);
}
