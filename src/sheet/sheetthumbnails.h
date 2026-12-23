/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_THUMBNAILS_H
#define SHEET_THUMBNAILS_H

#include <QHash>
#include <QListWidget>
#include <QSet>

class SheetDocument;
class SheetRenderer;

/**
 * Small pictures of the pages. Shown in the left panel of the window while
 * a document tab is active; pictures are rendered only for visible pages.
 */
class SheetThumbnails : public QListWidget
{
    Q_OBJECT

public:
    SheetThumbnails(SheetDocument *document, SheetRenderer *renderer, QWidget *parent = nullptr);

    QSize sizeHint() const override;

    /** What the document draws changed: the pictures are made again as they come into view. */
    void contentChanged();

public Q_SLOTS:
    void setCurrentPage(int page);

Q_SIGNALS:
    void pageActivated(int page);

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void requestVisible();
    void slotRendered(const QString &key, quint64 serial, int page, const QRect &clip, const QSize &pageSize, const QImage &image);
    QSize pictureSize(int page) const;

    SheetDocument *m_document;
    SheetRenderer *m_renderer;
    QList<QSizeF> m_pageSizes;
    QHash<int, quint64> m_pending;
    QSet<int> m_done;
    bool m_settingCurrent = false;
};

#endif
