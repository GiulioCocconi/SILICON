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

#include <QCheckBox>
#include <QComboBox>
#include <QGraphicsRectItem>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <core/serialization/component_registry.hpp>
#include <core/simulator.hpp>
#include <limits>
#include <mutex>
#include <set>
#include <thread>
#include <ui/circuit/components/graphicalLogicComponent.hpp>
#include <ui/circuit/diagram/graphicalWire.hpp>
#include <ui/waveform/waveformViewer.hpp>

#include <QApplication>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QFile>
#include <QMessageBox>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>

#include <core/serialization/component_registration.hpp>
#include <gtest/gtest.h>
#include <ui/circuit/components/graphicalIO.hpp>
#include <ui/circuit/diagram/diagramView.hpp>
#include <ui/circuit/editor/circuitEditor.hpp>
#include <ui/documents/editorWorkspace.hpp>
#include <ui/project/projectSession.hpp>
#include <ui/serialization/gui_component_registration.hpp>
#include <ui/shell/icons.hpp>
#include <ui/shell/settingsWindow.hpp>
#include <ui/shell/siliconWindow.hpp>
#include <ui/shell/simulationSpeedControl.hpp>

using namespace SILICON::ui;

namespace {
class SimulationSpeedTest : public testing::Test {
protected:
  static void SetUpTestSuite()
  {
    static int          argc   = 1;
    static char         name[] = "simulation_speed_tests";
    static char*        argv[] = {name, nullptr};
    static QApplication app(argc, argv);
    QApplication::setWindowIcon(Icon("silicon"));
    SILICON::core::registerAllComponents(SILICON::core::ComponentRegistry::instance());
    registerAllGUIComponents(GUIComponentFactory::instance());
  }

  void SetUp() override
  {
    ASSERT_TRUE(settingsDirectory.isValid());
    QSettings::setPath(SiliconSettings::format(), QSettings::UserScope,
                       settingsDirectory.path());
    SimulationSpeedSettings::instance().setExecutionMode(
        SILICON::simulation::ExecutionMode::Continuous);
    SimulationSpeedSettings::instance().setUnitsPerSecond(10);
  }

  QTemporaryDir settingsDirectory;
};

bool waitUntil(const std::function<bool()>& ready)
{
  if (ready())
    return true;
  QEventLoop loop;
  QTimer     poll;
  QObject::connect(&poll, &QTimer::timeout, &loop, [&] {
    if (ready())
      loop.quit();
  });
  poll.start(5);
  QTimer::singleShot(1000, &loop, &QEventLoop::quit);
  loop.exec();
  return ready();
}

void attachInputNet(DiagramScene& scene, GraphicalInput& input)
{
  const auto point   = input.mapToScene(input.getOutputPorts().front()->getPosition());
  auto*      segment = new GraphicalWireSegment(point);
  segment->setPoints({point, point + QPointF(0, 40)});
  scene.addItem(segment);
  scene.getWireManager().addSegment(segment);
}

void processFor(const int milliseconds)
{
  QEventLoop loop;
  QTimer::singleShot(milliseconds, &loop, &QEventLoop::quit);
  loop.exec();
}
}  // namespace

TEST_F(SimulationSpeedTest, DiagramAndSettingsShareThePersistedSpeed)
{
  SimulationSpeedControl control;
  auto*                  slider = control.findChild<QSlider*>("simulationSpeedSlider");
  auto* number = control.findChild<QSpinBox*>("simulationUnitsPerSecond");
  ASSERT_NE(slider, nullptr);
  ASSERT_NE(number, nullptr);
  EXPECT_EQ(number->minimum(), 0);
  EXPECT_EQ(slider->value(), 10);

  SettingsWindow settingsWindow("SILICON", {});
  auto* setting = settingsWindow.findChild<QSpinBox*>("simulationUnitsPerSecond");
  ASSERT_NE(setting, nullptr);
  setting->setValue(42);
  settingsWindow.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
  EXPECT_EQ(settingsWindow.result(), QDialog::Accepted);
  EXPECT_EQ(slider->value(), 42);
  EXPECT_EQ(number->value(), 42);

  slider->setValue(0);
  EXPECT_EQ(number->value(), 0);
  EXPECT_EQ(setting->value(), 0);
  EXPECT_EQ(SimulationSpeedSettings::instance().unitsPerSecond(), 0);
  SiliconSettings stored("SILICON");
  // Slider changes are persisted after the debounce timer fires.
  ASSERT_TRUE(waitUntil([&] { return readCommonSettings(stored).unitsPerSecond == 0; }));
  SettingsWindow reopenedSettings("SILICON", {});
  EXPECT_EQ(reopenedSettings.findChild<QSpinBox*>("simulationUnitsPerSecond")->value(),
            0);

  number->setValue(std::numeric_limits<int>::max());
  EXPECT_EQ(slider->value(), std::numeric_limits<int>::max());
  stored.sync();
  EXPECT_EQ(readCommonSettings(stored).unitsPerSecond, std::numeric_limits<int>::max());
}

