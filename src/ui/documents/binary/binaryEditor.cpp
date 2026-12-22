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

#include "binaryEditor.hpp"

#include <algorithm>
#include <array>
#include <limits>
#include <utility>

#include <QAbstractScrollArea>
#include <QApplication>
#include <QComboBox>
#include <QFontInfo>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollBar>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>

#include <ui/shell/theme.hpp>

namespace SILICON::ui {

namespace {

  constexpr std::size_t BYTES_PER_ROW = 16;

  QByteArray packedBytes(const SILICON::core::BusValue& states)
  {
    QByteArray result;
    result.reserve(static_cast<qsizetype>((states.size() + 7) / 8));
    for (std::size_t offset = 0; offset < states.size(); offset += 8) {
      unsigned char byte     = 0;
      const auto    bitCount = std::min<std::size_t>(8, states.size() - offset);
      for (std::size_t bit = 0; bit < bitCount; ++bit) {
        if (states[offset + bit] == SILICON::core::State::HIGH)
          byte |= 1u << bit;
      }
      result.append(static_cast<char>(byte));
    }
    return result;
  }

  [[nodiscard]] QFont monospacedFont()
  {
    auto font = QFont("NovaMono");
    font.setFixedPitch(true);
    return font;
  }

  [[nodiscard]] QString inspectorLabel(const SILICON::core::BusValueFormat format,
                                       const std::size_t                   width)
  {
    switch (format) {
      case SILICON::core::BusValueFormat::Signed:
        return QObject::tr("Signed %1 bit").arg(width);
      case SILICON::core::BusValueFormat::Unsigned:
        return QObject::tr("Unsigned %1 bit").arg(width);
      case SILICON::core::BusValueFormat::Bin: return QObject::tr("Binary");
      case SILICON::core::BusValueFormat::Oct: return QObject::tr("Octal");
      case SILICON::core::BusValueFormat::Hex: return QObject::tr("Hexadecimal");
      default: return {};
    }
  }

}  // namespace

class BinaryHexView final : public QAbstractScrollArea {
public:
  explicit BinaryHexView(BinaryEditor* editor)
    : QAbstractScrollArea(editor), editor(editor)
  {
    setFocusPolicy(Qt::StrongFocus);
    setProperty("class", "mono");
    setFont(monospacedFont());
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    verticalScrollBar()->setSingleStep(1);
    recalculateGeometry();
  }

  void dataChanged(bool revealCaret = true)
  {
    recalculateGeometry();
    if (revealCaret)
      ensureCaretVisible();
    viewport()->update();
  }

  void caretChanged()
  {
    ensureCaretVisible();
    viewport()->update();
  }

protected:
  void paintEvent(QPaintEvent*) override
  {
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), palette().brush(QPalette::Base));
    painter.setFont(font());

    const int baseline = fontMetrics().ascent() + 2;
    painter.setPen(palette().color(QPalette::Text));
    painter.drawText(OffsetX, baseline, editor->offsetLabelText());
    painter.drawText(hexX, baseline, editor->wordBytes ? tr("Hex words") : tr("Hex"));
    if (!editor->wordBytes)
      painter.drawText(asciiX, baseline, tr("ASCII"));

    const auto cellCount = editor->cellCount();
    const auto firstRow = static_cast<std::size_t>(verticalScrollBar()->value());
    const int  visibleRows =
        std::max(0, (viewport()->height() - headerHeight) / rowHeight + 1);
    const auto selection = editor->selectedCell();

