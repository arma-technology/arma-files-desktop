/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "wrappedlist.h"

#include <QApplication>
#include <QListView>
#include <QTextBoundaryFinder>

namespace
{
constexpr QChar BreakHere(0x200B); // zero width space
constexpr int LevelIndent = 12;
}

WrappedListDelegate::WrappedListDelegate(QListView *list)
    : QStyledItemDelegate(list)
    , m_list(list)
{
}

void WrappedListDelegate::enable(QListView *list)
{
    list->setItemDelegate(new WrappedListDelegate(list));
    list->setWordWrap(true); // also lays the list out again when its width changes
    list->setUniformItemSizes(false);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
}

QString WrappedListDelegate::breakable(const QString &text, const QFontMetrics &metrics, int width)
{
    QString result;
    QString part;
    auto finishPart = [&]() {
        if (metrics.horizontalAdvance(part) <= width) {
            result += part;
        } else {
            // Surrogate pairs and combining marks stay together.
            QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, part);
            for (int from = 0, to = finder.toNextBoundary(); to > from; from = to, to = finder.toNextBoundary()) {
                result += QStringView(part).mid(from, to - from);
                result += BreakHere;
            }
        }
        part.clear();
    };
    for (const QChar c : text) {
        part += c;
        if (c.isSpace()) {
            finishPart();
        } else if (QStringLiteral("_-/\\.|$:,;").contains(c)) {
            finishPart();
            result += BreakHere;
        }
    }
    finishPart();
    return result;
}

int WrappedListDelegate::prepare(QStyleOptionViewItem &option, const QModelIndex &index) const
{
    initStyleOption(&option, index);
    option.features |= QStyleOptionViewItem::WrapText;
    option.textElideMode = Qt::ElideNone;
    if (const int level = index.data(LevelRole).toInt(); level > 0) {
        // An empty picture before the text moves all of its lines.
        option.features |= QStyleOptionViewItem::HasDecoration;
        option.decorationSize = QSize(level * LevelIndent, 1);
    }
    const QStyle *style = option.widget ? option.widget->style() : QApplication::style();
    const int margin = style->pixelMetric(QStyle::PM_FocusFrameHMargin, &option, option.widget) + 1;
    const int width = std::max(1, style->subElementRect(QStyle::SE_ItemViewItemText, &option, option.widget).width() - 2 * margin);
    option.text = breakable(option.text, option.fontMetrics, width);
    return width;
}

QSize WrappedListDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    QStyleOptionViewItem prepared(option);
    const int listWidth = m_list->viewport()->width() - 2 * m_list->spacing();
    // High enough for any text, so the style does not squeeze it.
    prepared.rect = QRect(0, 0, listWidth, 10000);
    const int width = prepare(prepared, index);

    const QStyle *style = option.widget ? option.widget->style() : QApplication::style();
    auto lineHeight = [&]() {
        return style->sizeFromContents(QStyle::CT_ItemViewItem, &prepared, QSize(), option.widget).height();
    };
    const int fontHeight = prepared.fontMetrics.height();
    const int textHeight = prepared.fontMetrics.boundingRect(QRect(0, 0, width, 10000), Qt::TextWordWrap, prepared.text).height();
    // A single line with the box and the picture, then what the style adds around the text alone.
    prepared.features &= ~QStyleOptionViewItem::WrapText;
    prepared.text = QStringLiteral("X");
    const int whole = lineHeight();
    prepared.features &= ~(QStyleOptionViewItem::HasDecoration | QStyleOptionViewItem::HasCheckIndicator);
    const int around = std::max(0, lineHeight() - fontHeight);
    return QSize(listWidth, std::max(whole, textHeight + around));
}

void WrappedListDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    QStyleOptionViewItem prepared(option);
    prepare(prepared, index);
    const QStyle *style = option.widget ? option.widget->style() : QApplication::style();
    style->drawControl(QStyle::CE_ItemViewItem, &prepared, painter, option.widget);
}

#include "moc_wrappedlist.cpp"
