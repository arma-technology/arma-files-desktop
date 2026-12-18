/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dxfreader.h"

#include <cmath>
#include <cstring>

namespace
{
const char BinarySentinel[] = "AutoCAD Binary DXF";
}

DxfReader::DxfReader(QByteArray data)
    : m_data(std::move(data))
{
    m_binary = m_data.size() >= 22 && std::memcmp(m_data.constData(), BinarySentinel, 18) == 0;
    if (m_binary) {
        m_pos = 22;
        // The first group is always "0 SECTION": a two-byte code gives 00 00,
        // a one-byte code (R12) the letter S at once.
        if (m_data.size() >= 24) {
            m_shortCodes = m_data.at(22) == 0 && m_data.at(23) != 0;
        }
    }
}

bool DxfReader::next()
{
    if (m_pushedBack) {
        m_pushedBack = false;
        return true;
    }
    return m_binary ? nextBinary() : nextText();
}

QString DxfReader::string() const
{
    if (m_numeric) {
        if (m_number == std::floor(m_number) && std::abs(m_number) < 1e15) {
            return QString::number(qint64(m_number));
        }
        return QString::number(m_number, 'g', 17);
    }
    const QByteArrayView bytes(m_value, m_length);
    QString raw = m_utf8 || !m_decoder ? QString::fromUtf8(bytes) : m_decoder->decode(bytes);
    if (raw.contains(QLatin1String("\\U+")) || raw.contains(QLatin1String("\\M+"))) {
        raw = DxfText::unescapeUnicode(raw);
    }
    return raw;
}

double DxfReader::toDouble() const
{
    if (m_numeric) {
        return m_number;
    }
    QByteArray text = QByteArray(m_value, m_length).trimmed();
    bool ok = false;
    double value = text.toDouble(&ok);
    if (!ok) {
        value = text.replace(',', '.').toDouble(&ok);
    }
    return ok ? value : 0;
}

int DxfReader::toInt() const
{
    if (m_numeric) {
        return int(m_number);
    }
    const QByteArray text = QByteArray(m_value, m_length).trimmed();
    bool ok = false;
    const qint64 value = text.toLongLong(&ok);
    if (ok) {
        return int(value);
    }
    return int(text.toDouble());
}

bool DxfReader::valueIs(const char *text) const
{
    const qsizetype size = qsizetype(std::strlen(text));
    return !m_numeric && m_length == size && std::memcmp(m_value, text, size) == 0;
}

void DxfReader::setCodePage(const QString &codePage, const QString &version)
{
    const int v = QStringView(version).mid(version.startsWith(QLatin1String("AC")) ? 2 : 0).toInt();
    if (v >= 1021) {
        m_utf8 = true;
        return;
    }
    const QString upper = codePage.toUpper();
    QString name;
    if (upper.startsWith(QLatin1String("ANSI_"))) {
        name = QStringLiteral("windows-") + upper.mid(5);
    } else if (upper.startsWith(QLatin1String("DOS"))) {
        name = QStringLiteral("IBM") + upper.mid(3);
    } else if (upper == QLatin1String("UTF8") || upper == QLatin1String("UTF-8")) {
        m_utf8 = true;
        return;
    }
    m_utf8 = false;
    m_decoder = std::make_shared<QStringDecoder>(name.isEmpty() ? "windows-1252" : name.toLatin1().constData());
    if (!m_decoder->isValid()) {
        m_decoder = std::make_shared<QStringDecoder>("windows-1252");
    }
    if (!m_decoder->isValid()) {
        m_decoder = std::make_shared<QStringDecoder>(QStringDecoder::Latin1);
    }
}

bool DxfReader::readLine()
{
    if (m_pos >= m_data.size()) {
        return false;
    }
    const char *start = m_data.constData() + m_pos;
    const char *end = static_cast<const char *>(std::memchr(start, '\n', m_data.size() - m_pos));
    qsizetype length = end ? end - start : m_data.size() - m_pos;
    m_pos += length + (end ? 1 : 0);
    if (length > 0 && start[length - 1] == '\r') {
        --length;
    }
    m_value = start;
    m_length = length;
    return true;
}