    for (int visibleRow = 0; visibleRow < visibleRows; ++visibleRow) {
      const auto row      = firstRow + static_cast<std::size_t>(visibleRow);
      const auto rowStart = row * cellsPerRow;
      if (rowStart >= cellCount)
        break;

      const int top          = headerHeight + visibleRow * rowHeight;
      const int textBaseline = top + baseline;
      painter.setPen(palette().color(QPalette::Text));
      painter.drawText(OffsetX, textBaseline,
                       QString::number(static_cast<qulonglong>(rowStart), 16)
                           .rightJustified(offsetDigits, QLatin1Char('0'))
                           .toUpper());

      const auto count = std::min(cellsPerRow, cellCount - rowStart);
      for (std::size_t column = 0; column < count; ++column) {
        const auto index      = rowStart + column;
        const auto byteOffset = index * editor->bytesPerCell();
        const auto value      = editor->hexCellText(index);
        const bool selected   = index == selection;
        // Byte ranges supplied for Words cover entire words.
        const bool  written = editor->isByteHighlighted(byteOffset);
        const QRect cell(hexX + static_cast<int>(column) * cellStride, top,
                         cellStride - charWidth, rowHeight);
        if (selected)
          painter.fillRect(cell, palette().brush(QPalette::Highlight));

        const bool zero = std::ranges::all_of(
            value, [](QChar digit) { return digit == QLatin1Char('0'); });
        const auto foreground = selected ? palette().color(QPalette::HighlightedText)
                                : zero   ? ThemeEngine::getColor(theme::ColorToken::Grey)
                                         : palette().color(QPalette::Text);
        for (qsizetype digit = 0; digit < value.size(); ++digit) {
          const bool uncertain =
              value[digit] == QLatin1Char('X') || value[digit] == QLatin1Char('Z');
          painter.setPen(!selected && uncertain
                             ? ThemeEngine::getColor(theme::ColorToken::Violet)
                             : foreground);
          painter.drawText(cell.left() + static_cast<int>(digit) * charWidth,
                           textBaseline, QString(value[digit]));
        }
        if (written)
          underlineWrite(painter, cell);

        if (!editor->wordBytes) {
          const QRect asciiCell(asciiX + static_cast<int>(column) * charWidth, top,
                                charWidth, rowHeight);
          const bool  asciiSelected = selected && editor->memoryView;
          if (asciiSelected)
            painter.fillRect(asciiCell, palette().brush(QPalette::Highlight));
          const bool known = editor->byteIsKnown(byteOffset);
          painter.setPen(asciiSelected ? palette().color(QPalette::HighlightedText)
                         : known       ? palette().color(QPalette::Text)
                                 : ThemeEngine::getColor(theme::ColorToken::Violet));
          const auto byte = static_cast<unsigned char>(
              editor->bytes.at(static_cast<qsizetype>(byteOffset)));
          const QChar character = !known ? QLatin1Char('?')
                                  : byte >= 0x20 && byte <= 0x7e
                                      ? QChar(static_cast<char>(byte))
                                      : QLatin1Char('.');
          painter.drawText(asciiCell.left(), textBaseline, QString(character));
          if (written)
            underlineWrite(painter, asciiCell);
        }
      }
    }
  }

  void resizeEvent(QResizeEvent* event) override
  {
    QAbstractScrollArea::resizeEvent(event);
    recalculateGeometry();
  }

  void mousePressEvent(QMouseEvent* event) override
  {
    const auto count = editor->cellCount();
    if (event->button() != Qt::LeftButton || count == 0
        || event->position().y() < headerHeight) {
      QAbstractScrollArea::mousePressEvent(event);
      return;
    }

    const auto row =
        static_cast<std::size_t>(verticalScrollBar()->value())
        + static_cast<std::size_t>((event->position().y() - headerHeight) / rowHeight);
    const auto                 rowStart = row * cellsPerRow;
    const auto                 x        = event->position().x();
    std::optional<std::size_t> cell;
    if (rowStart < count && x >= hexX
        && x < hexX + static_cast<int>(cellsPerRow) * cellStride) {
      const auto column =
          static_cast<std::size_t>((x - hexX + charWidth / 2.0) / cellStride);
      cell = rowStart + std::min(column, std::min(cellsPerRow, count - rowStart) - 1);
    } else if (!editor->wordBytes && x >= asciiX
               && x < asciiX + static_cast<int>(cellsPerRow) * charWidth) {
      cell = rowStart + static_cast<std::size_t>((x - asciiX) / charWidth);
    }

    if (cell && editor->setCellOffset(*cell)) {
      setFocus();
      event->accept();
      return;
    }
    QAbstractScrollArea::mousePressEvent(event);
  }

  void keyPressEvent(QKeyEvent* event) override
  {
    const auto count = editor->cellCount();
    if (count == 0) {
      QAbstractScrollArea::keyPressEvent(event);
      return;
    }

    auto target = editor->selectedCell();
    switch (event->key()) {
      case Qt::Key_Left:
        if (target > 0)
          --target;
        break;
      case Qt::Key_Right:
        if (target + 1 < count)
          ++target;
        break;
      case Qt::Key_Up:
        if (target >= cellsPerRow)
          target -= cellsPerRow;
        break;
      case Qt::Key_Down: target = std::min(count - 1, target + cellsPerRow); break;
      case Qt::Key_Home: target = (target / cellsPerRow) * cellsPerRow; break;
      case Qt::Key_End:
        target = std::min(count - 1, (target / cellsPerRow + 1) * cellsPerRow - 1);
        break;
      default: {
        constexpr auto SHORTCUT_MODIFIERS =
            Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier;
        if (!(event->modifiers() & SHORTCUT_MODIFIERS)) {
          const auto text = event->text().toUpper();
          if (text.size() == 1) {
            const QChar character = text.front();
            const int   digit =
                character.isDigit() ? character.digitValue()
                  : character >= QLatin1Char('A') && character <= QLatin1Char('F')
                      ? character.unicode() - QLatin1Char('A').unicode() + 10
                      : -1;
            if (digit >= 0 && digit < 16) {
              editor->overwriteHexDigit(static_cast<unsigned>(digit));
              event->accept();
              return;
            }
          }
        }
        QAbstractScrollArea::keyPressEvent(event);
        return;
      }
    }

    editor->setCellOffset(target);
    event->accept();
  }

