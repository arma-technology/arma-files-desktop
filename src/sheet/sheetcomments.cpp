/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetcomments.h"
#include "touchscroll.h"

#include <KLocalizedString>
#include <KMessageBox>
#include <KUser>

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScrollArea>
#include <QStandardPaths>
#include <QToolButton>
#include <QVBoxLayout>

QString sheetAuthor()
{
    const KUser user;
    const QString name = user.property(KUser::FullName).toString();
    return name.isEmpty() ? user.loginName() : name;
}

namespace
{
QToolButton *button(QWidget *parent, const QString &icon, const QString &text, const QString &toolTip, bool withText)
{
    auto b = new QToolButton(parent);
    b->setIcon(QIcon::fromTheme(icon));
    b->setText(text);
    b->setToolTip(toolTip);
    b->setAutoRaise(true);
    b->setToolButtonStyle(withText ? Qt::ToolButtonTextBesideIcon : Qt::ToolButtonIconOnly);
    return b;
}

/** Colours offered for outlining, as in ARMA Files. */
const QList<std::pair<QString, QRgb>> &rectangleColours()
{
    static const QList<std::pair<QString, QRgb>> colours = {
        {i18nc("@item:inlistbox colour", "Red"), qRgb(0xE5, 0x39, 0x35)},
        {i18nc("@item:inlistbox colour", "Orange"), qRgb(0xFB, 0x8C, 0x00)},
        {i18nc("@item:inlistbox colour", "Green"), qRgb(0x43, 0xA0, 0x47)},
        {i18nc("@item:inlistbox colour", "Blue"), qRgb(0x1E, 0x88, 0xE5)},
    };
    return colours;
}
}

SheetComments::SheetComments(SheetDocument *document, SheetView *view, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_view(view)
    , m_list(new QListWidget(this))
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);

    // Adding: by clicking the page.
    auto adding = new QHBoxLayout;
    adding->setSpacing(0);
    auto note = button(this, QStringLiteral("note"), QString(), i18nc("@info:tooltip", "Add a note: click the place on the page"), false);
    connect(note, &QToolButton::clicked, this, &SheetComments::addNoteRequested);
    auto rectangle = button(this, QStringLiteral("draw-rectangle"), QString(), i18nc("@info:tooltip", "Outline an area: click two corners"), false);
    connect(rectangle, &QToolButton::clicked, this, &SheetComments::addRectangleRequested);
    m_photo = button(this, QStringLiteral("insert-image"), QString(), i18nc("@info:tooltip", "Pin a photo: choose the picture, then click the place"), false);
    connect(m_photo, &QToolButton::clicked, this, &SheetComments::choosePhoto);
    adding->addWidget(note);
    adding->addWidget(rectangle);
    adding->addWidget(m_photo);
    adding->addStretch();
    layout->addLayout(adding);

    m_list->setFrameShape(QFrame::NoFrame);
    TouchScroll::enable(m_list);
    m_list->setWordWrap(true);
    m_list->setTextElideMode(Qt::ElideNone);
    m_list->setSpacing(2);
    layout->addWidget(m_list, 1);

    // Acting on the chosen comment.
    auto acting = new QHBoxLayout;
    acting->setSpacing(0);
    m_reply = button(this, QStringLiteral("mail-reply-sender"), QString(), i18nc("@info:tooltip", "Reply to the chosen comment"), false);
    connect(m_reply, &QToolButton::clicked, this, &SheetComments::replyToSelected);
    m_resolve = button(this, QStringLiteral("checkmark"), QString(), i18nc("@info:tooltip", "Mark the chosen comment done (or not)"), false);
    connect(m_resolve, &QToolButton::clicked, this, &SheetComments::toggleResolved);
    m_move = button(this, QStringLiteral("transform-move"), QString(), i18nc("@info:tooltip", "Move the chosen comment: click its new place"), false);
    connect(m_move, &QToolButton::clicked, this, [this]() {
        if (m_selected) {
            Q_EMIT moveRequested(m_selected->id);
        }
    });
    m_delete = button(this, QStringLiteral("edit-delete"), QString(), i18nc("@info:tooltip", "Delete the chosen comment"), false);
    connect(m_delete, &QToolButton::clicked, this, &SheetComments::deleteSelected);
    acting->addWidget(m_reply);
    acting->addWidget(m_resolve);
    acting->addWidget(m_move);
    acting->addStretch();
    acting->addWidget(m_delete);
    layout->addLayout(acting);

    connect(m_list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        const int index = item ? item->data(Qt::UserRole).toInt() : -1;
        if (index < 0 || index >= m_comments.size()) {
            m_selected.reset();
        } else {
            m_selected = m_comments.at(index);
            m_view->showRect(m_selected->page, m_selected->rect.adjusted(-20, -20, 20, 20));
        }
        updateButtons();
        m_view->viewport()->update();
    });
    connect(m_list, &QListWidget::itemActivated, this, [this]() {
        if (m_selected && m_selected->photo) {
            showPhoto();
        }
    });
    m_view->addOverlay(this);
    refresh();
}