TEST_F(SimulationSpeedTest, ControlsAreNextToZoomAndHiddenForOtherDocuments)
{
  SiliconWindow window;
  window.resize(1000, 700);
  window.show();
  QApplication::processEvents();
  auto* workspace = window.findChild<EditorWorkspace*>();
  auto* control   = window.findChild<SimulationSpeedControl*>();
  auto* zoom      = window.findChild<QToolBar*>("zoomControls");
  ASSERT_NE(workspace, nullptr);
  ASSERT_NE(control, nullptr);
  ASSERT_NE(zoom, nullptr);
  EXPECT_TRUE(control->isVisible());
  EXPECT_EQ(control->parentWidget(), window.statusBar());
  EXPECT_EQ(zoom->parentWidget(), window.statusBar());
  EXPECT_LE(control->geometry().right(), zoom->geometry().left());
  EXPECT_EQ(control->geometry().center().y(), zoom->geometry().center().y());

  workspace->loadDocument({"code/test.v", std::string("module test; endmodule")});
  EXPECT_FALSE(control->isVisible());
  EXPECT_TRUE(zoom->isVisible());
  workspace->loadDocument({"bin/test.bin", std::vector<std::uint8_t>{0}});
  EXPECT_FALSE(control->isVisible());
  workspace->reset();
  EXPECT_TRUE(control->isVisible());
}

TEST_F(SimulationSpeedTest, RunningSimulationCanSwitchBetweenPacedAndMaximumSpeed)
{
  ProjectSession         session;
  CircuitEditor          editor(session, nullptr, {[] {}, [] {}});
  SimulationSpeedControl control;
  auto*                  slider = control.findChild<QSlider*>("simulationSpeedSlider");
  auto* number = control.findChild<QSpinBox*>("simulationUnitsPerSecond");
  ASSERT_NE(slider, nullptr);
  ASSERT_NE(number, nullptr);
  number->setValue(1);
  editor.scene()->addComponent(new GraphicalClock(), QPointF());

  qulonglong time = 0;
  bool       gap  = false;
  QObject::connect(editor.scene(), &DiagramScene::waveformLiveTraceSnapshots,
                   editor.widget(), [&](const auto& snapshots) {
                     for (const auto& [timestamp, values] : snapshots) {
                       if (!values.empty() && values[0] == BusValue{State::UNKNOWN})
                         gap = true;
                     }
                     if (!snapshots.isEmpty())
                       time = snapshots.back().first;
                   });
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_EQ(editor.scene()->getInteractionMode(), InteractionMode::SIMULATION_MODE);
  EXPECT_TRUE(slider->isEnabled());
  EXPECT_TRUE(number->isEnabled());
  ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled(); }));

  const auto realtimeStartedAt = time;
  slider->setValue(0);
  ASSERT_TRUE(waitUntil([&] { return time > realtimeStartedAt + 100; }));
  number->setValue(200);
  processFor(20);  // Deliver the outstanding unlimited slice before measuring pacing.
  EXPECT_FALSE(gap);

  number->setValue(1);
  processFor(20);  // A dispatched slice retains its timestamp-batch boundary.
  const auto pausedAt = time;
  processFor(100);
  EXPECT_EQ(time, pausedAt);

  number->setValue(200);
  ASSERT_TRUE(waitUntil([&] { return time > pausedAt; }));
  EXPECT_LT(time - pausedAt, 100);
  EXPECT_TRUE(slider->isEnabled());
  EXPECT_EQ(editor.scene()->getInteractionMode(), InteractionMode::SIMULATION_MODE);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