private:
  static constexpr int OffsetX = 4;

  static void underlineWrite(QPainter& painter, const QRect& cell)
  {
    painter.fillRect(cell.left(), cell.bottom() - 1, cell.width(), 2,
                     ThemeEngine::getColor(theme::ColorToken::Orange));
  }

  void recalculateGeometry()
  {
    const QFontMetrics metrics(font());
    charWidth    = std::max(1, metrics.horizontalAdvance(QLatin1Char('0')));
    rowHeight    = metrics.height() + 4;
    headerHeight = rowHeight;

    const auto count                = editor->cellCount();
    const auto maximumOffset        = count == 0 ? 0 : count - 1;
    int        requiredOffsetDigits = 1;
    for (auto value = maximumOffset; value >= 16; value >>= 4)
      ++requiredOffsetDigits;
    offsetDigits = std::max(8, requiredOffsetDigits);
    hexX         = OffsetX
           + std::max(offsetDigits * charWidth,
                      metrics.horizontalAdvance(editor->offsetLabelText()))
           + 2 * charWidth;
    cellStride  = static_cast<int>(editor->bytesPerCell() * 2 + 1) * charWidth;
    cellsPerRow = BYTES_PER_ROW;
    if (editor->wordBytes) {
      const auto fitting = static_cast<std::size_t>(
          std::max(1, (viewport()->width() - hexX + charWidth) / cellStride));
      cellsPerRow = std::min(BYTES_PER_ROW / editor->bytesPerCell(), fitting);
    }
    asciiX = hexX + static_cast<int>(cellsPerRow) * cellStride + 2 * charWidth;

    const auto rowCount = (count + cellsPerRow - 1) / cellsPerRow;
    const int visibleRows =
        std::max(1, (viewport()->height() - headerHeight) / rowHeight);
    const auto maximumRow = rowCount > static_cast<std::size_t>(visibleRows)
                                ? rowCount - static_cast<std::size_t>(visibleRows)
                                : 0;
    verticalScrollBar()->setPageStep(visibleRows);
    verticalScrollBar()->setRange(0, static_cast<int>(std::min<std::size_t>(
                                         maximumRow, std::numeric_limits<int>::max())));
    viewport()->update();
  }

  void ensureCaretVisible()
  {
    if (editor->cellCount() == 0)
      return;
    const auto row     = editor->selectedCell() / cellsPerRow;
    const auto first   = static_cast<std::size_t>(verticalScrollBar()->value());
    const auto visible = static_cast<std::size_t>(
        std::max(1, (viewport()->height() - headerHeight) / rowHeight));
    if (row < first)
      verticalScrollBar()->setValue(static_cast<int>(row));
    else if (row >= first + visible)
      verticalScrollBar()->setValue(static_cast<int>(row - visible + 1));
  }

  BinaryEditor* editor;
  int           charWidth    = 1;
  int           rowHeight    = 1;
  int           headerHeight = 1;
  int           offsetDigits = 8;
  int           hexX         = 0;
  int           asciiX       = 0;
  int           cellStride   = 1;
  std::size_t   cellsPerRow  = 1;
};