SheetComments::~SheetComments()
{
    m_view->removeOverlay(this);
}

QSize SheetComments::sizeHint() const
{
    return QSize(150, QWidget::sizeHint().height());
}

void SheetComments::refresh()
{
    const int keep = m_selected ? m_selected->id : -1;
    m_comments = m_document->comments();
    const QSignalBlocker blocker(m_list);
    m_list->clear();

    // Threads: each comment, then its replies indented under it.
    QHash<int, int> indexOfId;
    for (int i = 0; i < m_comments.size(); ++i) {
        indexOfId.insert(m_comments.at(i).id, i);
    }
    auto rootOf = [&](int index) {
        int guard = 0;
        while (m_comments.at(index).replyTo >= 0 && indexOfId.contains(m_comments.at(index).replyTo) && guard++ < 50) {
            index = indexOfId.value(m_comments.at(index).replyTo);
        }
        return index;
    };
    QListWidgetItem *current = nullptr;
    auto addItem = [&](int index, bool reply) {
        const SheetComment &c = m_comments.at(index);
        QString line;
        if (reply) {
            line = QStringLiteral("↳ ") + (c.author.isEmpty() ? QString() : c.author + QStringLiteral(": ")) + c.text;
        } else {
            line = (c.resolved ? QStringLiteral("✓ ") : QString()) + c.type;
            if (!c.author.isEmpty()) {
                line += QStringLiteral(" · ") + c.author;
            }
            if (!c.text.isEmpty()) {
                line += QLatin1Char('\n') + c.text;
            }
        }
        if (!c.modified.isEmpty()) {
            line += QLatin1Char('\n') + c.modified;
        }
        auto item = new QListWidgetItem(line, m_list);
        item->setData(Qt::UserRole, index);
        item->setToolTip(i18nc("@info:tooltip page number", "Page %1", c.page + 1));
        if (reply) {
            QFont font = item->font();
            font.setPointSizeF(font.pointSizeF() * 0.92);
            item->setFont(font);
            item->setData(Qt::TextAlignmentRole, int(Qt::AlignLeft | Qt::AlignVCenter));
            item->setText(QStringLiteral("    ") + item->text().replace(QLatin1Char('\n'), QStringLiteral("\n    ")));
        }
        if (m_comments.at(rootOf(index)).resolved) {
            item->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
        }
        if (c.id == keep) {
            current = item;
        }
    };
    for (int i = 0; i < m_comments.size(); ++i) {
        if (m_comments.at(i).replyTo >= 0 && indexOfId.contains(m_comments.at(i).replyTo)) {
            continue;
        }
        addItem(i, false);
        for (int j = 0; j < m_comments.size(); ++j) {
            if (j != i && m_comments.at(j).replyTo >= 0 && rootOf(j) == i) {
                addItem(j, true);
            }
        }
    }
    if (m_list->count() == 0) {
        auto item = new QListWidgetItem(i18nc("@info", "No comments. Add one with the buttons above."), m_list);
        item->setFlags(Qt::NoItemFlags);
        item->setData(Qt::UserRole, -1);
    }
    m_selected.reset();
    if (current) {
        m_list->setCurrentItem(current);
        m_selected = m_comments.at(current->data(Qt::UserRole).toInt());
    }
    updateButtons();
    m_view->viewport()->update();
}

void SheetComments::updateButtons()
{
    const bool chosen = m_selected.has_value();
    const bool reply = chosen && m_selected->replyTo >= 0;
    m_reply->setEnabled(chosen);
    m_resolve->setEnabled(chosen && !reply);
    m_move->setEnabled(chosen && !reply);
    m_delete->setEnabled(chosen);
}

