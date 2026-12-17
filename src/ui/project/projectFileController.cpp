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

#include "projectFileController.hpp"

#include <format>
#include <functional>
#include <stdexcept>
#include <string_view>
#include <utility>

#include <QByteArray>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLineEdit>
#include <QPushButton>
#include <QTemporaryFile>
#include <QVBoxLayout>

#ifdef __EMSCRIPTEN__
  #include <cstdlib>
  #include <emscripten/emscripten.h>
  #include <memory>
#endif

#include <nlohmann/json.hpp>

#include <core/circuit.hpp>
#include <core/serialization/projectFile.hpp>
#include <core/serialization/projectText.hpp>

#include <logging/logger.hpp>

#include <ui/circuit/diagram/diagramView.hpp>
#include <ui/circuit/diagram/scene/diagramScene.hpp>
#include <ui/documents/binary/binaryEditor.hpp>
#include <ui/shell/fileDialogUtils.hpp>
#include <ui/shell/inputDialogUtils.hpp>

#include <ui/documents/code/codeEditor.hpp>

#include <ui/circuit/editor/circuitEditor.hpp>
#include <ui/documents/architecture/architectureWorkspace.hpp>
#include <ui/documents/editorWorkspace.hpp>
#include <ui/project/projectDocumentController.hpp>
#include <ui/project/projectDocumentPolicy.hpp>
#include <ui/project/projectSession.hpp>
#include <ui/serialization/gui_component_factory.hpp>

namespace SILICON::ui {
using namespace SILICON::core;

#ifdef __EMSCRIPTEN__
// The JavaScript hashchange listener calls Module['_siliconProjectHashChanged'].
// C linkage prevents C++ name mangling, and EMSCRIPTEN_KEEPALIVE exports the callback.
// https://developer.mozilla.org/en-US/docs/WebAssembly/Guides/C_to_Wasm#calling_a_custom_function_defined_in_c
extern "C" EMSCRIPTEN_KEEPALIVE void
siliconProjectHashChanged(ProjectFileController* controller)
{
  controller->loadProjectFromBrowser();
}
#endif

namespace {
  const SILICON::logging::Logger uiLog("ui");

#ifdef __EMSCRIPTEN__
  constexpr std::string_view PROJECT_FRAGMENT_PREFIX = "#project=";
  EM_JS_DEPS(projectTextBrowser,
             "$lengthBytesUTF8,$stringToUTF8,$UTF8ToString,$stringToNewUTF8");

  EM_JS(int, browserProjectFragment, (int limit, char* buffer, int capacity), {
    const fragment = window.location.hash;
    if (!fragment.startsWith("#project="))
      return 0;
    // Check the JS string length before transferring the fragment into Wasm memory.
    if (fragment.length > limit)
      return -1;
    const length = lengthBytesUTF8(fragment);
    if (length > limit)
      return -1;
    if (buffer && length < capacity)
      stringToUTF8(fragment, buffer, capacity);
    return length;
  })

  EM_JS(char*, exportBrowserProjectLink, (const char* prefix, const char* text), {
    try {
      const url = new URL(window.location.href);
      url.hash  = UTF8ToString(prefix) + UTF8ToString(text);
      return stringToNewUTF8(url.href);
    } catch (error) {
      return 0;
    }
  })

  EM_JS(void, watchProjectHash, (ProjectFileController * controller), {
    Module['siliconProjectHashListener'] = function()
    {
      Module['_siliconProjectHashChanged'](controller);
    };
    window.addEventListener("hashchange", Module['siliconProjectHashListener']);
  })

  EM_JS(void, unwatchProjectHash, (), {
    window.removeEventListener("hashchange", Module['siliconProjectHashListener']);
    delete Module['siliconProjectHashListener'];
  })

  EM_JS(bool, clearBrowserProjectFragment, (), {
    if (!window.location.hash.startsWith("#project="))
      return true;
    try {
      const url = new URL(window.location.href);
      url.hash  = "";
      window.history.replaceState(window.history.state, "", url);
      return true;
    } catch (error) {
      return false;
    }
  })