class BinaryNibbleEditCommand final : public QUndoCommand {
public:
  BinaryNibbleEditCommand(BinaryEditor* editor, const std::size_t offset,
                          std::vector<unsigned> before, std::vector<unsigned> after,
                          QString text)
    : QUndoCommand(std::move(text)),
      editor(editor),
      offset(offset),
      before(std::move(before)),
      after(std::move(after))
  {
  }

  void undo() override { editor->applyNibbles(offset, before); }
  void redo() override { editor->applyNibbles(offset, after); }

private:
  BinaryEditor*         editor;
  std::size_t           offset;
  std::vector<unsigned> before;
  std::vector<unsigned> after;
};

/** History must not notify observers while the editor is being destroyed. */
class BinaryUndoStack : public QUndoStack {
public:
  ~BinaryUndoStack() override { blockSignals(true); }
};

BinaryEditor::BinaryEditor(QWidget* parent, const Presentation presentation)
  : QWidget(parent),
    memoryView(presentation == Presentation::MemorySnapshot),
    readOnly(memoryView),
    hexView(new BinaryHexView(this)),
    offsetEdit(new QLineEdit(this)),
    undoHistory(std::make_unique<BinaryUndoStack>())
{
  setProperty("class", "mono");
  setFont(monospacedFont());
  auto* layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->addWidget(hexView, 1);

  auto* inspectorLayout = new QGridLayout();
  layout->addLayout(inspectorLayout);

  const auto addField = [&](QLabel* label, QWidget* field, int row, int column,
                            int columnSpan = 1) {
    auto* container   = new QWidget(this);
    auto* fieldLayout = new QVBoxLayout(container);
    fieldLayout->setContentsMargins(0, 0, 0, 0);
    fieldLayout->setSpacing(2);
    label->setProperty("class", "mono");
    label->setFont(monospacedFont());
    label->setBuddy(field);
    fieldLayout->addWidget(label);
    field->setProperty("class", "mono");
    field->setFont(monospacedFont());
    fieldLayout->addWidget(field);
    inspectorLayout->addWidget(container, row, column, 1, columnSpan);
  };

  offsetLabel = new QLabel(offsetLabelText(), this);
  offsetEdit->setObjectName("binaryOffset");
  offsetEdit->setPlaceholderText(tr("Decimal or 0x-prefixed hexadecimal"));

  if (memoryView) {
    using SILICON::core::BusValueFormat;
    valueLabel = new QLabel(this);
    valueEdit  = new QLineEdit(this);
    valueEdit->setObjectName("selectedMemoryValue");
    valueEdit->setReadOnly(true);
    valueFormat = new QComboBox(this);
    valueFormat->setObjectName("memoryValueFormat");
    valueFormat->addItem(tr("Hexadecimal"), static_cast<int>(BusValueFormat::Hex));
    valueFormat->addItem(tr("Binary"), static_cast<int>(BusValueFormat::Raw));
    valueFormat->addItem(tr("Unsigned decimal"),
                         static_cast<int>(BusValueFormat::Unsigned));
    valueFormat->addItem(tr("Signed decimal"), static_cast<int>(BusValueFormat::Signed));
    addField(offsetLabel, offsetEdit, 0, 0);
    addField(new QLabel(tr("Value format"), this), valueFormat, 0, 1);
    addField(valueLabel, valueEdit, 1, 0, 2);
    callbacks.connect(valueFormat, &QComboBox::currentIndexChanged,
                      [this] { refreshSelectedValue(); });
  } else {
    const std::array definitions{
        std::pair{SILICON::core::BusValueFormat::Signed, std::size_t{8}},
        std::pair{SILICON::core::BusValueFormat::Signed, std::size_t{16}},
        std::pair{SILICON::core::BusValueFormat::Signed, std::size_t{32}},
        std::pair{SILICON::core::BusValueFormat::Signed, std::size_t{64}},
        std::pair{SILICON::core::BusValueFormat::Unsigned, std::size_t{8}},
        std::pair{SILICON::core::BusValueFormat::Unsigned, std::size_t{16}},
        std::pair{SILICON::core::BusValueFormat::Unsigned, std::size_t{32}},
        std::pair{SILICON::core::BusValueFormat::Unsigned, std::size_t{64}},
        std::pair{SILICON::core::BusValueFormat::Bin, std::size_t{8}},
        std::pair{SILICON::core::BusValueFormat::Oct, std::size_t{8}},
        std::pair{SILICON::core::BusValueFormat::Hex, std::size_t{8}},
    };

    for (std::size_t index = 0; index < definitions.size(); ++index) {
      const auto [format, width] = definitions[index];
      auto* edit                 = new QLineEdit(this);
      addField(new QLabel(inspectorLabel(format, width), this), edit,
               static_cast<int>(index / 4), static_cast<int>(index % 4));
      inspectors.push_back({.edit = edit, .format = format, .width = width});
      callbacks.connect(edit, &QLineEdit::editingFinished,
                        [this, index] { commitInspector(inspectors[index]); });
    }
    addField(offsetLabel, offsetEdit, 2, 3);
  }
  callbacks.connect(offsetEdit, &QLineEdit::editingFinished, [this] { commitOffset(); });

  callbacks.connect(undoHistory.get(), &QUndoStack::indexChanged, [this] {
    highHexDigitEntered = false;
    updateEditorState();
  });
  callbacks.connect(&ThemeEngine::instance(), &ThemeEngine::themeChanged, [this] {
    hexView->viewport()->update();
    refreshInspectorColors();
  });
  refreshInspectors();
  refreshOffset();
}

