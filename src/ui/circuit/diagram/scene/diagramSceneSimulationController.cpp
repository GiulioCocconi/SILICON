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

#include <utils/num_formatting.hpp>

#include <algorithm>
#include <format>
#include <string>

#include <QApplication>
#include <QGraphicsItem>
#include <QGraphicsView>
#include <QObject>
#include <QProgressDialog>
#include <QTimer>
#include <QWidget>

#include <utils/ranges_wrapper.hpp>

#include <core/circuit.hpp>
#include <core/simulationSession.hpp>
#include <core/simulator.hpp>
#include <logging/logger.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/circuit/diagram/enums.hpp>
#include <ui/circuit/diagram/graphicalWire.hpp>
#include <ui/circuit/components/graphicalIO.hpp>
#include <ui/circuit/components/graphicalLogicComponent.hpp>
#include <limits>
#include <ui/shell/siliconSettings.hpp>

namespace SILICON::ui {
using namespace SILICON::core;
using namespace SILICON::simulation;
using namespace SILICON::waveform;
using namespace SILICON::waveform::fst;

namespace {

constexpr ItemCategory INPUT_CATEGORY  = ItemCategory::IO | ItemCategory::Input;
constexpr ItemCategory OUTPUT_CATEGORY = ItemCategory::IO | ItemCategory::Output;
const SILICON::logging::Logger           simulationUiLog("simulation-ui");

void ensureClockOutput(const Component_ptr& component)
{
  if (!std::dynamic_pointer_cast<ClockComponent>(component))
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

Simulator::RunResult
settleInteractiveSimulation(SILICON::simulation::Session& simulator,
                            const Simulator::CancellationCheck&     isCancelled)
{
  return simulator.runUntilIdle(isCancelled);
}

}  // namespace

DiagramSceneSimulationController::DiagramSceneSimulationController(DiagramScene& scene)
  : scene(scene)
{
  liveTimer = new QTimer(&scene);
  liveTimer->setTimerType(Qt::PreciseTimer);
  liveTimer->setInterval(16);
  QObject::connect(liveTimer, &QTimer::timeout, &scene,
                   [this] { advanceLiveSimulation(); });
}

DiagramSceneSimulationController::~DiagramSceneSimulationController()
{
  liveEnabled = false;
  liveTimer->stop();
  cancelAndWait();
  delete liveTimer;
}

bool DiagramSceneSimulationController::enterSimulationMode()
{
  if (!scene.calculateWiresForComponents())
    return false;

  // Initialize all wires to UNKNOWN state (will be overridden by connected inputs)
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
  const auto circuit   = scene.getCircuit();
  const auto traceFile = fstTraceFile;
  const bool tracingEnabled = SimulationSpeedSettings::instance().unitsPerSecond() != 0;

  liveEnabled = true;

  startJob([this, circuit, trace = std::move(trace), traceFile,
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
        circuit, isCancelled, scene.circuitResolver());
    configureSimulatorTrace(trace, traceFile, tracingEnabled);
    return settleInteractiveSimulation(*simulator, isCancelled);
  });

