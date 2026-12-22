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

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include <QByteArray>
#include <QWidget>

#include <ui/lifetime.hpp>
#include <utils/num_formatting.hpp>

class QComboBox;
class QLabel;
class QLineEdit;
class QUndoStack;

namespace SILICON::ui {

class BinaryHexView;
class BinaryUndoStack;

/** Fixed-size binary document editor with a byte-oriented hexadecimal caret. */
class BinaryEditor : public QWidget {
public:
  enum class Presentation { BinaryDocument, MemorySnapshot };

  explicit BinaryEditor(QWidget*     parent       = nullptr,
                        Presentation presentation = Presentation::BinaryDocument);
  ~BinaryEditor() override;

  void                            setData(QByteArray data);
  [[nodiscard]] const QByteArray& data() const noexcept;

  struct ByteRange {
    std::size_t begin;
    std::size_t end;  // Exclusive.
  };
  /** Update logic-state contents without resetting navigation. Ranges must be sorted
   * and disjoint. Unknown states remain visible rather than becoming binary zero. */
  void setSnapshot(SILICON::core::BusValue data, std::vector<ByteRange> highlightedBytes);
  [[nodiscard]] static bool supportsWordWidth(std::size_t bitWidth) noexcept;
  /** Show word addresses for a supported width, or byte offsets for zero. */
  void               setWordWidth(std::size_t bitWidth);
  void setReadOnly(bool readOnly);
  [[nodiscard]] bool isReadOnly() const noexcept { return readOnly; }
  [[nodiscard]] bool isByteHighlighted(std::size_t offset) const;

  bool setByteOffset(std::size_t offset);

  [[nodiscard]] bool                         canReadValue(std::size_t bitWidth) const;
  [[nodiscard]] std::optional<std::uint64_t> readValue(std::size_t bitWidth) const;
  bool overwriteValue(std::uint64_t value, std::size_t bitWidth,
                      const QString& undoText = {});
  bool overwriteHexDigit(unsigned digit);

  [[nodiscard]] QUndoStack* history() const noexcept;
  [[nodiscard]] bool        isModified() const;
  void                      setModified(bool modified);

  void refreshInspectors();
  /** @brief Adjusts the hexadecimal view's text size by the given number of points. */
  void zoomBy(int steps);

private:
  friend class BinaryHexView;
  friend class BinaryNibbleEditCommand;

  struct Inspector {
    QLineEdit*                    edit;
    SILICON::core::BusValueFormat format;
    std::size_t                   width;
  };

  [[nodiscard]] unsigned nibbleAt(std::size_t offset) const;
  [[nodiscard]] QString  hexByteText(std::size_t offset) const;
  [[nodiscard]] bool     byteIsKnown(std::size_t offset) const;
  [[nodiscard]] std::size_t bytesPerCell() const;
  [[nodiscard]] std::size_t cellCount() const;
  [[nodiscard]] std::size_t selectedCell() const;
  [[nodiscard]] QString     hexCellText(std::size_t cell) const;
  [[nodiscard]] QString     offsetLabelText() const;
  bool                      setCellOffset(std::size_t cell);
  void                      refreshSelectedValue();
  void applyNibbles(std::size_t offset, const std::vector<unsigned>& values);
  void pushNibbleEdit(std::size_t offset, std::vector<unsigned> values,
                      const QString& text);
  void commitInspector(Inspector& inspector);
  void commitOffset();
  void refreshOffset();
  void refreshInspectorColors();
  void updateEditorState();

  QByteArray                             bytes;
  std::optional<SILICON::core::BusValue> logicStates;
  std::vector<ByteRange>                 highlightedBytes;
  const bool                             memoryView;
  bool                                   readOnly            = false;
  std::size_t                            wordBytes           = 0;
  std::size_t                            selectedByte        = 0;
  bool                                   highHexDigitEntered = false;
  BinaryHexView*                         hexView;
  QLineEdit*                             offsetEdit;
  QLabel*                                offsetLabel = nullptr;
  QLabel*                                valueLabel  = nullptr;
  QLineEdit*                             valueEdit   = nullptr;
  QComboBox*                             valueFormat = nullptr;
  std::vector<Inspector>                 inspectors;
  std::unique_ptr<BinaryUndoStack>       undoHistory;
  CallbackScope                          callbacks;
};

}  // namespace SILICON::ui