void SheetComments::deleteSelected()
{
    if (!m_selected) {
        return;
    }
    const QString what = m_selected->text.isEmpty() ? m_selected->type : m_selected->text.left(80);
    if (KMessageBox::warningContinueCancel(this,
                                           i18nc("@info", "Delete the comment \"%1\"?", what),
                                           i18nc("@title:window", "Delete Comment"),
                                           KStandardGuiItem::del())
        != KMessageBox::Continue) {
        return;
    }
    // Replies and done marks go with their comment, as in ARMA Files.
    if (m_document->deleteComment(m_selected->id)) {
        m_selected.reset();
        Q_EMIT documentChanged();
    } else {
        KMessageBox::error(this, i18nc("@info", "The comment could not be deleted."));
    }
}

void SheetComments::replyToSelected()
{
    if (!m_selected) {
        return;
    }
    // A reply to a reply joins the thread of its comment.
    int target = m_selected->id;
    for (int guard = 0; guard < 50; ++guard) {
        const auto it = std::find_if(m_comments.cbegin(), m_comments.cend(), [target](const SheetComment &c) {
            return c.id == target;
        });
        if (it == m_comments.cend() || it->replyTo < 0) {
            break;
        }
        target = it->replyTo;
    }
    bool ok = false;
    const QString text = QInputDialog::getMultiLineText(this, i18nc("@title:window", "Reply"), i18nc("@label:textbox", "Reply:"), QString(), &ok);
    if (!ok || text.trimmed().isEmpty()) {
        return;
    }
    if (m_document->addReply(target, text.trimmed(), sheetAuthor())) {
        Q_EMIT documentChanged();
    } else {
        KMessageBox::error(this, i18nc("@info", "The reply could not be added."));
    }
}

void SheetComments::toggleResolved()
{
    if (!m_selected) {
        return;
    }
    if (m_document->setResolved(m_selected->id, !m_selected->resolved, sheetAuthor())) {
        Q_EMIT documentChanged();
    } else {
        KMessageBox::error(this, i18nc("@info", "The comment could not be changed."));
    }
}

void SheetComments::choosePhoto()
{
    QStringList filters;
    for (const QByteArray &format : QImageReader::supportedImageFormats()) {
        filters.append(QStringLiteral("*.") + QString::fromLatin1(format));
    }
    const QString file = QFileDialog::getOpenFileName(this,
                                                      i18nc("@title:window", "Choose a Photo"),
                                                      QStandardPaths::writableLocation(QStandardPaths::PicturesLocation),
                                                      i18nc("@item:inlistbox file filter", "Pictures (%1)", filters.join(QLatin1Char(' '))));
    if (!file.isEmpty()) {
        Q_EMIT addPhotoRequested(file);
    }
}

void SheetComments::showPhoto()
{
    // The picture as it lies in the document, sharp enough to look at.
    const QSizeF page = m_document->pageSizes().value(m_selected->page);
    const QRectF rect = m_selected->rect;
    if (rect.isEmpty() || page.isEmpty()) {
        return;
    }
    const qreal scale = 1200 / std::max(rect.width(), rect.height());
    const QSize pageSize((page * scale).toSize());
    const QRect clip(QPointF(rect.topLeft() * scale).toPoint(), QSizeF(rect.size() * scale).toSize());
    const QImage image = m_document->render(m_selected->page, pageSize, clip);
    QDialog dialog(this);
    dialog.setWindowTitle(m_selected->text.isEmpty() ? i18nc("@title:window", "Photo") : m_selected->text);
    auto layout = new QVBoxLayout(&dialog);
    auto label = new QLabel(&dialog);
    label->setPixmap(QPixmap::fromImage(image).scaled(QSize(900, 700), Qt::KeepAspectRatio, Qt::SmoothTransformation));
    layout->addWidget(label);
    if (!m_selected->text.isEmpty()) {
        layout->addWidget(new QLabel(m_selected->text, &dialog));
    }
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.exec();
}