TEST_F(SimulationSpeedTest, UnlimitedFstRecordingIsIndependentOfLiveWaveforms)
{
  ProjectSession         session;
  CircuitEditor          editor(session, nullptr, {[] {}, [] {}});
  SimulationSpeedControl control;
  auto* number = control.findChild<QSpinBox*>("simulationUnitsPerSecond");
  ASSERT_NE(number, nullptr);
  number->setValue(0);
  editor.scene()->addComponent(new GraphicalClock(), QPointF());
  editor.scene()->setFstTraceFile(
      settingsDirectory.filePath("realtime.fst").toStdString());
  EXPECT_TRUE(editor.scene()->isFstTracingEnabled());
  editor.scene()->setLiveTracingEnabled(false);

  int        batches         = 0;
  qulonglong time            = 0;
  const auto recordSnapshots = [&](const auto& snapshots) {
    ++batches;
    if (!snapshots.isEmpty())
      time = snapshots.back().first;
  };
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceSnapshots, editor.widget(),
                   recordSnapshots);
  QObject::connect(editor.scene(), &DiagramScene::waveformLiveTraceSnapshots,
                   editor.widget(), recordSnapshots);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled(); }));
  processFor(50);
  EXPECT_EQ(batches, 0);

  editor.scene()->setLiveTracingEnabled(true);
  EXPECT_TRUE(editor.scene()->isFstTracingEnabled());
  ASSERT_TRUE(waitUntil([&] { return time >= 100; }));
  EXPECT_GT(batches, 0);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
  SILICON::waveform::fst::Reader reader(
      settingsDirectory.filePath("realtime.fst").toStdString());
  EXPECT_GT(reader.getEndTime(), 100);
  int changes = 0;
  reader.setFacProcessMaskAll();
  reader.readIterateBlocks([&](uint64_t, auto, std::string_view value, uint32_t) {
    EXPECT_NE(value, "x");
    ++changes;
  });
  EXPECT_GT(changes, 100);
}

TEST_F(SimulationSpeedTest, FrequentInputJobsPreserveFractionalSchedulerCredit)
{
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  SimulationSpeedSettings::instance().setUnitsPerSecond(2);
  auto* input = new GraphicalInput();
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  editor.scene()->addComponent(new GraphicalClock(), QPointF(100, 0));
  qulonglong time   = 0;
  const auto record = [&](const auto& snapshots) {
    if (!snapshots.isEmpty())
      time = snapshots.back().first;
  };
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceSnapshots, editor.widget(),
                   record);
  QObject::connect(editor.scene(), &DiagramScene::waveformLiveTraceSnapshots,
                   editor.widget(), record);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled(); }));
  // Each interval contributes less than a unit. Completed input jobs must let
  // those fractions accumulate rather than restarting the scheduler at zero.
  for (int i = 0; i < 10; ++i) {
    processFor(80);
    input->toggle();
    ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled(); }));
  }
  EXPECT_GE(time, 1);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

TEST_F(SimulationSpeedTest, PersistenceFailureWarnsAndKeepsTheLiveSpeed)
{
  const auto blockedPath = settingsDirectory.filePath("not-a-directory");
  QFile      blocker(blockedPath);
  ASSERT_TRUE(blocker.open(QIODevice::WriteOnly));
  blocker.close();
  QSettings::setPath(SiliconSettings::format(), QSettings::UserScope, blockedPath);
  SimulationSpeedControl control;
  auto* number = control.findChild<QSpinBox*>("simulationUnitsPerSecond");
  ASSERT_NE(number, nullptr);
  bool warned = false;
  QTimer::singleShot(0, &control, [&] {
    auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
    if (warning) {
      warned = true;
      EXPECT_EQ(warning->windowTitle(), "Settings Error");
      EXPECT_EQ(warning->text(), "Could not write the settings file.");
      EXPECT_EQ(SimulationSpeedSettings::instance().unitsPerSecond(), 42);
      warning->accept();
    }
  });
  number->setValue(42);
  EXPECT_TRUE(warned);
  EXPECT_EQ(number->value(), 42);
  EXPECT_EQ(SimulationSpeedSettings::instance().unitsPerSecond(), 42);
}