  return true;
}

void DiagramSceneSimulationController::exitSimulationMode()
{
  liveEnabled = false;
  liveTimer->stop();
  cancelAndWait();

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
  if (!simulator || !isJobFinished())
    return;

  updateTracingForSpeed();
  startJob([this, targetBus = std::move(targetBus), value,
            source = std::move(source)]() mutable {
    const auto isCancelled = [this]() {
#ifdef __EMSCRIPTEN__
      // Keep the synchronous WebAssembly fallback responsive at cancellation points.
      QApplication::processEvents();
#endif
      return isJobCancellationRequested();
    };

    auto result = simulator->setBus(std::move(targetBus), value, source, isCancelled);
    if (result != Simulator::RunResult::Completed)
      return result;
    return settleInteractiveSimulation(*simulator, isCancelled);
  });
}

void DiagramSceneSimulationController::setFstTraceFile(
    std::optional<std::string> fileName)
{
  if (!isJobFinished())
    return;

  fstTraceFile = std::move(fileName);

  if (!simulator || !isJobFinished())
    return;

  refreshTraceConfiguration();
}

bool DiagramSceneSimulationController::isFstTracingEnabled() const
{
  return fstTraceFile.has_value()
         && SimulationSpeedSettings::instance().unitsPerSecond() != 0;
}

void DiagramSceneSimulationController::refreshGraphicalOutputs()
{
  for (auto* item : scene.items()) {
    if (auto* clock = dynamic_cast<GraphicalClock*>(item)) {
      const auto component = clock->getComponent();
      if (!component || component->getOutputs().empty())
        continue;

      const auto& bus = component->outputBuses()[0];
      const State state =
          !bus.isInErrorState() && !bus.hasUnknowns()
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

      auto bus = out->getComponent()->getInputs()[0];

      State s = State::UNKNOWN;
      if (bus.isInErrorState())
        s = State::ERROR;
      else if (!bus.hasUnknowns())
        s = std::ranges::any_of(bus.getCurrentValue(),
                                [](const State st) { return st == State::HIGH; })
                ? State::HIGH
                : State::LOW;

      out->setState(s);
    } else if (auto* busOut = dynamic_cast<GraphicalBusOutput*>(output)) {
      if (!busOut->getComponent() || busOut->getComponent()->getInputs().empty())
        continue;

      busOut->setBusState(busOut->getComponent()->getInputs()[0]);
    }
  }
}

void DiagramSceneSimulationController::clearWaveformTrace()
{
  scene.waveformTraceReset({}, 0, {}, 0);
}

void DiagramSceneSimulationController::simulateEditedWaveform(
    const qulonglong duration, std::vector<Sample> inputSnapshots)
{
  if (!isJobFinished())
    return;

  if (!scene.calculateWiresForComponents())
    return;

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

  const auto byPosition = [](const auto* a, const auto* b) {
    if (a->scenePos().y() != b->scenePos().y())
      return a->scenePos().y() < b->scenePos().y();
    return a->scenePos().x() < b->scenePos().x();
  };

  std::ranges::sort(inputs, byPosition);
  std::ranges::sort(outputs, byPosition);

  for (auto* output : outputs)
    output->resetSimulationState();

  std::vector<Simulator::WaveformInputDriver> inputDrivers;
  inputDrivers.reserve(inputs.size());
  for (auto* input : inputs) {
    const auto component = input->getComponent();
    if (!component || std::dynamic_pointer_cast<ClockComponent>(component)
        || component->getOutputs().empty())
      continue;
    inputDrivers.push_back({component->getOutputs()[0], component->weak_from_this()});
  }

  scene.setCircuit(std::make_shared<Circuit>(coreComps, false));
  auto trace = collectTraceConfiguration();
  resetTrace(trace);
  const auto circuit   = scene.getCircuit();
  const auto traceFile = fstTraceFile;
  const bool tracingEnabled = SimulationSpeedSettings::instance().unitsPerSecond() != 0;

  startJob([this, circuit, trace = std::move(trace), traceFile, tracingEnabled,
            inputDrivers   = std::move(inputDrivers), duration,
            inputSnapshots = std::move(inputSnapshots)]() mutable {
    const auto isCancelled = [this]() {
#ifdef __EMSCRIPTEN__
      QApplication::processEvents();
#endif
      return isJobCancellationRequested();
    };

    simulator = std::make_unique<SILICON::simulation::Session>(
        circuit, isCancelled, scene.circuitResolver());
    configureSimulatorTrace(trace, traceFile, tracingEnabled);

    return simulator->simulateWaveform(duration, inputSnapshots, inputDrivers,
                                       isCancelled);
  });
}

void DiagramSceneSimulationController::refreshTraceConfiguration()
{
  if (!simulator)
    return;

  auto trace = collectTraceConfiguration();
  resetTrace(trace);
  configureSimulatorTrace(trace, fstTraceFile,
                          SimulationSpeedSettings::instance().unitsPerSecond() != 0);
  if (!pendingWaveformSnapshots.isEmpty()) {
    // Trace configuration can emit an immediate snapshot outside a worker job.
    scene.waveformTraceSnapshots(std::move(pendingWaveformSnapshots));
    pendingWaveformSnapshots.clear();
  }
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
  simulator->setTracingEnabled(tracingEnabled);
  simulator->setTraceBuses(trace.buses);
  simulator->setTraceSink([this](uint64_t time, const std::vector<BusValue>& values) {
    // Collect snapshots on the worker instead of posting one GUI event per timestamp.
    // finishJob() publishes the completed batch after joining the worker.
    pendingWaveformSnapshots.emplaceBack(time, values);
  });

  if (!traceFile) {
    simulator->setFstWriter(nullptr);
    return;
  }

  simulator->setFstWriter(std::make_unique<CircuitWriter>(
      *traceFile, trace.buses, CircuitWriter::Options{}));
}

void DiagramSceneSimulationController::startJob(std::function<Simulator::RunResult()> job)
{
  if (!isJobFinished())
    return;

  liveTimer->stop();

  // 1. Reset job state
  setJobFinished(false);
  resetJobCancellation();
  jobException = nullptr;
  pendingWaveformSnapshots.clear();

  // 2. Prepare progress dialog, polling timers, and lock the view
  setupJobUI();

  // 3. Wrap the job to handle exceptions and state completion safely
  auto executeAndCatch = [this, job = std::move(job)]() {
    try {
      jobResult = job();
    } catch (...) {
      jobException = std::current_exception();
    }
    setJobFinished(true);
  };

  // 4. Dispatch the job
#ifdef __EMSCRIPTEN__
  // Emscripten keeps the existing non-threaded build; cancellation remains cooperative.
  progressDialog->open();
  executeAndCatch();
  finishJob();
#else
  // Desktop simulation mutates only core objects asynchronously.
  worker = std::jthread(std::move(executeAndCatch));
#endif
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

  completionTimer = new QTimer(&scene);
  completionTimer->setInterval(25);
  QObject::connect(completionTimer, &QTimer::timeout, &scene, [this]() {
    if (isJobFinished())
      finishJob();
  });
  completionTimer->start();

  dialogTimer = new QTimer(&scene);
  dialogTimer->setSingleShot(true);
  dialogTimer->setInterval(300);
  QObject::connect(dialogTimer, &QTimer::timeout, &scene, [this]() {
    if (!isJobFinished() && progressDialog)
      progressDialog->open();
  });
  dialogTimer->start();
}

void DiagramSceneSimulationController::finishJob()
{
  if (!isJobFinished())
    return;

  // Reassigning to an empty jthread implicitly joins to guarantee the worker is cleanly
  // stopped
#ifndef __EMSCRIPTEN__
  worker = std::jthread{};
#endif

  updateTracingForSpeed();
  if (!pendingWaveformSnapshots.isEmpty()) {
    // Deliver one batch after the join so the viewer never observes
    // concurrently-mutated sample data and the event loop is not flooded by individual
    // timestamps.
    scene.waveformTraceSnapshots(std::move(pendingWaveformSnapshots));
    pendingWaveformSnapshots.clear();
  }

  // Use deferred deletion to prevent access violations if events are still pending in
  // the queue
  if (completionTimer) {
    completionTimer->stop();
    completionTimer->deleteLater();
    completionTimer = nullptr;
  }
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

  if (!jobException) {
    if (jobResult == Simulator::RunResult::Completed)
      resumeLiveSimulation();
    else {
      liveEnabled = false;
      if (jobResult == Simulator::RunResult::StepLimitReached)
        simulationUiLog.error("Simulation stopped at the configured step limit");
    }
    return;
  }

  liveEnabled = false;

  try {
    std::rethrow_exception(jobException);
  } catch (const std::exception& error) {
    simulationUiLog.error(std::format("Simulation failed: {}", error.what()));
  } catch (...) {
    simulationUiLog.error("Simulation failed with an unknown error");
  }
  jobException = nullptr;
}

void DiagramSceneSimulationController::resumeLiveSimulation()
{
  if (!liveEnabled || !simulator)
    return;
  liveRate     = SimulationSpeedSettings::instance().unitsPerSecond();
  liveCredit   = 0;
  lastLiveTime = std::chrono::steady_clock::now();
  liveTimer->start(liveRate == 0 ? 0 : 16);
}

void DiagramSceneSimulationController::updateTracingForSpeed()
{
  const bool enabled = SimulationSpeedSettings::instance().unitsPerSecond() != 0;
  if (simulator)
    simulator->setTracingEnabled(enabled);
  if (!enabled)
    pendingWaveformSnapshots.clear();
}

void DiagramSceneSimulationController::advanceLiveSimulation()
{
  if (!liveEnabled || !simulator || !isJobFinished())
    return;

  using Clock          = std::chrono::steady_clock;
  const auto   now     = Clock::now();
  const double elapsed = std::chrono::duration<double>(now - lastLiveTime).count();
  lastLiveTime         = now;
  const int rate       = SimulationSpeedSettings::instance().unitsPerSecond();
  if (rate != liveRate) {
    liveRate   = rate;
    liveCredit = 0;
    updateTracingForSpeed();
    liveTimer->setInterval(rate == 0 ? 0 : 16);
    return;
  }
  if (rate > 0) {
    liveCredit = std::min(liveCredit + elapsed * rate, std::max(1.0, rate * 0.25));
    if (liveCredit < 1)
      return;
  }

  try {
    const auto startTime = simulator->getCurrentTime();
    std::optional<uint64_t> targetTime;
    if (rate > 0) {
      const auto duration = std::min(static_cast<uint64_t>(liveCredit),
                                     std::numeric_limits<uint64_t>::max() - startTime);
      if (duration == 0)
        throw std::overflow_error("Simulation reached the timestamp limit");
      targetTime = startTime + duration;
    }
    for (int batch = 0; batch < 128; ++batch) {
      const auto result = simulator->runSlice(
          targetTime ? std::optional(*targetTime - simulator->getCurrentTime())
                     : std::nullopt,
          1);
      if (result == Simulator::RunResult::Completed) {
        // An idle unpaced circuit can wait for input without spinning the event loop.
        if (rate == 0)
          liveTimer->setInterval(16);
        break;
      }
      if (result != Simulator::RunResult::Yielded)
        throw std::runtime_error(
            "Live simulation stopped at the configured simulation limit");
      if (Clock::now() - now >= std::chrono::milliseconds(5))
        break;
    }
    liveCredit = std::max(0.0, liveCredit - (simulator->getCurrentTime() - startTime));
    if (!pendingWaveformSnapshots.isEmpty()) {
      scene.waveformLiveTraceSnapshots(std::move(pendingWaveformSnapshots));
      pendingWaveformSnapshots.clear();
    }
    refreshGraphicalOutputs();
    scene.update();
  } catch (const std::exception& error) {
    liveEnabled = false;
    liveTimer->stop();
    pendingWaveformSnapshots.clear();
    simulationUiLog.error(std::format("Live simulation failed: {}", error.what()));
  } catch (...) {
    liveEnabled = false;
    liveTimer->stop();
    pendingWaveformSnapshots.clear();
    simulationUiLog.error("Live simulation failed with an unknown error");
  }
}

void DiagramSceneSimulationController::cancelAndWait()
{
  // Teardown must outlive the worker because its callbacks capture controller state.
  if (!isJobFinished())
    requestJobCancellation();

#ifndef __EMSCRIPTEN__
  // Assigning an empty std::jthread forces a block and automatically joins the active
  // worker
  worker = std::jthread{};
#endif

  setJobFinished(true);
  finishJob();
}

bool DiagramSceneSimulationController::isJobFinished() const
{
  return jobFinished.load(std::memory_order_acquire);
}

void DiagramSceneSimulationController::setJobFinished(const bool finished)
{
  jobFinished.store(finished, std::memory_order_release);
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
DiagramSceneSimulationController::collectTraceConfiguration() const
{
  std::vector<const GraphicalLogicComponent*> inputs;
  std::vector<const GraphicalLogicComponent*> outputs;

  for (auto* item : scene.items()) {
    const auto* component =
        category_cast<GraphicalLogicComponent>(item, ItemCategory::LogicComponent);
    if (!component || !component->getComponent())
      continue;

    switch (component->getComponent()->metadata().portRole) {
      case PortRole::Input: inputs.push_back(component); break;
      case PortRole::Output: outputs.push_back(component); break;
      case PortRole::None: break;
    }
  }

  const auto byPosition = [](const auto* a, const auto* b) {
    if (a->scenePos().y() != b->scenePos().y())
      return a->scenePos().y() < b->scenePos().y();
    return a->scenePos().x() < b->scenePos().x();
  };

  std::ranges::sort(inputs, byPosition);
  std::ranges::sort(outputs, byPosition);
  // Keep manually driven inputs first to match the edited-waveform columns.
  // Autonomous clocks still belong to the input group.
  std::ranges::stable_partition(inputs, [](const GraphicalLogicComponent* input) {
    return !std::dynamic_pointer_cast<ClockComponent>(input->getComponent());
  });

  TraceConfiguration trace;
  trace.buses.reserve(inputs.size() + outputs.size());

  for (const auto& [index, input] : inputs | SILICON::views::enumerate) {
    const auto component = input->getComponent();
    if (component && !component->getOutputs().empty()) {
      trace.buses.emplace_back(
          componentNameOr(component, QString("input_%1").arg(index).toStdString()),
          component->getOutputs()[0]);
      trace.widths.push_back(static_cast<int>(component->getOutputs()[0].size()));
      ++trace.inputCount;
      if (!std::dynamic_pointer_cast<ClockComponent>(component))
        ++trace.editableInputCount;
    }
  }

  for (const auto& [index, output] : outputs | SILICON::views::enumerate) {
    const auto component = output->getComponent();
    if (component && !component->getInputs().empty()) {
      trace.buses.emplace_back(
          componentNameOr(component, QString("output_%1").arg(index).toStdString()),
          component->getInputs()[0]);
      trace.widths.push_back(static_cast<int>(component->getInputs()[0].size()));
    }
  }

  return trace;
}

}  // namespace SILICON::ui