BinaryEditor::~BinaryEditor() = default;

void BinaryEditor::zoomBy(int steps)
{
  auto        font = hexView->font();
  const qreal size = QFontInfo(font).pointSizeF();
  font.setPointSizeF(std::clamp((size > 0.0 ? size : 10.0) + steps, 6.0, 48.0));
  hexView->setFont(font);
  hexView->dataChanged();
}

void BinaryEditor::setData(QByteArray data)
{
  logicStates.reset();
  highlightedBytes.clear();
  bytes               = std::move(data);
  selectedByte        = 0;
  highHexDigitEntered = false;
  undoHistory->clear();
  undoHistory->setClean();
  updateEditorState();
  refreshOffset();
}

const QByteArray& BinaryEditor::data() const noexcept
{
  return bytes;
}

void BinaryEditor::setSnapshot(SILICON::core::BusValue data,
                               std::vector<ByteRange>  ranges)
{
  bytes                  = packedBytes(data);
  const auto paddedWidth = static_cast<std::size_t>(bytes.size()) * 8;
  data.resize(paddedWidth, SILICON::core::State::LOW);
  logicStates         = std::move(data);
  highlightedBytes    = std::move(ranges);
  selectedByte        = bytes.isEmpty()
                            ? 0
                            : std::min(selectedByte, static_cast<std::size_t>(bytes.size()) - 1);
  highHexDigitEntered = false;
  undoHistory->clear();
  hexView->dataChanged(false);
  refreshInspectors();
  refreshOffset();
}

bool BinaryEditor::supportsWordWidth(const std::size_t bitWidth) noexcept
{
  return bitWidth >= 8 && bitWidth <= 64 && bitWidth % 8 == 0;
}

void BinaryEditor::setWordWidth(const std::size_t bitWidth)
{
  if (!memoryView)
    return;
  const auto next = supportsWordWidth(bitWidth) ? bitWidth / 8 : 0;
  if (next == wordBytes)
    return;
  wordBytes = next;
  offsetLabel->setText(offsetLabelText());
  hexView->dataChanged();
  refreshInspectors();
  refreshOffset();
}

