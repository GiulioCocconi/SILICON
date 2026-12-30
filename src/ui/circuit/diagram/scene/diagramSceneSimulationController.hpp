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

#ifndef __EMSCRIPTEN__
  #include <QThreadPool>
  #include <condition_variable>
  #include <mutex>
  #include <thread>
#endif

#include <atomic>
#include <deque>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QList>
#include <QPair>
#include <QPointer>
#include <QStringList>

#include <chrono>
#include <core/component.hpp>
#include <core/siliconFst.hpp>
#include <core/siliconWaveform.hpp>
#include <core/simulationSession.hpp>

class QProgressDialog;
class QTimer;
class QObject;

namespace SILICON::ui {
using namespace SILICON::core;
using namespace SILICON::simulation;
using namespace SILICON::waveform;
using namespace SILICON::waveform::fst;

class DiagramScene;
class MemoryInspectorDialog;

/**
 * @class DiagramSceneSimulationController
 * @brief Manages simulation lifecycle and waveform tracing for DiagramScene.
 *
 * This helper owns the temporary runtime-only simulation state used by the editor,
 * including the Simulator instance and optional FST trace output. It keeps
 * DiagramScene focused on interaction and scene management while centralizing
 * simulation entry/exit, live input toggles, output refreshes, and waveform updates.
 */
class DiagramSceneSimulationController {
public:
  /**
   * @brief Constructs a simulation controller bound to a scene.
   * @param scene Host scene that provides items, signals, and repaint hooks
   */
  explicit DiagramSceneSimulationController(DiagramScene& scene);

  /**
   * @brief Destroys the controller and releases any simulator resources.
   */
  ~DiagramSceneSimulationController();

  /**
   * @brief Enters interactive simulation mode for the scene.
   *
   * Recalculates wire-to-component assignments before creating runtime simulation
   * state. If that recalculation fails while assigning an input, startup is aborted
   * and the caller should leave the scene in normal mode.
   *
   * @return True when simulation startup succeeds.
   */
  bool enterSimulationMode();

  /** @brief Returns whether the active job has completed. */
  [[nodiscard]] bool isJobFinished() const;

  /**
   * @brief Leaves interactive simulation mode and clears runtime state.
   */
  void exitSimulationMode();

  /**
   * @brief Applies a user input toggle to the running simulator.
   * @param targetBus Logic bus driven by the input widget
   * @param value New value to inject
   * @param source Component that originated the change
   */
  void handleInputToggled(Bus targetBus, const BusValue& value, Component_weakPtr source);

  /**
   * @brief Enables or disables FST tracing for the active simulation session.
   * @param fileName Destination file or std::nullopt to disable tracing
   */
  void setFstTraceFile(std::optional<std::string> fileName);
  void setLiveTracingEnabled(bool enabled);

  /**
   * @brief Refreshes the visual state of all graphical outputs from bus values.
   */
  void refreshGraphicalOutputs();
  /** Open the simulation debugger, optionally selecting a root schematic memory. */
  void openMemoryInspector(const Component_ptr& source = {});
  /** Refresh open memory inspectors while the runtime worker is idle. */
  void refreshMemoryInspectors();

  /**
   * @brief Clears waveform state after the scene has been fully emptied.
   */
  void clearWaveformTrace();
  void setWaveformEditing(bool editing);
  [[nodiscard]] bool allowsInteractiveInputs() const;
  [[nodiscard]] bool hasWaveformReplay() const;

  /**
   * @brief Runs the circuit from an edited input waveform and publishes output trace.
   * @param duration Total waveform duration to simulate
   * @param inputSnapshots Input-only timestamped values ordered like waveform inputs
   */
  void simulateEditedWaveform(qulonglong duration, std::vector<Sample> inputSnapshots);

  /**
   * @brief Returns whether FST tracing is currently enabled.
   */
  [[nodiscard]] bool isFstTracingEnabled() const;

private:
  /** @brief Ordered buses and group metadata used by waveform tracing. */
  struct TraceConfiguration {
    std::vector<CircuitWriter::NamedBus>        buses;
    std::vector<Simulator::WaveformInputDriver> inputDrivers;
    int                                         inputCount = 0;
  };

  struct WaveformReplay {
    TraceConfiguration         trace;
    std::vector<Sample>        inputs;
    std::optional<std::string> traceFile;
    qulonglong                 duration;

    [[nodiscard]] Simulator::RunResult
    run(Session& runtime, Simulator::TraceSink sink,
        const Simulator::CancellationCheck& cancellationCheck) const;
  };

  /**
   * @brief Refreshes waveform, simulator, and FST tracing from one scene snapshot.
   */
  void refreshTraceConfiguration();

  /**
   * @brief Collects ordered trace buses and their input count.
   */
  [[nodiscard]] TraceConfiguration
  collectTraceConfiguration(const Circuit* coreCircuit = nullptr) const;
  void runCoreWaveform(std::shared_ptr<Circuit> circuit, WaveformReplay replay);