bool DxfReader::nextText()
{
    while (true) {
        if (!readLine()) {
            return false;
        }
        int c = 0;
        int sign = 1;
        bool any = false;
        bool garbage = false;
        for (qsizetype i = 0; i < m_length; ++i) {
            const char b = m_value[i];
            if (b == '-') {
                sign = -1;
            } else if (b >= '0' && b <= '9') {
                c = c * 10 + (b - '0');
                any = true;
            } else if (b != ' ' && b != '\t') {
                garbage = true;
                break;
            }
        }
        if (garbage) {
            // LibreDWG 0.14 sometimes read strings past their end and pieces of
            // other strings landed where a group code belongs. That is junk;
            // skip the line instead of rejecting the drawing.
            if (m_code >= 0) {
                continue;
            }
            m_failed = true;
            return false;
        }
        if (!any) {
            continue; // empty lines at the end of the file
        }
        m_code = sign * c;
        m_numeric = false;
        if (!readLine()) {
            return false;
        }
        // Names (object types, sections, layers) are sometimes written with
        // spaces around by older programs; in text spaces matter.
        if (m_code == 0 || m_code == 2 || m_code == 8 || m_code == 9) {
            while (m_length > 0 && *m_value == ' ') {
                ++m_value;
                --m_length;
            }
            while (m_length > 0 && (m_value[m_length - 1] == ' ' || m_value[m_length - 1] == '\t')) {
                --m_length;
            }
        }
        return true;
    }
}

bool DxfReader::nextBinary()
{
    const qsizetype size = m_data.size();
    const auto *data = reinterpret_cast<const unsigned char *>(m_data.constData());
    auto need = [&](qsizetype n) {
        if (m_pos + n > size) {
            m_failed = true;
            return false;
        }
        return true;
    };
    if (m_pos >= size) {
        return false;
    }
    if (m_shortCodes) {
        const int first = data[m_pos++];
        if (first == 255) {
            if (!need(2)) {
                return false;
            }
            m_code = data[m_pos] | (data[m_pos + 1] << 8);
            m_pos += 2;
        } else {
            m_code = first;
        }
    } else {
        if (!need(2)) {
            return false;
        }
        m_code = data[m_pos] | (data[m_pos + 1] << 8);
        m_pos += 2;
    }

    auto little = [&](int bytes) {
        quint64 v = 0;
        for (int i = 0; i < bytes; ++i) {
            v |= quint64(data[m_pos + i]) << (8 * i);
        }
        m_pos += bytes;
        return v;
    };

    switch (valueType(m_code)) {
    case ValueType::String: {
        m_numeric = false;
        const char *start = m_data.constData() + m_pos;
        const char *end = static_cast<const char *>(std::memchr(start, 0, size - m_pos));
        m_value = start;
        m_length = end ? end - start : size - m_pos;
        m_pos += m_length + (end ? 1 : 0);
        break;
    }
    case ValueType::Double: {
        if (!need(8)) {
            return false;
        }
        const quint64 bits = little(8);
        double value;
        std::memcpy(&value, &bits, 8);
        m_number = value;
        m_numeric = true;
        break;
    }
    case ValueType::Int16:
        if (!need(2)) {
            return false;
        }
        m_number = qint16(little(2));
        m_numeric = true;
        break;
    case ValueType::Int32:
        if (!need(4)) {
            return false;
        }
        m_number = qint32(little(4));
        m_numeric = true;
        break;
    case ValueType::Int64:
        if (!need(8)) {
            return false;
        }
        m_number = double(qint64(little(8)));
        m_numeric = true;
        break;
    case ValueType::Bool:
        if (!need(1)) {
            return false;
        }
        m_number = data[m_pos++];
        m_numeric = true;
        break;
    case ValueType::Binary: {
        if (!need(1)) {
            return false;
        }
        const int length = data[m_pos++];
        if (!need(length)) {
            return false;
        }
        m_numeric = false;
        m_value = m_data.constData() + m_pos;
        m_length = length;
        m_pos += length;
        break;
    }
    }
    return true;
}

