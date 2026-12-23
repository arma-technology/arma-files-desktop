/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_RENDERER_H
#define SHEET_RENDERER_H

#include <QImage>
#include <QList>
#include <QObject>
#include <QRect>
#include <QSize>

#include <memory>

class QThread;
class SheetDocument;

/**
 * Renders pages on a background thread. A request replaces an older one with
 * the same key, so fast zooming does not queue up renders nobody will see.
 * Higher priority requests go first, the newest first among equals.
 *
 * The thread shares the ownership of the document, so deleting the renderer
 * does not wait for a page being drawn: the thread finishes it and goes.
 */
class SheetRenderer : public QObject
{
    Q_OBJECT

public:
    enum Priority {
        Thumbnail = 0,
        Page = 1,
        Detail = 2,
    };

    struct Job {
        QString key;
        quint64 serial = 0;
        int priority = Page;
        int page = 0;
        QSize pageSize;
        QRect clip;
    };

    explicit SheetRenderer(std::shared_ptr<SheetDocument> document, QObject *parent = nullptr);
    ~SheetRenderer() override;

    /** Queues @p job and returns its serial number. */
    quint64 request(Job job);

    /** Drops queued jobs whose key starts with @p prefix. */
    void cancel(const QString &prefix);

    /** Drops the queued job @p key. @return False if it is not in the queue (any more). */
    bool cancelJob(const QString &key);

Q_SIGNALS:
    void rendered(const QString &key, quint64 serial, int page, const QRect &clip, const QSize &pageSize, const QImage &image);

private:
    struct Shared;
    static void run(const std::shared_ptr<Shared> &shared);

    std::shared_ptr<Shared> m_shared;
    QThread *m_thread;
    quint64 m_nextSerial = 1;
};

#endif