  /**
   * @brief Starts one cancellable simulation operation and its progress UI.
   * @param job Operation that checks jobCancellationRequested cooperatively
   */
  void startJob(std::function<Simulator::RunResult()> job, bool foreground = true,
                bool replacesSession = false);
  void dispatch(std::function<void()> job);
  [[nodiscard]] bool isLiveSession() const;
  void accrueLiveTime();

  /**
   * @brief Configures progress dialog, timers, and locks the views before a job.
   */
  void setupJobUI();

  /** @brief Finalizes a completed job on the GUI thread. */
  void finishJob(double consumedCredit = 0);

  /** @brief Cancels pending jobs and waits for the native worker to exit. */
  void stopJob();

  /** @brief Returns whether cancellation has been requested for the active job. */
  [[nodiscard]] bool isJobCancellationRequested() const;

  /** @brief Publishes a cancellation request for the active job. */
  void requestJobCancellation();

  /** @brief Clears cancellation state before starting a job. */
  void resetJobCancellation();

  void resumeLiveSimulation();
  void advanceLiveSimulation();

  /** @brief Rebuilds the waveform viewer's signal-name configuration. */
  void resetTrace(const TraceConfiguration& trace);

  /**
   * @brief Applies trace buses, snapshot collection, and optional FST output.
   * @param trace Trace buses collected from the scene
   * @param traceFile Optional destination for FST output
   * @param tracingEnabled Whether live waveform snapshots should be recorded
   */
  void configureSimulatorTrace(const TraceConfiguration&         trace,
                               const std::optional<std::string>& traceFile,
                               bool                              tracingEnabled);
  [[nodiscard]] Simulator::TraceSink liveSnapshotSink();

  /** @brief Host scene that owns the graphical items and Qt signals */
  DiagramScene& scene;

  /** @brief Runtime simulation session active only during simulation mode */
  std::unique_ptr<SILICON::simulation::Session> simulator;
  QPointer<MemoryInspectorDialog>               memoryInspector;
  std::weak_ptr<const Component>                pendingMemorySelection;

  /** @brief Optional output file used for live FST tracing */
  std::optional<std::string> fstTraceFile;

#ifndef __EMSCRIPTEN__
  /** @brief Native worker synchronization */
  std::jthread                         worker;
  std::mutex                           workerMutex;
  std::condition_variable              workerReady;
  std::optional<std::function<void()>> pendingCommand;
#endif

  std::unique_ptr<QObject> completionContext;
  uint64_t                 coreWaveformRevision = 0;
#ifdef __EMSCRIPTEN__
  std::shared_ptr<std::deque<std::function<void()>>> coreWaveformJobs =
      std::make_shared<std::deque<std::function<void()>>>();
#else
  QThreadPool coreWaveformWorker;
#endif
  uint64_t                 jobGeneration             = 0;
  bool                     finishingJob              = false;
  bool                     foregroundJob             = false;
  bool                     waveformEditing           = false;
  bool                     traceConfigurationPending = false;
  std::optional<std::pair<qulonglong, std::vector<Sample>>> queuedReplay;

  // Written by the executor; read by the GUI only after job completion.
  bool recordingEnabled = true;

  // Requested on the GUI thread; applied by the next serialized operation.
  bool liveTracingEnabled = true;

  enum class SessionActivity { Idle, Interactive, InteractivePaused, WaveformReplay };
  SessionActivity         activity      = SessionActivity::Idle;
  ExecutionMode           executionMode = ExecutionMode::Continuous;
  uint64_t                completedTime = 0;
  std::optional<uint64_t> completedNextEvent;
  struct InputChange {
    Bus               bus;
    BusValue          value;
    Component_weakPtr source;
  };
  std::deque<InputChange> queuedInputs;

  /** @brief Cancellation is shared with the executor; completion is GUI-owned. */
  std::atomic_bool jobCancellationRequested = false;
  bool             jobFinished              = true;

  /** @brief Result produced by the latest simulation operation */
  Simulator::RunResult jobResult = Simulator::RunResult::Completed;

  /** @brief Exception captured during a job and reported on the GUI thread */
  std::exception_ptr jobException;

  /** @brief Delayed cancellation dialog for long-running jobs */
  QProgressDialog* progressDialog = nullptr;

  /** @brief GUI timer that prevents the progress dialog flashing for short jobs */
  QTimer* dialogTimer = nullptr;

  QTimer*                               liveTimer  = nullptr;
  int                                   liveRate   = 10;
  double                                liveCredit = 0;
  std::chrono::steady_clock::time_point lastLiveTime;

  /** @brief Worker-produced snapshots delivered to the viewer as one GUI batch */
  std::deque<QPair<qulonglong, std::vector<BusValue>>> pendingWaveformSnapshots;
};

}  // namespace SILICON::ui
