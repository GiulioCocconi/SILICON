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

#pragma once
#include <atomic>
#include <boost/dynamic_bitset.hpp>
#include <core/circuit.hpp>
#include <core/component.hpp>
#include <core/siliconFst.hpp>
#include <core/siliconWaveform.hpp>
#include <cstdint>
#include <functional>
#include <memory>
#include <queue>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace SILICON::simulation {

using namespace SILICON::core;
using namespace SILICON::waveform;
using namespace SILICON::waveform::fst;

/**
 * @brief Represents a timed event in the simulation.
 */
struct TimedEvent {
  /** @brief Simulation time at which the event occurs */
  uint64_t time;

  /** @brief The wire to update */
  Wire_ptr targetWire;

  /** @brief The new state to set on the wire */
  State newState;

  /** @brief The component that is the source of this state change */
  Component_weakPtr source;

  /** @brief Nonzero for a one-shot component wakeup rather than a wire update. */
  WakeupId wakeupEvent = 0;

  /** @brief Comparison operator for priority queue ordering */
  bool operator>(const TimedEvent& other) const
  {
    return time != other.time ? time > other.time : wakeupEvent > other.wakeupEvent;
  }
};

/**
 * @class Simulator
 * @brief Executes event-driven simulation of a Circuit.
 *
 * The Simulator manages the execution of a digital circuit using an event-driven
 * simulation paradigm. It handles both acyclic circuit parts (executed once in
 * topological order) and cyclic parts (executed iteratively using delta cycles until
 * convergence).
 *
 * @note The simulator compiles the circuit topology into a reusable execution plan.
 * The topology must remain fixed for the simulator's lifetime.
 */
class Simulator {
public:
  /** @brief Receives encoded waveform values for a simulation timestamp. */
  using TraceSink = std::function<void(uint64_t, const std::vector<BusValue>&)>;

  /** @brief Bus driven by one column of an input waveform. */
  struct WaveformInputDriver {
    Bus               bus;
    Component_weakPtr source;
  };

  /**
   * @brief Framework-independent cooperative cancellation callback.
   * @return True when the active operation should stop at its next checkpoint
   */
  using CancellationCheck = std::function<bool()>;

  /** @brief Outcome of a cancellable simulator operation. */
  enum class RunResult {
    Completed,        /**< The requested operation completed normally */
    Cancelled,        /**< The caller requested cancellation */
    StepLimitReached, /**< The configured simulation step limit was reached */
    Yielded           /**< A runSlice batch budget was consumed; work remains */
  };

  /** @brief Logical edge observed for one wire during a reactive evaluation. */
  enum class EdgeType {
    RISE,     /**< LOW -> HIGH */
    FALL,     /**< HIGH -> LOW */
    UNKNOWN,  /**< A changed transition involving UNKNOWN or HIGH_IMPEDANCE */
    NO_CHANGE /**< No captured change for this evaluation */
  };

  /**
   * @brief Classifies one wire's transition in a simulation context.
   *
   * @param context Reactive evaluation context with previous wire states
   * @param wire Wire to inspect
   * @return RISE, FALL, UNKNOWN, or NO_CHANGE for this evaluation
   */
  [[nodiscard]] static EdgeType edgeType(const Context& context, const Wire_ptr& wire);

  /**
   * @brief Constructs a Simulator for the given circuit.
   * @param c The circuit to simulate
   * @param initialSimulationTime If != 0 also simulate the circuit using
   * initialSimulationTime as duration
   * @param fstWriter Optional waveform writer used to trace simulation snapshots
   * @param isCancelled Optional cancellation callback used during initial evaluation
   * @throws std::invalid_argument If c is null
   */
  explicit Simulator(std::shared_ptr<const Circuit> c, uint64_t initialSimulationTime = 0,
                     std::unique_ptr<CircuitWriter> fstWriter   = nullptr,
                     CancellationCheck              isCancelled = {});
  /**
   * @brief Executes the simulation for a specified duration.
   *
   * Uses an event-driven simulation paradigm with a priority queue sorted by time.
   * Processes events in chronological order, re-evaluating blocks when wire states
   * change.
   *
   * @param duration The simulation duration in time units
   * @param isCancelled Optional cooperative cancellation callback
   * @return Completion, cancellation, or step-limit outcome
   */
  RunResult run(uint64_t duration, CancellationCheck isCancelled = {});

  /**
   * @brief Advances toward current time + duration, yielding between timestamp batches.
   * @param duration Time window, or std::nullopt to process events without pacing.
   * Unpaced slices leave the current time unchanged once the event queue is empty.
   * @param maxEventBatches Positive work budget; a yielded call may be resumed by
   * passing the remaining duration. An empty time window still completes normally.
   * This cooperative API is not subject to maxSimulationSteps.
   */
  RunResult runSlice(std::optional<uint64_t> duration, uint64_t maxEventBatches,
                     CancellationCheck isCancelled = {});

