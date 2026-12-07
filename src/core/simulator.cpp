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

#include "simulator.hpp"

#include <algorithm>
#include <ranges>
#include <utility>

#include <boost/scope/scope_exit.hpp>

#include <core/component.hpp>
#include <core/wireUtils.hpp>

#include <utils/num_formatting.hpp>
#include <utils/ranges_wrapper.hpp>

#include <logging/logger.hpp>
#include <limits>

namespace SILICON::simulation {

using namespace SILICON::core;
using namespace SILICON::waveform;
using namespace SILICON::waveform::fst;

namespace {
  const SILICON::logging::Logger simulationLog("simulation");

  struct StepVectorHash {
    [[nodiscard]] std::size_t
    operator()(const std::vector<std::size_t>& values) const noexcept
    {
      std::size_t seed = values.size();
      for (const auto value : values) {
        seed ^= std::hash<std::size_t>{}(value) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
      }
      return seed;
    }
  };

  bool cancellationRequested(const Simulator::CancellationCheck& isCancelled)
  {
    // An empty callback keeps existing synchronous callers on the zero-overhead path.
    return isCancelled && isCancelled();
  }

  void capturePreviousWireState(std::unordered_map<uint64_t, State>& previousWireStates,
                                const Wire_ptr&                      wire)
  {
    if (wire)
      previousWireStates.emplace(wire->getId(), wire->getCurrentState());
  }

  void capturePreviousBusStates(std::unordered_map<uint64_t, State>& previousWireStates,
                                const Bus&                           bus)
  {
    for (const auto& wire : bus)
      capturePreviousWireState(previousWireStates, wire);
  }

}  // namespace

std::atomic<uint64_t> Simulator::maxSimulationSteps{100000};
std::atomic<int>      Simulator::maxTransitionsPerDeltaCycle{1000};

std::size_t Simulator::PendingTransitionKeyHash::operator()(
    const PendingTransitionKey& key) const noexcept
{
  auto seed = std::hash<uint64_t>{}(key.first);
  seed ^=
      std::hash<std::uintptr_t>{}(key.second) + 0x9e3779b9 + (seed << 6) + (seed >> 2);
  return seed;
}

class Simulator::EvaluationStateGuard {
public:
  EvaluationStateGuard(Simulator&                           simulator,
                       std::unordered_map<uint64_t, State>* activePreviousWireStates,
                       bool                                 stageSequentialOutputs)
    : simulator(simulator),
      previousActivePreviousWireStates(simulator.activePreviousWireStates),
      previousStageSequentialOutputs(simulator.stageSequentialOutputs)
  {
    simulator.activePreviousWireStates = activePreviousWireStates;
    simulator.stageSequentialOutputs   = stageSequentialOutputs;
  }

  ~EvaluationStateGuard()
  {
    simulator.activePreviousWireStates = previousActivePreviousWireStates;
    simulator.stageSequentialOutputs   = previousStageSequentialOutputs;
  }