TEST_F(SimulationSpeedTest, ModeSelectorPersistsAndIsLockedDuringSimulation)
{
  SimulationSpeedControl control;
  auto*                  mode  = control.findChild<QComboBox*>("simulationExecutionMode");
  auto*                  speed = control.findChild<QSpinBox*>("simulationUnitsPerSecond");
  ASSERT_NE(mode, nullptr);
  EXPECT_EQ(mode->currentText(), "Continuous");
  mode->setCurrentIndex(1);
  EXPECT_EQ(mode->currentText(), "Run to settle");
  EXPECT_FALSE(speed->isEnabled());
  SiliconSettings settings("SILICON");
  EXPECT_EQ(readCommonSettings(settings).executionMode,
            SILICON::simulation::ExecutionMode::RunToSettle);
  control.setSimulationActive(true);
  EXPECT_FALSE(mode->isEnabled());
  control.setSimulationActive(false);
  EXPECT_TRUE(mode->isEnabled());
  mode->setCurrentIndex(0);
  EXPECT_TRUE(speed->isEnabled());
}

TEST_F(SimulationSpeedTest, RunToSettlePreservesInteractiveTicksAndIgnoresSpeed)
{
  SimulationSpeedSettings::instance().setExecutionMode(
      SILICON::simulation::ExecutionMode::RunToSettle);
  SimulationSpeedSettings::instance().setUnitsPerSecond(0);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  auto*          input = new GraphicalInput();
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  std::vector<qulonglong> times;
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceTimeAdvanced,
                   editor.widget(), [&](qulonglong time) { times.push_back(time); });
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return !times.empty() && times.back() == 1; }));
  processFor(50);
  EXPECT_EQ(times.size(), 1);
  input->toggle();
  ASSERT_TRUE(waitUntil([&] { return times.back() == 2; }));
  EXPECT_EQ(input->getState(), State::HIGH);
  input->toggle();
  ASSERT_TRUE(waitUntil([&] { return times.back() == 3; }));
  EXPECT_EQ(input->getState(), State::LOW);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

TEST_F(SimulationSpeedTest, RunToSettleRejectsClocksWithActionableError)
{
  SimulationSpeedSettings::instance().setExecutionMode(
      SILICON::simulation::ExecutionMode::RunToSettle);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  editor.scene()->addComponent(new GraphicalClock(), QPointF());
  bool   warned = false;
  QTimer dismiss;
  QObject::connect(&dismiss, &QTimer::timeout, &dismiss, [&] {
    if (auto* warning = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
      EXPECT_TRUE(warning->text().contains("Continuous"));
      warned = true;
      warning->accept();
    }
  });
  dismiss.start(5);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return warned; }));
  EXPECT_EQ(editor.scene()->getInteractionMode(), InteractionMode::NORMAL_MODE);
  EXPECT_TRUE(editor.view()->isEnabled());
}

TEST_F(SimulationSpeedTest, IdleContinuousCircuitSleepsAndTracksTimeLazily)
{
  SimulationSpeedSettings::instance().setUnitsPerSecond(1000);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  auto*          input = new GraphicalInput();
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  int        samples = 0;
  qulonglong time    = 0;
  const auto record  = [&](const auto& snapshots) {
    samples += snapshots.size();
    if (!snapshots.empty())
      time = snapshots.back().first;
  };
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceSnapshots, editor.widget(),
                   record);
  QObject::connect(editor.scene(), &DiagramScene::waveformLiveTraceSnapshots,
                   editor.widget(), record);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled() && samples > 0; }));
  processFor(20);  // Let the initial speed configuration complete.
  const auto initialSamples = samples;
  processFor(100);
  EXPECT_EQ(samples, initialSamples);
  input->toggle();
  ASSERT_TRUE(waitUntil([&] { return samples > initialSamples; }));
  EXPECT_GE(time, 90);
  const auto afterInput = samples;
  processFor(50);
  EXPECT_EQ(samples, afterInput);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

TEST_F(SimulationSpeedTest, DistantClockDeadlineDoesNotConsumeCatchupAllowance)
{
  SimulationSpeedSettings::instance().setUnitsPerSecond(1000);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  auto*          clock = new GraphicalClock();
  clock->getComponent()->setProperties({{"highTime", 500}, {"lowTime", 500}});
  editor.scene()->addComponent(clock, QPointF());
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled(); }));
  processFor(650);
  EXPECT_EQ(clock->getComponent()->outputBuses()[0][0]->getCurrentState(), State::HIGH);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

