/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CACHE_DIR_H
#define CACHE_DIR_H

#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QStandardPaths>

#include <mutex>

/**
 * Template of a QTemporaryDir for files as large as the opened document.
 * They go to the disk cache: /tmp is memory on many systems.
 */
inline QString cacheDirTemplate()
{
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    static std::once_flag cleaned;
    std::call_once(cleaned, [&cache]() {
        QDir().mkpath(cache);
        // Left by a program killed while it used them.
        const QDateTime old = QDateTime::currentDateTime().addDays(-1);
        const QFileInfoList left = QDir(cache).entryInfoList({QStringLiteral("arma-tmp-*")}, QDir::Dirs | QDir::NoSymLinks);
        for (const QFileInfo &directory : left) {
            if (directory.lastModified() < old) {
                QDir(directory.filePath()).removeRecursively();
            }
        }
    });
    return cache + QStringLiteral("/arma-tmp-XXXXXX");
}

#endif
