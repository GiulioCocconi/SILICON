/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
 */

#include "circuitEditor.hpp"

#include <cstdint>
#include <ranges>
#include <stdexcept>
#include <vector>

#include <QApplication>
#include <QByteArray>
#include <QClipboard>
#include <QCursor>
#include <QLabel>
#include <QMimeData>
#include <QPointF>
#include <QPushButton>
#include <QScopeGuard>
#include <QScopedValueRollback>
#include <QStackedWidget>
#include <QTimer>
#include <QUndoStack>
#include <QVBoxLayout>

#include <nlohmann/json.hpp>

#include <core/circuit.hpp>
#include <core/circuitDocument.hpp>
#include <core/serialization/component_registry.hpp>
#include <ui/circuit/components/subcircuit/metadata.hpp>
#include <ui/circuit/components/subcircuit/utils.hpp>
#include <ui/circuit/diagram/diagramView.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/circuit/diagram/scene/diagramSceneSerializer.hpp>
#include <ui/circuit/diagram/undoCommands.hpp>
#include <ui/circuit/editor/componentCatalogOverlay.hpp>
#include <ui/project/projectSession.hpp>
#include <ui/serialization/gui_component_factory.hpp>
#include <ui/shell/inputDialogUtils.hpp>
#include <ui/shell/siliconSettings.hpp>

namespace SILICON::ui {
namespace {
  /** Clipboard format carrying a serialized circuit selection. */
  constexpr char CIRCUIT_SELECTION_MIME_TYPE[] =
      "application/vnd.silicon.circuit-selection+bson";

  struct PreparedCircuit final : PreparedEditorDocument {
    std::shared_ptr<SceneLoadPlan> plan;
  };