void BinaryEditor::setReadOnly(const bool enabled)
{
  readOnly = memoryView || enabled;
  for (auto& inspector : inspectors)
    inspector.edit->setReadOnly(readOnly);
}

bool BinaryEditor::isByteHighlighted(const std::size_t offset) const
{
  const auto next = std::upper_bound(
      highlightedBytes.begin(), highlightedBytes.end(), offset,
      [](std::size_t byte, const ByteRange& range) { return byte < range.begin; });
  return next != highlightedBytes.begin() && offset < std::prev(next)->end;
}

bool BinaryEditor::byteIsKnown(const std::size_t offset) const
{
  return !logicStates || logicStates->slice(offset * 8, 8).isBinary();
}

QString BinaryEditor::hexByteText(const std::size_t offset) const
{
  const auto byte = static_cast<unsigned char>(bytes.at(static_cast<qsizetype>(offset)));
  auto       text = QStringLiteral("%1").arg(byte, 2, 16, QLatin1Char('0')).toUpper();
  if (logicStates) {
    for (std::size_t nibble = 0; nibble < 2; ++nibble) {
      const auto states = logicStates->slice(offset * 8 + nibble * 4, 4);
      if (!states.isBinary())
        text[static_cast<qsizetype>(1 - nibble)] =
            std::ranges::all_of(
                states,
                [](auto state) { return state == SILICON::core::State::HIGH_IMPEDANCE; })
                ? QLatin1Char('Z')
                : QLatin1Char('X');
    }
  }
  return text;
}

std::size_t BinaryEditor::bytesPerCell() const
{
  return std::max(std::size_t{1}, wordBytes);
}

std::size_t BinaryEditor::cellCount() const
{
  return static_cast<std::size_t>(bytes.size()) / bytesPerCell();
}

std::size_t BinaryEditor::selectedCell() const
{
  const auto count = cellCount();
  return count == 0 ? 0 : std::min(selectedByte / bytesPerCell(), count - 1);
}

QString BinaryEditor::hexCellText(const std::size_t cell) const
{
  const auto width = bytesPerCell();
  if (width == 1)
    return hexByteText(cell);
  QString text;
  text.reserve(static_cast<qsizetype>(width * 2));
  for (auto byte = width; byte > 0; --byte)
    text += hexByteText(cell * width + byte - 1);
  return text;
}

QString BinaryEditor::offsetLabelText() const
{
  if (!memoryView)
    return tr("Offset");
  return wordBytes ? tr("Word address") : tr("Byte offset");
}

bool BinaryEditor::setCellOffset(const std::size_t cell)
{
  return cell < cellCount() && setByteOffset(cell * bytesPerCell());
}

bool BinaryEditor::setByteOffset(const std::size_t offset)
{
  if (offset >= static_cast<std::size_t>(bytes.size()))
    return false;
  selectedByte        = offset;
  highHexDigitEntered = false;
  hexView->caretChanged();
  refreshInspectors();
  refreshOffset();
  return true;
}

bool BinaryEditor::canReadValue(const std::size_t bitWidth) const
{
  return supportsWordWidth(bitWidth)
         && selectedByte + bitWidth / 8 <= static_cast<std::size_t>(bytes.size());
}

std::optional<std::uint64_t> BinaryEditor::readValue(const std::size_t bitWidth) const
{
  if (!canReadValue(bitWidth))
    return std::nullopt;
  if (logicStates && !logicStates->slice(selectedByte * 8, bitWidth).isBinary())
    return std::nullopt;

  std::uint64_t result = 0;
  for (std::size_t byteIndex = 0; byteIndex < bitWidth / 8; ++byteIndex) {
    const auto high = nibbleAt((selectedByte + byteIndex) * 2);
    const auto low  = nibbleAt((selectedByte + byteIndex) * 2 + 1);
    result |= static_cast<std::uint64_t>((high << 4) | low) << (byteIndex * 8);
  }
  return result;
}

