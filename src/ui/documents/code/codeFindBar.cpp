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

#include "codeFindBar.hpp"

#include <algorithm>

#include <QApplication>
#include <QColor>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QRect>
#include <QShortcut>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextEdit>
#include <QToolButton>
#include <QWidget>

#include <ui/shell/icons.hpp>
#include <ui/shell/theme.hpp>

namespace SILICON::ui {
namespace {
  constexpr int       FIND_BAR_MARGIN    = 8;
  constexpr int       FIND_BAR_MAX_WIDTH = 420;
  constexpr qsizetype FIND_MATCH_LIMIT   = 10000;
}  // namespace

CodeFindBar::CodeFindBar(QPlainTextEdit* editor, QWidget* parent)
  : QFrame(parent), editor(editor)
{
  setObjectName(QStringLiteral("codeFindBar"));
  setFrameShape(QFrame::StyledPanel);
  setAutoFillBackground(true);
  setFocusPolicy(Qt::NoFocus);

  auto* layout = new QHBoxLayout(this);
  layout->setContentsMargins(6, 4, 6, 4);
  layout->setSpacing(4);

  searchInput = new QLineEdit(this);
  searchInput->setObjectName(QStringLiteral("findInput"));
  searchInput->setPlaceholderText(tr("Find"));
  searchInput->setClearButtonEnabled(true);
  searchInput->setMinimumWidth(120);
  layout->addWidget(searchInput, 1);

  matchLabel = new QLabel(this);
  matchLabel->setObjectName(QStringLiteral("findMatchLabel"));
  matchLabel->setMinimumWidth(60);
  matchLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  layout->addWidget(matchLabel);

  auto* previousButton = new QToolButton(this);
  previousButton->setObjectName(QStringLiteral("findPreviousButton"));
  previousButton->setIcon(Icon("arrow-up"));
  previousButton->setToolTip(tr("Previous match (Shift+Enter)"));
  previousButton->setFocusPolicy(Qt::NoFocus);
  layout->addWidget(previousButton);

  auto* nextButton = new QToolButton(this);
  nextButton->setObjectName(QStringLiteral("findNextButton"));
  nextButton->setIcon(Icon("arrow-down"));
  nextButton->setToolTip(tr("Next match (Enter)"));
  nextButton->setFocusPolicy(Qt::NoFocus);
  layout->addWidget(nextButton);

  caseButton = new QToolButton(this);
  caseButton->setObjectName(QStringLiteral("findCaseButton"));
  caseButton->setText(QStringLiteral("Aa"));
  caseButton->setToolTip(tr("Match case"));
  caseButton->setCheckable(true);
  caseButton->setFocusPolicy(Qt::NoFocus);
  layout->addWidget(caseButton);

  auto* closeButton = new QToolButton(this);
  closeButton->setObjectName(QStringLiteral("findCloseButton"));
  closeButton->setIcon(Icon("x"));
  closeButton->setToolTip(tr("Close (Esc)"));
  closeButton->setFocusPolicy(Qt::NoFocus);
  layout->addWidget(closeButton);

  // Widget-scoped Escape takes precedence over the window's general cancel action.
  escapeShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
  escapeShortcut->setContext(Qt::WidgetShortcut);

  callbacks.connect(searchInput, &QLineEdit::textChanged,
                    [this] { refreshMatches(anchor); });
  callbacks.connect(caseButton, &QToolButton::toggled,
                    [this] { refreshMatches(anchor); });
  callbacks.connect(previousButton, &QToolButton::clicked, [this] { findPrevious(); });
  callbacks.connect(nextButton, &QToolButton::clicked, [this] { findNext(); });
  callbacks.connect(closeButton, &QToolButton::clicked, [this] { closeAndReset(); });
  callbacks.connect(escapeShortcut, &QShortcut::activated, [this] { closeAndReset(); });
  callbacks.connect(editor, &QPlainTextEdit::textChanged, [this] {
    if (isVisible())
      refreshMatches(anchor);
  });
  callbacks.connect(&ThemeEngine::instance(), &ThemeEngine::themeChanged,
                    [this] { refreshPalette(); });

  editor->installEventFilter(this);
  searchInput->installEventFilter(this);
  refreshPalette();
  hide();
}

QString CodeFindBar::query() const
{
  return searchInput->text();
}

void CodeFindBar::open(const QString& query)
{
  const QSignalBlocker blocker(searchInput);
  searchInput->setText(query);
  anchor = editor->textCursor().selectionStart();
  refreshMatches(anchor);
  show();
  raise();
  positionOverEditor();
  searchInput->setFocus(Qt::OtherFocusReason);
  searchInput->selectAll();
}

void CodeFindBar::closeAndReset()
{
  if (!isVisible())
    return;

  const auto* focus        = QApplication::focusWidget();
  const bool  restoreFocus = !focus || focus == this || isAncestorOf(focus);
  matches.clear();
  currentMatch = -1;
  editor->setExtraSelections({});
  hide();

  if (restoreFocus && !QApplication::activeModalWidget()
      && !QApplication::activePopupWidget() && window()->isActiveWindow())
    editor->setFocus(Qt::OtherFocusReason);
}

void CodeFindBar::findNext()
{
  if (matches.empty())
    return;
  selectMatch((currentMatch + 1) % static_cast<int>(matches.size()));
}

void CodeFindBar::findPrevious()
{
  if (matches.empty())
    return;
  const int count = static_cast<int>(matches.size());
  selectMatch((currentMatch - 1 + count) % count);
}

void CodeFindBar::refreshMatches(const int from)
{
  matches.clear();
  currentMatch = -1;
  anchor       = from;

  const QString query = searchInput->text();
  if (query.isEmpty()) {
    refreshExtraSelections();
    updateStatus();
    return;
  }

  QTextDocument::FindFlags flags;
  if (caseButton->isChecked())
    flags |= QTextDocument::FindCaseSensitively;

  const QTextDocument* document = editor->document();
  for (auto found = document->find(query, 0, flags); !found.isNull();
       found      = document->find(query, found.selectionEnd(), flags)) {
    matches.push_back({found.selectionStart(), found.selectionEnd()});
    if (static_cast<qsizetype>(matches.size()) >= FIND_MATCH_LIMIT)
      break;
  }

  if (!matches.empty()) {
    const auto it = std::lower_bound(
        matches.begin(), matches.end(), from,
        [](const Match& match, const int position) { return match.start < position; });
    currentMatch = it == matches.end() ? 0 : static_cast<int>(it - matches.begin());
    selectMatch(currentMatch);
    return;
  }

  refreshExtraSelections();
  updateStatus();
}

void CodeFindBar::selectMatch(const int index)
{
  if (index < 0 || index >= static_cast<int>(matches.size()))
    return;

  currentMatch = index;
  anchor       = matches[index].start;
  QTextCursor cursor(editor->document());
  cursor.setPosition(matches[index].start);
  cursor.setPosition(matches[index].end, QTextCursor::KeepAnchor);
  editor->setTextCursor(cursor);
  editor->ensureCursorVisible();
  refreshExtraSelections();
  updateStatus();
}

void CodeFindBar::refreshExtraSelections()
{
  if (matches.empty()) {
    editor->setExtraSelections({});
    return;
  }

  QTextCharFormat matchFormat;
  QColor          matchColor = ThemeEngine::getColor(theme::ColorToken::Lorange);
  matchColor.setAlpha(110);
  matchFormat.setBackground(matchColor);

  QTextCharFormat currentFormat;
  QColor          currentColor = ThemeEngine::getColor(theme::ColorToken::Orange);
  currentColor.setAlpha(190);
  currentFormat.setBackground(currentColor);

  QList<QTextEdit::ExtraSelection> selections;
  selections.reserve(static_cast<qsizetype>(matches.size()));
  for (int index = 0; index < static_cast<int>(matches.size()); ++index) {
    QTextCursor cursor(editor->document());
    cursor.setPosition(matches[index].start);
    cursor.setPosition(matches[index].end, QTextCursor::KeepAnchor);
    selections.append({cursor, index == currentMatch ? currentFormat : matchFormat});
  }
  editor->setExtraSelections(selections);
}

void CodeFindBar::updateStatus()
{
  if (searchInput->text().isEmpty()) {
    matchLabel->clear();
  } else if (matches.empty()) {
    matchLabel->setText(tr("No results"));
  } else {
    matchLabel->setText(
        tr("%1 / %2").arg(currentMatch + 1).arg(static_cast<qlonglong>(matches.size())));
  }
}

void CodeFindBar::positionOverEditor()
{
  const QRect viewport  = editor->viewport()->geometry();
  const int   left      = viewport.left() + FIND_BAR_MARGIN;
  const int   right     = std::min(viewport.right(), editor->width()) - FIND_BAR_MARGIN;
  const int   available = right - left;
  if (available <= 0)
    return;

  const int width = std::min(sizeHint().width(), std::min(FIND_BAR_MAX_WIDTH, available));
  const int height = sizeHint().height();
  move(right - width, viewport.top() + FIND_BAR_MARGIN);
  resize(width, height);
}

void CodeFindBar::refreshPalette()
{
  QPalette barPalette = palette();
  barPalette.setColor(QPalette::Window,
                      ThemeEngine::getColor(theme::ColorToken::SurfaceRaised));
  barPalette.setColor(QPalette::WindowText,
                      ThemeEngine::getColor(theme::ColorToken::Ink));
  setPalette(barPalette);

  QPalette labelPalette = matchLabel->palette();
  labelPalette.setColor(QPalette::WindowText,
                        ThemeEngine::getColor(theme::ColorToken::Grey));
  matchLabel->setPalette(labelPalette);

  if (!matches.empty())
    refreshExtraSelections();
}

bool CodeFindBar::eventFilter(QObject* watched, QEvent* event)
{
  if (watched == editor && event->type() == QEvent::Resize) {
    if (isVisible())
      positionOverEditor();
  } else if (watched == searchInput && event->type() == QEvent::KeyPress) {
    const auto* keyEvent = static_cast<QKeyEvent*>(event);
    if (keyEvent->key() == Qt::Key_Enter || keyEvent->key() == Qt::Key_Return) {
      if (keyEvent->modifiers() & Qt::ShiftModifier)
        findPrevious();
      else
        findNext();
      return true;
    }
    if (keyEvent->key() == Qt::Key_Escape) {
      closeAndReset();
      return true;
    }
  }
  return QFrame::eventFilter(watched, event);
}

void CodeFindBar::showEvent(QShowEvent* event)
{
  QFrame::showEvent(event);
  positionOverEditor();
}

}  // namespace SILICON::ui