DxfReader::ValueType DxfReader::valueType(int code)
{
    // DXF Reference, "Group Code Value Types".
    if (code >= 0 && code <= 9) {
        return ValueType::String;
    }
    if (code >= 10 && code <= 59) {
        return ValueType::Double;
    }
    if (code >= 60 && code <= 79) {
        return ValueType::Int16;
    }
    if (code >= 90 && code <= 99) {
        return ValueType::Int32;
    }
    if (code == 100 || code == 101 || code == 102 || code == 105) {
        return ValueType::String;
    }
    if (code >= 110 && code <= 149) {
        return ValueType::Double;
    }
    if (code >= 160 && code <= 169) {
        return ValueType::Int64;
    }
    if (code >= 170 && code <= 179) {
        return ValueType::Int16;
    }
    if (code >= 210 && code <= 239) {
        return ValueType::Double;
    }
    if (code >= 270 && code <= 289) {
        return ValueType::Int16;
    }
    if (code >= 290 && code <= 299) {
        return ValueType::Bool;
    }
    if (code >= 300 && code <= 309) {
        return ValueType::String;
    }
    if (code >= 310 && code <= 319) {
        return ValueType::Binary;
    }
    if (code >= 320 && code <= 369) {
        return ValueType::String;
    }
    if (code >= 370 && code <= 389) {
        return ValueType::Int16;
    }
    if (code >= 390 && code <= 399) {
        return ValueType::String;
    }
    if (code >= 400 && code <= 409) {
        return ValueType::Int16;
    }
    if (code >= 410 && code <= 419) {
        return ValueType::String;
    }
    if (code >= 420 && code <= 429) {
        return ValueType::Int32;
    }
    if (code >= 430 && code <= 439) {
        return ValueType::String;
    }
    if (code >= 440 && code <= 459) {
        return ValueType::Int32;
    }
    if (code >= 460 && code <= 469) {
        return ValueType::Double;
    }
    if (code >= 470 && code <= 481) {
        return ValueType::String;
    }
    if (code == 999 || (code >= 1000 && code <= 1003)) {
        return ValueType::String;
    }
    if (code == 1004) {
        return ValueType::Binary;
    }
    if (code >= 1005 && code <= 1009) {
        return ValueType::String;
    }
    if (code >= 1010 && code <= 1059) {
        return ValueType::Double;
    }
    if (code >= 1060 && code <= 1070) {
        return ValueType::Int16;
    }
    if (code == 1071) {
        return ValueType::Int32;
    }
    return ValueType::String;
}

QString DxfText::unescapeUnicode(const QString &raw)
{
    QString out;
    out.reserve(raw.size());
    qsizetype i = 0;
    while (i < raw.size()) {
        if (raw.mid(i, 3) == QLatin1String("\\U+") && i + 7 <= raw.size()) {
            bool ok = false;
            const int hex = raw.mid(i + 3, 4).toInt(&ok, 16);
            if (ok) {
                out.append(QChar(hex));
                i += 7;
                continue;
            }
        }
        if (raw.mid(i, 3) == QLatin1String("\\M+") && i + 8 <= raw.size()) {
            out.append(QLatin1Char('?'));
            i += 8;
            continue;
        }
        out.append(raw.at(i));
        ++i;
    }
    return out;
}