  /**
   * @brief Schedules one simulate() call after a positive delay.
   * Writes are committed with other events at that timestamp before propagation.
   * The registration is consumed before dispatch; components may schedule their next
   * wakeup from simulate(). IDs are local to this simulator.
   */
  [[nodiscard]] WakeupId scheduleWakeup(const Component_weakPtr& component,
                                        uint64_t                 delay);
  void                   cancelWakeup(WakeupId id);
  [[nodiscard]] bool     isWakeupActive(WakeupId                 id,
                                        const Component_weakPtr& component) const;

  /** @brief Earliest pending event, ignoring cancelled wakeups and stale transitions. */
  [[nodiscard]] std::optional<uint64_t> nextEventTime();

  /** @brief Drains pending work, bounded by maxSimulationSteps. */
  RunResult runUntilIdle(CancellationCheck isCancelled = {});

  /**
   * @brief Drives input buses from a sampled internal waveform and runs to duration.
   *
   * Snapshot values are matched to input drivers by index. Missing values and extra
   * values are ignored, mirroring the viewer's input-only waveform behavior.
   *
   * @param duration Total simulation duration in time units
   * @param inputSnapshots Input samples in timestamp order, with values ordered like
   * inputDrivers. Samples after duration are ignored.
   * @param inputDrivers Ordered buses to drive from each snapshot
   * @param isCancelled Optional cooperative cancellation callback
   * @return Completion, cancellation, or step-limit outcome
   */
  RunResult simulateWaveform(uint64_t duration, std::span<const Sample> inputSnapshots,
                             std::span<const WaveformInputDriver> inputDrivers,
                             CancellationCheck                    isCancelled = {});

  /**
   * @brief Enables FST tracing for this simulator.
   *
   * The writer is initialized from the simulator's circuit and immediately receives a
   * snapshot for the current simulation time.
   */
  void enableFstTracing(std::string_view fileName, CircuitWriter::Options options = {});

  /**
   * @brief Installs a caller-created FST writer.
   *
   * Ownership transfers to the simulator. Passing nullptr disables tracing.
   */
  void setFstWriter(std::unique_ptr<CircuitWriter> writer);

  /**
   * @brief Configures bus-level waveform snapshots emitted by the simulator.
   *
   * The same registered buses are used for UI waveform snapshots and optional FST
   * export, ensuring both observe exactly the same simulation timing.
   */
  void setTraceBuses(std::vector<CircuitWriter::NamedBus> buses);
  void setTraceSink(TraceSink sink);

  /** @brief Pauses or resumes snapshots and FST writes without clearing trace setup. */
  void setTracingEnabled(bool enabled);
  /** @brief Controls live snapshots independently of FST recording. */
  void setLiveTracingEnabled(bool enabled);
  /** @brief Controls FST recording independently of live snapshots. */
  void setFstTracingEnabled(bool enabled);

  /**
   * @brief Updates the anonymous external bus driver and propagates changes through the
   * circuit.
   *
   * Optimized for pass-by-value buses (copies the bus).
   * Evaluates the cached forward execution steps affected by the bus.
   *
   * @param bus The bus to set
   * @param value The value to set
   * @param isCancelled Optional cooperative cancellation callback
   * @return Completion or cancellation outcome
   */
  RunResult setBus(Bus bus, BusValue value, CancellationCheck isCancelled = {});

  /**
   * @brief Updates a source component's bus contribution and propagates
   * the change through the circuit.
   *
   * Resolves this contribution together with all other sources. Evaluates the cached
   * forward execution steps affected by the bus.
   *
   * @param bus The bus to set
   * @param value The value to set
   * @param source The component driving this value
   * @param isCancelled Optional cooperative cancellation callback
   * @return Completion or cancellation outcome
   */
  RunResult setBus(Bus bus, BusValue value, const Component_weakPtr& source,
                   CancellationCheck isCancelled = {});

  /**
   * @brief Propagates changes from a bus through the circuit in reverse direction.
   *
   * Used when the bus value has changed externally and needs to update upstream
   * components. Extracts backwards subgraph and evaluates each block.
   *
   * @param bus The bus that changed
   * @param isCancelled Optional cooperative cancellation callback
   * @return Completion or cancellation outcome
   */
  RunResult simulateBus(const Bus& bus, CancellationCheck isCancelled = {});

  /**
   * @brief Updates a wire with a new state and optional delay.
   *
   * @param target The wire to update
   * @param newState The new state
   * @param delay Delay in time units (0 for immediate)
   * @param source The component that is the source of this change
   */
  void updateWire(const Wire_ptr& target, State newState, uint64_t delay,
                  const Component_weakPtr& source);

