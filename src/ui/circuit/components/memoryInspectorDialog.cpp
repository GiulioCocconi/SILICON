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

#include "memoryInspectorDialog.hpp"

#include <algorithm>
#include <ranges>
#include <set>
#include <utility>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QStringList>
#include <QStyleOptionComboBox>
#include <QStylePainter>
#include <QTreeView>
#include <QVBoxLayout>
#include <QWidgetAction>

#include <ui/documents/binary/binaryEditor.hpp>

namespace SILICON::ui {

using SILICON::simulation::RuntimeComponentId;

namespace {
  enum ViewMode { Words, RawBytes };
  constexpr auto VertexRole = Qt::UserRole + 1;

  class MemorySelectorMenu final : public QMenu {
  public:
    using QMenu::QMenu;

    QSize sizeHint() const override
    {
      // The button positions the menu before Qt recalculates its action geometry.
      return {parentWidget()->width(), QMenu::sizeHint().height()};
    }
  };

  // Use combo box styling with the button's tree-backed menu.
  class MemorySelector final : public QPushButton {
  public:
    using QPushButton::QPushButton;

    QSize sizeHint() const override
    {
      const auto option = comboBoxOption();
      return style()->sizeFromContents(QStyle::CT_ComboBox, &option,
                                       fontMetrics().size(Qt::TextSingleLine, text()),
                                       this);
    }

  protected:
    void paintEvent(QPaintEvent*) override
    {
      const auto    option = comboBoxOption();
      QStylePainter painter(this);
      painter.drawComplexControl(QStyle::CC_ComboBox, option);
      painter.drawControl(QStyle::CE_ComboBoxLabel, option);
    }

    void resizeEvent(QResizeEvent* event) override
    {
      QPushButton::resizeEvent(event);
      if (auto* popup = menu())
        popup->setFixedWidth(width());
    }

  private:
    QStyleOptionComboBox comboBoxOption() const
    {
      QStyleOptionComboBox option;
      option.initFrom(this);
      option.frame       = true;
      option.currentText = text();
      option.subControls = QStyle::SC_ComboBoxFrame | QStyle::SC_ComboBoxArrow
                           | QStyle::SC_ComboBoxEditField;
      if (isDown()) {
        option.state |= QStyle::State_Sunken;
        option.activeSubControls = QStyle::SC_ComboBoxArrow;
      }
      return option;
    }
  };