void SheetComments::paintOverlay(QPainter &painter, const SheetView &view)
{
    if (!m_selected) {
        return;
    }
    const qreal unit = view.screenPerUnit(m_selected->page);
    const QRectF rect(view.toScreen(m_selected->page, m_selected->rect.topLeft()), m_selected->rect.size() * unit);
    painter.setPen(QPen(QColor(0x29, 0x62, 0xFF), 3));
    painter.setBrush(QColor(0x29, 0x62, 0xFF, 30));
    painter.drawRoundedRect(rect.adjusted(-6, -6, 6, 6), 4, 4);
}

SheetClickTool::SheetClickTool(SheetView *view, QSizeF marker, Action act, std::function<void(bool)> done)
    : m_view(view)
    , m_marker(marker)
    , m_act(std::move(act))
    , m_done(std::move(done))
{
}

void SheetClickTool::paintOverlay(QPainter &painter, const SheetView &view)
{
    Q_UNUSED(view)
    // Where the thing will stand.
    painter.setPen(QPen(QColor(0xE6, 0xA0, 0x00), 2));
    painter.setBrush(QColor(0xFF, 0xD1, 0x00, 120));
    painter.drawRect(QRectF(m_position - QPointF(m_marker.width() / 2, m_marker.height() / 2), m_marker));
}

void SheetClickTool::hover(QPointF position, Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers)
    m_position = position;
}

void SheetClickTool::click(QPointF position, Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers)
    const int page = m_view->pageAtScreen(position);
    const bool changed = m_act(page, m_view->toPage(page, position));
    // Last: the callback may detach this tool.
    m_done(changed);
}

bool SheetClickTool::key(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        m_done(false);
        return true;
    }
    return false;
}

SheetRectangleTool::SheetRectangleTool(SheetDocument *document, SheetView *view, std::function<void(bool)> done)
    : m_document(document)
    , m_view(view)
    , m_done(std::move(done))
{
}

void SheetRectangleTool::paintOverlay(QPainter &painter, const SheetView &view)
{
    painter.setPen(QPen(QColor(0xE5, 0x39, 0x35), 2, Qt::DashLine));
    painter.setBrush(Qt::NoBrush);
    if (m_first) {
        const QPointF a = view.toScreen(m_first->first, m_first->second);
        painter.drawRect(QRectF(a, m_position).normalized());
    } else {
        painter.drawLine(m_position - QPointF(10, 0), m_position + QPointF(10, 0));
        painter.drawLine(m_position - QPointF(0, 10), m_position + QPointF(0, 10));
    }
}

void SheetRectangleTool::hover(QPointF position, Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers)
    m_position = position;
}

void SheetRectangleTool::click(QPointF position, Qt::KeyboardModifiers modifiers)
{
    Q_UNUSED(modifiers)
    const int page = m_first ? m_first->first : m_view->pageAtScreen(position);
    const QPointF point = m_view->toPage(page, position);
    if (!m_first) {
        m_first = std::make_pair(page, point);
        return;
    }
    const QRectF area = QRectF(m_first->second, point).normalized();
    m_first.reset();

    QDialog dialog(m_view);
    dialog.setWindowTitle(i18nc("@title:window", "Outline"));
    auto form = new QFormLayout(&dialog);
    auto colour = new QComboBox(&dialog);
    for (const auto &[name, rgb] : rectangleColours()) {
        QPixmap swatch(14, 14);
        swatch.fill(QColor::fromRgb(rgb));
        colour->addItem(QIcon(swatch), name, QVariant::fromValue(uint(rgb)));
    }
    auto text = new QLineEdit(&dialog);
    text->setPlaceholderText(i18nc("@info:placeholder", "optional"));
    form->addRow(i18nc("@label:listbox", "Colour:"), colour);
    form->addRow(i18nc("@label:textbox", "Text:"), text);
    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    text->setFocus();
    bool added = false;
    if (dialog.exec() == QDialog::Accepted && area.width() > 0 && area.height() > 0) {
        added = m_document->addRectangle(page, area, QRgb(colour->currentData().toUInt()), text->text().trimmed(), sheetAuthor());
        if (!added) {
            KMessageBox::error(m_view, i18nc("@info", "The outline could not be added."));
        }
    }
    // Last: the callback may detach this tool.
    m_done(added);
}

bool SheetRectangleTool::key(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Escape) {
        if (m_first) {
            m_first.reset();
        } else {
            m_done(false);
        }
        return true;
    }
    return false;
}

#include "moc_sheetcomments.cpp"