TEST_F(SimulationSpeedTest, ContinuousIgnoresTheBoundedRunStepLimit)
{
  const auto oldLimit = SILICON::simulation::Simulator::getMaxSimulationSteps();
  SILICON::simulation::Simulator::setMaxSimulationSteps(1);
  SimulationSpeedSettings::instance().setUnitsPerSecond(1000);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  editor.scene()->addComponent(new GraphicalClock(), QPointF());
  qulonglong time = 0;
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceTimeAdvanced,
                   editor.widget(), [&](qulonglong value) { time = value; });
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  const bool advanced = waitUntil([&] { return time >= 30; });
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
  SILICON::simulation::Simulator::setMaxSimulationSteps(oldLimit);
  EXPECT_TRUE(advanced);
}

TEST_F(SimulationSpeedTest, ReplayRecordsWithLiveWaveformsPaused)
{
  SimulationSpeedSettings::instance().setUnitsPerSecond(0);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  auto*          input = new GraphicalInput();
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled(); }));
  editor.scene()->setIoInteractionsEnabled(false);
  editor.scene()->setLiveTracingEnabled(false);
  qulonglong time    = 0;
  int        samples = 0;
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceTimeAdvanced,
                   editor.widget(), [&](qulonglong value) { time = value; });
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceSnapshots, editor.widget(),
                   [&](const auto& values) { samples += values.size(); });
  editor.scene()->simulateEditedWaveform(20,
                                         {{0, {{State::LOW}}}, {10, {{State::HIGH}}}});
  ASSERT_TRUE(waitUntil([&] { return time == 20; }));
  EXPECT_GE(samples, 2);
  editor.scene()->setIoInteractionsEnabled(true);
  processFor(50);
  const auto recorded = samples;
  processFor(30);
  EXPECT_EQ(samples, recorded);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

#ifndef __EMSCRIPTEN__
namespace {
struct SlowProbeState {
  std::mutex                mutex;
  std::condition_variable   ready;
  std::string               name    = "SlowSimulationProbe";
  bool                      release = false;
  std::atomic_bool          slow    = false;
  std::vector<uint64_t>     times;
  std::atomic_bool          running = false;
  std::atomic_int           wakeups = 0;
  std::set<std::thread::id> threads;
};
class SlowSimulationProbe : public Component {
public:
  explicit SlowSimulationProbe(std::shared_ptr<SlowProbeState> state)
    : Component({}, {}), state(std::move(state))
  {
  }
  std::string_view typeName() const override { return state->name; }
  bool             isAutonomous() const override { return true; }
  void             simulate(SILICON::simulation::Simulator&     sim,
                            const SILICON::simulation::Context& context) override
  {
    std::unique_lock lock(state->mutex);
    state->threads.insert(std::this_thread::get_id());
    if (context.wakeupEvent)
      state->times.push_back(sim.getCurrentTime());
    if (context.wakeupEvent && state->wakeups.fetch_add(1) == 0) {
      state->running = true;
      state->ready.wait_for(lock, std::chrono::milliseconds(300),
                            [&] { return state->release; });
      state->running = false;
    }
    if (context.wakeupEvent && state->slow)
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    (void)sim.scheduleWakeup(weak_from_this(), 1);
  }

private:
  std::shared_ptr<SlowProbeState> state;
};
}  // namespace