  void disambiguateSiblings(QStandardItem& parent)
  {
    std::map<QString, int> labels;
    for (const auto row : std::views::iota(0, parent.rowCount())) {
      ++labels[parent.child(row)->text()];
    }

    for (const auto row : std::views::iota(0, parent.rowCount())) {
      auto*      item  = parent.child(row);
      const auto label = item->text();
      if (labels.at(label) < 2)
        continue;
      const auto numberedLabel =
          QStringLiteral("%1 #%2").arg(label).arg(item->data(VertexRole).toULongLong());
      auto uniqueLabel = numberedLabel;
      for (int collision = 2; !labels.try_emplace(uniqueLabel, 1).second; ++collision)
        uniqueLabel = QStringLiteral("%1 (%2)").arg(numberedLabel).arg(collision);
      item->setText(uniqueLabel);
    }
  }
}  // namespace

MemoryInspectorDialog::MemoryInspectorDialog(QWidget* parent)
  : QDialog(parent),
    selector(new MemorySelector(tr("No memories"), this)),
    memoryTree(new QTreeView(selector)),
    memoryModel(new QStandardItemModel(memoryTree)),
    viewMode(new QComboBox(this)),
    viewer(new BinaryEditor(this, BinaryEditor::Presentation::MemorySnapshot)),
    summary(new QLabel(tr("Waiting for simulation..."), this)),
    lastWriteSummary(new QLabel(this)),
    lastWriteButton(new QPushButton(tr("Go to last write"), this))
{
  setObjectName("memoryInspectorDialog");
  setWindowTitle(tr("Memory inspector"));
  setAttribute(Qt::WA_DeleteOnClose);
  resize(850, 600);
  auto* layout = new QVBoxLayout(this);
  selector->setObjectName("memorySelector");
  selector->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  selector->setEnabled(false);
  auto* menu = new MemorySelectorMenu(selector);
  memoryTree->setObjectName("memoryTree");
  memoryTree->setModel(memoryModel);
  memoryTree->setHeaderHidden(true);
  memoryTree->setUniformRowHeights(true);
  auto* treeAction = new QWidgetAction(menu);
  treeAction->setDefaultWidget(memoryTree);
  menu->addAction(treeAction);
  menu->setFocusProxy(memoryTree);
  selector->setMenu(menu);
  viewMode->setObjectName("memoryViewMode");
  viewMode->addItem(tr("Words"));
  viewMode->addItem(tr("Raw bytes"));
  auto* options = new QFormLayout;
  options->addRow(tr("Memory"), selector);
  options->addRow(tr("View"), viewMode);
  layout->addLayout(options);
  updateViewMode();
  summary->setWordWrap(true);
  layout->addWidget(summary);
  viewer->setObjectName("memoryContents");
  layout->addWidget(viewer, 1);
  lastWriteSummary->setObjectName("lastWriteSummary");
  layout->addWidget(lastWriteSummary);
  auto* legend = new QLabel(
      tr("An orange underline marks the latest enabled write, even if the value "
         "stayed the same. X means unknown and Z means high impedance."),
      this);
  legend->setWordWrap(true);
  layout->addWidget(legend);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
  buttons->addButton(lastWriteButton, QDialogButtonBox::ActionRole);
  lastWriteButton->setObjectName("goToLastWrite");
  lastWriteButton->setToolTip(tr("Jump to the lowest word address touched by the "
                                 "latest enabled write."));
  lastWriteButton->setEnabled(false);
  layout->addWidget(buttons);
  connect(menu, &QMenu::aboutToShow, this, [this] {
    if (!selectedId)
      return;
    auto current = memoryItems.at(*selectedId)->index();
    for (auto ancestor = current.parent(); ancestor.isValid();
         ancestor      = ancestor.parent())
      if (!memoryTree->isExpanded(ancestor))
        current = ancestor;
    memoryTree->setCurrentIndex(current);
  });
  const auto chooseMemory = [this, menu](const QModelIndex& index) {
    const auto id = index.data(Qt::UserRole);
    if (!id.isValid())
      return;
    const auto previous = selectedId;
    selectMemory(id.value<RuntimeComponentId>());
    menu->hide();
    if (selectedId != previous) {
      refresh(nullptr);
      if (onMemorySelected)
        onMemorySelected();
    }
  };
  connect(memoryTree, &QTreeView::clicked, this, chooseMemory);
  connect(memoryTree, &QTreeView::activated, this, chooseMemory);
  connect(viewMode, &QComboBox::currentIndexChanged, this, [this](const int index) {
    preferWords = index == Words;
    updateViewMode();
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
  connect(lastWriteButton, &QPushButton::clicked, this, [this] {
    if (lastWriteOffset)
      viewer->setByteOffset(*lastWriteOffset);
  });
}

void MemoryInspectorDialog::updateViewMode()
{
  const QSignalBlocker blocker(viewMode);
  const bool           supported = BinaryEditor::supportsWordWidth(wordWidth);
  const bool           showWords = supported && preferWords;
  viewMode->setCurrentIndex(showWords ? Words : RawBytes);
  viewMode->setEnabled(supported);
  viewMode->setToolTip(wordWidth != 0 && !supported
                           ? tr("This word width is shown as packed raw bytes.")
                           : QString());
  viewer->setWordWidth(showWords ? wordWidth : 0);
}

void MemoryInspectorDialog::setMemories(std::vector<Target> memories)
{
  if (targets == memories)
    return;
  std::set<RuntimeComponentId> expanded;
  for (const auto& [id, item] : memoryItems)
    if (memoryTree->isExpanded(item->index()))
      expanded.insert(id);

  const auto previous = selectedId;
  targets             = std::move(memories);
  memoryItems.clear();
  memoryModel->clear();
  for (const auto& target : targets) {
    RuntimeComponentId prefix;
    auto*              parent = memoryModel->invisibleRootItem();
    for (const auto& [vertex, label] : std::views::zip(target.id.path, target.labels)) {
      prefix.path.push_back(vertex);
      auto [it, inserted] = memoryItems.try_emplace(prefix, nullptr);
      if (inserted) {
        auto* item = new QStandardItem(QString::fromStdString(label));
        item->setData(QVariant::fromValue(static_cast<qulonglong>(vertex)), VertexRole);
        item->setEditable(false);
        const bool leaf = prefix == target.id;
        item->setSelectable(leaf);
        if (leaf)
          item->setData(QVariant::fromValue(target.id), Qt::UserRole);
        parent->appendRow(item);
        it->second = item;
      }
      parent = it->second;
    }
  }
  disambiguateSiblings(*memoryModel->invisibleRootItem());
  for (auto* item : memoryItems | std::views::values)
    if (item->hasChildren())
      disambiguateSiblings(*item);

  selectedId.reset();
  selector->setEnabled(!targets.empty());
  const bool keepSelection =
      previous && std::ranges::contains(targets, *previous, &Target::id);
  if (keepSelection)
    selectMemory(*previous);
  else if (!targets.empty())
    selectMemory(targets.front().id);
  else {
    selector->setText(tr("No memories"));
    selector->setToolTip({});
  }
  for (const auto& [id, item] : memoryItems)
    if (item->hasChildren() && (keepSelection || expanded.contains(id)))
      memoryTree->setExpanded(item->index(), expanded.contains(id));
  refresh(nullptr);
}

void MemoryInspectorDialog::selectMemory(const RuntimeComponentId& id)
{
  const auto found = memoryItems.find(id);
  if (found == memoryItems.end() || !found->second->isSelectable())
    return;

  auto*       leaf = found->second;
  QStringList path{leaf->text()};
  for (auto* parent = leaf->parent(); parent; parent = parent->parent()) {
    memoryTree->expand(parent->index());
    path.prepend(parent->text());
  }
  selectedId = id;
  memoryTree->setCurrentIndex(leaf->index());
  const auto label = path.join(QStringLiteral(" / "));
  selector->setText(label);
  selector->setToolTip(label);
}

std::optional<RuntimeComponentId> MemoryInspectorDialog::selectedMemory() const
{
  return selectedId;
}

void MemoryInspectorDialog::refresh(
    const std::shared_ptr<const SILICON::core::Memory>& memory)
{
  if (!memory) {
    displayedMemory.reset();
    displayedRevision = 0;
    lastWriteOffset.reset();
    viewer->setSnapshot({}, {});
    wordWidth = 0;
    updateViewMode();
    lastWriteButton->setEnabled(false);
    lastWriteSummary->clear();
    summary->setText(targets.empty() ? tr("No memories in the simulation.")
                                     : tr("Waiting for simulation..."));
    return;
  }
  const bool firstSnapshot = displayedMemory.lock() != memory;
  if (!firstSnapshot && displayedRevision == memory->inspectionRevision())
    return;
  displayedMemory   = memory;
  displayedRevision = memory->inspectionRevision();

  wordWidth =
      static_cast<std::size_t>(memory->getPropertyValue<int>("dataWidth").value());
  const auto&                          addresses = memory->lastWrittenAddresses();
  std::vector<BinaryEditor::ByteRange> ranges;
  for (const auto address : addresses) {
    const auto begin = address * wordWidth / 8;
    const auto end   = ((address + 1) * wordWidth + 7) / 8;
    if (!ranges.empty() && begin <= ranges.back().end)
      ranges.back().end = std::max(ranges.back().end, end);
    else
      ranges.push_back({begin, end});
  }
  lastWriteOffset = ranges.empty() ? std::nullopt : std::optional(ranges.front().begin);
  viewer->setSnapshot(memory->contentsSnapshot(), std::move(ranges));
  updateViewMode();
  lastWriteButton->setEnabled(lastWriteOffset.has_value());
  if (firstSnapshot)
    viewer->setByteOffset(lastWriteOffset.value_or(0));
  summary->setText(tr("%1 words × %2 bits · %3 bytes")
                       .arg(memory->memoryDepth())
                       .arg(wordWidth)
                       .arg(viewer->data().size()));
  if (!memory->isWritable())
    lastWriteSummary->setText(tr("Read-only memory"));
  else if (addresses.empty())
    lastWriteSummary->setText(tr("No writes yet"));
  else if (addresses.size() == 1)
    lastWriteSummary->setText(tr("Last write at word address 0x%1")
                                  .arg(QString::number(addresses.front(), 16).toUpper()));
  else
    lastWriteSummary->setText(
        tr("Last write touched %1 possible word addresses").arg(addresses.size()));
}

}  // namespace SILICON::ui
