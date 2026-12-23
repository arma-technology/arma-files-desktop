/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "workbook.h"
#include "textprofile.h"

#include <KLocalizedString>
#include <KZip>

#include <QDateTime>
#include <QFile>
#include <QHash>
#include <QRegularExpression>
#include <QTimeZone>
#include <QXmlStreamReader>

#include <cmath>
#include <memory>

QString Workbook::columnName(int index)
{
    QString name;
    int n = index + 1;
    while (n > 0) {
        const int rest = (n - 1) % 26;
        name.prepend(QLatin1Char(char('A' + rest)));
        n = (n - 1) / 26;
    }
    return name;
}

bool Workbook::isSpreadsheet(const QString &fileName, const QString &mimeType)
{
    const QString name = fileName.toLower();
    return mimeType == QLatin1String("application/vnd.openxmlformats-officedocument.spreadsheetml.sheet") || mimeType == QLatin1String("text/csv")
        || mimeType == QLatin1String("text/tab-separated-values") || name.endsWith(QLatin1String(".xlsx")) || name.endsWith(QLatin1String(".csv"))
        || name.endsWith(QLatin1String(".tsv"));
}

bool Workbook::readFile(const QString &fileName, const QString &mimeType, Workbook *book, QString *error)
{
    const QString name = fileName.mid(fileName.lastIndexOf(QLatin1Char('/')) + 1);
    if (mimeType.contains(QLatin1String("spreadsheetml")) || name.endsWith(QLatin1String(".xlsx"), Qt::CaseInsensitive)) {
        return XlsxReader::readFile(fileName, book, error);
    }
    // At most this much from the beginning: an export from a database can have
    // hundreds of megabytes, and all of the text goes to memory as cells.
    constexpr qint64 maxBytes = 32 * 1024 * 1024;
    QFile file(fileName);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = i18nc("@info", "The file cannot be read.");
        return false;
    }
    QByteArray bytes = file.read(maxBytes);
    const bool cut = file.size() > bytes.size();
    if (cut) {
        // Ends at the last full line, without half a row or half a character.
        const qsizetype end = bytes.lastIndexOf('\n');
        if (end > 0) {
            bytes.truncate(end + 1);
        } else {
            TextReader::dropCutCharacter(&bytes);
        }
    }
    if (TextReader::looksBinary(bytes)) {
        *error = i18nc("@info", "The file is not text.");
        return false;
    }
    *book = CsvReader::read(bytes, name);
    book->truncated = book->truncated || cut;
    return true;
}

// ---------------------------------------------------------------------------

