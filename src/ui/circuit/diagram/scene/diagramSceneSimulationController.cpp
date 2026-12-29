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

#include "diagramSceneSimulationController.hpp"

#include <algorithm>
#include <ranges>

#include <string>

#include <QApplication>
#include <QGraphicsView>
#include <QObject>
#include <QProgressDialog>
#include <QTimer>
#include <QWidget>
#include <ui/shell/inputDialogUtils.hpp>

#include <utils/ranges_wrapper.hpp>

#include <cmath>
#include <core/circuit.hpp>
#include <core/memory.hpp>
#include <core/projectCircuitResolver.hpp>
#include <core/projectContext.hpp>
#include <core/serialization/component_registry.hpp>
#include <core/simulationSession.hpp>
#include <core/simulator.hpp>
#include <limits>
#include <logging/logger.hpp>
#include <ui/circuit/components/graphicalIO.hpp>
#include <ui/circuit/components/graphicalLogicComponent.hpp>
#include <ui/circuit/components/memoryInspectorDialog.hpp>
#include <ui/circuit/diagram/enums.hpp>
#include <ui/circuit/diagram/graphicalWire.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/shell/siliconSettings.hpp>

namespace SILICON::ui {
using namespace SILICON::core;
using namespace SILICON::simulation;
using namespace SILICON::waveform;
using namespace SILICON::waveform::fst;

namespace {

  constexpr ItemCategory INPUT_CATEGORY  = ItemCategory::IO | ItemCategory::Input;
  constexpr ItemCategory OUTPUT_CATEGORY = ItemCategory::IO | ItemCategory::Output;
  const SILICON::logging::Logger simulationUiLog("simulation-ui");

  void ensureClockOutput(const Component_ptr& component)
  {
    if (!std::dynamic_pointer_cast<Clock>(component))
      return;
    const auto outputs = component->outputBuses();
    if (outputs.empty() || outputs[0].size() == 0 || !outputs[0][0])
      component->setOutputs({Bus{std::make_shared<Wire>(State::UNKNOWN)}});
  }

  std::string componentNameOr(const Component_ptr& component, const std::string& fallback)
  {
    if (!component)
      return fallback;

    const auto property = component->getProperty("name");
    if (!property)
      return fallback;

    if (const auto* name = std::get_if<std::string>(&*property); name && !name->empty())
      return *name;

    return fallback;
  }

  uint64_t availableDuration(const double credit, const uint64_t currentTime)
  {
    const auto available = std::numeric_limits<uint64_t>::max() - currentTime;
    return static_cast<long double>(credit) >= static_cast<long double>(available)
               ? available
               : static_cast<uint64_t>(credit);
  }

