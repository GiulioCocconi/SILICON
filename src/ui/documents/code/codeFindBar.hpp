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

#include <QFrame>
#include <QString>
#include <vector>

#include <ui/lifetime.hpp>

class QEvent;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QShortcut;
class QShowEvent;
class QToolButton;

namespace SILICON::ui {

/** Floating find bar with match highlighting and wrap-around navigation. */
class CodeFindBar : public QFrame {
  Q_OBJECT
public:
  explicit CodeFindBar(QPlainTextEdit* editor, QWidget* parent = nullptr);

  void                  open(const QString& query);
  void                  closeAndReset();
  [[nodiscard]] QString query() const;
  void                  findNext();
  void                  findPrevious();

protected:
  bool eventFilter(QObject* watched, QEvent* event) override;
  void showEvent(QShowEvent* event) override;

private:
  struct Match {
    int start;
    int end;
  };

  void refreshMatches(int anchor);
  void selectMatch(int index);
  void refreshExtraSelections();
  void updateStatus();
  void positionOverEditor();
  void refreshPalette();

  QPlainTextEdit*    editor;
  QLineEdit*         searchInput;
  QLabel*            matchLabel;
  QToolButton*       caseButton;
  QShortcut*         escapeShortcut;
  std::vector<Match> matches;
  int                currentMatch = -1;
  int                anchor       = 0;
  CallbackScope      callbacks;
};

}  // namespace SILICON::ui