TEST_F(SimulationSpeedTest, NativeWorkerKeepsGuiResponsiveAndQueuesInputs)
{
  auto state = std::make_shared<SlowProbeState>();
  ComponentRegistry::instance().registerType("SlowSimulationProbe", [state] {
    return std::make_shared<SlowSimulationProbe>(state);
  });
  SimulationSpeedSettings::instance().setUnitsPerSecond(1000);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  auto* probe = new GraphicalLogicComponent(std::make_shared<SlowSimulationProbe>(state),
                                            new QGraphicsRectItem(0, 0, 20, 20), nullptr);
  auto* input = new GraphicalInput();
  editor.scene()->addComponent(probe, QPointF(100, 0));
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  std::vector<State> values;
  const auto         record = [&](const auto& snapshots) {
    for (const auto& [time, buses] : snapshots) {
      if (!buses.empty())
        values.push_back(buses[0][0]);
    }
  };
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceSnapshots, editor.widget(),
                   record);
  QObject::connect(editor.scene(), &DiagramScene::waveformLiveTraceSnapshots,
                   editor.widget(), record);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return state->running.load(); }));
  input->toggle();
  input->toggle();
  input->toggle();
  bool heartbeat = false;
  QTimer::singleShot(20, editor.widget(), [&] {
    heartbeat = state->running.load();
    {
      std::lock_guard lock(state->mutex);
      state->release = true;
    }
    state->ready.notify_all();
  });
  ASSERT_TRUE(waitUntil([&] { return values.size() >= 4; }));
  EXPECT_TRUE(heartbeat);
  EXPECT_EQ(values,
            (std::vector<State>{State::LOW, State::HIGH, State::LOW, State::HIGH}));
  ASSERT_TRUE(waitUntil([&] { return state->wakeups >= 2; }));
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
  std::lock_guard lock(state->mutex);
  EXPECT_EQ(state->threads.size(), 1);
  EXPECT_FALSE(state->threads.contains(std::this_thread::get_id()));
}

namespace {
void exercisePacingBacklog(const std::string& name, const bool initiallyUnlimited)
{
  auto state  = std::make_shared<SlowProbeState>();
  state->name = name;
  state->slow = true;
  ComponentRegistry::instance().registerType(
      name, [state] { return std::make_shared<SlowSimulationProbe>(state); });
  SimulationSpeedSettings::instance().setUnitsPerSecond(initiallyUnlimited ? 0 : 1000);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  editor.scene()->addComponent(
      new GraphicalLogicComponent(std::make_shared<SlowSimulationProbe>(state),
                                  new QGraphicsRectItem(0, 0, 20, 20), nullptr),
      QPointF());
  std::vector<qulonglong> times;
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceTimeAdvanced,
                   editor.widget(), [&](qulonglong time) { times.push_back(time); });
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return state->running.load(); }));
  if (initiallyUnlimited)
    SimulationSpeedSettings::instance().setUnitsPerSecond(1000);
  processFor(100);
  // The worker is inside an incomplete slice. Earned credit must survive both
  // the rate change and the subsequent series of small, expensive slices.
  SimulationSpeedSettings::instance().setUnitsPerSecond(1);
  {
    std::lock_guard lock(state->mutex);
    state->release = true;
  }
  state->ready.notify_all();
  ASSERT_TRUE(waitUntil([&] { return !times.empty() && times.back() >= 10; }));
  EXPECT_LT(times.back(), 60);
  state->slow = false;
  ASSERT_TRUE(waitUntil([&] { return times.back() >= 60; }));
  EXPECT_TRUE(std::is_sorted(times.begin(), times.end()));
  SimulationSpeedSettings::instance().setUnitsPerSecond(0);
  ASSERT_TRUE(waitUntil([&] { return times.back() >= 300; }));
  SimulationSpeedSettings::instance().setUnitsPerSecond(1);
  processFor(20);  // Complete the already dispatched unlimited slice.
  const auto pacedAt = times.back();
  processFor(100);
  EXPECT_LE(times.back() - pacedAt, 1);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
  for (size_t i = 0; i < state->times.size(); ++i)
    EXPECT_EQ(state->times[i], i + 1);
}
}  // namespace

TEST_F(SimulationSpeedTest, LowerSpeedPreservesCreditAcrossPartiallyCompletedSlices)
{
  exercisePacingBacklog("PacedBacklogProbe", false);
}

TEST_F(SimulationSpeedTest, UnlimitedToPacedPreservesNewCreditDuringAnOutstandingSlice)
{
  exercisePacingBacklog("UnlimitedBacklogProbe", true);
}
#endif

TEST_F(SimulationSpeedTest, LiveWaveformRecordingHasItsOwnControl)
{
  SILICON::ui::waveform::Viewer viewer;
  auto* record = viewer.findChild<QCheckBox*>("liveWaveformRecording");
  ASSERT_NE(record, nullptr);
  EXPECT_TRUE(record->isChecked());
  bool enabled = true;
  QObject::connect(&viewer, &SILICON::ui::waveform::Viewer::liveTracingChanged, &viewer,
                   [&](bool value) { enabled = value; });
  record->setChecked(false);
  EXPECT_FALSE(enabled);
  EXPECT_EQ(SimulationSpeedSettings::instance().unitsPerSecond(), 10);
}