  /**
   * @brief Updates a bus to a new value through the normal wire-update path.
   *
   * Normalizes @p value to the bus width, then delegates each bit to updateWire()
   * so immediate and delayed updates share the usual simulator bookkeeping.
   *
   * @param bus The bus to update
   * @param value The new value
   * @param delay
   * @param source The component driving this value
   */
  void updateBus(const Bus& bus, const BusValue& value, uint64_t delay,
                 const Component_weakPtr& source);

  /**
   * @brief Claims one immediate state capture in the current sequential output pass.
   *
   * Returns false on repeated SCC visits in the same pass. On true, the component
   * updates its internal state immediately and publishes through updateWire/Bus
   * with usesStagedSequentialOutputs(), just like other sequential components.
   *
   * The nonthrowing restore callback undoes that capture if evaluation is cancelled
   * or throws before the staged outputs commit. It must not drive wires. Successful
   * passes discard it, even when no output changes. This adds optional rollback to
   * the existing output boundary; it does not schedule internal-state commits or
   * owner reevaluation. Outside staged evaluation, returns true without saving it.
   *
   * @param source Component in this simulator that owns the state
   * @param restore Restores the state preceding the capture
   * @throws std::invalid_argument If source is expired or does not stage outputs
   */
  [[nodiscard]] bool beginSequentialCapture(const Component_weakPtr& source,
                                            std::function<void()>    restore);

  /**
   * @brief Gets the current simulation time.
   * @return Current time in simulation units
   */
  [[nodiscard]] uint64_t getCurrentTime() const { return currentTime; }

  static void setMaxSimulationSteps(uint64_t value);
  static void setMaxTransitionsPerDeltaCycle(int value);

  [[nodiscard]] static uint64_t getMaxSimulationSteps();
  [[nodiscard]] static int      getMaxTransitionsPerDeltaCycle();

private:
  using ExecutionStepSet = boost::dynamic_bitset<>;

  using PendingTransitionKey = std::pair<uint64_t, std::uintptr_t>;

  struct PendingTransitionKeyHash {
    [[nodiscard]] std::size_t operator()(const PendingTransitionKey& key) const noexcept;
  };

  struct PendingTransition {
    uint64_t time  = 0;
    State    state = State::UNKNOWN;
  };

  struct StagedWireTransition {
    Wire_ptr          target;
    State             state = State::UNKNOWN;
    Component_weakPtr source;
  };

  using StagedTransitions = std::unordered_map<PendingTransitionKey, StagedWireTransition,
                                               PendingTransitionKeyHash>;

  struct StagedCyclicWire {
    std::vector<Wire::DriverUpdate> updates;
  };

  struct CyclicStaging {
    // Compiled output-wire slots are reused; only dirty slots are visited at commit.
    std::vector<Wire_ptr>                     wires;
    std::unordered_map<uint64_t, std::size_t> indices;
    std::vector<StagedCyclicWire>             writes;
    std::vector<std::size_t>                  dirtyWires;
  };

  struct ExecutionStep {
    ExecutionStep(bool cyclic, std::vector<Component_ptr> orderedComponents)
      : isCyclic(cyclic), components(std::move(orderedComponents))
    {
      if (isCyclic)
        cyclicStaging = std::make_unique<CyclicStaging>();
    }

    bool                           isCyclic = false;
    std::vector<Component_ptr>     components;
    std::unique_ptr<CyclicStaging> cyclicStaging;
  };

  class EvaluationStateGuard;

  /** @brief The circuit being simulated */
  std::shared_ptr<const Circuit> circuit;

  /** @brief Builds execution and reachability caches once, during construction. */
  void initializeExecutionPlan();

  /** @brief Compiled component/SCC execution plan in topological order */
  std::vector<ExecutionStep> executionPlan;

  /** @brief Cached downstream execution-step membership for each input wire ID */
  std::unordered_map<uint64_t, ExecutionStepSet> forwardExecutionStepsByWire;

  /** @brief Priority queue of timed events sorted by time */
  std::priority_queue<TimedEvent, std::vector<TimedEvent>, std::greater<>> eventQueue;

  std::unordered_map<WakeupId, Component_weakPtr> wakeupRegistrations;
  std::unordered_set<const Component*>            compiledComponents;
  WakeupId                                        nextWakeupId = 1;

  /** @brief Batch-local writes collected while scheduled components are evaluated. */
  StagedTransitions* activeTimedTransitions = nullptr;

  /** @brief Latest valid delayed transition for each component-output wire */
  std::unordered_map<PendingTransitionKey, PendingTransition, PendingTransitionKeyHash>
      pendingTransitions;

  /** @brief Zero-delay sequential writes waiting for the active pass to finish */
  StagedTransitions stagedSequentialTransitions;