  void consumeBrowserProjectLink()
  {
    if (!clearBrowserProjectFragment())
      uiLog.warning("Could not clear the browser project link");
  }
#endif

}  // namespace

ProjectFileController::ProjectFileController(ProjectSession&            session,
                                             EditorWorkspace&           workspace,
                                             ProjectDocumentController& documents,
                                             QUndoStack& undoStack, QWidget* dialogParent)
  : QObject(dialogParent),
    session(session),
    workspace(workspace),
    documents(documents),
    undoStack(undoStack),
    dialogParent(dialogParent)
{
#ifdef __EMSCRIPTEN__
  watchProjectHash(this);
#endif
}

ProjectFileController::~ProjectFileController()
{
#ifdef __EMSCRIPTEN__
  unwatchProjectHash();
#endif
}

void ProjectFileController::setFileName(const QString& fileName)
{
  session.currentFileName       = fileName;
  const QString displayFileName = QFileInfo(session.currentFileName).fileName();

  if (!displayFileName.isEmpty())
    dialogParent->setWindowTitle(QString("SILICON - %1").arg(displayFileName));
  else
    dialogParent->setWindowTitle("SILICON");
}

void ProjectFileController::newFile()
{
  confirmSaveIfDirty([this] {
    setFileName("");
    resetProjectState();
    this->documents.rebuildTree();
    emit projectChanged();
  });
}

void ProjectFileController::resetProjectState()
{
  workspace.reset();
  session.currentProjectMetadata.reset();
  session.currentProjectInfo =
      projectDocumentPolicy::defaultProjectInfo(session.currentFileName);
  session.activeDocumentPath = projectDocumentPolicy::defaultCircuitPath();
  auto document              = projectDocumentPolicy::defaultCircuitDocument();
  document.setContents(workspace.circuitEditor().scene()->serialize());
  session.projectContext.setDocuments({std::move(document)});
  documents.notifyActiveDocumentActivated();
}

void ProjectFileController::loadProjectContent(const QString&    fileName,
                                               const QByteArray& fileContent)
{
  uiLog.info(std::format("Opening {}", fileName.toStdString()));

  try {
    QTemporaryFile archive;
    if (!archive.open() || archive.write(fileContent) != fileContent.size()
        || !archive.flush())
      throw std::runtime_error("Cannot stage the selected project archive");

    const QString archivePath = archive.fileName();
    archive.close();

    applyProject(SILICON::project::readProjectFile(archivePath.toStdString()), fileName);
  } catch (const nlohmann::json::exception& e) {
    SILICON::ui::inputDialog::critical(
        dialogParent, tr("Corrupted File"),
        tr("The project contains invalid JSON data:\n%1").arg(e.what()));
  } catch (const std::exception& e) {
    SILICON::ui::inputDialog::critical(
        dialogParent, tr("Load Error"),
        tr("Failed to load the project:\n%1").arg(e.what()));
  }
}

void ProjectFileController::applyProject(SILICON::project::ProjectFile projectFile,
                                         const QString&                fileName)
{
  ProjectSession incoming;
  incoming.projectContext.setDocuments(std::move(projectFile.documents));
  auto initialCircuit = incoming.firstCircuitPath();
  if (!initialCircuit)
    throw std::runtime_error("Project has no circuit document");

  const auto*  document = incoming.projectContext.documents().find(*initialCircuit);
  DiagramScene preparationScene;
  preparationScene.setDocumentStore(&incoming.projectContext.documents());
  preparationScene.setCircuitResolver(&incoming.circuitResolver);
  auto prepared = preparationScene.prepareDeserialize(document->getContents(),
                                                      GUIComponentFactory::instance(),
                                                      ComponentRegistry::instance());

  workspace.reset();
  session.currentProjectMetadata = std::move(projectFile.metadata);
  session.currentProjectInfo     = std::move(projectFile.project);
  session.activeDocumentPath     = std::move(*initialCircuit);
  session.projectContext.replaceDocuments(std::move(incoming.projectContext));
  workspace.circuitEditor().applyScene(prepared);
  documents.notifyActiveDocumentActivated();
  setFileName(fileName);
  documents.rebuildTree();
  emit projectChanged();
}

#ifdef __EMSCRIPTEN__
void ProjectFileController::loadProjectFromBrowser()
{
  if (browserLoadState != BrowserLoadState::Idle) {
    browserLoadState = BrowserLoadState::NavigationPending;
    return;
  }
  if (browserProjectFragment(0, nullptr, 0) == 0)
    return;

  browserLoadState = BrowserLoadState::InProgress;
  confirmSaveIfDirty(
      [this] {
        // Read the current fragment, including any navigation during the prompt.
        browserLoadState = BrowserLoadState::InProgress;
        importBrowserProjectLink();
        // The layout of a legacy circuit can process browser events during import.
        if (std::exchange(browserLoadState, BrowserLoadState::Idle)
            == BrowserLoadState::NavigationPending)
          loadProjectFromBrowser();
      },
      [this] {
        consumeBrowserProjectLink();
        browserLoadState = BrowserLoadState::Idle;
      });
}

void ProjectFileController::importBrowserProjectLink()
{
  constexpr auto limit = static_cast<int>(PROJECT_FRAGMENT_PREFIX.size()
                                          + SILICON::project::MAX_PROJECT_TEXT_LENGTH);
  try {
    const int length = browserProjectFragment(limit, nullptr, 0);
    if (length == 0)
      return;
    if (length < 0) {
      consumeBrowserProjectLink();
      throw std::runtime_error("The project link exceeds the compressed size limit");
    }

    QByteArray fragment(length + 1, Qt::Uninitialized);
    if (browserProjectFragment(limit, fragment.data(), fragment.size()) != length)
      throw std::runtime_error("Cannot read the browser project link");
    consumeBrowserProjectLink();
    const std::string_view urlFragment(fragment.constData(), length);
    applyProject(SILICON::project::decodeProjectText(
                     urlFragment.substr(PROJECT_FRAGMENT_PREFIX.size())),
                 {});
    uiLog.info("Opened a shared project");
  } catch (const std::exception& e) {
    SILICON::ui::inputDialog::critical(
        dialogParent, tr("Project Link Error"),
        tr("Failed to open the shared project:\n%1").arg(e.what()));
  }
}
#endif

void ProjectFileController::open()
{
  confirmSaveIfDirty([this] {
    SILICON::ui::fileDialog::openFileContent(
        dialogParent, tr("Open Project"), tr("SILICON Project (*.sil);;All Files (*)"),
        [this](const QString& fileName, const QByteArray& fileContent) {
          loadProjectContent(fileName, fileContent);
        },
        this);
  });
}

bool ProjectFileController::save()
{
  try {
    workspace.flushActiveDocument();
  } catch (const std::exception& e) {
    SILICON::ui::inputDialog::critical(
        dialogParent, tr("Save Error"),
        tr("Failed to serialize the active circuit:\n%1").arg(e.what()));
    return false;
  }

  QString destinationFileName = session.currentFileName;
#ifndef __EMSCRIPTEN__
  if (destinationFileName.isEmpty()) {
    destinationFileName =
        QFileDialog::getSaveFileName(dialogParent, tr("Save Project"), QString(),
                                     tr("SILICON Project (*.sil);;All Files (*)"));
    if (destinationFileName.isEmpty())
      return false;
  }
#else
  if (destinationFileName.isEmpty())
    destinationFileName = QStringLiteral("project.sil");
#endif

  try {
    projectDocumentPolicy::ensureProjectDocuments(session.projectContext);
    auto projectFile           = snapshotProject(destinationFileName);
    session.currentProjectInfo = projectFile.project;

#ifdef __EMSCRIPTEN__
    QTemporaryFile archive;
    if (!archive.open())
      throw std::runtime_error("Cannot create a temporary project archive");
    const QString archivePath = archive.fileName();
    archive.close();

    SILICON::project::writeProjectFile(archivePath.toStdString(), projectFile);

    QFile archiveFile(archivePath);
    if (!archiveFile.open(QIODevice::ReadOnly))
      throw std::runtime_error("Cannot read the temporary project archive");

    const auto savedFileName = SILICON::ui::fileDialog::saveFileContent(
        dialogParent, tr("Save Project"), destinationFileName,
        tr("SILICON Project (*.sil);;All Files (*)"), archiveFile.readAll());
    if (!savedFileName)
      return false;
    setFileName(*savedFileName);
#else
    SILICON::project::writeProjectFile(destinationFileName.toStdString(), projectFile);
    setFileName(destinationFileName);
#endif
    session.currentProjectMetadata = std::move(projectFile.metadata);
    this->documents.rebuildTree();
    undoStack.setClean();
    workspace.resetEditorDirtyState();
    return true;
  } catch (const std::exception& e) {
    SILICON::ui::inputDialog::critical(
        dialogParent, tr("Save Error"),
        tr("Failed to save the project:\n%1").arg(e.what()));
    return false;
  }
}

SILICON::project::ProjectFile
ProjectFileController::snapshotProject(const QString& destinationFileName) const
{
  auto metadata =
      session.currentProjectMetadata.value_or(SILICON::project::metadataForNewFile());
  metadata.formatVersion  = SILICON::project::FORMAT_VERSION;
  metadata.siliconVersion = SILICON_VERSION;
  metadata.lastModify     = SILICON::project::currentUtcTimestamp();

  auto project = session.currentProjectInfo.value_or(SILICON::project::ProjectInfo{});
  if (project.name.empty())
    project.name = QFileInfo(destinationFileName).baseName().toStdString();
  return {.metadata  = std::move(metadata),
          .project   = std::move(project),
          .documents = session.projectContext.documents().getDocuments()};
}

void ProjectFileController::exportProject()
{
  try {
    workspace.flushActiveDocument();
    const auto fileName = session.currentFileName.isEmpty()
                              ? QStringLiteral("project.sil")
                              : session.currentFileName;
    const auto payload  = SILICON::project::encodeProjectText(snapshotProject(fileName));
#ifdef __EMSCRIPTEN__
    const std::unique_ptr<char, decltype(&std::free)> link(
        exportBrowserProjectLink(PROJECT_FRAGMENT_PREFIX.data(), payload.c_str()),
        std::free);
    if (!link)
      throw std::runtime_error("Cannot create the browser project link");
    const auto text      = QString::fromUtf8(link.get());
    const auto title     = tr("Export Link");
    const auto fieldName = tr("Project link");
#else
    const auto text      = QString::fromStdString(payload);
    const auto title     = tr("Export Project Text");
    const auto fieldName = tr("Compressed project text");
#endif

    auto* dialog = new QDialog(dialogParent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(title);
    auto* layout = new QVBoxLayout(dialog);
    auto* field  = new QLineEdit(dialog);
    field->setAccessibleName(fieldName);
    field->setMaxLength(static_cast<int>(text.size()));
    field->setReadOnly(true);
    field->setText(text);
    layout->addWidget(field);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    auto* copy    = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
    connect(copy, &QPushButton::clicked, field,
            [field] { QGuiApplication::clipboard()->setText(field->text()); });
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog->open();
    field->setFocus();
    field->selectAll();
  } catch (const std::exception& e) {
    SILICON::ui::inputDialog::critical(
        dialogParent, tr("Project Export Error"),
        tr("Failed to export the project:\n%1").arg(e.what()));
  }
}

void ProjectFileController::importProjectText()
{
  SILICON::ui::inputDialog::getText(
      dialogParent, tr("Import Project Text"), tr("Paste the compressed project text."),
      {},
      [this](const QString& input) {
        const auto text = input.trimmed().toLatin1();
        loadProjectText(std::string_view(text.constData(), text.size()));
      },
      this,
      // Allow the decoder to reject a paste that exceeds its limit.
      static_cast<int>(SILICON::project::MAX_PROJECT_TEXT_LENGTH + 1), tr("Import"));
}

void ProjectFileController::loadProjectText(std::string_view text)
{
  try {
    auto projectFile = SILICON::project::decodeProjectText(text);
    confirmSaveIfDirty([this, projectFile = std::move(projectFile)]() mutable {
      try {
        applyProject(std::move(projectFile), {});
        uiLog.info("Opened a shared project");
      } catch (const std::exception& e) {
        SILICON::ui::inputDialog::critical(
            dialogParent, tr("Project Import Error"),
            tr("Failed to import the project text:\n%1").arg(e.what()));
      }
    });
  } catch (const std::exception& e) {
    SILICON::ui::inputDialog::critical(
        dialogParent, tr("Project Import Error"),
        tr("Failed to import the project text:\n%1").arg(e.what()));
  }
}

void ProjectFileController::confirmSaveIfDirty(std::function<void()> continuation,
                                               std::function<void()> cancelled)
{
  if (!workspace.hasUnsavedChanges()) {
    continuation();
    return;
  }

  SILICON::ui::inputDialog::warningChoice(
      dialogParent, tr("Unsaved Changes"),
      tr("The current project has unsaved changes. Do you want to save them?"),
      tr("Save"), tr("Discard"),
      [this, continuation = std::move(continuation),
       cancelled = std::move(cancelled)](const SILICON::ui::inputDialog::Choice choice) {
        if (choice == SILICON::ui::inputDialog::Choice::Cancel
            || (choice == SILICON::ui::inputDialog::Choice::Primary && !save())) {
          if (cancelled)
            cancelled();
          return;
        }

        continuation();
      },
      this);
}

}  // namespace SILICON::ui
