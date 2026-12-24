/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetlayers.h"
#include "touchscroll.h"
#include "wrappedlist.h"

#include "sheetdocument.h"

#include <KLocalizedString>

#include <QHBoxLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QToolButton>
#include <QVBoxLayout>

namespace
{
QIcon swatch(QRgb color)
{
    QPixmap pixmap(14, 14);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setPen(QColor(0, 0, 0, 90));
    painter.setBrush(QColor::fromRgb(color));
    painter.drawRect(0, 0, 13, 13);
    return QIcon(pixmap);
}
}

SheetLayers::SheetLayers(SheetDocument *document, QWidget *parent)
    : QWidget(parent)
    , m_document(document)
    , m_filter(new QLineEdit(this))
    , m_list(new QListWidget(this))
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(4);

    m_filter->setPlaceholderText(i18nc("@info:placeholder", "Filter layers…"));
    m_filter->setClearButtonEnabled(true);
    layout->addWidget(m_filter);

    auto buttons = new QHBoxLayout;
    auto all = new QToolButton(this);
    all->setText(i18nc("@action:button all layers", "All"));
    all->setAutoRaise(true);
    connect(all, &QToolButton::clicked, this, [this]() {
        setAll(true);
    });
    auto none = new QToolButton(this);
    none->setText(i18nc("@action:button no layers", "None"));
    none->setAutoRaise(true);
    connect(none, &QToolButton::clicked, this, [this]() {
        setAll(false);
    });
    buttons->addWidget(all);
    buttons->addWidget(none);
    buttons->addStretch();
    layout->addLayout(buttons);

    m_list->setFrameShape(QFrame::NoFrame);
    TouchScroll::enable(m_list);
    WrappedListDelegate::enable(m_list);
    layout->addWidget(m_list, 1);

    fill();
    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &text) {
        for (int i = 0; i < m_list->count(); ++i) {
            QListWidgetItem *item = m_list->item(i);
            item->setHidden(!item->text().contains(text, Qt::CaseInsensitive));
        }
    });
    connect(m_list, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        if (m_filling) {
            return;
        }
        m_document->setLayerVisible(item->data(Qt::UserRole).toInt(), item->checkState() == Qt::Checked);
        Q_EMIT layersChanged();
    });
}

QSize SheetLayers::sizeHint() const
{
    return QSize(150, QWidget::sizeHint().height());
}

void SheetLayers::fill()
{
    m_filling = true;
    m_list->clear();
    const QList<SheetLayer> layers = m_document->layers();
    for (int i = 0; i < layers.size(); ++i) {
        auto item = new QListWidgetItem(swatch(layers.at(i).color), layers.at(i).name, m_list);
        item->setFlags(Qt::ItemIsEnabled | Qt::ItemIsUserCheckable);
        item->setCheckState(layers.at(i).visible ? Qt::Checked : Qt::Unchecked);
        item->setData(Qt::UserRole, i);
        item->setHidden(!m_filter->text().isEmpty() && !item->text().contains(m_filter->text(), Qt::CaseInsensitive));
    }
    m_filling = false;
}

void SheetLayers::setAll(bool visible)
{
    // With a filter only the layers in view change.
    m_filling = true;
    for (int i = 0; i < m_list->count(); ++i) {
        QListWidgetItem *item = m_list->item(i);
        if (item->isHidden()) {
            continue;
        }
        item->setCheckState(visible ? Qt::Checked : Qt::Unchecked);
        m_document->setLayerVisible(item->data(Qt::UserRole).toInt(), visible);
    }
    m_filling = false;
    Q_EMIT layersChanged();
}

#include "moc_sheetlayers.cpp"
