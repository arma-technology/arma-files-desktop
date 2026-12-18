/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_RENDERER_H
#define SHEET_RENDERER_H

#include <QImage>
#include <QList>
#include <QMutex>
#include <QObject>
#include <QRect>
#include <QWaitCondition>

class QThread;
class SheetDocument;

/**
 * Renders pages on a background thread. A request replaces an older one with
 * the same key, so fast zooming does not queue up renders nobody will see.
 * Higher priority requests go first, the newest first among equals.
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

    explicit SheetRenderer(SheetDocument *document, QObject *parent = nullptr);
    ~SheetRenderer() override;

    /** Queues @p job and returns its serial number. */
    quint64 request(Job job);

    /** Drops queued jobs whose key starts with @p prefix. */
    void cancel(const QString &prefix);

Q_SIGNALS:
    void rendered(const QString &key, quint64 serial, int page, const QRect &clip, const QSize &pageSize, const QImage &image);

private:
    void run();

    SheetDocument *m_document;
    QThread *m_thread;
    QMutex m_mutex;
    QWaitCondition m_wake;
    QList<Job> m_queue;
    quint64 m_nextSerial = 1;
    bool m_stop = false;
};

#endif
