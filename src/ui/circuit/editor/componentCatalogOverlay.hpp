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

#include <string>
#include <vector>

#include <QStringList>
#include <QWidget>

#include <ui/lifetime.hpp>

#include <core/component.hpp>
#include <core/serialization/component_registry.hpp>

class QLineEdit;
class QTableWidget;

namespace SILICON::ui {
using namespace SILICON::core;

class DiagramScene;
struct ProjectSession;

class ComponentCatalogOverlay : public QWidget {
  Q_OBJECT

public:
  struct CatalogRow {
    std::string                          guiType;
    ComponentRegistry::ComponentMetadata metadata;
    PropertyMap                          initialProperties;
  };

  explicit ComponentCatalogOverlay(DiagramScene* scene, const ProjectSession& session,
                                   QWidget* parent = nullptr);

  void open();
  void dismiss();

signals:
  void visibilityChanged(bool visible);

protected:
  void showEvent(QShowEvent* event) override;
  void hideEvent(QHideEvent* event) override;
  bool eventFilter(QObject* watched, QEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

private:
  void rebuildRows();
  void addCategoryRow(ComponentRegistry::ComponentCategory category);
  void addComponentRow(const CatalogRow& rowData);
  void activateRow(int row);
  void selectFirstComponentRow();
  void resizeCatalogColumns();
  [[nodiscard]] static QStringList searchableFields(const CatalogRow& rowData);

  DiagramScene*           diagramScene = nullptr;
  const ProjectSession&   session;
  QLineEdit*              searchInput = nullptr;
  QTableWidget*           table       = nullptr;
  std::vector<CatalogRow> catalogRows;
  CallbackScope           callbacks;
  ScopedEventFilter       viewportFilter;
};

}  // namespace SILICON::ui
