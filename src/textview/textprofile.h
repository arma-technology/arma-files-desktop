/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef TEXT_PROFILE_H
#define TEXT_PROFILE_H

#include <QList>
#include <QString>
#include <QStringDecoder>

/**
 * What kind of text a file is: label, way of showing it and whether an
 * outline is worth computing. Ported from ARMA Files (viewer/text).
 */
struct TextProfile {
    enum class Kind {
        Markdown,
        Code,
        Data,
        Plain,
    };

    QString label;
    Kind kind = Kind::Plain;
    bool code = false;

    bool outlineable() const
    {
        return kind == Kind::Markdown || code;
    }

    /**
     * Whether a file is worth opening as text: by MIME type and by name —
     * the MIME type alone is not enough, network places often do not give it.
     */
    static bool isTextFile(const QString &fileName, const QString &mimeType);

    static TextProfile of(const QString &fileName);
};

/** Outline entry: a Markdown heading or a declaration in code. */
struct OutlineEntry {
    QString title;
    int line = 0;
    int level = 1;
};

namespace TextOutline
{
QList<OutlineEntry> of(const QString &text, const TextProfile &profile, int limit = 300);
}

/** A text file read for showing. */
struct TextDocument {
    QString text;
    QString encoding;
    bool truncated = false;
    qint64 totalBytes = 0;
    int lineCount = 0;
};

/**
 * Reading text files: the encoding is recognised and binary files are
 * refused. Files from Polish Windows are often in CP1250 and read as UTF-8
 * look like a row of question marks.
 */
namespace TextReader
{
/** Beyond this only the beginning is read — the rest does not fit on screen anyway. */
constexpr qint64 DefaultLimit = 4 * 1024 * 1024;

/** A binary file has a zero byte; UTF-16 files too, so the byte order mark is checked first. */
bool looksBinary(const QByteArray &bytes);

/** Byte order mark, strict UTF-8, then CP1250. */
QString decode(const QByteArray &bytes, QString *encoding);

/**
 * Removes a character cut in half at the end of @p bytes, which are the
 * beginning of a longer file: half a letter would make valid UTF-8 look like
 * another encoding.
 */
void dropCutCharacter(QByteArray *bytes);

/**
 * Recognises the encoding as decode() does, but from the whole file however
 * large, piece by piece: an editor writes the file in this encoding, so the
 * beginning alone is not enough.
 * @return False with @p error set if the file is not text or cannot be read.
 */
bool detectEncoding(const QString &fileName, QString *encoding, QString *error);

/** @return False with @p error set if the file is not text or cannot be read. */
bool readFile(const QString &fileName, TextDocument *document, QString *error, qint64 limit = DefaultLimit);
}

#endif