QString DxfText::specialCodes(const QString &text)
{
    if (!text.contains(QLatin1String("%%"))) {
        return text;
    }
    QString out;
    out.reserve(text.size());
    qsizetype i = 0;
    while (i < text.size()) {
        if (text.mid(i, 2) == QLatin1String("%%") && i + 2 < text.size()) {
            const QChar c = text.at(i + 2);
            switch (c.toLower().unicode()) {
            case 'c':
                out.append(QChar(0x00D8));
                break;
            case 'd':
                out.append(QChar(0x00B0));
                break;
            case 'p':
                out.append(QChar(0x00B1));
                break;
            case '%':
                out.append(QLatin1Char('%'));
                break;
            case 'u':
            case 'o':
            case 'k':
                break;
            default:
                if (c.isDigit()) {
                    qsizetype j = i + 2;
                    while (j < text.size() && j < i + 5 && text.at(j).isDigit()) {
                        ++j;
                    }
                    bool ok = false;
                    const int code = text.mid(i + 2, j - i - 2).toInt(&ok);
                    if (ok) {
                        out.append(QChar(code));
                    }
                    i = j;
                    continue;
                }
                out.append(QLatin1String("%%")).append(c);
            }
            i += 3;
            continue;
        }
        out.append(text.at(i));
        ++i;
    }
    return out;
}

QString DxfText::mtextPlain(const QString &raw)
{
    QString out;
    out.reserve(raw.size());
    const qsizetype n = raw.size();
    qsizetype i = 0;
    while (i < n) {
        const QChar c = raw.at(i);
        if (c == QLatin1Char('\\') && i + 1 < n) {
            const char16_t k = raw.at(i + 1).unicode();
            switch (k) {
            case 'P':
            case 'X':
            case 'N':
                out.append(QLatin1Char('\n'));
                i += 2;
                break;
            case '~':
                out.append(QLatin1Char(' '));
                i += 2;
                break;
            case '\\':
            case '{':
            case '}':
                out.append(QChar(k));
                i += 2;
                break;
            case 'L':
            case 'l':
            case 'O':
            case 'o':
            case 'K':
            case 'k':
                i += 2;
                break;
            case 'S': {
                qsizetype end = raw.indexOf(QLatin1Char(';'), i + 2);
                if (end < 0) {
                    end = n;
                }
                QString fraction = raw.mid(i + 2, end - i - 2);
                fraction.replace(QLatin1Char('^'), QLatin1Char('/')).replace(QLatin1Char('#'), QLatin1Char('/'));
                out.append(fraction.trimmed());
                i = end + 1;
                break;
            }
            case 'U':
                if (raw.mid(i, 3) == QLatin1String("\\U+") && i + 7 <= n) {
                    bool ok = false;
                    const int hex = raw.mid(i + 3, 4).toInt(&ok, 16);
                    if (ok) {
                        out.append(QChar(hex));
                    }
                    i += 7;
                } else {
                    i += 2;
                }
                break;
            case 'f':
            case 'F':
            case 'H':
            case 'h':
            case 'C':
            case 'c':
            case 'T':
            case 't':
            case 'Q':
            case 'q':
            case 'W':
            case 'w':
            case 'A':
            case 'a':
            case 'p': {
                const qsizetype end = raw.indexOf(QLatin1Char(';'), i + 2);
                i = end < 0 ? n : end + 1;
                break;
            }
            default:
                out.append(QChar(k));
                i += 2;
            }
        } else if (c == QLatin1Char('{') || c == QLatin1Char('}')) {
            ++i;
        } else if (c == QLatin1Char('^') && i + 1 < n) {
            // "^I" is a tab, "^J" a new line, "^ " the caret itself.
            switch (raw.at(i + 1).unicode()) {
            case 'I':
                out.append(QLatin1Char('\t'));
                break;
            case 'J':
            case 'M':
                out.append(QLatin1Char('\n'));
                break;
            case ' ':
                out.append(QLatin1Char('^'));
                break;
            default:
                break;
            }
            i += 2;
        } else {
            out.append(c);
            ++i;
        }
    }
    return specialCodes(out);
}
