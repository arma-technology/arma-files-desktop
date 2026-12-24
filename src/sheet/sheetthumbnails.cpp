/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetthumbnails.h"
#include "touchscroll.h"
#include "wrappedlist.h"

#include "sheetdocument.h"
#include "sheetrenderer.h"

#include <QPainter>
#include <QScrollBar>
#include <QStyle>
#include <QSet>

namespace
{
constexpr int PictureBox = 96;
}

SheetThumbnails::SheetThumbnails(SheetDocument *document, SheetRenderer *renderer, QWidget *parent)
    : QListWidget(parent)
    , m_document(document)
    , m_renderer(renderer)
    , m_pageSizes(document->pageSizes())
{
    TouchScroll::enable(this);
    setViewMode(QListView::IconMode);
    setFlow(QListView::TopToBottom);
    setWrapping(false);
    setMovement(QListView::Static);
    setResizeMode(QListView::Adjust);
    setIconSize(QSize(PictureBox, PictureBox));
    setSpacing(6);
    setUniformItemSizes(true);
    setWordWrap(true);
    setTextElideMode(Qt::ElideNone);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSelectionMode(QAbstractItemView::SingleSelection);

    QPixmap blank(QSize(PictureBox, PictureBox));
    blank.fill(Qt::transparent);
    for (int page = 0; page < m_pageSizes.size(); ++page) {
        auto item = new QListWidgetItem(QIcon(blank), document->pageLabel(page), this);
        item->setTextAlignment(Qt::AlignHCenter);
    }

    connect(this, &QListWidget::currentRowChanged, this, [this](int row) {
        if (!m_settingCurrent && row >= 0) {
            Q_EMIT pageActivated(row);
        }
    });
    connect(verticalScrollBar(), &QScrollBar::valueChanged, this, &SheetThumbnails::requestVisible);
    connect(m_renderer, &SheetRenderer::rendered, this, &SheetThumbnails::slotRendered);
}

void SheetThumbnails::setCurrentPage(int page)
{
    m_settingCurrent = true;
    setCurrentRow(page);
    scrollToItem(item(page));
    m_settingCurrent = false;
}

QSize SheetThumbnails::sizeHint() const
{
    // One column of pictures with a little air and the scroll bar.
    const int scrollBar = style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, this);
    return QSize(PictureBox + 4 * spacing() + scrollBar + 2 * frameWidth(), QListWidget::sizeHint().height());
}

void SheetThumbnails::contentChanged()
{
    m_renderer->cancel(QStringLiteral("t"));
    m_pending.clear();
    m_done.clear();
    requestVisible();
}

void SheetThumbnails::showEvent(QShowEvent *event)
{
    QListWidget::showEvent(event);
    requestVisible();
}

void SheetThumbnails::resizeEvent(QResizeEvent *event)
{
    QListWidget::resizeEvent(event);
    // Items as wide as the panel, so the pictures stand in the middle.
    const int itemWidth = std::max(viewport()->width() - 2 * spacing(), PictureBox);
    if (count() > 0 && item(0)->sizeHint().width() != itemWidth) {
        // Long labels go on in the next line; all items are as high as the highest.
        const int textWidth = itemWidth - 2 * (style()->pixelMetric(QStyle::PM_FocusFrameHMargin, nullptr, this) + 1);
        int textHeight = fontMetrics().height();
        for (int page = 0; page < count(); ++page) {
            const QString label = WrappedListDelegate::breakable(m_document->pageLabel(page), fontMetrics(), textWidth);
            item(page)->setText(label);
            if (fontMetrics().horizontalAdvance(label) > textWidth) {
                textHeight = std::max(textHeight, fontMetrics().boundingRect(QRect(0, 0, textWidth, 10000), Qt::TextWordWrap, label).height());
            }
        }
        const QSize itemSize(itemWidth, PictureBox + textHeight + 2 * spacing());
        for (int page = 0; page < count(); ++page) {
            item(page)->setSizeHint(itemSize);
        }
    }
    requestVisible();
}

QSize SheetThumbnails::pictureSize(int page) const
{
    const QSizeF size = m_pageSizes.at(page);
    const qreal scale = PictureBox / std::max(size.width(), size.height());
    return QSize(std::max(1, qRound(size.width() * scale)), std::max(1, qRound(size.height() * scale)));
}

void SheetThumbnails::requestVisible()
{
    if (!isVisible()) {
        return;
    }
    const QRect view = viewport()->rect();
    const qreal dpr = devicePixelRatioF();
    for (int page = 0; page < count(); ++page) {
        if (m_done.contains(page)) {
            continue;
        }
        const QString key = QStringLiteral("t%1").arg(page);
        const QRect rect = visualItemRect(item(page));
        // A few pages ahead, so scrolling shows them ready.
        if (!rect.intersects(view.adjusted(0, -view.height(), 0, view.height()))) {
            // Scrolled away before its turn came.
            if (m_pending.contains(page) && m_renderer->cancelJob(key)) {
                m_pending.remove(page);
            }
            continue;
        }
        if (m_pending.contains(page)) {
            continue;
        }
        const quint64 serial = m_renderer->request({key, 0, SheetRenderer::Thumbnail, page, pictureSize(page) * dpr, QRect()});
        m_pending.insert(page, serial);
    }
}

void SheetThumbnails::slotRendered(const QString &key, quint64 serial, int page, const QRect &clip, const QSize &pageSize, const QImage &image)
{
    Q_UNUSED(clip)
    Q_UNUSED(pageSize)
    if (!key.startsWith(QLatin1Char('t')) || m_pending.value(page) != serial) {
        return;
    }
    m_pending.remove(page);
    m_done.insert(page);
    if (image.isNull()) {
        return;
    }

    const qreal dpr = devicePixelRatioF();
    QPixmap picture(QSize(PictureBox, PictureBox) * dpr);
    picture.setDevicePixelRatio(dpr);
    picture.fill(Qt::transparent);
    QPainter painter(&picture);
    const QSize size = pictureSize(page);
    const QRect target(QPoint((PictureBox - size.width()) / 2, (PictureBox - size.height()) / 2), size);
    painter.fillRect(target.adjusted(1, 1, 1, 1), QColor(0, 0, 0, 60));
    painter.drawImage(target, image);
    painter.setPen(QColor(0, 0, 0, 70));
    painter.drawRect(target.adjusted(0, 0, -1, -1));
    painter.end();
    // The same picture when selected: the selection colours the background,
    // not the page itself.
    QIcon icon;
    icon.addPixmap(picture, QIcon::Normal);
    icon.addPixmap(picture, QIcon::Selected);
    item(page)->setIcon(icon);
}

#include "moc_sheetthumbnails.cpp"