  Simulator::RunResult
  settleInteractiveSimulation(SILICON::simulation::Session&       simulator,
                              const Simulator::CancellationCheck& isCancelled)
  {
    const auto result = simulator.runUntilIdle(isCancelled);
    // Propagation has already settled. This display tick separates successive user
    // interactions in the waveform; it is not an additional propagation delay.
    if (result == Simulator::RunResult::Completed
        && simulator.getCurrentTime() < std::numeric_limits<uint64_t>::max())
      return simulator.run(1, isCancelled);
    return result;
  }

}  // namespace

DiagramSceneSimulationController::DiagramSceneSimulationController(DiagramScene& scene)
  : scene(scene)
{
  completionContext = std::make_unique<QObject>();
  liveTimer         = new QTimer(&scene);
  liveTimer->setSingleShot(true);
  liveTimer->setTimerType(Qt::PreciseTimer);
  QObject::connect(liveTimer, &QTimer::timeout, &scene,
                   [this] { advanceLiveSimulation(); });
  QObject::connect(&SimulationSpeedSettings::instance(),
                   &SimulationSpeedSettings::unitsPerSecondChanged,
                   completionContext.get(), [this] {
                     if (!liveEnabled)
                       return;
                     // Account for elapsed time at the old rate, including while a
                     // bounded worker slice is still processing its event backlog.
                     if (isJobFinished() || !foregroundJob)
                       accrueLiveTime();
                     liveRate = SimulationSpeedSettings::instance().unitsPerSecond();
                     if (isJobFinished())
                       advanceLiveSimulation();
                   });
}

DiagramSceneSimulationController::~DiagramSceneSimulationController()
{
  liveEnabled = false;
  liveTimer->stop();
  cancelAndWait();
  delete memoryInspector.data();
  delete liveTimer;
}

bool DiagramSceneSimulationController::enterSimulationMode()
{
  if (!isJobFinished() || !scene.calculateWiresForComponents())
    return false;
  for (const auto& warning : scene.currentConnectionReport().connectivityWarnings)
    simulationUiLog.warning(warning);

  executionMode = SimulationSpeedSettings::instance().executionMode();
  completedTime = 0;
  liveCredit    = 0;
  liveRate      = SimulationSpeedSettings::instance().unitsPerSecond();

  // Initialize all wires to undriven Z state (will be overridden by connected inputs)
  for (const auto& wire : scene.getWireManager().wires())
    wire->clearBusState();

  std::vector<GraphicalIO*> inputs;
  std::vector<GraphicalIO*> outputs;
  Component_set             coreComps;

  for (auto* item : scene.items()) {
    if (auto* input = category_cast<GraphicalIO>(item, INPUT_CATEGORY))
      inputs.push_back(input);
    else if (auto* output = category_cast<GraphicalIO>(item, OUTPUT_CATEGORY))
      outputs.push_back(output);

    if (const auto* component =
            category_cast<GraphicalLogicComponent>(item, ItemCategory::LogicComponent);
        component && component->getComponent()) {
      ensureClockOutput(component->getComponent());
      coreComps.insert(component->getComponent());
    }
  }

  // Reset visible outputs first, then inject input start values. Doing this in two
  // phases prevents output reset from overwriting a shared bus after an input starts
  // it.
  for (auto* output : outputs)
    output->resetSimulationState();

  // Do this BEFORE creating the Simulator to avoid double-evaluations.
  for (auto* input : inputs) {
    input->applyStartValue();
    QObject::connect(input, &GraphicalIO::inputToggled, &scene,
                     &DiagramScene::handleInputToggled, Qt::UniqueConnection);
  }

  // Initialize Circuit & Simulator frameworks.
  scene.setCircuit(std::make_shared<Circuit>(coreComps, false));

  auto trace = collectTraceConfiguration();
  resetTrace(trace);
  const auto circuit        = scene.getCircuit();
  const auto traceFile      = fstTraceFile;
  const bool tracingEnabled = liveTracingEnabled;

  liveEnabled = executionMode == ExecutionMode::Continuous;

  const auto* resolver = scene.circuitResolver();
  startJob(
      [this, circuit, resolver, trace = std::move(trace), traceFile,
       tracingEnabled]() mutable {
        const auto isCancelled = [this]() {
#ifdef __EMSCRIPTEN__
          // The web build has no worker thread, so periodically service the dialog and
          // cancellation button while simulation runs cooperatively on the GUI thread.
          QApplication::processEvents();
#endif
          return isJobCancellationRequested();
        };

        simulator = std::make_unique<SILICON::simulation::Session>(
            circuit, isCancelled, resolver, executionMode);
        configureSimulatorTrace(trace, traceFile, tracingEnabled);
        return executionMode == ExecutionMode::RunToSettle
                   ? settleInteractiveSimulation(*simulator, isCancelled)
                   : simulator->run(0, isCancelled);
      },
      true, true);

  return true;
}

void DiagramSceneSimulationController::exitSimulationMode()
{
  liveEnabled = false;
  liveTimer->stop();
  cancelAndWait();
  waveformEditing = false;
  delete memoryInspector.data();
  pendingMemorySelection.reset();

  for (auto* item : scene.items()) {
    if (auto* io = category_cast<GraphicalIO>(item, ItemCategory::IO)) {
      QObject::disconnect(io, &GraphicalIO::inputToggled, &scene,
                          &DiagramScene::handleInputToggled);
      io->resetSimulationState();
    }
  }

  simulator.reset();
  scene.setCircuit(nullptr);

  // Clear bus states to reset visual wire colors
  for (const auto& wire : scene.getWireManager().wires())
    wire->clearBusState();

  scene.update();
}

void DiagramSceneSimulationController::handleInputToggled(Bus               targetBus,
                                                          const BusValue&   value,
                                                          Component_weakPtr source)
{
  if (!isJobFinished()) {
    queuedInputs.push_back({std::move(targetBus), value, std::move(source)});
    return;
  }
  if (!simulator)
    return;

  accrueLiveTime();
  const auto duration = executionMode == ExecutionMode::Continuous
                            ? availableDuration(liveCredit, completedTime)
                            : 0;
  startJob(
      [this, targetBus = std::move(targetBus), value, duration,
       source = std::move(source)]() mutable {
        const auto isCancelled = [this]() {
#ifdef __EMSCRIPTEN__
          QApplication::processEvents();
#endif
          return isJobCancellationRequested();
        };
        if (duration) {
          const auto advanced = simulator->runSlice(
              duration, std::numeric_limits<uint64_t>::max(), isCancelled);
          if (advanced != Simulator::RunResult::Completed)
            return advanced;
        }
        auto result = simulator->setBus(std::move(targetBus), value, source, isCancelled);
        if (result != Simulator::RunResult::Completed)
          return result;
        return executionMode == ExecutionMode::RunToSettle
                   ? settleInteractiveSimulation(*simulator, isCancelled)
                   : simulator->runSlice(0, 128, isCancelled);
      },
      false);
}

void DiagramSceneSimulationController::setFstTraceFile(
    std::optional<std::string> fileName)
{
  fstTraceFile = std::move(fileName);
  if (!isJobFinished()) {
    traceConfigurationPending = true;
    return;
  }

  if (!simulator)
    return;

  refreshTraceConfiguration();
}

void DiagramSceneSimulationController::setLiveTracingEnabled(const bool enabled)
{
  liveTracingEnabled = enabled;
  if (!coreWaveform && isJobFinished() && simulator && recordingEnabled != enabled)
    startJob([] { return Simulator::RunResult::Completed; }, false);
}

bool DiagramSceneSimulationController::isFstTracingEnabled() const
{
  return fstTraceFile.has_value();
}

void DiagramSceneSimulationController::refreshGraphicalOutputs()
{
  refreshMemoryInspectors();
  if (!simulator)
    return;

  for (const auto& wire : scene.getWireManager().wires()) {
    auto bus = simulator->runtimeBus(wire->electricalBus());
    wire->setRuntimeBus(bus == wire->electricalBus() ? std::nullopt
                                                     : std::optional(std::move(bus)));
  }
  for (auto* item : scene.items()) {
    if (auto* clock = dynamic_cast<GraphicalClock*>(item)) {
      const auto component = clock->getComponent();
      if (!component || component->getOutputs().empty())
        continue;

      const auto  bus = simulator->runtimeBus(component->outputBuses()[0]);
      const State state =
          !bus.hasUnknowns()
                  && std::ranges::any_of(bus.getCurrentValue(),
                                         [](const State st) { return st == State::HIGH; })
              ? State::HIGH
              : State::LOW;
      clock->setState(state);
      continue;
    }

    auto* output = category_cast<GraphicalIO>(item, OUTPUT_CATEGORY);
    if (!output)
      continue;

    if (auto* out = dynamic_cast<GraphicalOutputSingle*>(output)) {
      if (!out->getComponent())
        continue;

      const auto bus = simulator->runtimeBus(out->getComponent()->inputBuses()[0]);

      State s = State::UNKNOWN;
      if (bus.size() == 1 && bus[0])
        s = bus[0]->getCurrentState();
      else if (bus.hasHighImpedance()
               && !std::ranges::contains(bus.getCurrentValue(), State::UNKNOWN))
        s = State::HIGH_IMPEDANCE;
      else if (!bus.hasUnknowns())
        s = std::ranges::any_of(bus.getCurrentValue(),
                                [](const State st) { return st == State::HIGH; })
                ? State::HIGH
                : State::LOW;

      out->setState(s);
    } else if (auto* busOut = dynamic_cast<GraphicalBusOutput*>(output)) {
      if (!busOut->getComponent() || busOut->getComponent()->getInputs().empty())
        continue;

      busOut->setBusState(simulator->runtimeBus(busOut->getComponent()->inputBuses()[0]));
    }
  }
}

void DiagramSceneSimulationController::openMemoryInspector(const Component_ptr& source)
{
  if (!memoryInspector) {
    auto* parent    = scene.views().isEmpty() ? nullptr : scene.views().first()->window();
    memoryInspector = new MemoryInspectorDialog(parent);
    memoryInspector->onMemorySelected = [this] { refreshMemoryInspectors(); };
  }
  if (source)
    pendingMemorySelection = source;
  memoryInspector->show();
  memoryInspector->raise();
  memoryInspector->activateWindow();
  refreshMemoryInspectors();
}

void DiagramSceneSimulationController::refreshMemoryInspectors()
{
  // finishJob() also publishes inspections while its GUI finalization is in progress.
  if (!jobFinished || !simulator || !memoryInspector || !memoryInspector->isVisible())
    return;

  std::vector<MemoryInspectorDialog::Target> memories;
  for (const auto& [id, runtime] : simulator->runtimeComponents())
    if (std::dynamic_pointer_cast<const Memory>(runtime.component))
      memories.push_back({id, runtime.labels});
  memoryInspector->setMemories(std::move(memories));
  if (const auto source = pendingMemorySelection.lock()) {
    pendingMemorySelection.reset();
    if (const auto id = simulator->runtimeComponentId(source.get()))
      memoryInspector->selectMemory(*id);
  }
  const auto id = memoryInspector->selectedMemory();
  memoryInspector->refresh(
      id ? std::dynamic_pointer_cast<const Memory>(simulator->runtimeComponent(*id))
         : nullptr);
}

void DiagramSceneSimulationController::clearWaveformTrace()
{
  scene.waveformTraceReset({}, 0, {}, 0);
}

void DiagramSceneSimulationController::stopCoreWaveform()
{
  if (!coreWaveform)
    return;

  coreWaveform    = false;
  waveformEditing = false;
#ifdef __EMSCRIPTEN__
  if (!isJobFinished()) {
    // The cooperative job can service GUI events before its call stack unwinds.
    // Its completion will discard samples and release the runtime.
    discardCoreWaveform = true;
    queuedReplay.reset();
    requestJobCancellation();
    return;
  }
#endif
  cancelAndWait();
  simulator.reset();
}

void DiagramSceneSimulationController::simulateEditedWaveform(
    const qulonglong duration, std::vector<Sample> inputSnapshots)
{
  if (!isJobFinished()) {
    queuedReplay = std::pair{duration, std::move(inputSnapshots)};
    queuedInputs.clear();
    return;
  }

  coreWaveform = !scene.hasVisualDiagram();
  std::optional<std::vector<SILICON::project::Document>> projectDocuments;
  if (coreWaveform) {
    const auto circuit = scene.getCircuit();
    if (!circuit)
      return;
    if (const auto* documents = scene.documentStore()) {
      // The worker can elaborate subcircuits while the document store changes.
      projectDocuments.emplace();
      for (const auto& document : documents->getDocuments()) {
        if (document.getType() == SILICON::project::DocumentType::Circuit
            || document.getType() == SILICON::project::DocumentType::RawBinary)
          projectDocuments->push_back(document);
      }
    }
    for (const auto vertex : circuit->getComponentToVertex() | std::views::values)
      ensureClockOutput(circuit->getComponentByVertexId(vertex));

    liveEnabled   = false;
    executionMode = ExecutionMode::Continuous;
  } else {
    if (!scene.calculateWiresForComponents())
      return;
    for (const auto& warning : scene.currentConnectionReport().connectivityWarnings)
      simulationUiLog.warning(warning);
    for (const auto& wire : scene.getWireManager().wires())
      wire->clearBusState();

    Component_set coreComps;
    for (auto* item : scene.items()) {
      if (auto* output = category_cast<GraphicalIO>(item, OUTPUT_CATEGORY))
        output->resetSimulationState();
      if (const auto* graphical =
              category_cast<GraphicalLogicComponent>(item, ItemCategory::LogicComponent);
          graphical && graphical->getComponent()) {
        ensureClockOutput(graphical->getComponent());
        coreComps.insert(graphical->getComponent());
      }
    }
    scene.setCircuit(std::make_shared<Circuit>(coreComps, false));
  }

  const auto circuit = scene.getCircuit();
  auto       trace   = collectTraceConfiguration(coreWaveform ? circuit.get() : nullptr);
  if (coreWaveform && inputSnapshots.empty()) {
    Sample start{.time = 0, .values = {}};
    start.values.reserve(trace.inputDrivers.size());
    for (const auto& driver : trace.inputDrivers) {
      const auto component = driver.source.lock();
      start.values.push_back(component->getPropertyValue<BusValue>("startValue")
                                 .value_or(BusValue(driver.bus.size(), State::LOW)));
    }
    inputSnapshots.push_back(std::move(start));
  }
  resetTrace(trace);
  const auto traceFile      = fstTraceFile;
  const bool tracingEnabled = true;
  completedTime             = 0;
  liveCredit                = 0;
  const auto* resolver      = scene.circuitResolver();

  startJob(
      [this, circuit, resolver, trace = std::move(trace), traceFile,
       projectDocuments = std::move(projectDocuments), duration,
       inputSnapshots   = std::move(inputSnapshots)]() mutable {
        const auto isCancelled = [this]() {
#ifdef __EMSCRIPTEN__
          QApplication::processEvents();
#endif
          return isJobCancellationRequested();
        };

        SILICON::project::ProjectContext                        snapshot;
        std::optional<SILICON::project::ProjectCircuitResolver> snapshotResolver;
        if (projectDocuments) {
          snapshot.setDocuments(std::move(*projectDocuments));
          snapshotResolver.emplace(snapshot, ComponentRegistry::instance());
          for (const auto vertex : circuit->getComponentToVertex() | std::views::values) {
            const auto memory = std::dynamic_pointer_cast<Memory>(
                circuit->getComponentByVertexId(vertex));
            if (!memory)
              continue;

            const auto binarySlug =
                memory->getPropertyValue<std::string>("binaryContents");
            memory->refreshBinaryContents(binarySlug
                                              ? SILICON::project::binaryContentsSnapshot(
                                                    snapshot.documents(), *binarySlug)
                                              : nullptr);
          }
        }
        simulator = std::make_unique<SILICON::simulation::Session>(
            circuit, isCancelled, snapshotResolver ? &*snapshotResolver : resolver,
            executionMode);
        configureSimulatorTrace(trace, traceFile, tracingEnabled);

        return simulator->simulateWaveform(duration, inputSnapshots, trace.inputDrivers,
                                           isCancelled);
      },
      true, true);
}

void DiagramSceneSimulationController::refreshTraceConfiguration()
{
  if (!simulator)
    return;

  auto trace =
      collectTraceConfiguration(coreWaveform ? scene.getCircuit().get() : nullptr);
  resetTrace(trace);
  const auto file    = fstTraceFile;
  const bool enabled = liveTracingEnabled;
  startJob(
      [this, trace = std::move(trace), file, enabled] {
        configureSimulatorTrace(trace, file, enabled);
        return Simulator::RunResult::Completed;
      },
      false);
}

void DiagramSceneSimulationController::resetTrace(const TraceConfiguration& trace)
{
  QStringList names;
  names.reserve(static_cast<qsizetype>(trace.buses.size()));
  for (const auto& [name, bus] : trace.buses) {
    Q_UNUSED(bus);
    names.push_back(QString::fromStdString(name));
  }
  scene.waveformTraceReset(names, trace.inputCount, trace.widths,
                           trace.editableInputCount);
}

void DiagramSceneSimulationController::configureSimulatorTrace(
    const TraceConfiguration& trace, const std::optional<std::string>& traceFile,
    const bool tracingEnabled)
{
  recordingEnabled = tracingEnabled;
  simulator->setLiveTracingEnabled(tracingEnabled);
  simulator->setTraceBuses(trace.buses);
  simulator->setTraceSink([this](uint64_t time, const std::vector<BusValue>& values) {
    // Collect snapshots on the worker instead of posting one GUI event per timestamp.
    // finishJob() publishes the completed batch before the next operation.
    if (!foregroundJob && executionMode == ExecutionMode::Continuous
        && pendingWaveformSnapshots.size() == 10000)
      pendingWaveformSnapshots.pop_front();
    pendingWaveformSnapshots.emplace_back(time, values);
  });

  if (!traceFile) {
    simulator->setFstWriter(nullptr);
    return;
  }

  auto buses = trace.buses;
  for (auto& [name, bus] : buses)
    bus = simulator->runtimeBus(std::move(bus));
  simulator->setFstWriter(
      std::make_unique<CircuitWriter>(*traceFile, buses, CircuitWriter::Options{}));
}

void DiagramSceneSimulationController::dispatch(std::function<void()> job)
{
#ifdef __EMSCRIPTEN__
  job();
#else
  if (!worker.joinable()) {
    worker = std::jthread([this](std::stop_token stop) {
      for (;;) {
        std::function<void()> command;
        {
          std::unique_lock lock(workerMutex);
          workerReady.wait(
              lock, [&] { return stop.stop_requested() || pendingCommand.has_value(); });
          if (stop.stop_requested())
            return;
          command = std::move(*pendingCommand);
          pendingCommand.reset();
        }
        command();
      }
    });
  }
  {
    std::lock_guard lock(workerMutex);
    pendingCommand = std::move(job);
  }
  workerReady.notify_one();
#endif
}

void DiagramSceneSimulationController::startJob(std::function<Simulator::RunResult()> job,
                                                const bool foreground,
                                                const bool replacesSession)
{
  if (!isJobFinished())
    return;
  liveTimer->stop();
  jobFinished = false;
  resetJobCancellation();
  foregroundJob = foreground;
  jobException  = nullptr;
  pendingWaveformSnapshots.clear();
  if (foreground)
    setupJobUI();
  const auto generation = ++jobGeneration;
  dispatch([this, job = std::move(job), generation, startTime = completedTime,
            credit = liveCredit, tracing = liveTracingEnabled, replacesSession]() {
    auto                    time = startTime;
    std::optional<uint64_t> nextEvent;
    try {
      if (!replacesSession) {
        recordingEnabled = tracing;
        if (simulator)
          simulator->setLiveTracingEnabled(tracing);
      }
      jobResult = job();
      if (simulator) {
        time      = simulator->getCurrentTime();
        nextEvent = simulator->nextEventTime();
      }
    } catch (...) {
      jobException = std::current_exception();
    }
    const auto complete = [this, generation, time, nextEvent, startTime, credit] {
      if (generation != jobGeneration)
        return;
      completedTime      = time;
      completedNextEvent = nextEvent;
      jobFinished        = true;
      // An unlimited slice in flight must not consume credit earned after a
      // transition to paced execution. Only retire credit present at dispatch.
      finishJob(time >= startTime ? std::min(credit, double(time - startTime)) : 0);
    };
#ifdef __EMSCRIPTEN__
    if (discardCoreWaveform) {
      discardCoreWaveform = false;
      pendingWaveformSnapshots.clear();
      recordingEnabled = false;
      simulator.reset();
      jobResult    = Simulator::RunResult::Cancelled;
      jobException = nullptr;
    }
    complete();
#else
    QMetaObject::invokeMethod(completionContext.get(), complete, Qt::QueuedConnection);
#endif
  });
}

void DiagramSceneSimulationController::setupJobUI()
{
  for (auto* view : scene.views())
    view->setEnabled(false);

  // Create and operate all Qt objects on the GUI thread.
  auto* parent   = scene.views().isEmpty() ? nullptr : scene.views().first()->window();
  progressDialog = new QProgressDialog(QObject::tr("Simulation is running..."),
                                       QObject::tr("Cancel"), 0, 0, parent);
  progressDialog->setWindowTitle(QObject::tr("Simulation"));
  progressDialog->setWindowModality(Qt::WindowModal);
  progressDialog->setAutoClose(false);
  progressDialog->setAutoReset(false);

  QObject::connect(progressDialog, &QProgressDialog::canceled, &scene,
                   [this]() { requestJobCancellation(); });

  dialogTimer = new QTimer(&scene);
  dialogTimer->setSingleShot(true);
  dialogTimer->setInterval(300);
  QObject::connect(dialogTimer, &QTimer::timeout, &scene, [this]() {
    if (!isJobFinished() && progressDialog)
      progressDialog->open();
  });
  dialogTimer->start();
}

void DiagramSceneSimulationController::finishJob(const double consumedCredit)
{
  if (!jobFinished || finishingJob)
    return;
  finishingJob = true;

  liveCredit = std::max(0.0, liveCredit - consumedCredit);
  if (!pendingWaveformSnapshots.empty()) {
    // The executor waits for the GUI to consume this batch before its next job.
    QList<QPair<qulonglong, std::vector<BusValue>>> snapshots;
    snapshots.reserve(static_cast<qsizetype>(pendingWaveformSnapshots.size()));
    for (auto& snapshot : pendingWaveformSnapshots)
      snapshots.push_back(std::move(snapshot));
    pendingWaveformSnapshots.clear();
    if (!foregroundJob && executionMode == ExecutionMode::Continuous)
      scene.waveformLiveTraceSnapshots(std::move(snapshots));
    else
      scene.waveformTraceSnapshots(std::move(snapshots));
  }

  if (recordingEnabled)
    scene.waveformTraceTimeAdvanced(completedTime);

  // Qt objects are retired on the GUI thread after the operation completes.
  if (dialogTimer) {
    dialogTimer->stop();
    dialogTimer->deleteLater();
    dialogTimer = nullptr;
  }
  if (progressDialog) {
    progressDialog->close();
    progressDialog->deleteLater();
    progressDialog = nullptr;
  }

  for (auto* view : scene.views())
    view->setEnabled(true);
  refreshGraphicalOutputs();
  scene.update();
  finishingJob = false;

  if (!jobException
      && (jobResult == Simulator::RunResult::Completed
          || jobResult == Simulator::RunResult::Yielded)) {
    if (foregroundJob)
      lastLiveTime = std::chrono::steady_clock::now();
    if (queuedReplay) {
      auto replay = std::move(*queuedReplay);
      queuedReplay.reset();
      // Input changes queued while waiting still belong to the previous session.
      queuedInputs.clear();
      simulateEditedWaveform(replay.first, std::move(replay.second));
      return;
    }
    if (traceConfigurationPending) {
      traceConfigurationPending = false;
      refreshTraceConfiguration();
      return;
    }
    if (!coreWaveform && recordingEnabled != liveTracingEnabled) {
      setLiveTracingEnabled(liveTracingEnabled);
      return;
    }
    if (!queuedInputs.empty()) {
      auto input = std::move(queuedInputs.front());
      queuedInputs.pop_front();
      handleInputToggled(std::move(input.bus), input.value, std::move(input.source));
      return;
    }
    resumeLiveSimulation();
    return;
  }

  liveEnabled = false;
  queuedInputs.clear();
  if (!jobException) {
    if (jobResult == Simulator::RunResult::StepLimitReached)
      simulationUiLog.error("Simulation stopped at the configured step limit");
    return;
  }
  QString message;
  try {
    std::rethrow_exception(jobException);
  } catch (const std::exception& error) {
    message = QString::fromUtf8(error.what());
  } catch (...) {
    message = QObject::tr("Simulation failed with an unknown error");
  }
  jobException = nullptr;
  simulationUiLog.error(message.toStdString());
  if (foregroundJob) {
    scene.setInteractionMode(DiagramScene::InteractionMode::NORMAL_MODE);
    inputDialog::warning(scene.views().isEmpty() ? nullptr : scene.views().first(),
                         QObject::tr("Simulation"), message);
  }
}

void DiagramSceneSimulationController::accrueLiveTime()
{
  if (!liveEnabled || waveformEditing)
    return;
  const auto now = std::chrono::steady_clock::now();
  if (liveRate > 0) {
    const double elapsed = std::chrono::duration<double>(now - lastLiveTime).count();
    double       earned  = elapsed * liveRate;
    // A long wait until a distant deadline is intentional, not catch-up backlog.
    // Cap only the credit beyond the next deadline. Fully idle time stays lazy.
    if (completedNextEvent) {
      const auto distance = static_cast<double>(*completedNextEvent - completedTime);
      // A lower rate must not erase credit already earned at the previous rate.
      earned = std::min(
          earned, std::max(0.0, distance + std::max(1.0, liveRate * 0.25) - liveCredit));
    }
    liveCredit += earned;
  }
  lastLiveTime = now;
}

void DiagramSceneSimulationController::resumeLiveSimulation()
{
  if (!liveEnabled || !simulator || waveformEditing)
    return;
  if (!completedNextEvent)
    return;  // No polling for idle circuits. Inputs and speed changes wake the executor.
  accrueLiveTime();
  if (liveRate == 0) {
    liveTimer->start(0);
    return;
  }
  const auto distance = *completedNextEvent - completedTime;
  const auto milliseconds =
      std::max(0.0, (static_cast<double>(distance) - liveCredit) * 1000.0 / liveRate);
  liveTimer->start(static_cast<int>(
      std::min<double>(std::ceil(milliseconds), std::numeric_limits<int>::max())));
}

void DiagramSceneSimulationController::advanceLiveSimulation()
{
  if (!liveEnabled || !isJobFinished() || !simulator || waveformEditing)
    return;
  accrueLiveTime();
  std::optional<uint64_t> duration;
  if (liveRate > 0 || liveCredit >= 1) {
    duration = availableDuration(liveCredit, completedTime);
    if (*duration == 0) {
      resumeLiveSimulation();
      return;
    }
  }
  startJob(
      [this, duration] {
        const auto isCancelled = [this] { return isJobCancellationRequested(); };
        const auto started     = std::chrono::steady_clock::now();
        const auto target      = duration
                                     ? std::optional(simulator->getCurrentTime() + *duration)
                                     : std::nullopt;
        auto       result      = Simulator::RunResult::Completed;
        for (int batch = 0; batch < 128; ++batch) {
          result = simulator->runSlice(
              target ? std::optional(*target - simulator->getCurrentTime())
                     : std::nullopt,
              1, isCancelled);
          if (result != Simulator::RunResult::Yielded
              || std::chrono::steady_clock::now() - started
                     >= std::chrono::milliseconds(5))
            break;
        }
        return result;
      },
      false);
}

void DiagramSceneSimulationController::setWaveformEditing(const bool editing)
{
  waveformEditing = editing;
  liveTimer->stop();
  if (!editing && isJobFinished()) {
    lastLiveTime = std::chrono::steady_clock::now();
    resumeLiveSimulation();
  }
}

void DiagramSceneSimulationController::cancelAndWait()
{
  ++jobGeneration;  // Invalidate queued GUI completions before joining.
  requestJobCancellation();
#ifndef __EMSCRIPTEN__
  if (worker.joinable()) {
    {
      std::lock_guard lock(workerMutex);
      worker.request_stop();
    }
    workerReady.notify_all();
    worker.join();
  }
  {
    std::lock_guard lock(workerMutex);
    pendingCommand.reset();
  }
#endif
  jobFinished  = true;
  jobException = nullptr;
  jobResult    = Simulator::RunResult::Cancelled;
  queuedInputs.clear();
  queuedReplay.reset();
  pendingWaveformSnapshots.clear();
  traceConfigurationPending = false;
  finishJob();
}

bool DiagramSceneSimulationController::isJobFinished() const
{
  return jobFinished && !finishingJob;
}

bool DiagramSceneSimulationController::isJobCancellationRequested() const
{
  return jobCancellationRequested.load(std::memory_order_acquire);
}

void DiagramSceneSimulationController::requestJobCancellation()
{
  jobCancellationRequested.store(true, std::memory_order_release);
}

void DiagramSceneSimulationController::resetJobCancellation()
{
  jobCancellationRequested.store(false, std::memory_order_release);
}

DiagramSceneSimulationController::TraceConfiguration
DiagramSceneSimulationController::collectTraceConfiguration(
    const Circuit* coreCircuit) const
{
  std::vector<Component_ptr> inputs;
  std::vector<Component_ptr> outputs;
  const auto                 collect = [&](const Component_ptr& component) {
    if (!component)
      return;
    switch (component->metadata().portRole) {
      case PortRole::Input: inputs.push_back(component); break;
      case PortRole::Output: outputs.push_back(component); break;
      case PortRole::None: break;
    }
  };

  if (coreCircuit) {
    const auto& graph = coreCircuit->getGraph();
    for (const auto vertex : boost::make_iterator_range(boost::vertices(graph)))
      collect(graph[vertex].component);
  } else {
    std::vector<const GraphicalLogicComponent*> graphicalPorts;
    for (auto* item : scene.items()) {
      const auto* graphical =
          category_cast<GraphicalLogicComponent>(item, ItemCategory::LogicComponent);
      if (graphical && graphical->getComponent()
          && graphical->getComponent()->metadata().portRole != PortRole::None)
        graphicalPorts.push_back(graphical);
    }
    std::ranges::stable_sort(graphicalPorts, [](const auto* a, const auto* b) {
      if (a->scenePos().y() != b->scenePos().y())
        return a->scenePos().y() < b->scenePos().y();
      return a->scenePos().x() < b->scenePos().x();
    });
    for (const auto* graphical : graphicalPorts)
      collect(graphical->getComponent());
  }

  // Keep manually driven inputs first to match the edited-waveform columns.
  // Autonomous clocks still belong to the input group.
  std::ranges::stable_partition(inputs, [](const Component_ptr& input) {
    return !std::dynamic_pointer_cast<Clock>(input);
  });

  TraceConfiguration trace;
  trace.buses.reserve(inputs.size() + outputs.size());

  for (const auto& [index, component] : inputs | SILICON::views::enumerate) {
    if (!component->outputBuses().empty()) {
      const auto& bus = component->outputBuses().front();
      trace.buses.emplace_back(
          componentNameOr(component, QString("input_%1").arg(index).toStdString()), bus);
      trace.widths.push_back(static_cast<int>(bus.size()));
      ++trace.inputCount;
      if (!std::dynamic_pointer_cast<Clock>(component)) {
        ++trace.editableInputCount;
        trace.inputDrivers.push_back({bus, component->weak_from_this()});
      }
    }
  }

  for (const auto& [index, component] : outputs | SILICON::views::enumerate) {
    if (!component->inputBuses().empty()) {
      const auto& bus = component->inputBuses().front();
      trace.buses.emplace_back(
          componentNameOr(component, QString("output_%1").arg(index).toStdString()), bus);
      trace.widths.push_back(static_cast<int>(bus.size()));
    }
  }

  return trace;
}

}  // namespace SILICON::ui
