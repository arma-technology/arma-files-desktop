/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef WRAPPED_LIST_H
#define WRAPPED_LIST_H

#include <QStyledItemDelegate>

class QListView;

/**
 * Long texts of a list in a side panel go on in the next line instead of
 * being cut. Names without spaces ("E_LIGHTING_GROUND-FLOOR") break after
 * their separators, and anywhere if a part is still wider than the panel.
 */
class WrappedListDelegate : public QStyledItemDelegate
{
    Q_OBJECT

public:
    /** The item's level (int, from 0): all of its lines are indented. */
    static constexpr int LevelRole = Qt::UserRole + 100;

    static void enable(QListView *list);

    /** @p text with invisible places to break, so that it fits in @p width. */
    static QString breakable(const QString &text, const QFontMetrics &metrics, int width);

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
    void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;

private:
    explicit WrappedListDelegate(QListView *list);

    /** Fills @p option for @p index and returns the width there is for the text. */
    int prepare(QStyleOptionViewItem &option, const QModelIndex &index) const;

    QListView *m_list;
};

#endif
