/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetrenderer.h"

#include "sheetdocument.h"

#include <QThread>

SheetRenderer::SheetRenderer(SheetDocument *document, QObject *parent)
    : QObject(parent)
    , m_document(document)
    , m_thread(QThread::create([this]() {
        run();
    }))
{
    m_thread->setObjectName(QStringLiteral("SheetRenderer"));
    m_thread->start(QThread::LowPriority);
}

SheetRenderer::~SheetRenderer()
{
    {
        QMutexLocker locker(&m_mutex);
        m_stop = true;
        m_queue.clear();
    }
    m_wake.wakeAll();
    m_thread->wait();
    delete m_thread;
}

quint64 SheetRenderer::request(Job job)
{
    QMutexLocker locker(&m_mutex);
    job.serial = m_nextSerial++;
    m_queue.removeIf([&job](const Job &queued) {
        return queued.key == job.key;
    });
    m_queue.append(job);
    m_wake.wakeOne();
    return job.serial;
}

void SheetRenderer::cancel(const QString &prefix)
{
    QMutexLocker locker(&m_mutex);
    m_queue.removeIf([&prefix](const Job &queued) {
        return queued.key.startsWith(prefix);
    });
}

void SheetRenderer::run()
{
    while (true) {
        Job job;
        {
            QMutexLocker locker(&m_mutex);
            while (!m_stop && m_queue.isEmpty()) {
                m_wake.wait(&m_mutex);
            }
            if (m_stop) {
                return;
            }
            // Highest priority, newest first.
            int best = m_queue.size() - 1;
            for (int i = m_queue.size() - 1; i >= 0; --i) {
                if (m_queue.at(i).priority > m_queue.at(best).priority) {
                    best = i;
                }
            }
            job = m_queue.takeAt(best);
        }
        const QImage image = m_document->render(job.page, job.pageSize, job.clip);
        Q_EMIT rendered(job.key, job.serial, job.page, job.clip, job.pageSize, image);
    }
}

#include "moc_sheetrenderer.cpp"
