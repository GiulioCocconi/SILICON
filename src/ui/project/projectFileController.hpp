/*
  Copyright (c) 2026. Giulio Cocconi

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.
 */

#pragma once

#include <functional>
#include <string_view>

#include <QObject>

class QByteArray;
class QUndoStack;
class QWidget;
class QString;

namespace SILICON::project {
struct ProjectFile;
}

namespace SILICON::ui {

class EditorWorkspace;
class ProjectDocumentController;
struct ProjectSession;

/** Handles project archive persistence and unsaved change prompts. */
class ProjectFileController : public QObject {
  Q_OBJECT

public:
  ProjectFileController(ProjectSession& session, EditorWorkspace& workspace,
                        ProjectDocumentController& documents, QUndoStack& undoStack,
                        QWidget* dialogParent);
  ~ProjectFileController() override;

  void newFile();
  void open();
  bool save();
  void exportProject();
  void importProjectText();
#ifdef __EMSCRIPTEN__
  void loadProjectFromBrowser();
#endif
  void confirmSaveIfDirty(std::function<void()> continuation,
                          std::function<void()> cancelled = {});
  void resetProjectState();
  void setFileName(const QString& fileName);

signals:
  void projectChanged();

private:
  void loadProjectText(std::string_view text);
#ifdef __EMSCRIPTEN__
  enum class BrowserLoadState { Idle, InProgress, NavigationPending };
  void             importBrowserProjectLink();
  BrowserLoadState browserLoadState = BrowserLoadState::Idle;
#endif
  void loadProjectContent(const QString& fileName, const QByteArray& fileContent);
  void applyProject(SILICON::project::ProjectFile projectFile, const QString& fileName);
  [[nodiscard]] SILICON::project::ProjectFile
  snapshotProject(const QString& destinationFileName) const;

  ProjectSession&            session;
  EditorWorkspace&           workspace;
  ProjectDocumentController& documents;
  QUndoStack&                undoStack;
  QWidget*                   dialogParent;
};

}  // namespace SILICON::ui