namespace
{
int countOutsideQuotes(const QString &line, QChar delimiter)
{
    bool quoted = false;
    int count = 0;
    for (const QChar ch : line) {
        if (ch == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (ch == delimiter && !quoted) {
            ++count;
        }
    }
    return count;
}
}

QChar CsvReader::guessDelimiter(const QString &text)
{
    QStringList sample;
    for (const QStringView line : QStringTokenizer(text, QLatin1Char('\n'))) {
        if (!line.trimmed().isEmpty()) {
            sample.append(line.toString());
            if (sample.size() == 20) {
                break;
            }
        }
    }
    if (sample.isEmpty()) {
        return QLatin1Char(',');
    }
    // The winner divides the rows into the same number of fields (more than one).
    QChar best = QLatin1Char(';');
    int bestScore = -1;
    for (const QChar candidate : {QLatin1Char(';'), QLatin1Char(','), QLatin1Char('\t'), QLatin1Char('|')}) {
        QHash<int, int> frequency;
        for (const QString &line : std::as_const(sample)) {
            ++frequency[countOutsideQuotes(line, candidate)];
        }
        int commonCount = 0;
        int commonValue = 0;
        for (auto it = frequency.cbegin(); it != frequency.cend(); ++it) {
            if (it.value() > commonCount || (it.value() == commonCount && it.key() > commonValue)) {
                commonCount = it.value();
                commonValue = it.key();
            }
        }
        const int score = commonValue == 0 ? 0 : commonCount * 100 + commonValue;
        if (score > bestScore) {
            bestScore = score;
            best = candidate;
        }
    }
    return best;
}

bool CsvReader::looksNumeric(const QString &value)
{
    static const QRegularExpression number(QStringLiteral("^[-+]?(\\d{1,3}([ \\x{00A0}.,]\\d{3})*|\\d+)([.,]\\d+)?\\s?%?$"));
    return value.size() < 30 && number.match(value.trimmed()).hasMatch();
}

QList<QList<WorkbookCell>> CsvReader::parse(const QString &text, QChar delimiter, bool *truncated)
{
    QList<QList<WorkbookCell>> rows;
    QList<WorkbookCell> fields;
    QString field;
    bool quoted = false;
    qint64 cells = 0;
    auto endField = [&]() {
        fields.append({field, !field.isEmpty() && looksNumeric(field), false});
        field.clear();
    };
    auto endRow = [&]() {
        endField();
        if (fields.size() > Workbook::MaxColumns) {
            fields.resize(Workbook::MaxColumns);
        }
        cells += fields.size();
        rows.append(std::exchange(fields, {}));
    };
    const qsizetype length = text.size();
    for (qsizetype i = 0; i < length; ++i) {
        const QChar ch = text.at(i);
        if (quoted && ch == QLatin1Char('"') && i + 1 < length && text.at(i + 1) == QLatin1Char('"')) {
            field.append(QLatin1Char('"'));
            ++i;
        } else if (ch == QLatin1Char('"') && (quoted || field.isEmpty())) {
            quoted = !quoted;
        } else if (!quoted && ch == delimiter) {
            endField();
        } else if (!quoted && (ch == QLatin1Char('\n') || ch == QLatin1Char('\r'))) {
            if (ch == QLatin1Char('\r') && i + 1 < length && text.at(i + 1) == QLatin1Char('\n')) {
                ++i;
            }
            endRow();
            if (rows.size() >= Workbook::MaxRows || cells >= Workbook::MaxCells) {
                *truncated = true;
                return rows;
            }
        } else {
            field.append(ch);
        }
    }
    if (!field.isEmpty() || !fields.isEmpty()) {
        endRow();
    }
    return rows;
}

Workbook CsvReader::read(const QByteArray &bytes, const QString &name)
{
    QString encoding;
    const QString text = TextReader::decode(bytes, &encoding);
    const QChar delimiter = name.endsWith(QLatin1String(".tsv"), Qt::CaseInsensitive) ? QChar(QLatin1Char('\t')) : guessDelimiter(text);
    Workbook book;
    WorkbookSheet sheet;
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    sheet.name = dot > 0 ? name.left(dot) : name;
    sheet.rows = parse(text, delimiter, &book.truncated);
    for (const auto &row : std::as_const(sheet.rows)) {
        sheet.columns = std::max(sheet.columns, int(row.size()));
    }
    // Widths from the content of the first rows, within reason.
    sheet.widths.resize(sheet.columns);
    const int sampleRows = std::min(int(sheet.rows.size()), 300);
    for (int column = 0; column < sheet.columns; ++column) {
        int longest = 0;
        for (int row = 0; row < sampleRows; ++row) {
            const auto &cells = sheet.rows.at(row);
            if (column < cells.size()) {
                longest = std::max(longest, int(cells.at(column).text.size()));
            }
        }
        sheet.widths[column] = std::clamp(longest, 4, 40) + 1;
    }
    book.sheets.append(std::move(sheet));
    return book;
}

// ---------------------------------------------------------------------------

namespace
{
struct Styles {
    /** For every cell style: number format and whether the font is bold. */
    QList<std::pair<int, bool>> cells;
    QHash<int, QString> customFormats;