bool BinaryEditor::overwriteValue(const std::uint64_t value, const std::size_t bitWidth,
                                  const QString& undoText)
{
  if (readOnly || !canReadValue(bitWidth))
    return false;
  std::vector<unsigned> nibbles;
  nibbles.reserve(bitWidth / 4);
  for (std::size_t byteIndex = 0; byteIndex < bitWidth / 8; ++byteIndex) {
    const auto byte = static_cast<unsigned>((value >> (byteIndex * 8)) & 0xffU);
    nibbles.push_back(byte >> 4);
    nibbles.push_back(byte & 0x0fU);
  }
  highHexDigitEntered = false;
  pushNibbleEdit(selectedByte * 2, std::move(nibbles),
                 undoText.isEmpty() ? tr("Edit binary value") : undoText);
  return true;
}

bool BinaryEditor::overwriteHexDigit(const unsigned digit)
{
  if (readOnly || digit > 0x0f || bytes.isEmpty())
    return false;
  const bool enteringLowDigit = highHexDigitEntered;
  const auto editOffset       = selectedByte * 2 + (enteringLowDigit ? 1 : 0);
  pushNibbleEdit(editOffset, {digit}, tr("Edit hexadecimal byte"));
  if (!enteringLowDigit) {
    highHexDigitEntered = true;
  } else {
    highHexDigitEntered = false;
    if (selectedByte + 1 < static_cast<std::size_t>(bytes.size()))
      setByteOffset(selectedByte + 1);
  }
  return true;
}

QUndoStack* BinaryEditor::history() const noexcept
{
  return undoHistory.get();
}

bool BinaryEditor::isModified() const
{
  return !undoHistory->isClean();
}

void BinaryEditor::setModified(const bool modified)
{
  if (!modified)
    undoHistory->setClean();
}

unsigned BinaryEditor::nibbleAt(const std::size_t offset) const
{
  const auto byte =
      static_cast<unsigned char>(bytes.at(static_cast<qsizetype>(offset / 2)));
  return offset % 2 == 0 ? byte >> 4 : byte & 0x0fU;
}

void BinaryEditor::applyNibbles(const std::size_t            offset,
                                const std::vector<unsigned>& values)
{
  for (std::size_t index = 0; index < values.size(); ++index) {
    const auto nibbleOffset = offset + index;
    const auto byteIndex    = static_cast<qsizetype>(nibbleOffset / 2);
    auto       byte         = static_cast<unsigned char>(bytes.at(byteIndex));
    if (nibbleOffset % 2 == 0)
      byte = static_cast<unsigned char>((byte & 0x0fU) | (values[index] << 4));
    else
      byte = static_cast<unsigned char>((byte & 0xf0U) | values[index]);
    bytes[byteIndex] = static_cast<char>(byte);
    if (logicStates)
      logicStates->replace(nibbleOffset * 4,
                           SILICON::core::busValueFromInteger(values[index], 4));
  }
  updateEditorState();
}

void BinaryEditor::pushNibbleEdit(const std::size_t offset, std::vector<unsigned> values,
                                  const QString& text)
{
  std::vector<unsigned> before;
  before.reserve(values.size());
  for (std::size_t index = 0; index < values.size(); ++index)
    before.push_back(nibbleAt(offset + index));
  if (before == values)
    return;
  undoHistory->push(new BinaryNibbleEditCommand(this, offset, std::move(before),
                                                std::move(values), text));
}

void BinaryEditor::commitInspector(Inspector& inspector)
{
  if (readOnly || !inspector.edit->isEnabled() || !inspector.edit->isModified())
    return;
  const auto parsed = SILICON::core::parseInteger(inspector.edit->text().toStdString(),
                                                  inspector.format, inspector.width);
  if (!parsed) {
    QApplication::beep();
    inspector.edit->setToolTip(tr("The value is invalid or does not fit this width."));
    inspector.edit->selectAll();
    return;
  }
  inspector.edit->setModified(false);
  inspector.edit->setToolTip({});
  overwriteValue(parsed->convert_to<std::uint64_t>(), inspector.width,
                 tr("Edit %1").arg(inspectorLabel(inspector.format, inspector.width)));
}

