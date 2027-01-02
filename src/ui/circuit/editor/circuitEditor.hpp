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

#include <cstdint>

#include <ui/documents/documentEditor.hpp>
#include <ui/lifetime.hpp>

class QLabel;
class QPushButton;
class QStackedWidget;

namespace SILICON::ui {

class ComponentCatalogOverlay;
class DiagramScene;
class DiagramView;
class SceneLoadPlan;
struct ProjectSession;

/** Owns the circuit scene and its view. */
class CircuitEditor final : public DocumentEditor {
public:
  CircuitEditor(ProjectSession& session, QWidget* parent,
                EditorNotifications notifications);
  ~CircuitEditor() override;

  [[nodiscard]] DiagramScene* scene() const noexcept { return diagramScene.get(); }
  [[nodiscard]] DiagramView*  view() const noexcept { return diagramView; }

  void openComponentCatalog();
  void dismissComponentCatalog();
  void cancelDiagramInteraction();

  [[nodiscard]] QWidget* widget() const noexcept override;
  [[nodiscard]] std::shared_ptr<PreparedEditorDocument>
                     prepare(const SILICON::project::Document& document) override;
  void               apply(const PreparedEditorDocument& prepared) override;
  void               applyScene(const std::shared_ptr<SceneLoadPlan>& plan);
  void               flush(const std::string& path) override;
  [[nodiscard]] bool isDirty() const override;
  void               resetDirtyState() noexcept override;
  void               reset() override;
  void               undo() override;
  void               redo() override;
  [[nodiscard]] bool canUndo() const override;
  [[nodiscard]] bool canRedo() const override;
  void               copy() override;
  void               cut() override;
  void               paste() override;
  void               deleteSelection() override;
  void               zoom(bool in) override;

  /**
   * @brief Reports which editing commands the diagram currently accepts.
   *
   * Availability follows the scene: the interaction mode, the current selection, and
   * the clipboard contents this editor put there or can deserialize.
   */
  [[nodiscard]] EditorEditState editState() const override;

private:
  void bindProjectContext() noexcept;
  void generateDiagram();
  bool copySelectionToClipboard();

  ProjectSession&               session;
  std::unique_ptr<DiagramScene> diagramScene;
  std::unique_ptr<QStackedWidget> editorPages;
  DiagramView*                    diagramView;
  QWidget*                        generationPage;
  QLabel*                         generationPrompt;
  QPushButton*                    generateButton;
  ComponentCatalogOverlay*        componentCatalog      = nullptr;
  std::uint64_t                   loadRevision          = 0;
  bool                            generationInProgress  = false;
  bool                            generatedDrawingDirty = false;
  CallbackScope                 callbacks;
};

}  // namespace SILICON::ui