    QString format(int style) const;
    bool bold(int style) const
    {
        return style >= 0 && style < cells.size() && cells.at(style).second;
    }
};

/** Built-in Excel formats, which the file does not write (ECMA-376, 18.8.30). */
QString builtinFormat(int id)
{
    static const QHash<int, QString> formats = {
        {0, QStringLiteral("General")},
        {1, QStringLiteral("0")},
        {2, QStringLiteral("0.00")},
        {3, QStringLiteral("#,##0")},
        {4, QStringLiteral("#,##0.00")},
        {9, QStringLiteral("0%")},
        {10, QStringLiteral("0.00%")},
        {11, QStringLiteral("0.00E+00")},
        {12, QStringLiteral("# ?/?")},
        {13, QStringLiteral("# ?\?/??")},
        {14, QStringLiteral("dd.mm.yyyy")},
        {15, QStringLiteral("d-mmm-yy")},
        {16, QStringLiteral("d-mmm")},
        {17, QStringLiteral("mmm-yy")},
        {18, QStringLiteral("h:mm AM/PM")},
        {19, QStringLiteral("h:mm:ss AM/PM")},
        {20, QStringLiteral("hh:mm")},
        {21, QStringLiteral("hh:mm:ss")},
        {22, QStringLiteral("dd.mm.yyyy hh:mm")},
        {37, QStringLiteral("#,##0 ;(#,##0)")},
        {38, QStringLiteral("#,##0 ;[Red](#,##0)")},
        {39, QStringLiteral("#,##0.00;(#,##0.00)")},
        {40, QStringLiteral("#,##0.00;[Red](#,##0.00)")},
        {45, QStringLiteral("mm:ss")},
        {46, QStringLiteral("[h]:mm:ss")},
        {47, QStringLiteral("mm:ss.0")},
        {48, QStringLiteral("##0.0E+0")},
        {49, QStringLiteral("@")},
    };
    return formats.value(id);
}

QString Styles::format(int style) const
{
    if (style < 0 || style >= cells.size()) {
        return QString();
    }
    const int id = cells.at(style).first;
    const auto it = customFormats.constFind(id);
    return it != customFormats.constEnd() ? it.value() : builtinFormat(id);
}

/** Beyond any real column (Excel has 16384), far from overflowing. */
constexpr int ColumnLimit = 1000000;

/**
 * Characters of one part of the package. A small file can unpack into
 * gigabytes; parts are read piece by piece, so this limits only the time.
 */
constexpr qint64 MaxPartCharacters = 1024 * 1024 * 1024;

/** Characters of the shared texts, which are all kept in memory. */
constexpr qint64 MaxTextCharacters = 128 * 1024 * 1024;

int columnIndex(QStringView reference)
{
    int index = 0;
    for (const QChar ch : reference) {
        if (ch < QLatin1Char('A') || ch > QLatin1Char('Z')) {
            break;
        }
        index = index * 26 + (ch.unicode() - 'A' + 1);
        if (index > ColumnLimit) {
            return ColumnLimit; // more letters than a sheet has columns
        }
    }
    return index - 1;
}

int rowIndex(QStringView reference)
{
    qsizetype start = 0;
    while (start < reference.size() && reference.at(start) >= QLatin1Char('A') && reference.at(start) <= QLatin1Char('Z')) {
        ++start;
    }
    bool ok = false;
    const int row = reference.mid(start).toInt(&ok);
    return ok ? row - 1 : -1;
}

bool isTrue(QStringView value)
{
    return value == QLatin1String("1") || value == QLatin1String("true");
}

class Package
{
public:
    explicit Package(const QString &fileName)
        : m_zip(fileName)
    {
    }

    bool open()
    {
        return m_zip.open(QIODevice::ReadOnly);
    }

