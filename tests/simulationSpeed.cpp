/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
 */

#include <limits>

#include <QApplication>
#include <QDialogButtonBox>
#include <QEventLoop>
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
  EXPECT_EQ(readCommonSettings(stored).unitsPerSecond, 0);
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
  QObject::connect(editor.scene(), &DiagramScene::waveformLiveTraceSnapshots,
                   editor.widget(), [&](const auto& snapshots) {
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
  processFor(50);
  EXPECT_EQ(time, realtimeStartedAt);
  number->setValue(200);
  ASSERT_TRUE(waitUntil([&] { return time >= realtimeStartedAt + 100; }));

  number->setValue(1);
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

TEST_F(SimulationSpeedTest, StartingAtRealtimeSpeedDoesNotRecordWaveforms)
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
  EXPECT_FALSE(editor.scene()->isFstTracingEnabled());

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

  number->setValue(200);
  EXPECT_TRUE(editor.scene()->isFstTracingEnabled());
  ASSERT_TRUE(waitUntil([&] { return time >= 100; }));
  EXPECT_GT(batches, 0);
  editor.scene()->setInteractionMode(InteractionMode::NORMAL_MODE);
}
