/*
  Copyright (c) 2027. Giulio Cocconi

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

#include "projectExportDialog.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include <QApplication>
#include <QBuffer>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPersistentModelIndex>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QShortcut>
#include <QStyledItemDelegate>
#include <QSvgGenerator>
#include <QToolButton>

#include <ui/export/projectPdf.hpp>
#include <ui/lifetime.hpp>
#include <ui/project/projectDocumentPolicy.hpp>
#include <ui/project/projectSession.hpp>
#include <ui/shell/fileDialogUtils.hpp>
#include <ui/shell/icons.hpp>
#include <ui/shell/inputDialogUtils.hpp>

namespace SILICON::ui {
namespace {

  constexpr QSize thumbnailSize(118, 79);

  class PageList final : public QListWidget {
  public:
    using QListWidget::QListWidget;

  protected:
    void mousePressEvent(QMouseEvent* event) override
    {
      if (event->button() == Qt::LeftButton) {
        pressed       = indexAt(event->position().toPoint());
        pressPosition = event->position().toPoint();
      }
      QListWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
      const auto position = event->position().toPoint();
      if (!pressed.isValid() || !(event->buttons() & Qt::LeftButton)
          || (!reordering
              && (position - pressPosition).manhattanLength()
                     < QApplication::startDragDistance())) {
        QListWidget::mouseMoveEvent(event);
        return;
      }
      reordering = true;
      viewport()->setCursor(Qt::ClosedHandCursor);
      const auto target = indexAt(position);
      const int  from   = pressed.row();
      if (!target.isValid() || target.row() == from)
        return;
      const bool movingDown = target.row() > from;
      const auto center     = visualRect(target).center().y();
      if (movingDown ? position.y() >= center : position.y() <= center) {
        model()->moveRow({}, from, {}, target.row() + (movingDown ? 1 : 0));
        scrollTo(pressed);
      }
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
      if (event->button() == Qt::LeftButton) {
        pressed = QPersistentModelIndex();
        viewport()->unsetCursor();
        if (std::exchange(reordering, false))
          return;
      }
      QListWidget::mouseReleaseEvent(event);
    }

  private:
    QPersistentModelIndex pressed;
    QPoint                pressPosition;
    bool                  reordering = false;
  };

  class PageThumbnailDelegate final : public QStyledItemDelegate {
  public:
    using QStyledItemDelegate::QStyledItemDelegate;

  protected:
    void initStyleOption(QStyleOptionViewItem* option,
                         const QModelIndex&    index) const override
    {
      QStyledItemDelegate::initStyleOption(option, index);
      option->decorationPosition  = QStyleOptionViewItem::Top;
      option->decorationAlignment = Qt::AlignHCenter | Qt::AlignVCenter;
      option->displayAlignment    = Qt::AlignHCenter;
    }
  };

  class PagePreview final : public QWidget {
    Q_DECLARE_TR_FUNCTIONS(PagePreview)

  public:
    PagePreview(const qicad::worksheet::Content& frame, QWidget* parent)
      : QWidget(parent), frame(frame)
    {
      setMinimumSize(250, 240);
      setMouseTracking(true);
      setAutoFillBackground(true);
      setBackgroundRole(QPalette::AlternateBase);
      setAccessibleName(tr("Page preview"));
    }

    void showPage(PdfPage* next, int pageNumber, int pageCount)
    {
      page   = next;
      number = pageNumber;
      count  = pageCount;
      fields.clear();
      drag.reset();
      unsetCursor();
      update();
    }

    std::function<void()>               placementChanged;
    std::function<void(const QString&)> editField;
    std::function<void(const QPoint&)>  circuitMenuRequested;

  protected:
    void contextMenuEvent(QContextMenuEvent* event) override
    {
      if (page && page->viewportMm().contains(toPaper(event->pos()))) {
        event->accept();
        circuitMenuRequested(event->globalPos());
      } else {
        event->ignore();
      }
    }

    void paintEvent(QPaintEvent*) override
    {
      QPainter painter(this);
      if (!page) {
        painter.setPen(palette().color(QPalette::PlaceholderText));
        painter.drawText(rect(), Qt::AlignCenter,
                         tr("Add a circuit to start the layout."));
        return;
      }

      const auto paper = paperRect();
      painter.fillRect(paper.translated(2, 3), palette().color(QPalette::Mid));
      const auto rendered =
          paintPdfPage(painter, paper, frame, *page, number, count, &fields);
      if (!rendered) {
        painter.setPen(palette().color(QPalette::Text));
        painter.drawText(rect().adjusted(20, 20, -20, -20),
                         Qt::AlignCenter | Qt::TextWordWrap, rendered.error());
        return;
      }

      const auto accent = ThemeEngine::getColor(theme::ColorToken::Blue);
      painter.setRenderHint(QPainter::Antialiasing);
      const auto viewport = paperTransform().mapRect(page->viewportMm());
      painter.setPen(QPen(accent, 1, Qt::DashLine));
      painter.setBrush(Qt::NoBrush);
      painter.drawRect(viewport);
      painter.setPen(accent);
      painter.setBrush(palette().color(QPalette::Base));
      for (const auto& corner : corners(viewport))
        painter.drawRect(QRectF(corner - QPointF(3, 3), QSizeF(6, 6)));

      painter.setPen(QPen(accent, 1, Qt::DotLine));
      for (const auto& field : fields) {
        if (page->variables.contains(field.variable)
            && page->variables.value(field.variable).isEmpty()) {
          const auto blank = paperTransform().map(field.areaMm).boundingRect();
          painter.drawLine(blank.bottomLeft(), blank.bottomRight() + QPointF(3, 0));
        }
      }
    }

    void mousePressEvent(QMouseEvent* event) override
    {
      if (!page || event->button() != Qt::LeftButton)
        return;
      const auto point  = toPaper(event->position());
      const auto box    = page->viewportMm();
      const auto corner = cornerAt(event->position());
      if (corner || box.contains(point)) {
        drag = Drag{point, box, corner};
        if (!corner)
          setCursor(Qt::ClosedHandCursor);
      }
    }

    void mouseMoveEvent(QMouseEvent* event) override
    {
      if (!page)
        return;
      const auto point = toPaper(event->position());
      if (!drag) {
        if (const auto corner = cornerAt(event->position()))
          setCursor(*corner % 2 == 0 ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
        else if (fieldAt(event->position()))
          setCursor(Qt::IBeamCursor);
        else if (page->viewportMm().contains(point))
          setCursor(Qt::OpenHandCursor);
        else
          unsetCursor();
        return;
      }

      const auto paper = page->paperSizeMm();
      const auto delta = point - drag->start;
      QRectF     box   = drag->box;
      if (drag->corner) {
        const auto handles   = corners(box);
        const auto anchor    = handles[(*drag->corner + 2) % handles.size()];
        const auto direction = handles[*drag->corner] - anchor;
        const auto limitX = direction.x() > 0 ? paper.width() - anchor.x() : anchor.x();
        const auto limitY = direction.y() > 0 ? paper.height() - anchor.y() : anchor.y();
        const auto maxScale =
            std::min(limitX / std::abs(direction.x()), limitY / std::abs(direction.y()));
        const auto minScale =
            std::min(maxScale, std::min(1.0, 5 / std::max(box.width(), box.height())));
        const auto scale = 1
                           + QPointF::dotProduct(delta, direction)
                                 / QPointF::dotProduct(direction, direction);
        box = QRectF(anchor, anchor + direction * std::clamp(scale, minScale, maxScale))
                  .normalized();
      } else {
        box.moveTo(std::clamp(box.x() + delta.x(), 0.0,
                              std::max(0.0, paper.width() - box.width())),
                   std::clamp(box.y() + delta.y(), 0.0,
                              std::max(0.0, paper.height() - box.height())));
      }

      page->viewport = QRectF(box.x() / paper.width(), box.y() / paper.height(),
                              box.width() / paper.width(), box.height() / paper.height());
      update();
    }

    void mouseReleaseEvent(QMouseEvent* event) override
    {
      if (event->button() == Qt::LeftButton && drag) {
        drag.reset();
        unsetCursor();
        placementChanged();
      }
    }

    void mouseDoubleClickEvent(QMouseEvent* event) override
    {
      if (event->button() == Qt::LeftButton) {
        if (const auto* field = fieldAt(event->position())) {
          drag.reset();
          editField(field->variable);
        }
      }
    }

  private:
    struct Drag {
      QPointF                    start;
      QRectF                     box;
      std::optional<std::size_t> corner;
    };

    QRectF paperRect() const
    {
      return fitPdfPage(QRectF(rect()).adjusted(16, 16, -16, -16), page->paperSizeMm());
    }

    QTransform paperTransform() const
    {
      const auto paper = paperRect();
      const auto size  = page->paperSizeMm();
      return {paper.width() / size.width(),   0,         0,
              paper.height() / size.height(), paper.x(), paper.y()};
    }

    QPointF toPaper(const QPointF& point) const
    {
      return paperTransform().inverted().map(point);
    }

    static std::array<QPointF, 4> corners(const QRectF& box)
    {
      return {box.topLeft(), box.topRight(), box.bottomRight(), box.bottomLeft()};
    }

    std::optional<std::size_t> cornerAt(const QPointF& point) const
    {
      const auto handles = corners(paperTransform().mapRect(page->viewportMm()));
      for (std::size_t corner = 0; corner < handles.size(); ++corner)
        if (QRectF(handles[corner] - QPointF(6, 6), QSizeF(12, 12)).contains(point))
          return corner;
      return std::nullopt;
    }

    const worksheet::TextField* fieldAt(const QPointF& point) const
    {
      if (!page || !paperRect().contains(point))
        return nullptr;
      const auto                  position     = toPaper(point);
      const worksheet::TextField* nearest      = nullptr;
      qreal                       bestDistance = 5;
      for (const auto& field : fields) {
        if (!page->variables.contains(field.variable))
          continue;
        if (field.areaMm.contains(position))
          return &field;
        const auto bounds = paperTransform().map(field.areaMm).boundingRect();
        const auto dx =
            std::max({bounds.left() - point.x(), point.x() - bounds.right(), 0.0});
        const auto dy =
            std::max({bounds.top() - point.y(), point.y() - bounds.bottom(), 0.0});
        const auto distance = std::hypot(dx, dy);
        if (distance < bestDistance) {
          bestDistance = distance;
          nearest      = &field;
        }
      }
      return nearest;
    }

    const qicad::worksheet::Content& frame;
    PdfPage*                         page   = nullptr;
    int                              number = 0;
    int                              count  = 0;
    QList<worksheet::TextField>      fields;
    std::optional<Drag>              drag;
  };

  class ProjectExportDialog final : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(ProjectExportDialog)

  public:
    ProjectExportDialog(ProjectSession& session, qicad::worksheet::Content loadedFrame,
                        QWidget* parent);

  private:
    PdfPage& pageFor(const QListWidgetItem& item)
    {
      return pages.at(item.data(Qt::UserRole).toInt());
    }
    PdfPage* selectedPage()
    {
      auto* item = pageList->currentItem();
      return item ? &pageFor(*item) : nullptr;
    }
    void    chooseDocument();
    void    addPage(const std::string& path, const QString& title);
    void    removePage();
    void    syncSelection();
    void    refreshPages();
    void    refreshThumbnail(int row);
    void    setPageTheme();
    void    editVariable(const QString& variable);
    void    showCircuitMenu(const QPoint& globalPosition);
    void    exportSvg(const PdfPage& page);
    void    exportAll();
    QString fieldLabel(const QString& variable) const;

    const std::shared_ptr<const project::ProjectContext> projectContext;
    const core::CircuitResolver&                         resolver;
    const QString                                        projectTitle;
    const QString                                        suggestedName;
    const theme::Mode                                    defaultTheme;
    const qicad::worksheet::Content                      frame;
    std::map<int, PdfPage>                               pages;
    int                                                  nextPageId = 0;
    QListWidget*                                         pageList;
    PagePreview*                                         preview;
    QWidget*                                             properties;
    QComboBox*                                           pageSize;
    QComboBox*                                           orientation;
    QComboBox*                                           pageTheme;
    QToolButton*                                         remove;
    QPushButton*                                         exportButton;
    CallbackScope                                        callbacks;
  };

  ProjectExportDialog::ProjectExportDialog(ProjectSession&           session,
                                           qicad::worksheet::Content loadedFrame,
                                           QWidget*                  parent)
    : QDialog(parent),
      projectContext(session.projectContextHandle().lock()),
      resolver(session.circuitResolver()),
      projectTitle(QString::fromStdString(
          session.currentProjectInfo && !session.currentProjectInfo->name.empty()
              ? session.currentProjectInfo->name
              : projectDocumentPolicy::defaultProjectInfo(session.currentFileName).name)),
      suggestedName(QString(projectTitle)
                        .replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|])")),
                                 QStringLiteral("_"))
                    + QStringLiteral(".pdf")),
      defaultTheme(ThemeEngine::mode()),
      frame(std::move(loadedFrame))
  {
    setWindowTitle(tr("Export Project"));
    setAttribute(Qt::WA_DeleteOnClose);
    resize(std::clamp(parent->width() - 34, 660, 960),
           std::clamp(parent->height() - 70, 400, 640));

    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* pagesPanel = new QWidget(this);
    pagesPanel->setFixedWidth(156);
    auto* pagesLayout = new QVBoxLayout(pagesPanel);
    auto* pageHeader  = new QHBoxLayout;
    pageHeader->addWidget(new QLabel(tr("Pages"), pagesPanel), 1);
    auto* add = new QToolButton(pagesPanel);
    add->setIcon(Icon("plus"));
    add->setToolTip(tr("Add page"));
    add->setAccessibleName(tr("Add page"));
    pageHeader->addWidget(add);
    remove = new QToolButton(pagesPanel);
    remove->setIcon(Icon("delete"));
    remove->setToolTip(tr("Remove selected page"));
    remove->setAccessibleName(tr("Remove selected page"));
    pageHeader->addWidget(remove);
    pagesLayout->addLayout(pageHeader);

    pageList = new PageList(pagesPanel);
    pageList->setAccessibleName(tr("Export pages"));
    pageList->setFrameShape(QFrame::NoFrame);
    pageList->setIconSize(thumbnailSize);
    pageList->setSpacing(4);
    pageList->setItemDelegate(new PageThumbnailDelegate(pageList));
    pagesLayout->addWidget(pageList);
    layout->addWidget(pagesPanel);

    auto* previewPanel = new QWidget(this);
    previewPanel->setAutoFillBackground(true);
    previewPanel->setBackgroundRole(QPalette::AlternateBase);
    auto* previewLayout = new QVBoxLayout(previewPanel);
    previewLayout->setContentsMargins(0, 0, 0, 8);
    previewLayout->setSpacing(0);
    preview = new PagePreview(frame, previewPanel);
    previewLayout->addWidget(preview, 1);
    auto* previewHelp =
        new QLabel(tr("Double-click a title block value to edit it."), previewPanel);
    previewHelp->setAlignment(Qt::AlignCenter);
    previewHelp->setWordWrap(true);
    previewLayout->addWidget(previewHelp);
    layout->addWidget(previewPanel, 1);

    auto* rightPanel = new QWidget(this);
    rightPanel->setFixedWidth(180);
    auto* rightLayout = new QVBoxLayout(rightPanel);
    rightLayout->addWidget(new QLabel(tr("Properties"), rightPanel));
    properties = new QWidget(rightPanel);
    auto* form = new QVBoxLayout(properties);
    form->setContentsMargins(0, 4, 0, 0);
    const auto addProperty = [&](const QString& name) {
      auto* label = new QLabel(name, properties);
      auto* combo = new QComboBox(properties);
      combo->setAccessibleName(name);
      label->setBuddy(combo);
      form->addWidget(label);
      form->addWidget(combo);
      form->addSpacing(7);
      return combo;
    };
    pageSize = addProperty(tr("Page Size"));
    for (const auto size :
         {QPageSize::A0, QPageSize::A1, QPageSize::A2, QPageSize::A3, QPageSize::A4,
          QPageSize::A5, QPageSize::Letter, QPageSize::Legal, QPageSize::Tabloid})
      pageSize->addItem(QPageSize::name(size), static_cast<int>(size));
    orientation = addProperty(tr("Orientation"));
    orientation->addItem(tr("Landscape"), static_cast<int>(QPageLayout::Landscape));
    orientation->addItem(tr("Portrait"), static_cast<int>(QPageLayout::Portrait));
    addProperty(tr("Template"))->addItem(tr("SILICON"));
    pageTheme = addProperty(tr("Theme"));
    pageTheme->addItem(tr("SILICON Light"), static_cast<int>(theme::Mode::Light));
    pageTheme->addItem(tr("SILICON Dark"), static_cast<int>(theme::Mode::Dark));
    rightLayout->addWidget(properties);
    rightLayout->addStretch();
    exportButton = new QPushButton(Icon("export"), tr("Export all"), rightPanel);
    exportButton->setAutoDefault(false);
    rightLayout->addWidget(exportButton);
    layout->addWidget(rightPanel);

    callbacks.connect(add, &QToolButton::clicked, [this] { chooseDocument(); });
    callbacks.connect(remove, &QToolButton::clicked, [this] { removePage(); });
    auto* removeShortcut = new QShortcut(QKeySequence(Qt::Key_Delete), pageList);
    removeShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    callbacks.connect(removeShortcut, &QShortcut::activated, [this] { removePage(); });
    callbacks.connect(pageList, &QListWidget::currentRowChanged, [this, previewHelp] {
      syncSelection();
      previewHelp->setVisible(selectedPage() != nullptr);
    });
    callbacks.connect(pageList->model(), &QAbstractItemModel::rowsMoved,
                      [this] { refreshPages(); });
    const auto setPageLayout = [this] {
      auto* page = selectedPage();
      if (!page)
        return;

      PdfPage candidate;
      candidate.size =
          static_cast<QPageSize::PageSizeId>(pageSize->currentData().toInt());
      candidate.orientation =
          static_cast<QPageLayout::Orientation>(orientation->currentData().toInt());
      if (const auto valid =
              worksheet::validateWorksheetLayout(frame, candidate.paperSizeMm());
          !valid) {
        syncSelection();
        inputDialog::warning(this, tr("Page Layout"), valid.error());
        return;
      }

      page->size        = candidate.size;
      page->orientation = candidate.orientation;
      syncSelection();
      refreshThumbnail(pageList->currentRow());
    };
    callbacks.connect(pageSize, &QComboBox::activated, setPageLayout);
    callbacks.connect(orientation, &QComboBox::activated, setPageLayout);
    callbacks.connect(pageTheme, &QComboBox::activated, [this] { setPageTheme(); });
    callbacks.connect(exportButton, &QPushButton::clicked, [this] { exportAll(); });
    preview->placementChanged =
        callbacks.guard([this] { refreshThumbnail(pageList->currentRow()); });
    preview->editField =
        callbacks.guard([this](const QString& variable) { editVariable(variable); });
    preview->circuitMenuRequested = callbacks.guard(
        [this](const QPoint& globalPosition) { showCircuitMenu(globalPosition); });
    previewHelp->hide();
    syncSelection();
    add->setFocus();
  }

  void ProjectExportDialog::chooseDocument()
  {
    auto* dialog = new QDialog(this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(tr("Add Page"));
    dialog->resize(375, 285);
    auto* layout = new QVBoxLayout(dialog);
    auto* picker = new QListWidget(dialog);
    picker->setAccessibleName(tr("Circuit documents"));
    layout->addWidget(picker);
    auto* buttons =
        new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    auto* confirm = buttons->button(QDialogButtonBox::Ok);
    confirm->setText(tr("Add Page"));
    layout->addWidget(buttons);

    QListWidgetItem* firstAvailable = nullptr;
    for (const auto& document : projectContext->documents().getDocuments()) {
      if (document.getType() != project::DocumentType::Circuit)
        continue;
      const auto path = QString::fromStdString(document.getPath());
      const auto name = QString::fromStdString(
          project::documentSlugForPath(document.getPath()).value_or(document.getPath()));
      const auto ready = hasExportableDrawing(document);
      auto*      item  = new QListWidgetItem(
          Icon("circuit-board"),
          ready ? name : tr("%1 (generate diagram in the editor)").arg(name), picker);
      item->setData(Qt::UserRole, path);
      if (!ready)
        item->setFlags(item->flags() & ~Qt::ItemIsEnabled & ~Qt::ItemIsSelectable);
      else if (!firstAvailable)
        firstAvailable = item;
    }
    picker->setCurrentItem(firstAvailable);
    confirm->setEnabled(firstAvailable != nullptr);
    if (!firstAvailable) {
      auto* hint = new QLabel(
          tr("Generate a circuit diagram in the editor to add a page."), dialog);
      hint->setWordWrap(true);
      layout->insertWidget(0, hint);
    }
    connect(picker, &QListWidget::currentItemChanged, dialog,
            [confirm](const QListWidgetItem* item) {
              confirm->setEnabled(item && (item->flags() & Qt::ItemIsEnabled));
            });
    connect(picker, &QListWidget::itemDoubleClicked, dialog, [dialog, confirm] {
      if (confirm->isEnabled())
        dialog->accept();
    });
    connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    callbacks.connect(dialog, &QDialog::accepted, [this, picker] {
      if (const auto* item = picker->currentItem();
          item && (item->flags() & Qt::ItemIsEnabled))
        addPage(item->data(Qt::UserRole).toString().toStdString(), item->text());
    });
    dialog->open();
  }

  void ProjectExportDialog::addPage(const std::string& path, const QString& title)
  {
    const auto& documents = projectContext->documents();
    const auto* document  = documents.find(path);
    if (!document)
      return;

    try {
      PdfPage page;
      page.documentPath  = path;
      page.documentTitle = title;
      page.theme         = defaultTheme;
      page.variables     = {
          {QStringLiteral("TITLE"), title},
          {QStringLiteral("PROJECT_TITLE"), projectTitle},
          {QStringLiteral("ORGANIZATION"), {}},
          {QStringLiteral("AUTHOR"), {}},
          {QStringLiteral("ISSUE_DATE"), {}},
          {QStringLiteral("REVISION"), {}},
          {QStringLiteral("SILICON_VERSION"), QStringLiteral(SILICON_VERSION)}};
      page.diagram  = loadPdfDiagram(*document, documents, resolver, page.theme);
      page.viewport = initialPdfViewport(page, frame.setup);
      const auto id = nextPageId++;
      pages.emplace(id, std::move(page));
      auto* item = new QListWidgetItem;
      item->setData(Qt::UserRole, id);
      item->setToolTip(title);
      pageList->addItem(item);
      pageList->setCurrentItem(item);
      pageList->scrollToItem(item);
      refreshPages();
    } catch (const std::exception& error) {
      inputDialog::warning(
          this, tr("Add Page"),
          tr("Cannot load %1.\n%2").arg(title, QString::fromUtf8(error.what())));
    }
  }

  void ProjectExportDialog::removePage()
  {
    if (const auto* current = pageList->currentItem()) {
      const auto id = current->data(Qt::UserRole).toInt();
      delete pageList->takeItem(pageList->currentRow());
      refreshPages();
      pages.erase(id);
    }
  }

  void ProjectExportDialog::syncSelection()
  {
    auto* page = selectedPage();
    pageSize->setCurrentIndex(
        pageSize->findData(static_cast<int>(page ? page->size : QPageSize::A3)));
    orientation->setCurrentIndex(orientation->findData(
        static_cast<int>(page ? page->orientation : QPageLayout::Landscape)));
    pageTheme->setCurrentIndex(
        pageTheme->findData(static_cast<int>(page ? page->theme : defaultTheme)));
    properties->setEnabled(page != nullptr);
    remove->setEnabled(page != nullptr);
    exportButton->setEnabled(pageList->count() > 0);
    preview->showPage(page, pageList->currentRow() + 1, pageList->count());
  }

  void ProjectExportDialog::refreshPages()
  {
    syncSelection();
    for (int row = 0; row < pageList->count(); ++row) {
      auto& item = *pageList->item(row);
      item.setText(tr("%1. %2").arg(row + 1).arg(pageFor(item).documentTitle));
      refreshThumbnail(row);
    }
  }

  void ProjectExportDialog::refreshThumbnail(int row)
  {
    if (auto* item = pageList->item(row)) {
      QImage thumbnail(thumbnailSize, QImage::Format_ARGB32_Premultiplied);
      thumbnail.fill(Qt::transparent);
      QPainter   painter(&thumbnail);
      const auto result = paintPdfPage(painter, thumbnail.rect(), frame, pageFor(*item),
                                       row + 1, pageList->count());
      painter.end();
      if (result)
        item->setIcon(QIcon(QPixmap::fromImage(thumbnail)));
    }
  }

  void ProjectExportDialog::setPageTheme()
  {
    auto* page = selectedPage();
    if (!page)
      return;
    const auto mode = static_cast<theme::Mode>(pageTheme->currentData().toInt());
    if (page->theme == mode)
      return;
    const auto& documents = projectContext->documents();
    const auto* document  = documents.find(page->documentPath);
    if (!document) {
      syncSelection();
      return;
    }
    try {
      page->diagram = loadPdfDiagram(*document, documents, resolver, mode);
      page->theme   = mode;
      syncSelection();
      refreshThumbnail(pageList->currentRow());
    } catch (const std::exception& error) {
      syncSelection();
      inputDialog::warning(this, tr("Theme"), QString::fromUtf8(error.what()));
    }
  }

  QString ProjectExportDialog::fieldLabel(const QString& variable) const
  {
    if (variable == QStringLiteral("TITLE"))
      return tr("Document title");
    if (variable == QStringLiteral("PROJECT_TITLE"))
      return tr("Project title");
    if (variable == QStringLiteral("ORGANIZATION"))
      return tr("Organization");
    if (variable == QStringLiteral("AUTHOR"))
      return tr("Author");
    if (variable == QStringLiteral("ISSUE_DATE"))
      return tr("Issue date");
    if (variable == QStringLiteral("REVISION"))
      return tr("Revision");
    return tr("SILICON version");
  }

  void ProjectExportDialog::editVariable(const QString& variable)
  {
    const auto* item = pageList->currentItem();
    if (!item)
      return;
    const auto id = item->data(Qt::UserRole).toInt();
    inputDialog::getText(
        this, tr("Edit title block"), fieldLabel(variable),
        pages.at(id).variables.value(variable),
        [this, id, key = variable](const QString& value) {
          if (const auto page = pages.find(id); page != pages.end()) {
            page->second.variables.insert(key, value);
            refreshPages();
          }
        },
        callbacks.context());
  }

  void ProjectExportDialog::showCircuitMenu(const QPoint& globalPosition)
  {
    const auto* item = pageList->currentItem();
    if (!item)
      return;

    const auto id     = item->data(Qt::UserRole).toInt();
    auto*      menu   = new QMenu(preview);
    auto*      action = menu->addAction(Icon("export"), tr("Export SVG"));
    callbacks.connect(action, &QAction::triggered, [this, id] {
      if (const auto page = pages.find(id); page != pages.end())
        exportSvg(page->second);
    });
    connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
    menu->popup(globalPosition);
  }

  void ProjectExportDialog::exportSvg(const PdfPage& page)
  {
    const auto showError = [this](const QString& error) {
      inputDialog::critical(this, tr("SVG Export Error"), error);
    };
    const auto suggestedName =
        QString(page.documentTitle)
            .replace(QRegularExpression(QStringLiteral(R"([\\/:*?"<>|])")),
                     QStringLiteral("_"))
        + QStringLiteral(".svg");

    QByteArray    bytes;
    QBuffer       buffer(&bytes);
    QSvgGenerator generator;
    generator.setOutputDevice(&buffer);
    generator.setTitle(page.documentTitle);
    const auto&  bounds = page.diagram.bounds;
    const auto   size   = bounds.isEmpty() ? QSizeF(1, 1) : bounds.size();
    const QRectF target(QPointF(0, 0), size);
    generator.setSize(size.toSize().expandedTo(QSize(1, 1)));
    generator.setViewBox(target);

    QPainter painter;
    if (!painter.begin(&generator)) {
      showError(tr("Cannot start writing the SVG."));
      return;
    }
    if (!bounds.isEmpty()) {
      const ThemeEngine::ScopedRenderTheme useTheme(page.theme);
      page.diagram.scene->render(&painter, target, bounds, Qt::IgnoreAspectRatio);
    }
    if (!painter.end()) {
      showError(tr("Cannot finish writing the SVG."));
      return;
    }

#ifdef __EMSCRIPTEN__
    if (!fileDialog::downloadFileContent(suggestedName, bytes, "image/svg+xml"))
      showError(tr("Cannot start the SVG download."));
#else
    QFileDialog dialog(this, tr("Export SVG"), {}, tr("SVG files (*.svg)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(QStringLiteral("svg"));
    dialog.selectFile(suggestedName);
    if (dialog.exec() != QDialog::Accepted)
      return;

    QSaveFile destination(dialog.selectedFiles().constFirst());
    if (!destination.open(QIODevice::WriteOnly)
        || destination.write(bytes) != bytes.size() || !destination.commit())
      showError(destination.errorString());
#endif
  }

  void ProjectExportDialog::exportAll()
  {
    std::vector<const PdfPage*> ordered;
    ordered.reserve(pageList->count());
    for (int row = 0; row < pageList->count(); ++row)
      ordered.push_back(&pageFor(*pageList->item(row)));
    if (ordered.empty())
      return;

    const auto showError = [this](const QString& error) {
      inputDialog::critical(this, tr("PDF Export Error"), error);
    };

#ifdef __EMSCRIPTEN__
    QByteArray bytes;
    QBuffer    destination(&bytes);
    if (!destination.open(QIODevice::WriteOnly)) {
      showError(destination.errorString());
      return;
    }
    const auto result = writeProjectPdf(destination, projectTitle, frame, ordered);
    if (!result) {
      showError(result.error());
      return;
    }
    destination.close();
    if (!fileDialog::downloadFileContent(suggestedName, bytes, "application/pdf")) {
      showError(tr("Cannot start the PDF download."));
      return;
    }
#else
    QFileDialog dialog(this, tr("Export PDF"), {}, tr("PDF files (*.pdf)"));
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setDefaultSuffix(QStringLiteral("pdf"));
    dialog.selectFile(suggestedName);
    if (dialog.exec() != QDialog::Accepted)
      return;

    QSaveFile destination(dialog.selectedFiles().constFirst());
    if (!destination.open(QIODevice::WriteOnly)) {
      showError(destination.errorString());
      return;
    }
    const auto result = writeProjectPdf(destination, projectTitle, frame, ordered);
    if (!result) {
      showError(result.error());
      return;
    }
    if (!destination.commit()) {
      showError(destination.errorString());
      return;
    }
#endif
    accept();
  }

}  // namespace

void openProjectExportDialog(ProjectSession& session, QWidget* parent)
{
  auto frame = loadExportWorksheet();
  if (!frame) {
    inputDialog::critical(
        parent, QObject::tr("PDF Export Error"),
        QObject::tr("Cannot load the SILICON worksheet.\n%1").arg(frame.error()));
    return;
  }
  auto* dialog = new ProjectExportDialog(session, std::move(*frame), parent);
  dialog->open();
}

}  // namespace SILICON::ui
