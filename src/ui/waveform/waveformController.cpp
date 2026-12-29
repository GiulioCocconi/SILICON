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

#include "waveformController.hpp"

#include <QAction>
#include <QDialog>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/project/projectDocumentController.hpp>
#include <ui/project/projectSession.hpp>
#include <ui/waveform/waveformViewer.hpp>

namespace SILICON::ui {

namespace {

  [[nodiscard]] bool isDiagramDocument(const ProjectSession& session)
  {
    const auto type = SILICON::project::documentTypeForPath(session.activeDocumentPath);
    return type
           && SILICON::project::categoryOf(*type)
                  == SILICON::project::DocumentCategory::Diagram;
  }

}  // namespace

WaveformController::WaveformController(ProjectSession& session, DiagramScene& scene,
                                       ProjectDocumentController& documents,
                                       QWidget*                   window)
  : QObject(window), scene(scene), activeIsDiagram(isDiagramDocument(session))
{
  activeDocumentPath = QString::fromStdString(session.activeDocumentPath);

  this->window = std::make_unique<QDialog>(window);
  this->window->setWindowTitle(tr("Waveform"));
  this->window->setModal(false);
  this->window->resize(900, 420);

  auto* layout = new QVBoxLayout(this->window.get());
  layout->setContentsMargins(0, 0, 0, 0);
  this->viewer = new waveform::Viewer(this->window.get());
  layout->addWidget(this->viewer);

  callbacks.connect(this->window.get(), &QDialog::finished, [this] {
    setTraceActionChecked(false);
    if (showingCoreTrace)
      stopCoreTrace();
    else
      this->viewer->setEditMode(false);
  });
  connect(&this->scene, &DiagramScene::waveformTraceReset, this->viewer,
          &waveform::Viewer::resetTrace);
  connect(&this->scene, &DiagramScene::waveformTraceSnapshots, this->viewer,
          &waveform::Viewer::appendSnapshots);
  connect(&this->scene, &DiagramScene::waveformLiveTraceSnapshots, this->viewer,
          &waveform::Viewer::appendLiveSnapshots);
  connect(&this->scene, &DiagramScene::waveformTraceTimeAdvanced, this->viewer,
          &waveform::Viewer::advanceTraceTime);
  callbacks.connect(
      this->viewer, &waveform::Viewer::editModeChanged,
      [this](bool enabled) { this->scene.setIoInteractionsEnabled(!enabled); });
  connect(this->viewer, &waveform::Viewer::liveTracingChanged, &this->scene,
          &DiagramScene::setLiveTracingEnabled);
  connect(this->viewer, &waveform::Viewer::editTraceCommitted, &this->scene,
          &DiagramScene::simulateEditedWaveform);

  // Traces belong to the circuit that produced them, so the viewer follows the document
  // controller instead of inspecting the project session on its own.
  callbacks.connect(
      &documents, &ProjectDocumentController::activeDocumentChanged,
      [this](const QString& path, SILICON::project::DocumentCategory category) {
        handleActiveDocumentChanged(path, category);
      });
  callbacks.connect(&scene, &DiagramScene::visualDiagramChanged, [this](bool available) {
    if (available && showingCoreTrace)
      closeViewer();
  });
}

void WaveformController::bindActions(const WaveformActions& actions)
{
  toggleAction = actions.toggleTrace;
  callbacks.connect(toggleAction, &QAction::toggled,
                    [this](bool enabled) { toggle(enabled); });
}

WaveformController::~WaveformController() = default;

void WaveformController::toggle(const bool enabled)
{
  if (enabled && !activeIsDiagram) {
    setTraceActionChecked(false);
    return;
  }

  window->setVisible(enabled);
  if (!enabled) {
    if (showingCoreTrace)
      stopCoreTrace();
    return;
  }

  showingCoreTrace = !scene.hasVisualDiagram();
  window->raise();
  window->activateWindow();
  if (showingCoreTrace)
    scene.simulateEditedWaveform(1, {});
  else
    scene.setInteractionMode(DiagramScene::InteractionMode::SIMULATION_MODE);
}

void WaveformController::handleActiveDocumentChanged(
    const QString& path, const SILICON::project::DocumentCategory category)
{
  const bool switchedDocument = path != activeDocumentPath;
  activeDocumentPath          = path;
  activeIsDiagram             = category == SILICON::project::DocumentCategory::Diagram;

  if (!activeIsDiagram || showingCoreTrace || !scene.hasVisualDiagram()) {
    closeViewer();
    return;
  }

  // Another circuit is now shown, so the previous circuit's samples would be misleading.
  if (switchedDocument)
    viewer->resetTrace({}, 0, {});
}

void WaveformController::setTraceActionChecked(const bool checked)
{
  if (!toggleAction)
    return;
  const QSignalBlocker blocker(toggleAction);
  toggleAction->setChecked(checked);
}

void WaveformController::closeViewer()
{
  if (showingCoreTrace)
    stopCoreTrace();

  // Avoid committing input edits after the active document has changed.
  const QSignalBlocker viewerSignals(viewer);
  if (window->isVisible())
    window->close();

  setTraceActionChecked(false);
  viewer->setEditMode(false);
  scene.setIoInteractionsEnabled(true);
  scene.setInteractionMode(DiagramScene::InteractionMode::NORMAL_MODE);
}

void WaveformController::stopCoreTrace()
{
  showingCoreTrace = false;
  const QSignalBlocker blocker(viewer);
  viewer->setEditMode(false);
  scene.setIoInteractionsEnabled(true);
  scene.stopCoreWaveform();
}

}  // namespace SILICON::ui