void BinaryEditor::refreshSelectedValue()
{
  const auto width = bytesPerCell() * 8;
  valueLabel->setText(wordBytes ? tr("Selected word (%1 bits)").arg(width)
                                : tr("Selected byte (8 bits)"));
  const bool available = logicStates && cellCount() != 0;
  valueFormat->setEnabled(available);
  valueEdit->setEnabled(available);
  if (!available) {
    valueEdit->clear();
    return;
  }

  using SILICON::core::BusValueFormat;
  const auto cell   = selectedCell();
  const auto format = static_cast<BusValueFormat>(valueFormat->currentData().toInt());
  if (format == BusValueFormat::Hex) {
    valueEdit->setText(QStringLiteral("0x") + hexCellText(cell));
    return;
  }
  const auto value = logicStates->slice(cell * width, width);
  valueEdit->setText(
      format == BusValueFormat::Raw || value.isBinary()
          ? QString::fromStdString(SILICON::core::formatValue(value, format))
          : tr("Unknown"));
}

void BinaryEditor::refreshInspectors()
{
  if (memoryView) {
    refreshSelectedValue();
    return;
  }
  for (auto& inspector : inspectors) {
    const auto value     = readValue(inspector.width);
    const bool available = canReadValue(inspector.width);
    inspector.edit->setEnabled(available);
    inspector.edit->setToolTip({});
    auto text = value ? QString::fromStdString(SILICON::core::formatInteger(
                            *value, inspector.format, inspector.width))
                      : QString();
    if (available && !value && logicStates) {
      text = inspector.format == SILICON::core::BusValueFormat::Bin
                 ? QString::fromStdString(SILICON::core::formatValue(
                       logicStates->slice(selectedByte * 8, inspector.width),
                       SILICON::core::BusValueFormat::Raw))
                 : tr("Unknown");
    }
    if (value && inspector.format == SILICON::core::BusValueFormat::Hex)
      text = text.rightJustified(static_cast<int>((inspector.width + 3) / 4),
                                 QLatin1Char('0'));
    inspector.edit->setText(text);
    inspector.edit->setModified(false);
  }
  refreshInspectorColors();
}

void BinaryEditor::refreshInspectorColors()
{
  for (auto& inspector : inspectors) {
    auto colors = palette();
    if (canReadValue(inspector.width) && !readValue(inspector.width))
      colors.setColor(QPalette::Text, ThemeEngine::getColor(theme::ColorToken::Violet));
    inspector.edit->setPalette(colors);
  }
}

void BinaryEditor::commitOffset()
{
  if (!offsetEdit->isEnabled() || !offsetEdit->isModified())
    return;

  const auto text   = offsetEdit->text().trimmed();
  const auto format = text.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive)
                          ? SILICON::core::BusValueFormat::Hex
                          : SILICON::core::BusValueFormat::Unsigned;
  const auto offset = SILICON::core::parseInteger(text.toStdString(), format, 64);
  if (!offset || *offset >= cellCount()) {
    QApplication::beep();
    offsetEdit->setToolTip(wordBytes ? tr("Enter a word address within this memory.")
                           : memoryView
                               ? tr("Enter a byte offset within this memory.")
                               : tr("Enter an offset within the current binary file."));
    offsetEdit->selectAll();
    return;
  }

  offsetEdit->setModified(false);
  offsetEdit->setToolTip({});
  setCellOffset(offset->convert_to<std::size_t>());
  hexView->setFocus();
}

void BinaryEditor::refreshOffset()
{
  const bool available = cellCount() != 0;
  offsetEdit->setEnabled(available);
  offsetEdit->setToolTip({});
  offsetEdit->setText(
      available
          ? QStringLiteral("0x%1").arg(
                QString::number(static_cast<qulonglong>(selectedCell()), 16).toUpper())
          : QString());
  offsetEdit->setModified(false);
}

void BinaryEditor::updateEditorState()
{
  hexView->dataChanged();
  refreshInspectors();
}

}  // namespace SILICON::ui