TEST_F(SimulationSpeedTest, SettledDisplayTickDoesNotOverflowAfterReplay)
{
  SimulationSpeedSettings::instance().setExecutionMode(
      SILICON::simulation::ExecutionMode::RunToSettle);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  auto*          input = new GraphicalInput();
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  qulonglong time        = 0;
  int        completions = 0;
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceTimeAdvanced,
                   editor.widget(), [&](qulonglong value) {
                     time = value;
                     ++completions;
                   });
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return time == 1; }));
  constexpr auto end = std::numeric_limits<uint64_t>::max();
  editor.scene()->simulateEditedWaveform(end, {{0, {{State::LOW}}}});
  ASSERT_TRUE(waitUntil([&] { return time == end; }));
  const auto before = completions;
  input->toggle();
  ASSERT_TRUE(waitUntil([&] { return completions > before; }));
  EXPECT_EQ(time, end);
  EXPECT_EQ(editor.scene()->getInteractionMode(), InteractionMode::SIMULATION_MODE);
  EXPECT_EQ(input->getState(), State::HIGH);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

TEST_F(SimulationSpeedTest, ApplyingImportedModeUpdatesSelectorForTheNextSession)
{
  SimulationSpeedSettings::instance().setUnitsPerSecond(0);
  ProjectSession         session;
  CircuitEditor          editor(session, nullptr, {[] {}, [] {}});
  SimulationSpeedControl control;
  auto*                  mode  = control.findChild<QComboBox*>("simulationExecutionMode");
  auto*                  input = new GraphicalInput();
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  int        completions = 0;
  qulonglong time        = 0;
  QObject::connect(editor.scene(), &DiagramScene::waveformTraceTimeAdvanced,
                   editor.widget(), [&](qulonglong value) {
                     ++completions;
                     time = value;
                   });
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return completions > 0; }));
  control.setSimulationActive(true);

  // Import replaces the persisted store before applySettings runs.
  SiliconSettings imported("SILICON");
  imported.setValue(settings::ExecutionMode.name, "run-to-settle");
  imported.sync();
  SettingsWindow settingsWindow("SILICON", {});
  settingsWindow.findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
  EXPECT_EQ(SimulationSpeedSettings::instance().executionMode(),
            SILICON::simulation::ExecutionMode::RunToSettle);
  EXPECT_EQ(mode->currentIndex(), 1);
  EXPECT_FALSE(mode->isEnabled());

  // The active continuous session still has no interactive display tick.
  const auto previous = completions;
  input->toggle();
  ASSERT_TRUE(waitUntil([&] { return completions > previous; }));
  EXPECT_EQ(time, 0);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
  control.setSimulationActive(false);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  ASSERT_TRUE(waitUntil([&] { return time == 1; }));
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}

#ifndef __EMSCRIPTEN__
TEST_F(SimulationSpeedTest, RepeatedShutdownBeforeAndAfterWorkerWait)
{
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  for (int i = 0; i < 20; ++i) {
    editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
    editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
    editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
    ASSERT_TRUE(waitUntil([&] { return editor.view()->isEnabled(); }));
    editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
  }
}
#else
TEST_F(SimulationSpeedTest, InputJobRejectsReentrantSimulationExit)
{
  SimulationSpeedSettings::instance().setExecutionMode(
      SILICON::simulation::ExecutionMode::RunToSettle);
  ProjectSession session;
  CircuitEditor  editor(session, nullptr, {[] {}, [] {}});
  auto*          input = new GraphicalInput();
  editor.scene()->addComponent(input, QPointF());
  attachInputNet(*editor.scene(), *input);
  editor.scene()->setInteractionMode(InteractionMode::SIMULATION_MODE);
  bool attemptedExit = false;
  QTimer::singleShot(0, editor.widget(), [&] {
    attemptedExit = true;
    editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
    EXPECT_EQ(editor.scene()->getInteractionMode(), InteractionMode::SIMULATION_MODE);
  });
  input->toggle();
  EXPECT_TRUE(attemptedExit);
  EXPECT_EQ(editor.scene()->getInteractionMode(), InteractionMode::SIMULATION_MODE);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
  EXPECT_EQ(editor.scene()->getInteractionMode(), InteractionMode::NORMAL_MODE);
}
#endif
