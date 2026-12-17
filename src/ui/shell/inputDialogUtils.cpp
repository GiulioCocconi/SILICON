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

#include "inputDialogUtils.hpp"

#include <ui/lifetime.hpp>

#include <utility>

#include <QGraphicsItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QInputDialog>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QWidget>

namespace SILICON::ui::inputDialog {

QWidget* parentWidgetForGraphicsItem(const QGraphicsItem* item)
{
  if (!item || !item->scene() || item->scene()->views().empty())
    return nullptr;

  return item->scene()->views().front();
}

void getText(QWidget* parent, const QString& title, const QString& label,
             const QString& defaultText, TextCallback callback, QObject* context,
             std::optional<int> maxLength, const QString& acceptText)
{
  callback = guardCallback(context ? context : parent, std::move(callback));
#ifdef __EMSCRIPTEN__
  auto* dialog = new QInputDialog(parent);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
#else
  QInputDialog desktopDialog(parent);
  auto*        dialog = &desktopDialog;
#endif
  dialog->setWindowTitle(title);
  dialog->setLabelText(label);
  dialog->setInputMode(QInputDialog::TextInput);
  dialog->setTextEchoMode(QLineEdit::Normal);
  if (auto* field = dialog->findChild<QLineEdit*>(); maxLength && field)
    field->setMaxLength(*maxLength);
  if (!acceptText.isEmpty())
    dialog->setOkButtonText(acceptText);
  dialog->setTextValue(defaultText);

#ifdef __EMSCRIPTEN__
  QObject::connect(
      dialog, &QInputDialog::accepted, dialog,
      [dialog, callback = std::move(callback)] { callback(dialog->textValue()); });
  dialog->open();
#else
  if (dialog->exec() == QDialog::Accepted)
    callback(dialog->textValue());
#endif
}

void getItem(QWidget* parent, const QString& title, const QString& label,
             const QStringList& items, int current, bool editable, TextCallback callback,
             QObject* context)
{
  callback = guardCallback(context ? context : parent, std::move(callback));
#ifdef __EMSCRIPTEN__
  auto* dialog = new QInputDialog(parent);
  dialog->setAttribute(Qt::WA_DeleteOnClose);
  dialog->setWindowTitle(title);
  dialog->setLabelText(label);
  dialog->setInputMode(QInputDialog::TextInput);
  dialog->setComboBoxItems(items);
  dialog->setComboBoxEditable(editable);
  if (current >= 0 && current < items.size())
    dialog->setTextValue(items[current]);

  QObject::connect(
      dialog, &QInputDialog::accepted, dialog,
      [dialog, callback = std::move(callback)] { callback(dialog->textValue()); });
  dialog->open();
#else
  bool          ok = false;
  const QString text =
      QInputDialog::getItem(parent, title, label, items, current, editable, &ok);
  if (ok)
    callback(text);
#endif
}

void warning(QWidget* parent, const QString& title, const QString& text)
{
#ifdef __EMSCRIPTEN__
  auto* messageBox =
      new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::Ok, parent);
  messageBox->setAttribute(Qt::WA_DeleteOnClose);
  messageBox->open();
#else
  QMessageBox::warning(parent, title, text);
#endif
}

void critical(QWidget* parent, const QString& title, const QString& text)
{
#ifdef __EMSCRIPTEN__
  auto* messageBox =
      new QMessageBox(QMessageBox::Critical, title, text, QMessageBox::Ok, parent);
  messageBox->setAttribute(Qt::WA_DeleteOnClose);
  messageBox->open();
#else
  QMessageBox::critical(parent, title, text);
#endif
}

void question(QWidget* parent, const QString& title, const QString& text,
              AcceptedCallback accepted, QObject* context)
{
  accepted = guardCallback(context ? context : parent, std::move(accepted));
#ifdef __EMSCRIPTEN__
  auto* messageBox = new QMessageBox(QMessageBox::Question, title, text,
                                     QMessageBox::Yes | QMessageBox::No, parent);
  messageBox->setDefaultButton(QMessageBox::No);
  messageBox->setAttribute(Qt::WA_DeleteOnClose);
  QObject::connect(messageBox, &QMessageBox::finished, messageBox,
                   [accepted = std::move(accepted)](const int result) {
                     if (result == QMessageBox::Yes)
                       accepted();
                   });
  messageBox->open();
#else
  if (QMessageBox::question(parent, title, text, QMessageBox::Yes | QMessageBox::No,
                            QMessageBox::No)
      == QMessageBox::Yes) {
    accepted();
  }
#endif
}

void warningChoice(QWidget* parent, const QString& title, const QString& text,
                   const QString& primaryText, const QString& secondaryText,
                   ChoiceCallback callback, QObject* context)
{
  callback = guardCallback(context ? context : parent, std::move(callback));
#ifdef __EMSCRIPTEN__
  auto* messageBox =
      new QMessageBox(QMessageBox::Warning, title, text, QMessageBox::NoButton, parent);
  auto* primaryButton = messageBox->addButton(primaryText, QMessageBox::AcceptRole);
  auto* secondaryButton =
      messageBox->addButton(secondaryText, QMessageBox::DestructiveRole);
  messageBox->addButton(QMessageBox::Cancel);
  messageBox->setDefaultButton(primaryButton);
  messageBox->setAttribute(Qt::WA_DeleteOnClose);
  QObject::connect(messageBox, &QMessageBox::finished, messageBox,
                   [messageBox, primaryButton, secondaryButton,
                    callback = std::move(callback)](const int) {
                     if (messageBox->clickedButton() == primaryButton)
                       callback(Choice::Primary);
                     else if (messageBox->clickedButton() == secondaryButton)
                       callback(Choice::Secondary);
                     else
                       callback(Choice::Cancel);
                   });
  messageBox->open();
#else
  QMessageBox messageBox(QMessageBox::Warning, title, text, QMessageBox::NoButton,
                         parent);
  auto*       primaryButton = messageBox.addButton(primaryText, QMessageBox::AcceptRole);
  auto*       secondaryButton =
      messageBox.addButton(secondaryText, QMessageBox::DestructiveRole);
  messageBox.addButton(QMessageBox::Cancel);
  messageBox.setDefaultButton(primaryButton);
  messageBox.exec();

  if (messageBox.clickedButton() == primaryButton)
    callback(Choice::Primary);
  else if (messageBox.clickedButton() == secondaryButton)
    callback(Choice::Secondary);
  else
    callback(Choice::Cancel);
#endif
}

}  // namespace SILICON::ui::inputDialog