  bool hasClipboardItems(const nlohmann::json& payload)
  {
    if (!payload.contains("visual") || !payload["visual"].is_object())
      return false;

    const auto& visual        = payload["visual"];
    const bool  hasComponents = visual.contains("components")
                               && visual["components"].is_array()
                               && !visual["components"].empty();
    const bool hasWires = visual.contains("wires") && visual["wires"].is_array()
                          && !visual["wires"].empty();

    return hasComponents || hasWires;
  }
}  // namespace

CircuitEditor::CircuitEditor(ProjectSession& session, QWidget* parent,
                             EditorNotifications notifications)
  : session(session),
    diagramScene(std::make_unique<DiagramScene>()),
    editorPages(std::make_unique<QStackedWidget>(parent)),
    diagramView(new DiagramView(editorPages.get())),
    generationPage(new QWidget(editorPages.get())),
    generationPrompt(new QLabel(generationPage)),
    generateButton(new QPushButton(QObject::tr("Generate diagram"), generationPage))
{
  bindProjectContext();
  diagramView->setScene(diagramScene.get());
  editorPages->addWidget(diagramView);
  editorPages->addWidget(generationPage);

  generationPrompt->setAlignment(Qt::AlignCenter);
  generationPrompt->setWordWrap(true);
  auto* layout = new QVBoxLayout(generationPage);
  layout->addStretch();
  layout->addWidget(generationPrompt);
  layout->addWidget(generateButton, 0, Qt::AlignHCenter);
  layout->addStretch();
  callbacks.connect(generateButton, &QPushButton::clicked, [this] { generateDiagram(); });

  // Selection and interaction mode both decide which diagram commands apply, so the scene
  // reports them through the workspace. The clipboard is not observed here: the workspace
  // watches it once and this editor only answers what its own contents mean.
  const auto reportEditState   = [notifications] { notifications.editStateChanged(); };
  const auto reportEditHistory = [notifications, reportEditState] {
    reportEditState();
    notifications.historyChanged();
  };

  callbacks.connect(diagramScene.get(), &DiagramScene::selectionChanged, reportEditState);
  callbacks.connect(diagramScene.get(), &DiagramScene::modeChanged, reportEditHistory);
}

CircuitEditor::~CircuitEditor() = default;

void CircuitEditor::openComponentCatalog()
{
  if (!componentCatalog)
    componentCatalog =
        new ComponentCatalogOverlay(diagramScene.get(), session, diagramView->viewport());
  componentCatalog->open();
}

void CircuitEditor::dismissComponentCatalog()
{
  if (componentCatalog)
    componentCatalog->dismiss();
}

void CircuitEditor::cancelDiagramInteraction()
{
  if (componentCatalog && componentCatalog->isVisible())
    componentCatalog->dismiss();
  else
    diagramScene->cancelCurrentInteraction();
}

void CircuitEditor::bindProjectContext() noexcept
{
  diagramScene->setDocumentStore(&session.projectContext().documents());
  diagramScene->setCircuitResolver(&session.circuitResolver());
}

QWidget* CircuitEditor::widget() const noexcept
{
  return editorPages.get();
}

std::shared_ptr<PreparedEditorDocument>
CircuitEditor::prepare(const SILICON::project::Document& document)
{
  auto prepared  = std::make_shared<PreparedCircuit>();
  prepared->plan = diagramScene->prepareDeserialize(
      document.getContents(), GUIComponentFactory::instance(),
      SILICON::core::ComponentRegistry::instance());
  return prepared;
}

void CircuitEditor::apply(const PreparedEditorDocument& prepared)
{
  const auto* circuit = dynamic_cast<const PreparedCircuit*>(&prepared);
  if (!circuit || !circuit->plan)
    throw std::logic_error("Prepared circuit document has no load plan");
  applyScene(circuit->plan);
}

void CircuitEditor::applyScene(const std::shared_ptr<SceneLoadPlan>& plan)
{
  const auto revision = ++loadRevision;
  bindProjectContext();
  diagramScene->setSubcircuitDocumentMode(true);
  diagramScene->applyDeserialize(plan);

  if (!diagramScene->hasVisualDiagram()) {
    const auto count = boost::num_vertices(diagramScene->getCircuit()->getGraph());
    generationPrompt->setText(
        QObject::tr(
            "Should I generate the visual diagram?\n(%1 components in the design)")
            .arg(static_cast<qulonglong>(count)));
    editorPages->setCurrentWidget(generationPage);

    const SiliconSettings store(QStringLiteral("SILICON"));
    if (settings::value(store, settings::AutogenerateGraphicalDiagram).toString()
        == QLatin1String(settings::AUTOGENERATE_ALWAYS)) {
      QTimer::singleShot(
          0, editorPages.get(), [this, revision, path = session.activeDocumentPath] {
            if (loadRevision == revision && session.activeDocumentPath == path)
              generateDiagram();
          });
    }
    return;
  }

  editorPages->setCurrentWidget(diagramView);
  // The editor can be hidden while another document type is active. Center after the
  // workspace has made this view current, when its viewport has its final geometry.
  QTimer::singleShot(0, diagramView, &DiagramView::centerCircuit);
}

void CircuitEditor::generateDiagram()
{
  if (diagramScene->hasVisualDiagram() || generationInProgress)
    return;

  const auto  path          = session.activeDocumentPath;
  const auto  revision      = loadRevision;
  const auto  project       = session.projectContextHandle().lock();
  const auto* document = project->documents().find(path);
  if (!document)
    return;

  const auto                 original = document->getContents();
  const QScopedValueRollback generating(generationInProgress, true);
  generateButton->setEnabled(false);
  const auto enableButton = qScopeGuard([this] { generateButton->setEnabled(true); });
  try {
    auto& registry = SILICON::core::ComponentRegistry::instance();
    auto& factory  = GUIComponentFactory::instance();
    auto  circuit  = std::make_shared<SILICON::core::Circuit>(
        SILICON::core::deserializeCircuitDocument(original, registry,
                                                    &session.circuitResolver()));
    DiagramScene staged;
    staged.setDocumentStore(&project->documents());
    staged.setCircuitResolver(&session.circuitResolver());
    staged.setSubcircuitDocumentMode(true);
    if (!staged.loadCircuit(circuit, factory, editorPages->window())
        || loadRevision != revision || session.activeDocumentPath != path
        || project.get() != &session.projectContext())
      return;

    const auto* current = project->documents().find(path);
    if (!current || current->getContents() != original)
      return;

    auto drawing = nlohmann::ordered_json::parse(
        DiagramSceneSerializer(staged).serialize(circuit.get()));
    const auto previous = nlohmann::ordered_json::parse(original);
    if (const auto shape = previous.find("graphicalComponent"); shape != previous.end())
      drawing["graphicalComponent"] = *shape;

    auto generated = drawing.dump(2);
    auto prepared  = diagramScene->prepareDeserialize(generated, factory, registry);
    project->upsertDocument({path, std::move(generated)});
    applyScene(prepared);
    generatedDrawingDirty = true;
  } catch (const std::exception& error) {
    inputDialog::warning(editorPages.get(), QObject::tr("Generate diagram"),
                         QObject::tr("Could not generate the diagram:\n%1")
                             .arg(QString::fromUtf8(error.what())));
  }
}

void CircuitEditor::flush(const std::string& path)
{
  if (!diagramScene->hasVisualDiagram())
    return;

  diagramScene->cancelComponentResize();
  auto serialized = diagramScene->serialize();
  if (const auto* existing = session.projectContext().documents().find(path)) {
    try {
      auto       json = nlohmann::json::parse(serialized);
      const auto fallback =
          parseGraphicalSubcircuitMetadata(
              nlohmann::json::parse(existing->getContents(), nullptr, false))
              .value_or(GraphicalSubcircuitMetadata{});
      json["graphicalComponent"] =
          graphicalSubcircuitMetadataToJson(synchronizeGraphicalSubcircuitMetadata(
              json, fallback, &session.circuitResolver()));
      serialized = json.dump(2);
    } catch (const nlohmann::json::exception&) {
    }
  }
  session.projectContext().upsertDocument({path, std::move(serialized)});
}

bool CircuitEditor::isDirty() const
{
  return generatedDrawingDirty || (projectHistory && !projectHistory->isClean());
}
void CircuitEditor::resetDirtyState() noexcept
{
  generatedDrawingDirty = false;
}
void CircuitEditor::reset()
{
  ++loadRevision;
  resetDirtyState();
  diagramScene->clear();
  diagramScene->setDocumentCircuit(std::make_shared<SILICON::core::Circuit>());
  diagramScene->setSubcircuitDocumentMode(false);
  editorPages->setCurrentWidget(diagramView);
  QTimer::singleShot(0, diagramView, &DiagramView::centerCircuit);
}
void CircuitEditor::undo()
{
  diagramScene->cancelComponentResize();
  if (canUndo())
    projectHistory->undo();
}
void CircuitEditor::redo()
{
  diagramScene->cancelComponentResize();
  if (canRedo())
    projectHistory->redo();
}
bool CircuitEditor::canUndo() const
{
  return diagramScene->getInteractionMode() != InteractionMode::SIMULATION_MODE
         && projectHistory && projectHistory->canUndo();
}
bool CircuitEditor::canRedo() const
{
  return diagramScene->getInteractionMode() != InteractionMode::SIMULATION_MODE
         && projectHistory && projectHistory->canRedo();
}

bool CircuitEditor::copySelectionToClipboard()
{
  diagramScene->cancelComponentResize();
  try {
    const auto payload = diagramScene->serializeSelection();
    if (!hasClipboardItems(payload))
      return false;

    const auto bson = nlohmann::json::to_bson(payload);
    QByteArray bytes(reinterpret_cast<const char*>(bson.data()),
                     static_cast<qsizetype>(bson.size()));

    auto* mimeData = new QMimeData();
    mimeData->setData(CIRCUIT_SELECTION_MIME_TYPE, bytes);
    QApplication::clipboard()->setMimeData(mimeData);

    return true;
  } catch (const std::exception&) {
    return false;
  }
}

void CircuitEditor::copy()
{
  copySelectionToClipboard();
}

void CircuitEditor::cut()
{
  if (copySelectionToClipboard())
    deleteSelection();
}

void CircuitEditor::paste()
{
  if (!diagramScene->hasVisualDiagram())
    return;

  const QMimeData* mimeData = QApplication::clipboard()->mimeData();
  if (!mimeData || !mimeData->hasFormat(CIRCUIT_SELECTION_MIME_TYPE))
    return;

  const QByteArray bytes = mimeData->data(CIRCUIT_SELECTION_MIME_TYPE);
  if (bytes.isEmpty())
    return;

  try {
    auto&      guiFactory   = GUIComponentFactory::instance();
    auto&      coreRegistry = ComponentRegistry::instance();
    const auto payload      = nlohmann::json::from_bson(
        reinterpret_cast<const std::uint8_t*>(bytes.data()),
        reinterpret_cast<const std::uint8_t*>(bytes.data() + bytes.size()));

    if (diagramScene->getInteractionMode() != InteractionMode::NORMAL_MODE)
      diagramScene->setInteractionMode(InteractionMode::NORMAL_MODE);

    const QPointF targetOrigin =
        diagramView->mapToScene(diagramView->mapFromGlobal(QCursor::pos()));
    if (!diagramScene->insertSelection(payload, guiFactory, coreRegistry, targetOrigin,
                                       true))
      return;

    if (projectHistory)
      projectHistory->push(new SceneSelectionCommand(
          diagramScene.get(), diagramScene->serializeSelection(),
          SceneSelectionCommand::Operation::Add, true));
  } catch (const std::exception&) {
  }
}

void CircuitEditor::deleteSelection()
{
  diagramScene->cancelComponentResize();
  auto itemsToDelete =
      diagramScene->selectedItems()
      | std::views::filter([](auto* item) { return item->type() > UNKNOWN; })
      | std::ranges::to<std::vector>();
  if (itemsToDelete.empty())
    return;

  std::vector<GraphicalWireSegment*> wires;
  std::vector<QGraphicsItem*>        components;
  for (auto* item : itemsToDelete) {
    if (auto* wire = category_cast<GraphicalWireSegment>(item, ItemCategory::WireSegment))
      wires.push_back(wire);
    else
      components.push_back(item);
  }
  if (!wires.empty()) {
    QUndoCommand* command = nullptr;
    if (projectHistory) {
      if (components.empty()) {
        command = new WireTopologyCommand(diagramScene.get(), wires,
                                          WireTopologyCommand::Operation::Remove);
      } else {
        command = new QUndoCommand("Remove Selection");
        new WireTopologyCommand(diagramScene.get(), wires,
                                WireTopologyCommand::Operation::Remove, true, command);
        new SceneSelectionCommand(
            diagramScene.get(), diagramScene->serializeItems(components),
            SceneSelectionCommand::Operation::Remove, true, command);
      }
    }
    diagramScene->removeItems(itemsToDelete);
    if (projectHistory && command)
      projectHistory->push(command);
    return;
  }

  const auto payload = diagramScene->serializeItems(itemsToDelete);
  diagramScene->removeItems(itemsToDelete);
  if (projectHistory)
    projectHistory->push(new SceneSelectionCommand(
        diagramScene.get(), payload, SceneSelectionCommand::Operation::Remove, true));
}

void CircuitEditor::zoom(bool in)
{
  if (in)
    diagramView->zoomIn();
  else
    diagramView->zoomOut();
}

EditorEditState CircuitEditor::editState() const
{
  if (!diagramScene->hasVisualDiagram())
    return {};

  const auto interactionMode = diagramScene->getInteractionMode();
  const bool normalMode      = interactionMode == InteractionMode::NORMAL_MODE;
  const auto selected        = diagramScene->selectedItems();

  EditorEditState state;
  state.canCut = state.canCopy = state.canDelete = normalMode && !selected.empty();
  state.canRotate                                = (normalMode && selected.size() == 1)
                    || interactionMode == InteractionMode::COMPONENT_PLACING_MODE;

  const auto* clipboardData = QApplication::clipboard()->mimeData();
  state.canPaste            = normalMode && clipboardData
                   && clipboardData->hasFormat(CIRCUIT_SELECTION_MIME_TYPE);
  return state;
}

}  // namespace SILICON::ui