  void setActivePreviousWireStates(
      std::unordered_map<uint64_t, State>* activePreviousWireStates) const
  {
    simulator.activePreviousWireStates = activePreviousWireStates;
  }

private:
  Simulator&                           simulator;
  std::unordered_map<uint64_t, State>* previousActivePreviousWireStates = nullptr;
  bool                                 previousStageSequentialOutputs   = false;
};

Simulator::EdgeType Simulator::edgeType(const Context& context, const Wire_ptr& wire)
{
  const auto previousState = context.previousState(wire);
  if (!previousState || !wire)
    return EdgeType::NO_CHANGE;

  const State currentState = wire->getCurrentState();
  if (*previousState == currentState)
    return EdgeType::NO_CHANGE;

  if (*previousState == State::LOW && currentState == State::HIGH)
    return EdgeType::RISE;

  if (*previousState == State::HIGH && currentState == State::LOW)
    return EdgeType::FALL;

  return EdgeType::UNKNOWN;
}

Simulator::Simulator(std::shared_ptr<const Circuit> c, uint64_t initialSimulationTime,
                     std::unique_ptr<CircuitWriter> fstWriter,
                     CancellationCheck              isCancelled)
  : circuit(std::move(c)), fstWriter(std::move(fstWriter))
{
  if (!circuit)
    throw std::invalid_argument("Simulator requires a valid Circuit pointer");

  initializeExecutionPlan();

  // Initial evaluation participates in the same cancellation contract as later runs.
  const Context initialContext{true, {}};
  if (!evaluateExecutionPlan(executionPlan, initialContext, isCancelled))
    return;
  emitTraceSnapshot();

  if (initialSimulationTime != 0)
    static_cast<void>(run(initialSimulationTime, std::move(isCancelled)));
}

void Simulator::initializeExecutionPlan()
{
  auto compiledBlocks = circuit->splitCyclic();
  executionPlan       = compileExecutionPlan(compiledBlocks);

  std::unordered_map<const Component*, std::size_t> componentToStep;
  for (const auto& [stepIndex, executionStep] :
       executionPlan | SILICON::views::enumerate) {
    for (const auto& comp : executionStep.components) {
      componentToStep[comp.get()] = stepIndex;
      compiledComponents.insert(comp.get());
    }
  }

  std::vector<std::vector<std::size_t>> stepGraph(executionPlan.size());
  const auto&                           graph = circuit->getGraph();

  for (const auto edge : boost::make_iterator_range(boost::edges(graph))) {
    const auto sourceComp = graph[boost::source(edge, graph)].component;
    const auto targetComp = graph[boost::target(edge, graph)].component;
    if (!sourceComp || !targetComp)
      continue;

    const auto sourceIt = componentToStep.find(sourceComp.get());
    const auto targetIt = componentToStep.find(targetComp.get());
    if (sourceIt == componentToStep.end() || targetIt == componentToStep.end()
        || sourceIt->second == targetIt->second)
      continue;

    auto& successors = stepGraph[sourceIt->second];
    if (!std::ranges::contains(successors, targetIt->second))
      successors.push_back(targetIt->second);
  }

  // Direct listeners are normally a sparse subset of the plan, so retain a compact
  // vector here. The transitive cones below are dense enough to benefit from bitsets.
  std::unordered_map<uint64_t, std::vector<std::size_t>> seedStepsByWire;
  for (const auto vertex : boost::make_iterator_range(boost::vertices(graph))) {
    const auto comp = graph[vertex].component;
    if (!comp)
      continue;

    const auto stepIt = componentToStep.find(comp.get());
    if (stepIt == componentToStep.end())
      continue;

    auto inputWires =
        comp->inputBuses() | std::views::join
        | std::views::filter([](const auto& wire) { return static_cast<bool>(wire); });

    for (const auto& wire : inputWires) {
      auto& seeds = seedStepsByWire[wire->getId()];
      if (!std::ranges::contains(seeds, stepIt->second))
        seeds.push_back(stepIt->second);
    }
  }

  std::unordered_map<std::vector<std::size_t>, ExecutionStepSet, StepVectorHash>
      affectedStepsBySeedSet;
  affectedStepsBySeedSet.reserve(seedStepsByWire.size());
  for (auto& [wireId, seedSteps] : seedStepsByWire) {
    std::ranges::sort(seedSteps);

    const auto cachedAffectedSteps = affectedStepsBySeedSet.find(seedSteps);
    if (cachedAffectedSteps != affectedStepsBySeedSet.end()) {
      forwardExecutionStepsByWire.emplace(wireId, cachedAffectedSteps->second);
      continue;
    }

    ExecutionStepSet affectedSteps(executionPlan.size());
    ExecutionStepSet frontier(executionPlan.size());
    for (const auto stepIndex : seedSteps) {
      if (stepIndex >= frontier.size())
        throw std::logic_error(
            "Execution-plan seed index exceeds the compiled plan size");
      frontier.set(stepIndex);
    }
    while (frontier.any()) {
      affectedSteps |= frontier;

      ExecutionStepSet successors(executionPlan.size());
      for (auto stepIndex = frontier.find_first(); stepIndex != ExecutionStepSet::npos;
           stepIndex      = frontier.find_next(stepIndex)) {
        if (stepIndex >= stepGraph.size())
          throw std::logic_error(
              "Forward-cone index exceeds the compiled step graph size");
        for (const auto successor : stepGraph[stepIndex]) {
          if (successor >= successors.size())
            throw std::logic_error(
                "Forward-cone successor exceeds the compiled plan size");
          successors.set(successor);
        }
      }

      successors &= ~affectedSteps;
      frontier = std::move(successors);
    }

    auto [insertedAffectedSteps, _inserted] =
        affectedStepsBySeedSet.emplace(seedSteps, std::move(affectedSteps));
    forwardExecutionStepsByWire.emplace(wireId, insertedAffectedSteps->second);
  }

  simulationLog.debug(std::format("Compiled {} simulation steps", executionPlan.size()));
}

void Simulator::enableFstTracing(std::string_view       fileName,
                                 CircuitWriter::Options options)
{
  if (!traceBuses.empty()) {
    setFstWriter(
        std::make_unique<CircuitWriter>(fileName, traceBuses, std::move(options)));
  } else {
    setFstWriter(std::make_unique<CircuitWriter>(fileName, *circuit, std::move(options)));
  }
}

void Simulator::setFstWriter(std::unique_ptr<CircuitWriter> writer)
{
  fstWriter = std::move(writer);
  emitTraceSnapshot();
}

void Simulator::setTraceBuses(std::vector<CircuitWriter::NamedBus> buses)
{
  traceBuses = std::move(buses);
  previousTraceValues.reset();
  emitTraceSnapshot();
}

void Simulator::setTraceSink(TraceSink sink)
{
  traceSink = std::move(sink);
  previousTraceValues.reset();
  emitTraceSnapshot();
}

void Simulator::setTracingEnabled(const bool enabled)
{
  setFstTracingEnabled(enabled);
  setLiveTracingEnabled(enabled);
}

void Simulator::setFstTracingEnabled(const bool enabled)
{
  if (fstTracingEnabled == enabled)
    return;
  fstTracingEnabled = enabled;
  if (!enabled) {
    fstTraceGapStart = currentTime;
    return;
  }
  if (fstWriter && fstTraceGapStart && *fstTraceGapStart < currentTime) {
    fstWriter->emitUnknownSnapshot(*fstTraceGapStart);
    fstWriter->flush();
  }
  fstTraceGapStart.reset();
  emitTraceSnapshot();
}

void Simulator::setLiveTracingEnabled(const bool enabled)
{
  if (liveTracingEnabled == enabled)
    return;
  liveTracingEnabled = enabled;
  if (!enabled) {
    liveTraceGapStart = currentTime;
    return;
  }
  // Mark an unobserved interval without changing circuit wires or the FST trace.
  if (traceSink && liveTraceGapStart && *liveTraceGapStart < currentTime) {
    std::vector<BusValue> values;
    values.reserve(traceBuses.size());
    for (const auto& [name, bus] : traceBuses)
      values.emplace_back(bus.size(), State::UNKNOWN);
    if (!values.empty())
      traceSink(*liveTraceGapStart, values);
  }
  liveTraceGapStart.reset();
  previousTraceValues.reset();
  emitTraceSnapshot();
}

void Simulator::emitTraceSnapshot()
{
  // libfst defers flushing until the next timestamp. Flushing a time-only
  // section can duplicate its time origin, so request a flush only after writes.
  if (fstTracingEnabled && fstWriter && fstWriter->emitSnapshot(currentTime))
    fstWriter->flush();

  if (!liveTracingEnabled || !traceSink || traceBuses.empty())
    return;

  std::vector<BusValue> values;
  values.reserve(traceBuses.size());
  for (const auto& [name, bus] : traceBuses)
    values.push_back(bus.getCurrentValue());

  if (!previousTraceValues || *previousTraceValues != values) {
    traceSink(currentTime, values);
    previousTraceValues = std::move(values);
  }
}

Simulator::PendingTransitionKey
Simulator::pendingTransitionKey(const Wire_ptr& target, const Component_weakPtr& source)
{
  const auto sourceAddress = reinterpret_cast<std::uintptr_t>(source.lock().get());
  return {target ? target->getId() : 0, sourceAddress};
}

void Simulator::scheduleDelayedWireUpdate(const Wire_ptr& target, const State newState,
                                          const uint64_t           delay,
                                          const Component_weakPtr& source)
{
  const auto key = pendingTransitionKey(target, source);

  auto visibleState = target->getCurrentState();
  if (activeTimedTransitions) {
    const auto staged = activeTimedTransitions->find(key);
    if (staged != activeTimedTransitions->end())
      visibleState = staged->second.state;
  }
  if (visibleState == newState) {
    pendingTransitions.erase(key);
    return;
  }

  // An unchanged result must keep its original inertial deadline, even when
  // another input change causes the component to be evaluated again.
  const auto pending = pendingTransitions.find(key);
  if (pending != pendingTransitions.end() && pending->second.state == newState)
    return;

  if (delay > std::numeric_limits<uint64_t>::max() - currentTime)
    throw std::overflow_error("Delayed transition exceeds simulation time range");
  const uint64_t eventTime = currentTime + delay;

  pendingTransitions[key] = {eventTime, newState};
  eventQueue.push({eventTime, target, newState, source});
}

bool Simulator::shouldStageSequentialOutput(const Component_weakPtr& source) const
{
  const auto sourceComponent = source.lock();
  return stageSequentialOutputs && sourceComponent
         && sourceComponent->usesStagedSequentialOutputs();
}

void Simulator::stageSequentialWireUpdate(const Wire_ptr& target, const State newState,
                                          const Component_weakPtr& source)
{
  const auto key = pendingTransitionKey(target, source);
  pendingTransitions.erase(key);

  if (target->getCurrentState() == newState) {
    stagedSequentialTransitions.erase(key);
    return;
  }

  stagedSequentialTransitions[key] = {target, newState, source};
}

void Simulator::stageCyclicWireUpdate(const Wire_ptr& target, const State newState,
                                      const Component_weakPtr& source)
{
  if (!pendingTransitions.empty())
    pendingTransitions.erase(pendingTransitionKey(target, source));

  auto& staging = *activeCyclicStaging;
  auto  it      = staging.indices.find(target->getId());
  if (it == staging.indices.end()) {
    // Components normally write their declared outputs. Preserve staging for an
    // undeclared target as well, extending this step's reusable buffer once.
    const auto index = staging.wires.size();
    staging.wires.push_back(target);
    staging.writes.emplace_back();
    it = staging.indices.emplace(target->getId(), index).first;
  }

  // Even a write equal to s_k remains marked, so another source cannot hide it.
  auto& staged = staging.writes[it->second];
  if (!staged.written) {
    staged.written = true;
    staged.source  = source;
    staged.state   = newState;
    staging.dirtyWires.push_back(it->second);
    return;
  }

  if (staged.source.lock() == source.lock()) {
    // Repeated writes by one source retain its last value, as the keyed map did.
    staged.state = newState;
    return;
  }

  // Keep the two lowest source addresses so even three or more drivers give
  // an unowned wire the same owner regardless of evaluation order.
  if (!staged.conflict) {
    staged.conflictingSource = source;
    staged.conflict           = true;
  }

  const auto before = std::less<const Component*>{};
  if (before(source.lock().get(), staged.source.lock().get())) {
    staged.conflictingSource = staged.source;
    staged.source            = source;
    return;
  }

  if (before(source.lock().get(), staged.conflictingSource.lock().get()))
    staged.conflictingSource = source;
}

void Simulator::discardStagedCyclicTransitions(CyclicStaging& staging)
{
  for (const auto index : staging.dirtyWires) {
    auto& staged = staging.writes[index];
    staged.source.reset();
    staged.conflictingSource.reset();
    staged.written  = false;
    staged.conflict = false;
  }
  staging.dirtyWires.clear();
}

bool Simulator::commitStagedCyclicTransitions(CyclicStaging& staging)
{
  bool changed = false;
  for (const auto index : staging.dirtyWires) {
    const auto& target = staging.wires[index];
    auto&       staged = staging.writes[index];
    // All writes were staged, so this is still the wire's state at cycle start.
    const auto previous = target->getCurrentState();

    if (!staged.conflict) {
      if (previous != staged.state) {
        if (activePreviousWireStates)
          capturePreviousWireState(*activePreviousWireStates, target);
        target->setCurrentState(staged.state, staged.source);
      }
    } else {
      // Distinct sources claimed the same output in this delta-cycle. Both writes
      // pass through Wire's ownership check. A fixed source order also makes the
      // initial owner independent of the SCC's component evaluation order.
      if (activePreviousWireStates)
        capturePreviousWireState(*activePreviousWireStates, target);
      target->setCurrentState(State::ERROR, staged.source);
      target->setCurrentState(State::ERROR, staged.conflictingSource);
    }

    changed |= target->getCurrentState() != previous;
  }
  discardStagedCyclicTransitions(staging);
  return changed;
}

std::vector<Bus> Simulator::commitStagedSequentialTransitions(
    std::unordered_map<uint64_t, State>& previousWireStates)
{
  std::vector<Bus> changedBuses;

  auto transitions = std::move(stagedSequentialTransitions);
  stagedSequentialTransitions.clear();

  for (const auto& [_key, transition] : transitions) {
    if (!transition.target || transition.target->getCurrentState() == transition.state)
      continue;

    capturePreviousWireState(previousWireStates, transition.target);
    transition.target->setCurrentState(transition.state, transition.source);
    changedBuses.push_back(Bus{transition.target});
  }

  return changedBuses;
}

bool Simulator::isDelayedEventPending(const TimedEvent& event) const
{
  if (!event.targetWire)
    return false;

  const auto key = pendingTransitionKey(event.targetWire, event.source);
  const auto it  = pendingTransitions.find(key);
  return it != pendingTransitions.end() && it->second.time == event.time
         && it->second.state == event.newState;
}

std::vector<Simulator::ExecutionStep>
Simulator::compileExecutionPlan(std::span<const Circuit::SimulationBlock> blocks)
{
  std::vector<ExecutionStep> plan;

  for (const auto& block : blocks) {
    if (!block.isCyclic) {
      for (const auto& weakComp : block.executionOrder) {
        if (auto comp = weakComp.lock())
          plan.emplace_back(false, std::vector<Component_ptr>{std::move(comp)});
      }
      continue;
    }

    std::vector<Component_ptr>     cyclicComps;
    const auto&                    blockGraph = block.circuit.getGraph();
    auto [viBegin, viEnd]                     = boost::vertices(blockGraph);
    for (const auto vertex : std::ranges::subrange(viBegin, viEnd)) {
      if (auto comp = blockGraph[vertex].component)
        cyclicComps.push_back(comp);
    }

    if (!cyclicComps.empty()) {
      ExecutionStep step(true, std::move(cyclicComps));
      auto&         staging = *step.cyclicStaging;

      auto outputWires =
          step.components
          | std::views::transform([](const auto& comp) -> const std::vector<Bus>& {
              return comp->outputBuses();
            })
          | std::views::join | std::views::join
          | std::views::filter([](const auto& wire) { return static_cast<bool>(wire); });
      for (const auto& wire : outputWires) {
        const auto index = staging.wires.size();
        if (staging.indices.emplace(wire->getId(), index).second)
          staging.wires.push_back(wire);
      }
      staging.writes.resize(staging.wires.size());
      staging.dirtyWires.reserve(staging.wires.size());
      plan.push_back(std::move(step));
    }
  }

  return plan;
}

bool Simulator::evaluateExecutionStep(const ExecutionStep& step, const Context& context,
                                      const CancellationCheck& isCancelled)
{
  if (cancellationRequested(isCancelled))
    return false;

  if (!step.isCyclic) {
    for (const auto& comp : step.components) {
      if (cancellationRequested(isCancelled))
        return false;

      comp->simulate(*this, context);
    }
    return true;
  }

  auto&       staging               = *step.cyclicStaging;
  auto* const previousCyclicStaging = activeCyclicStaging;
  activeCyclicStaging = &staging;
  boost::scope::scope_exit restoreStaging([&] {
    discardStagedCyclicTransitions(staging);
    activeCyclicStaging = previousCyclicStaging;
  });

  for (int i = 0; i < maxTransitionsPerDeltaCycle; ++i) {
    if (cancellationRequested(isCancelled))
      return false;

    // No wire changes during evaluation, so every component reads the same s_k.
    // Applying the collected writes afterward produces s_(k+1) in one commit.
    for (const auto& comp : step.components) {
      if (cancellationRequested(isCancelled))
        return false;
      comp->simulate(*this, context);
    }

    if (!commitStagedCyclicTransitions(staging))
      return true;
  }

  const std::string errorMsg =
      "Delta cycle limit exceeded! Unstable zero-delay loop detected.";
  simulationLog.warning(errorMsg);
  throw std::runtime_error(errorMsg);
}

bool Simulator::evaluateExecutionPlan(std::span<const ExecutionStep> steps,
                                      const Context&                  context,
                                      const CancellationCheck&        isCancelled)
{
  for (const auto& step : steps) {
    if (!evaluateExecutionStep(step, context, isCancelled))
      return false;
  }
  return true;
}

bool Simulator::evaluateExecutionSteps(const ExecutionStepSet&  steps,
                                       const Context&           context,
                                       const CancellationCheck& isCancelled)
{
  if (steps.size() != executionPlan.size())
    throw std::logic_error(
        "Execution-step set size does not match the compiled plan size");

  for (auto stepIndex = steps.find_first(); stepIndex != ExecutionStepSet::npos;
       stepIndex      = steps.find_next(stepIndex)) {
    if (!evaluateExecutionStep(executionPlan[stepIndex], context, isCancelled))
      return false;
  }
  return true;
}

Simulator::ExecutionStepSet
Simulator::getForwardExecutionSteps(std::span<const Bus> changedBuses) const
{
  ExecutionStepSet steps(executionPlan.size());

  for (const auto& bus : changedBuses) {
    for (const auto& wire : bus) {
      if (!wire)
        continue;

      const auto it = forwardExecutionStepsByWire.find(wire->getId());
      if (it == forwardExecutionStepsByWire.end())
        continue;

      if (it->second.size() != executionPlan.size())
        throw std::logic_error(
            "Cached forward-cone size does not match the compiled plan size");
      steps |= it->second;
    }
  }

  return steps;
}

void Simulator::updateWire(const Wire_ptr& target, const State newState,
                           const uint64_t delay, const Component_weakPtr& source)
{
  if (!target)
    return;

  if (delay != 0) {
    scheduleDelayedWireUpdate(target, newState, delay, source);
    return;
  }

  if (activeTimedTransitions) {
    const auto key = pendingTransitionKey(target, source);
    pendingTransitions.erase(key);
    (*activeTimedTransitions)[key] = {target, newState, source};
    return;
  }

  if (shouldStageSequentialOutput(source)) {
    stageSequentialWireUpdate(target, newState, source);
    return;
  }

  if (activeCyclicStaging) {
    stageCyclicWireUpdate(target, newState, source);
    return;
  }

  pendingTransitions.erase(pendingTransitionKey(target, source));

  if (target->getCurrentState() == newState)
    return;

  if (activePreviousWireStates)
    capturePreviousWireState(*activePreviousWireStates, target);

  target->setCurrentState(newState, source);
}

void Simulator::updateBus(const Bus& bus, const BusValue& value, const uint64_t delay,
                          const Component_weakPtr& source)
{
  if (value.size() != bus.size()) {
    throw std::invalid_argument(
        std::format("Trying to set size {} bus to size {} busValue", bus.size(),
        value.size()));
  }

  for (auto i = 0uz; i < bus.size(); ++i) {
    updateWire(bus[i], value[i], delay, source);
  }
}

bool Simulator::beginSequentialCapture(const Component_weakPtr& source,
                                       std::function<void()>    restore)
{
  auto owner = source.lock();
  if (!owner || !owner->usesStagedSequentialOutputs())
    throw std::invalid_argument(
        "Sequential capture requires a source with staged outputs");
  if (!stageSequentialOutputs)
    return true;
  return sequentialCaptureRestores.try_emplace(owner.get(), std::move(restore)).second;
}

void Simulator::discardStagedSequentialTransitions()
{
  stagedSequentialTransitions.clear();
  for (auto& [owner, restore] : sequentialCaptureRestores)
    restore();
  sequentialCaptureRestores.clear();
}

Simulator::RunResult
Simulator::evaluateExecutionPlanAndTrace(std::span<const ExecutionStep> steps,
                                         const Context&                  context,
                                         const CancellationCheck&        isCancelled)
{
  if (!evaluateExecutionPlan(steps, context, isCancelled))
    return RunResult::Cancelled;

  emitTraceSnapshot();
  return RunResult::Completed;
}

Simulator::RunResult Simulator::evaluateForwardConeAndTrace(
    std::span<const Bus>                changedBuses,
    std::unordered_map<uint64_t, State> previousWireStates,
    const CancellationCheck& isCancelled, const bool enableSequentialStaging)
{
  Context                    context{false, changedBuses, std::move(previousWireStates)};
  auto                       steps = getForwardExecutionSteps(changedBuses);
  const EvaluationStateGuard evaluationState(*this, &context.previousWireStates,
                                             enableSequentialStaging);

  try {
    std::vector<Bus> committedBuses;
    // Keep every pass staged: a committed output may itself clock another storage
    // element. Publishing that element's outputs immediately would let downstream
    // components observe new data on the same edge, depending on plan order.
    for (int delta = 0; ; ++delta) {
      evaluationState.setActivePreviousWireStates(&context.previousWireStates);
      if (!evaluateExecutionSteps(steps, context, isCancelled)
          || cancellationRequested(isCancelled)) {
        discardStagedSequentialTransitions();
        return RunResult::Cancelled;
      }
      if (stagedSequentialTransitions.empty()) {
        sequentialCaptureRestores.clear();
        break;
      }
      if (delta >= maxTransitionsPerDeltaCycle)
        throw std::runtime_error("Sequential delta cycle limit exceeded");

      // Internal state is already captured. Only externally observable wire
      // changes advance here; no owner or unchanged-output cone is rescheduled.
      std::unordered_map<uint64_t, State> nextPreviousStates;
      committedBuses = commitStagedSequentialTransitions(nextPreviousStates);
      sequentialCaptureRestores.clear();
      steps = getForwardExecutionSteps(committedBuses);
      // Each output boundary gets fresh edge history and capture claims.
      context = Context{false, committedBuses, std::move(nextPreviousStates)};
    }

    emitTraceSnapshot();
    return RunResult::Completed;
  } catch (...) {
    discardStagedSequentialTransitions();
    throw;
  }
}

Simulator::RunResult Simulator::run(uint64_t duration, CancellationCheck isCancelled)
{
  return runSliceImpl(duration, std::numeric_limits<uint64_t>::max(),
                      std::move(isCancelled), true);
}

WakeupId Simulator::scheduleWakeup(const Component_weakPtr& component,
                                   const uint64_t           delay)
{
  const auto owner = component.lock();
  if (!owner || !compiledComponents.contains(owner.get()) || delay == 0)
    throw std::invalid_argument(
        "Component wakeups require a circuit component and positive timing");
  if (delay > std::numeric_limits<uint64_t>::max() - currentTime || nextWakeupId == 0)
    throw std::overflow_error("Component wakeup exceeds simulation time or ID range");

  const auto id   = nextWakeupId++;
  const auto time = currentTime + delay;

  wakeupRegistrations.emplace(id, component);
  eventQueue.push({time, nullptr, State::UNKNOWN, component, id});
  return id;
}

void Simulator::cancelWakeup(const WakeupId id)
{
  wakeupRegistrations.erase(id);
}

bool Simulator::isWakeupActive(const WakeupId           id,
                               const Component_weakPtr& component) const
{
  const auto owner = component.lock();
  const auto it    = wakeupRegistrations.find(id);
  return owner && it != wakeupRegistrations.end() && it->second.lock() == owner;
}

void Simulator::discardStaleEvents()
{
  while (!eventQueue.empty()) {
    const auto& event = eventQueue.top();
    if (event.wakeupEvent) {
      const auto it = wakeupRegistrations.find(event.wakeupEvent);
      if (it != wakeupRegistrations.end() && !it->second.expired())
        break;
      if (it != wakeupRegistrations.end())
        wakeupRegistrations.erase(it);
    } else if (isDelayedEventPending(event)) {
      break;
    }
    eventQueue.pop();
  }
}

std::optional<uint64_t> Simulator::nextEventTime()
{
  discardStaleEvents();
  return eventQueue.empty() ? std::nullopt : std::optional(eventQueue.top().time);
}

Simulator::RunResult Simulator::runSlice(const std::optional<uint64_t> duration,
                                         const uint64_t                maxEventBatches,
                                         CancellationCheck             isCancelled)
{
  return runSliceImpl(duration, maxEventBatches, std::move(isCancelled), true, false);
}

Simulator::RunResult Simulator::runSliceImpl(const std::optional<uint64_t> duration,
                                             const uint64_t    maxEventBatches,
                                             CancellationCheck isCancelled,
                                             const bool        includeEndTime,
                                             const bool        enforceStepLimit)
{
  if (maxEventBatches == 0)
    throw std::invalid_argument("Simulation slice requires a positive batch budget");
  if (duration && *duration > std::numeric_limits<uint64_t>::max() - currentTime)
    throw std::overflow_error("Run exceeds simulation time range");
  const auto minimumEndTime =
      duration ? std::optional(currentTime + *duration) : std::nullopt;

  uint64_t processedSteps = 0;
  for (;;) {
    discardStaleEvents();
    if (cancellationRequested(isCancelled))
      return RunResult::Cancelled;
    if (eventQueue.empty())
      break;
    if (minimumEndTime) {
      const auto nextTime = eventQueue.top().time;
      if (includeEndTime ? nextTime > *minimumEndTime : nextTime >= *minimumEndTime)
        break;
    }
    if (enforceStepLimit && processedSteps >= maxSimulationSteps.load()) {
      simulationLog.warning("Simulation step limit exceeded before the event queue "
                            "stabilized. This might be an unstable circuit.");
      return RunResult::StepLimitReached;
    }
    if (processedSteps >= maxEventBatches)
      return RunResult::Yielded;
    ++processedSteps;

    const auto result = processNextEventBatch(isCancelled);
    if (result != RunResult::Completed)
      return result;
  }

  if (minimumEndTime) {
    currentTime = *minimumEndTime;
    if (fstTracingEnabled && fstWriter)
      fstWriter->advanceTime(currentTime);
  }

  return RunResult::Completed;
}

Simulator::RunResult Simulator::runUntilIdle(CancellationCheck isCancelled)
{
  simulationLog.info("Running simulation until pending events are idle");

  uint64_t processedSteps = 0;
  for (;;) {
    discardStaleEvents();
    if (cancellationRequested(isCancelled))
      return RunResult::Cancelled;
    if (eventQueue.empty())
      break;
    if (processedSteps >= maxSimulationSteps) {
      simulationLog.warning("Simulation step limit exceeded before the event queue "
                            "stabilized. This might be an unstable circuit.");
      return RunResult::StepLimitReached;
    }
    ++processedSteps;

    const auto result = processNextEventBatch(isCancelled);
    if (result != RunResult::Completed)
      return result;
  }

  simulationLog.info("Circuit state stabilized (simulation complete)");
  return RunResult::Completed;
}

Simulator::RunResult
Simulator::processNextEventBatch(const CancellationCheck& isCancelled)
{
  // Stop only between event batches so a timestamp is never left half-applied.
  if (cancellationRequested(isCancelled))
    return RunResult::Cancelled;

  currentTime = eventQueue.top().time;
  std::vector<Bus>                    changedBuses;
  std::unordered_map<uint64_t, State> previousWireStates;

  // Delayed inputs and clock writes share one commit before sequential capture:
  // inputs at an edge are visible to the flip-flops capturing that edge.
  StagedTransitions       transitions;
  std::vector<TimedEvent> wakeups;

  while (!eventQueue.empty() && eventQueue.top().time == currentTime) {
    auto ev = eventQueue.top();
    eventQueue.pop();

    if (ev.wakeupEvent != 0) {
      wakeups.push_back(std::move(ev));
      continue;
    }

    if (!isDelayedEventPending(ev))
      continue;

    const auto key = pendingTransitionKey(ev.targetWire, ev.source);
    pendingTransitions.erase(key);
    transitions[key] = {ev.targetWire, ev.newState, ev.source};
  }

  {
    activeTimedTransitions = &transitions;
    const boost::scope::scope_exit restoreStaging(
        [this] { activeTimedTransitions = nullptr; });
    for (const auto& wakeup : wakeups) {
      const auto it = wakeupRegistrations.find(wakeup.wakeupEvent);
      if (it == wakeupRegistrations.end())
        continue;
      const auto component = it->second.lock();
      if (!component) {
        wakeupRegistrations.erase(it);
        continue;
      }
      wakeupRegistrations.erase(it);
      component->simulate(*this, Context{false, {}, {}, wakeup.wakeupEvent});
    }
  }

  // Group every claim before comparing values: equal values from distinct
  // sources still conflict, including writes equal to the old wire state.
  std::unordered_map<uint64_t, std::vector<const StagedWireTransition*>> writesByWire;
  for (const auto& [key, transition] : transitions)
    writesByWire[transition.target->getId()].push_back(&transition);
  for (auto& [id, writes] : writesByWire) {
    std::ranges::sort(writes, [](const auto* a, const auto* b) {
      return std::less<const Component*>{}(a->source.lock().get(),
                                           b->source.lock().get());
    });
    const auto& target   = writes.front()->target;
    const auto  previous = target->getCurrentState();
    capturePreviousWireState(previousWireStates, target);
    // The transition map already coalesces repeated writes by one source.
    if (writes.size() > 1) {
      // Match cyclic staging's deterministic ownership and conflict handling.
      target->setCurrentState(State::ERROR, writes[0]->source);
      target->setCurrentState(State::ERROR, writes[1]->source);
    } else if (previous != writes.front()->state) {
      target->setCurrentState(writes.front()->state, writes.front()->source);
    }
    if (target->getCurrentState() != previous)
      changedBuses.push_back(Bus{target});
  }

  if (changedBuses.empty()) {
    if (!wakeups.empty())
      emitTraceSnapshot();
    return RunResult::Completed;
  }

  return evaluateForwardConeAndTrace(changedBuses, std::move(previousWireStates),
                                     isCancelled);
}

Simulator::RunResult Simulator::simulateWaveform(
    const uint64_t duration, std::span<const Sample> inputSnapshots,
    std::span<const WaveformInputDriver> inputDrivers, CancellationCheck isCancelled)
{
  for (std::size_t sampleIndex = 0; sampleIndex < inputSnapshots.size();) {
    const uint64_t sampleTime = inputSnapshots[sampleIndex].time;
    if (sampleTime > currentTime) {
      // Inputs at a clock timestamp settle before that timestamp's clock capture,
      // just like delayed data committed together with a periodic clock edge.
      const auto result =
          runSliceImpl(sampleTime - currentTime, std::numeric_limits<uint64_t>::max(),
                       isCancelled, false);
      if (result != RunResult::Completed)
        return result;
    }

    std::vector<BusValue> values = inputSnapshots[sampleIndex].values;
    ++sampleIndex;
    while (sampleIndex < inputSnapshots.size()
           && inputSnapshots[sampleIndex].time == sampleTime) {
      const auto& sameTimeValues = inputSnapshots[sampleIndex].values;
      if (values.size() < sameTimeValues.size())
        values.resize(sameTimeValues.size());
      for (std::size_t i = 0; i < sameTimeValues.size(); ++i)
        values[i] = sameTimeValues[i];
      ++sampleIndex;
    }

    const auto result = applyWaveformInputSample(values, inputDrivers, isCancelled);
    if (result != RunResult::Completed)
      return result;
    const auto settled = run(0, isCancelled);
    if (settled != RunResult::Completed)
      return settled;
  }

  if (duration > currentTime)
    return run(duration - currentTime, isCancelled);
  return RunResult::Completed;
}

Simulator::RunResult
Simulator::applyWaveformInputSample(std::span<const BusValue>            values,
                                    std::span<const WaveformInputDriver> inputDrivers,
                                    const CancellationCheck&             isCancelled)
{
  if (cancellationRequested(isCancelled))
    return RunResult::Cancelled;

  bool             inputsChanged = false;
  const auto       inputCount    = std::min(values.size(), inputDrivers.size());
  std::vector<Bus> changedBuses;
  std::unordered_map<uint64_t, State> previousWireStates;
  for (std::size_t i = 0; i < inputCount; ++i) {
    const auto& driver     = inputDrivers[i];
    auto        bus    = driver.bus;
    const auto  normalized = SILICON::wireUtils::normalizeBusValue(values[i], bus.size());

    if (bus.getCurrentValue() != normalized) {
      inputsChanged = true;
      changedBuses.push_back(bus);
      capturePreviousBusStates(previousWireStates, bus);
    }
    (void)bus.forceSetCurrentValue(normalized, driver.source);
  }

  if (!inputsChanged)
    return RunResult::Completed;

  return evaluateForwardConeAndTrace(changedBuses, std::move(previousWireStates),
                                     isCancelled);
}

void Simulator::setMaxSimulationSteps(uint64_t value)
{
  maxSimulationSteps = std::max<uint64_t>(1, value);
}

void Simulator::setMaxTransitionsPerDeltaCycle(int value)
{
  maxTransitionsPerDeltaCycle = std::max(1, value);
}

uint64_t Simulator::getMaxSimulationSteps()
{
  return maxSimulationSteps;
}

int Simulator::getMaxTransitionsPerDeltaCycle()
{
  return maxTransitionsPerDeltaCycle;
}

Simulator::RunResult Simulator::setBus(Bus bus, BusValue value,
                                       CancellationCheck isCancelled)
{
  return setBus(std::move(bus), value, {}, std::move(isCancelled));
}

Simulator::RunResult Simulator::setBus(Bus bus, BusValue value,
                                       const Component_weakPtr& source,
                                       CancellationCheck        isCancelled)
{
  if (cancellationRequested(isCancelled))
    return RunResult::Cancelled;

  value = SILICON::wireUtils::normalizeBusValue(value, bus.size());

  // Early return if bus current value == new value (only if the prev value is valid)
  if (!bus.isInErrorState() && !bus.hasUnknowns()) {
    BusValue currentVal = bus.getCurrentValue();
    if (currentVal == value)
      return RunResult::Completed;
  }

  std::vector<Bus>                    changedBuses{bus};
  std::unordered_map<uint64_t, State> previousWireStates;
  capturePreviousBusStates(previousWireStates, bus);

  (void)bus.forceSetCurrentValue(value, source);

  return evaluateForwardConeAndTrace(changedBuses, std::move(previousWireStates),
                                     isCancelled);
}

Simulator::RunResult Simulator::simulateBus(const Bus& bus, CancellationCheck isCancelled)
{
  Circuit subCircuit = circuit->getBackwardsSubgraph(bus);
  auto    blocks     = subCircuit.splitCyclic();
  auto    plan       = compileExecutionPlan(blocks);

  const Context context{true, {}};
  return evaluateExecutionPlanAndTrace(plan, context, isCancelled);
}

}  // namespace SILICON::simulation
