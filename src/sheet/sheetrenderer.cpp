/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheetrenderer.h"

#include "sheetdocument.h"

#include <QMutex>
#include <QThread>
#include <QThreadPool>
#include <QWaitCondition>

#include <utility>

struct SheetRenderer::Shared {
    std::shared_ptr<SheetDocument> document;
    QMutex mutex;
    QWaitCondition wake;
    QList<Job> queue;
    /** Null once the renderer is gone; then the thread ends. */
    SheetRenderer *renderer = nullptr;
};

SheetRenderer::SheetRenderer(std::shared_ptr<SheetDocument> document, QObject *parent)
    : QObject(parent)
    , m_shared(std::make_shared<Shared>())
{
    m_shared->document = std::move(document);
    m_shared->renderer = this;
    m_thread = QThread::create([shared = m_shared]() {
        run(shared);
    });
    m_thread->setObjectName(QStringLiteral("SheetRenderer"));
    m_thread->start(QThread::LowPriority);
}

SheetRenderer::~SheetRenderer()
{
    {
        QMutexLocker locker(&m_shared->mutex);
        m_shared->renderer = nullptr;
        m_shared->queue.clear();
    }
    m_shared->wake.wakeAll();
    // An idle thread ends at once. One drawing a page is left to finish it;
    // the pool waits for it, also when the program ends.
    if (m_thread->wait(20)) {
        delete m_thread;
    } else {
        QThreadPool::globalInstance()->start([thread = m_thread]() {
            thread->wait();
            delete thread;
        });
    }
}

quint64 SheetRenderer::request(Job job)
{
    QMutexLocker locker(&m_shared->mutex);
    job.serial = m_nextSerial++;
    m_shared->queue.removeIf([&job](const Job &queued) {
        return queued.key == job.key;
    });
    m_shared->queue.append(job);
    m_shared->wake.wakeOne();
    return job.serial;
}

void SheetRenderer::cancel(const QString &prefix)
{
    QMutexLocker locker(&m_shared->mutex);
    m_shared->queue.removeIf([&prefix](const Job &queued) {
        return queued.key.startsWith(prefix);
    });
}

bool SheetRenderer::cancelJob(const QString &key)
{
    QMutexLocker locker(&m_shared->mutex);
    return m_shared->queue.removeIf([&key](const Job &queued) {
        return queued.key == key;
    }) > 0;
}

void SheetRenderer::run(const std::shared_ptr<Shared> &shared)
{
    while (true) {
        Job job;
        {
            QMutexLocker locker(&shared->mutex);
            while (shared->renderer && shared->queue.isEmpty()) {
                shared->wake.wait(&shared->mutex);
            }
            if (!shared->renderer) {
                return;
            }
            // Highest priority, newest first.
            int best = shared->queue.size() - 1;
            for (int i = shared->queue.size() - 1; i >= 0; --i) {
                if (shared->queue.at(i).priority > shared->queue.at(best).priority) {
                    best = i;
                }
            }
            job = shared->queue.takeAt(best);
        }
        const QImage image = shared->document->render(job.page, job.pageSize, job.clip);
        // Locked: the renderer cannot go away while it emits. The receivers
        // live in the main thread, so they only get an event here.
        QMutexLocker locker(&shared->mutex);
        if (!shared->renderer) {
            return;
        }
        Q_EMIT shared->renderer->rendered(job.key, job.serial, job.page, job.clip, job.pageSize, image);
    }
}

#include "moc_sheetrenderer.cpp"