    /** The part unpacked while it is read; nullptr if the package has none. */
    std::unique_ptr<QIODevice> read(QString path) const
    {
        while (path.startsWith(QLatin1Char('/'))) {
            path.remove(0, 1);
        }
        const KArchiveEntry *entry = m_zip.directory()->entry(path);
        if (!entry || !entry->isFile()) {
            return nullptr;
        }
        return std::unique_ptr<QIODevice>(static_cast<const KArchiveFile *>(entry)->createDevice());
    }

private:
    KZip m_zip;
};

/**
 * Walks all start and end elements and text of @p data.
 * @return False if the part is too long and was left unfinished.
 */
template<typename Start, typename Text, typename End>
bool walk(QIODevice *data, Start start, Text text, End end)
{
    if (!data) {
        return true;
    }
    QXmlStreamReader xml(data);
    while (!xml.atEnd()) {
        if (xml.characterOffset() > MaxPartCharacters) {
            return false;
        }
        switch (xml.readNext()) {
        case QXmlStreamReader::StartElement:
            start(xml.name(), xml.attributes());
            break;
        case QXmlStreamReader::Characters:
            text(xml.text());
            break;
        case QXmlStreamReader::EndElement:
            end(xml.name());
            break;
        default:
            break;
        }
    }
    return true;
}

struct WorkbookInfo {
    QList<std::pair<QString, QString>> sheets;
    bool date1904 = false;
};

WorkbookInfo parseWorkbook(QIODevice *data)
{
    WorkbookInfo info;
    walk(
        data,
        [&](QStringView name, const QXmlStreamAttributes &attributes) {
            if (name == QLatin1String("sheet")) {
                QString id;
                for (const QXmlStreamAttribute &attribute : attributes) {
                    if (attribute.qualifiedName().endsWith(QLatin1String(":id"))) {
                        id = attribute.value().toString();
                    }
                }
                // Sheets hidden by the author stay hidden. LibreOffice also writes
                // state="visible" — that is not hiding.
                const QStringView state = attributes.value(QLatin1String("state"));
                if (!id.isEmpty() && state != QLatin1String("hidden") && state != QLatin1String("veryHidden")) {
                    info.sheets.append({attributes.value(QLatin1String("name")).toString(), id});
                }
            } else if (name == QLatin1String("workbookPr")) {
                info.date1904 = isTrue(attributes.value(QLatin1String("date1904")));
            }
        },
        [](QStringView) {},
        [](QStringView) {});
    return info;
}

QHash<QString, QString> parseRelationships(QIODevice *data)
{
    QHash<QString, QString> map;
    walk(
        data,
        [&](QStringView name, const QXmlStreamAttributes &attributes) {
            if (name == QLatin1String("Relationship")) {
                map.insert(attributes.value(QLatin1String("Id")).toString(), attributes.value(QLatin1String("Target")).toString());
            }
        },
        [](QStringView) {},
        [](QStringView) {});
    return map;
}

/** Shared texts; an entry with several formatting runs (<r>) is joined. */
QStringList parseSharedStrings(QIODevice *data, bool *truncated)
{
    QStringList list;
    QString current;
    bool inText = false;
    bool inPhonetic = false;
    qint64 characters = 0;
    const bool whole = walk(
        data,
        [&](QStringView name, const QXmlStreamAttributes &) {
            if (name == QLatin1String("si")) {
                current.clear();
            } else if (name == QLatin1String("t")) {
                inText = !inPhonetic;
            } else if (name == QLatin1String("rPh")) {
                inPhonetic = true;
            }
        },
        [&](QStringView text) {
            if (inText && characters < MaxTextCharacters) {
                characters += text.size();
                current.append(text);
            }
        },
        [&](QStringView name) {
            if (name == QLatin1String("t")) {
                inText = false;
            } else if (name == QLatin1String("rPh")) {
                inPhonetic = false;
            } else if (name == QLatin1String("si")) {
                list.append(current);
            }
        });
    if (!whole || characters >= MaxTextCharacters) {
        *truncated = true;
    }
    return list;
}

Styles parseStyles(QIODevice *data)
{
    Styles styles;
    QList<bool> boldFonts;
    QString section;
    bool fontBold = false;
    auto isSection = [](QStringView name) {
        return name == QLatin1String("fonts") || name == QLatin1String("cellXfs") || name == QLatin1String("cellStyleXfs") || name == QLatin1String("dxfs");
    };
    walk(
        data,
        [&](QStringView name, const QXmlStreamAttributes &attributes) {
            if (name == QLatin1String("numFmt")) {
                bool ok = false;
                const int id = attributes.value(QLatin1String("numFmtId")).toInt(&ok);
                if (ok) {
                    styles.customFormats.insert(id, attributes.value(QLatin1String("formatCode")).toString());
                }
            } else if (isSection(name)) {
                section = name.toString();
            } else if (name == QLatin1String("font") && section == QLatin1String("fonts")) {
                fontBold = false;
            } else if (name == QLatin1String("b") && section == QLatin1String("fonts")) {
                const QStringView value = attributes.value(QLatin1String("val"));
                fontBold = value.isEmpty() || isTrue(value);
            } else if (name == QLatin1String("xf") && section == QLatin1String("cellXfs")) {
                const int format = attributes.value(QLatin1String("numFmtId")).toInt();
                const int font = attributes.value(QLatin1String("fontId")).toInt();
                styles.cells.append({format, font >= 0 && font < boldFonts.size() && boldFonts.at(font)});
            }
        },
        [](QStringView) {},
        [&](QStringView name) {
            if (name == QLatin1String("font") && section == QLatin1String("fonts")) {
                boldFonts.append(fontBold);
            } else if (isSection(name)) {
                section.clear();
            }
        });
    return styles;
}

WorkbookCell cellOf(const QString &raw, QStringView type, int style, const QStringList &strings, const Styles &styles, const QLocale &locale, bool date1904)
{
    const bool bold = styles.bold(style);
    const bool polish = locale.language() == QLocale::Polish;
    if (type == QLatin1String("s")) {
        bool ok = false;
        const int index = raw.trimmed().toInt(&ok);
        return {ok && index >= 0 && index < strings.size() ? strings.at(index) : QString(), false, bold};
    }
    if (type == QLatin1String("inlineStr") || type == QLatin1String("str") || type == QLatin1String("e")) {
        return {raw, false, bold};
    }
    if (type == QLatin1String("b")) {
        const bool value = raw.trimmed() == QLatin1String("1");
        return {polish ? (value ? QStringLiteral("PRAWDA") : QStringLiteral("FAŁSZ")) : (value ? QStringLiteral("TRUE") : QStringLiteral("FALSE")), false, bold};
    }
    bool ok = false;
    const double number = raw.trimmed().toDouble(&ok);
    if (!ok) {
        return {raw, false, bold};
    }
    return {XlsxReader::formatValue(number, styles.format(style), locale, date1904), true, bold};
}

WorkbookSheet parseSheet(QIODevice *data,
                         const QString &sheetName,
                         const QStringList &strings,
                         const Styles &styles,
                         const QLocale &locale,
                         bool date1904,
                         qint64 *cells,
                         bool *truncated)
{
    WorkbookSheet sheet;
    sheet.name = sheetName;
    QHash<int, double> widths;
    double defaultWidth = 8.43;

    QHash<int, WorkbookCell> rowCells;
    int row = -1;
    int nextRow = 0;
    int column = -1;
    int nextColumn = 0;
    QString type;
    int style = 0;
    QString value;
    bool hasValue = false;
    bool inValue = false;
    bool inInline = false;

    auto flushRow = [&]() {
        if (row < 0) {
            return;
        }
        if (row >= Workbook::MaxRows || *cells > Workbook::MaxCells) {
            *truncated = true;
            rowCells.clear();
            return;
        }
        // Rows usually come in order, but nothing makes them.
        if (sheet.rows.size() <= row) {
            sheet.rows.resize(row + 1);
        }
        int width = 0;
        for (auto it = rowCells.cbegin(); it != rowCells.cend(); ++it) {
            width = std::max(width, it.key() + 1);
        }
        sheet.columns = std::max(sheet.columns, width);
        QList<WorkbookCell> cellList(width);
        for (auto it = rowCells.cbegin(); it != rowCells.cend(); ++it) {
            cellList[it.key()] = it.value();
        }
        if (width > 0) {
            sheet.rows[row] = std::move(cellList);
        }
        *cells += width;
        rowCells.clear();
    };

    const bool whole = walk(
        data,
        [&](QStringView name, const QXmlStreamAttributes &attributes) {
            if (name == QLatin1String("sheetFormatPr")) {
                bool ok = false;
                const double width = attributes.value(QLatin1String("defaultColWidth")).toDouble(&ok);
                if (ok) {
                    defaultWidth = width;
                }
            } else if (name == QLatin1String("col")) {
                bool ok = false;
                const int min = attributes.value(QLatin1String("min")).toInt(&ok);
                if (!ok || min < 1 || min > Workbook::MaxColumns) {
                    return;
                }
                bool hasMax = false;
                int max = attributes.value(QLatin1String("max")).toInt(&hasMax);
                max = std::min(hasMax ? max : min, Workbook::MaxColumns);
                double width = 0;
                if (!isTrue(attributes.value(QLatin1String("hidden")))) {
                    width = attributes.value(QLatin1String("width")).toDouble(&ok);
                    if (!ok) {
                        return;
                    }
                }
                for (int c = min; c <= max; ++c) {
                    widths.insert(c - 1, width);
                }
            } else if (name == QLatin1String("row")) {
                flushRow();
                // Rows without a number go one after another.
                bool ok = false;
                const int number = attributes.value(QLatin1String("r")).toInt(&ok);
                row = std::min(ok && number > 0 ? number - 1 : nextRow, Workbook::MaxRows);
                nextRow = row + 1;
                nextColumn = 0;
            } else if (name == QLatin1String("c")) {
                const QStringView reference = attributes.value(QLatin1String("r"));
                column = reference.isEmpty() ? nextColumn : columnIndex(reference);
                nextColumn = std::min(column + 1, ColumnLimit);
                type = attributes.value(QLatin1String("t")).toString();
                style = attributes.value(QLatin1String("s")).toInt();
                value.clear();
                hasValue = false;
                inInline = false;
            } else if (name == QLatin1String("v")) {
                inValue = true;
                hasValue = true;
                value.clear();
            } else if (name == QLatin1String("is")) {
                inInline = true;
                hasValue = true;
                value.clear();
            } else if (name == QLatin1String("t") && inInline) {
                inValue = true;
            } else if (name == QLatin1String("mergeCell")) {
                const QString reference = attributes.value(QLatin1String("ref")).toString();
                const QStringList parts = reference.split(QLatin1Char(':'));
                if (parts.size() == 2) {
                    const WorkbookMerge merge{rowIndex(parts[0]), columnIndex(parts[0]), rowIndex(parts[1]), columnIndex(parts[1])};
                    if (merge.firstRow >= 0 && merge.firstColumn >= 0 && merge.lastRow >= merge.firstRow && merge.lastColumn >= merge.firstColumn) {
                        sheet.merges.append(merge);
                    }
                }
            }
        },
        [&](QStringView text) {
            if (inValue) {
                value.append(text);
            }
        },
        [&](QStringView name) {
            if (name == QLatin1String("v")) {
                inValue = false;
            } else if (name == QLatin1String("t") && inInline) {
                inValue = false;
            } else if (name == QLatin1String("c")) {
                if (hasValue && column >= 0 && column < Workbook::MaxColumns) {
                    rowCells.insert(column, cellOf(value, type, style, strings, styles, locale, date1904));
                }
            } else if (name == QLatin1String("row")) {
                flushRow();
                row = -1;
            }
        });
    if (!whole) {
        *truncated = true;
    }
    flushRow();
    sheet.widths.resize(sheet.columns);
    for (int c = 0; c < sheet.columns; ++c) {
        sheet.widths[c] = widths.value(c, defaultWidth);
    }
    return sheet;
}

/** Excel serial number to a date. 1900: day 1 = 1.01.1900, with the false 29.02.1900. */
QString formatDate(double value, const QString &code, const QLocale &locale, bool date1904)
{
    if (value < 0 || value > 2958465) {
        return QString();
    }
    const QDateTime base(date1904 ? QDate(1904, 1, 1) : QDate(1899, 12, 30), QTime(0, 0), QTimeZone::UTC);
    const qint64 days = qint64(std::floor(value));
    const qint64 seconds = std::llround((value - days) * 86400);
    const QDateTime time = base.addDays(days).addSecs(seconds);
    const QString lower = code.toLower();
    const bool hasDate = lower.contains(QLatin1Char('y')) || lower.contains(QLatin1Char('d'));
    const bool hasTime = lower.contains(QLatin1Char('h')) || lower.contains(QLatin1Char('s'));
    const bool polish = locale.language() == QLocale::Polish;
    const QString datePattern = polish ? QStringLiteral("dd.MM.yyyy") : QStringLiteral("yyyy-MM-dd");
    const QString timePattern = lower.contains(QLatin1Char('s')) ? QStringLiteral("HH:mm:ss") : QStringLiteral("HH:mm");
    QString pattern;
    if (hasDate && hasTime) {
        pattern = datePattern + QLatin1Char(' ') + timePattern;
    } else if (hasTime) {
        pattern = timePattern;
    } else if (!lower.contains(QLatin1Char('d')) && lower.contains(QLatin1Char('y'))) {
        // "mmm-yy" and the like: month and year.
        pattern = polish ? QStringLiteral("MM.yyyy") : QStringLiteral("yyyy-MM");
    } else {
        pattern = datePattern;
    }
    return time.toString(pattern);
}

/** A number in the general format: up to 11 significant digits, without a 0.30000000000000004 tail. */
QString formatGeneral(double value, const QLocale &locale)
{
    if (value == std::rint(value) && std::abs(value) < 1e15) {
        return QString::number(qint64(value));
    }
    QString text = QString::number(value, 'g', 11);
    if (text.contains(QLatin1Char('e'))) {
        return text;
    }
    return text.replace(QLatin1Char('.'), locale.decimalPoint());
}

QString formatNumber(double value, const QString &code, const QLocale &locale)
{
    const qsizetype dot = code.indexOf(QLatin1Char('.'));
    int decimals = 0;
    if (dot >= 0) {
        for (qsizetype i = dot + 1; i < code.size(); ++i) {
            if (code.at(i) == QLatin1Char('0') || code.at(i) == QLatin1Char('#')) {
                ++decimals;
            }
        }
    }
    static const QRegularExpression groupingPattern(QStringLiteral("[#0],[#0]"));
    const bool grouping = groupingPattern.match(dot >= 0 ? code.left(dot) : code).hasMatch();
    QLocale numberLocale = locale;
    numberLocale.setNumberOptions(grouping ? QLocale::DefaultNumberOptions : QLocale::OmitGroupSeparator);
    return numberLocale.toString(value, 'f', decimals);
}
}

QString XlsxReader::formatValue(double value, const QString &code, const QLocale &locale, bool date1904)
{
    if (code.isEmpty() || code.compare(QLatin1String("General"), Qt::CaseInsensitive) == 0 || code == QLatin1String("@")) {
        return formatGeneral(value, locale);
    }
    // Formats with "positive;negative;zero" sections: the first one, the minus is added by us.
    const QString section = code.section(QLatin1Char(';'), 0, 0);
    static const QRegularExpression brackets(QStringLiteral("\\[[^\\]]*\\]"));
    static const QRegularExpression quotes(QStringLiteral("\"[^\"]*\""));
    static const QRegularExpression quoted(QStringLiteral("\"([^\"]*)\""));
    static const QRegularExpression currency(QStringLiteral("\\[\\$([^-\\]]*)"));
    static const QRegularExpression durationPattern(QStringLiteral("^\\[[hms]+\\]"), QRegularExpression::CaseInsensitiveOption);
    QString plain = section;
    plain.remove(brackets).remove(quotes).remove(QLatin1Char('\\'));
    QString literal;
    for (auto it = quoted.globalMatch(section); it.hasNext();) {
        literal += it.next().captured(1);
    }
    literal += currency.match(section).captured(1);

    // Duration "[h]:mm:ss" counts hours over a day; brackets are gone from
    // `plain`, so they are checked in the original.
    if (durationPattern.match(section.trimmed()).hasMatch()) {
        const qint64 total = std::llround(std::abs(value) * 86400);
        return QStringLiteral("%1%2:%3:%4")
            .arg(value < 0 ? QStringLiteral("-") : QString())
            .arg(total / 3600)
            .arg(total % 3600 / 60, 2, 10, QLatin1Char('0'))
            .arg(total % 60, 2, 10, QLatin1Char('0'));
    }
    const QString lower = plain.toLower();
    const bool isDate = lower.contains(QLatin1Char('y')) || lower.contains(QLatin1Char('d')) || lower.contains(QLatin1Char('h'))
        || lower.contains(QLatin1Char('s')) || (lower.contains(QLatin1Char('m')) && !lower.contains(QLatin1Char('0')) && !lower.contains(QLatin1Char('#')));
    if (isDate) {
        const QString date = formatDate(value, plain, locale, date1904);
        return date.isEmpty() ? formatGeneral(value, locale) : date;
    }
    if (plain.contains(QLatin1Char('%'))) {
        return formatNumber(value * 100, QString(plain).remove(QLatin1Char('%')), locale) + QLatin1Char('%');
    }
    if (plain.contains(QLatin1Char('E'), Qt::CaseInsensitive)) {
        return locale.toString(value, 'E', 2);
    }
    if (!plain.contains(QLatin1Char('0')) && !plain.contains(QLatin1Char('#'))) {
        return formatGeneral(value, locale);
    }
    const QString text = formatNumber(value, plain, locale);
    return literal.trimmed().isEmpty() ? text : text + QLatin1Char(' ') + literal.trimmed();
}

bool XlsxReader::readFile(const QString &fileName, Workbook *book, QString *error, const QLocale &locale)
{
    Package package(fileName);
    if (!package.open()) {
        *error = i18nc("@info", "The file cannot be read.");
        return false;
    }
    const std::unique_ptr<QIODevice> workbookXml = package.read(QStringLiteral("xl/workbook.xml"));
    if (!workbookXml) {
        *error = i18nc("@info", "The file is not an Excel workbook.");
        return false;
    }
    const WorkbookInfo info = parseWorkbook(workbookXml.get());
    const QHash<QString, QString> targets = parseRelationships(package.read(QStringLiteral("xl/_rels/workbook.xml.rels")).get());
    *book = Workbook();
    const QStringList strings = parseSharedStrings(package.read(QStringLiteral("xl/sharedStrings.xml")).get(), &book->truncated);
    const Styles styles = parseStyles(package.read(QStringLiteral("xl/styles.xml")).get());

    // The limit of cells is for the whole workbook: all sheets are in memory.
    qint64 cells = 0;
    for (const auto &[name, relation] : info.sheets) {
        const QString target = targets.value(relation);
        if (target.isEmpty()) {
            continue;
        }
        // Paths in relations are relative to xl/, sometimes absolute.
        const QString path = target.startsWith(QLatin1Char('/')) ? target.mid(1) : QStringLiteral("xl/") + target;
        const std::unique_ptr<QIODevice> data = package.read(path);
        if (data) {
            book->sheets.append(parseSheet(data.get(), name, strings, styles, locale, info.date1904, &cells, &book->truncated));
        }
    }
    if (book->sheets.isEmpty()) {
        *error = i18nc("@info", "The workbook has no sheets.");
        return false;
    }
    return true;
}