  /** @brief Optional undo actions for immediate captures in the staged output pass.
   * Keys also prevent repeated sampling while an SCC settles. */
  std::unordered_map<const Component*, std::function<void()>> sequentialCaptureRestores;

  /** @brief Active SCC's reusable staging buffer; null outside a cyclic step. */
  CyclicStaging* activeCyclicStaging = nullptr;

  /** @brief Current simulation time */
  uint64_t currentTime = 0;

  /** @brief Optional waveform writer for simulation tracing */
  std::unique_ptr<CircuitWriter> fstWriter;

  /** @brief Bus list observed by waveform tracing */
  std::vector<CircuitWriter::NamedBus> traceBuses;

  /** @brief Optional callback for live waveform viewers */
  TraceSink                            traceSink;
  std::optional<std::vector<BusValue>> previousTraceValues;

  /** @brief Whether configured tracing currently records simulation snapshots. */
  bool                    liveTracingEnabled = true;
  bool                    fstTracingEnabled  = true;
  std::optional<uint64_t> liveTraceGapStart;
  std::optional<uint64_t> fstTraceGapStart;

  /** @brief Previous-state index being populated during the active reactive pass. */
  std::unordered_map<uint64_t, State>* activePreviousWireStates = nullptr;

  /** @brief True while reactive evaluation should stage opted-in zero-delay writes. */
  bool stageSequentialOutputs = false;

  static std::atomic<uint64_t> maxSimulationSteps;
  static std::atomic<int>      maxTransitionsPerDeltaCycle;

  /**
   * @brief Emits a waveform snapshot when tracing is enabled.
   */
  void emitTraceSnapshot();

  RunResult runSliceImpl(std::optional<uint64_t> duration, uint64_t maxEventBatches,
                         CancellationCheck isCancelled, bool includeEndTime,
                         bool enforceStepLimit = true);

  [[nodiscard]] static PendingTransitionKey
  pendingTransitionKey(const Wire_ptr& target, const Component_weakPtr& source);

  void scheduleDelayedWireUpdate(const Wire_ptr& target, State newState, uint64_t delay,
                                 const Component_weakPtr& source);

  [[nodiscard]] bool shouldStageSequentialOutput(const Component_weakPtr& source) const;

  void stageSequentialWireUpdate(const Wire_ptr& target, State newState,
                                 const Component_weakPtr& source);

  void stageCyclicWireUpdate(const Wire_ptr& target, State newState,
                             const Component_weakPtr& source);

  [[nodiscard]] bool commitStagedCyclicTransitions(CyclicStaging& staging);
  void               discardStagedCyclicTransitions(CyclicStaging& staging);

  [[nodiscard]] std::vector<Bus> commitStagedSequentialTransitions(
      std::unordered_map<uint64_t, State>& previousWireStates);

  [[nodiscard]] std::vector<Bus>
  commitTransitions(const StagedTransitions&             transitions,
                    std::unordered_map<uint64_t, State>& previousWireStates);

  void discardStagedSequentialTransitions();

  [[nodiscard]] RunResult
  evaluateForwardConeAndTrace(std::span<const Bus>                changedBuses,
                              std::unordered_map<uint64_t, State> previousWireStates,
                              const CancellationCheck&            isCancelled = {},
                              bool enableSequentialStaging                    = true);

  [[nodiscard]] bool isDelayedEventPending(const TimedEvent& event) const;

  [[nodiscard]] static std::vector<ExecutionStep>
  compileExecutionPlan(std::span<const Circuit::SimulationBlock> blocks);

  [[nodiscard]] bool evaluateExecutionStep(const ExecutionStep&     step,
                                           const Context&           context,
                                           const CancellationCheck& isCancelled = {});

  [[nodiscard]] bool evaluateExecutionPlan(std::span<const ExecutionStep> steps,
                                           const Context&                 context,
                                           const CancellationCheck& isCancelled = {});

  [[nodiscard]] bool evaluateExecutionSteps(const ExecutionStepSet&  steps,
                                            const Context&           context,
                                            const CancellationCheck& isCancelled = {});

  [[nodiscard]] ExecutionStepSet
  getForwardExecutionSteps(std::span<const Bus> changedBuses) const;

  [[nodiscard]] RunResult
  applyWaveformInputSample(std::span<const BusValue>            values,
                           std::span<const WaveformInputDriver> inputDrivers,
                           const CancellationCheck&             isCancelled);

  [[nodiscard]] RunResult processNextEventBatch(const CancellationCheck& isCancelled);

  void discardStaleEvents();

  /**
   * @brief Evaluates a plan and emits a trace snapshot on success.
   */
  [[nodiscard]] RunResult
  evaluateExecutionPlanAndTrace(std::span<const ExecutionStep> steps,
                                const Context&                 context,
                                const CancellationCheck&       isCancelled = {});
};

}  // namespace SILICON::simulation
