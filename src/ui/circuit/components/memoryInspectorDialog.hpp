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
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <QDialog>

#include <core/elaboration.hpp>
#include <core/memory.hpp>

class QComboBox;
class QLabel;
class QPushButton;
class QStandardItem;
class QStandardItemModel;
class QTreeView;

namespace SILICON::ui {

class BinaryEditor;

/** Live memory presentation using the shared binary document viewer. */
class MemoryInspectorDialog final : public QDialog {
public:
  explicit MemoryInspectorDialog(QWidget* parent = nullptr);
  struct Target {
    SILICON::simulation::RuntimeComponentId id;
    std::vector<std::string>                labels;
    bool                                    operator==(const Target&) const = default;
  };
  void setMemories(std::vector<Target> targets);
  void selectMemory(const SILICON::simulation::RuntimeComponentId& id);
  [[nodiscard]] std::optional<SILICON::simulation::RuntimeComponentId>
                        selectedMemory() const;
  std::function<void()> onMemorySelected;

  /** Called on the GUI thread between simulation jobs. */
  void refresh(const std::shared_ptr<const SILICON::core::Memory>& memory);

private:
  void updateViewMode();

  QPushButton*                                                      selector;
  QTreeView*                                                        memoryTree;
  QStandardItemModel*                                               memoryModel;
  std::vector<Target>                                               targets;
  std::map<SILICON::simulation::RuntimeComponentId, QStandardItem*> memoryItems;
  std::optional<SILICON::simulation::RuntimeComponentId>            selectedId;

  QComboBox*                                 viewMode;
  BinaryEditor*                              viewer;
  QLabel*                                    summary;
  QLabel*                                    lastWriteSummary;
  QPushButton*                               lastWriteButton;
  std::size_t                                wordWidth   = 0;
  bool                                       preferWords = true;
  std::optional<std::size_t>                 lastWriteOffset;
  std::weak_ptr<const SILICON::core::Memory> displayedMemory;
  std::uint64_t                              displayedRevision = 0;
};

}  // namespace SILICON::ui
