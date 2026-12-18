/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef DXF_READER_H
#define DXF_READER_H

#include <QByteArray>
#include <QString>
#include <QStringDecoder>

#include <memory>

/**
 * Stream of "group code – value" pairs of a DXF file, text or binary.
 * Values stay raw bytes until asked for: the code page ($DWGCODEPAGE) is in
 * the header, which has to be read with this same reader first.
 *
 * Ported from ARMA Files (viewer/cad/DxfReader.kt).
 */
class DxfReader
{
public:
    enum class ValueType {
        String,
        Double,
        Int16,
        Int32,
        Int64,
        Bool,
        Binary,
    };

    /** @p data is the whole file. */
    explicit DxfReader(QByteArray data);

    bool isBinary() const
    {
        return m_binary;
    }

    /** Goes to the next group; false at the end of the file or on an error. */
    bool next();

    /** The next next() returns the current group once more. */
    void pushBack()
    {
        m_pushedBack = true;
    }

    /** Set when the file is not DXF at all. */
    bool failed() const
    {
        return m_failed;
    }

    int code() const
    {
        return m_code;
    }

    QString string() const;
    double toDouble() const;
    int toInt() const;

    /** True if the current value is exactly @p text (no conversion). */
    bool valueIs(const char *text) const;

    /** Code page from $DWGCODEPAGE; since AutoCAD 2007 (AC1021) always UTF-8. */
    void setCodePage(const QString &codePage, const QString &version);

    static ValueType valueType(int code);

private:
    bool nextText();
    bool nextBinary();
    bool readLine();

    QByteArray m_data;
    qsizetype m_pos = 0;
    bool m_binary = false;
    /** Binary DXF before R13 has one-byte group codes. */
    bool m_shortCodes = false;
    bool m_pushedBack = false;
    bool m_failed = false;

    int m_code = -1;
    const char *m_value = nullptr;
    qsizetype m_length = 0;
    double m_number = 0;
    bool m_numeric = false;

    bool m_utf8 = true;
    std::shared_ptr<QStringDecoder> m_decoder;
};

/** Texts of DXF (%% codes, formatted MTEXT) as plain text. */
namespace DxfText
{
/** "\U+0105" → "ą". \M+ sequences (multi-byte code pages) become "?". */
QString unescapeUnicode(const QString &raw);

/** Control codes of single-line text: %%c → Ø, %%d → °, %%p → ±. */
QString specialCodes(const QString &text);

/** MTEXT without formatting: paragraphs as new lines, fractions as "1/2". */
QString mtextPlain(const QString &raw);
}

#endif
