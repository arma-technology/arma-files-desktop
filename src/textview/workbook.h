/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef WORKBOOK_H
#define WORKBOOK_H

#include <QList>
#include <QLocale>
#include <QString>
#include <QStringList>

/** A cell: the text to show, numbers to the right, bold from the file. */
struct WorkbookCell {
    QString text;
    bool numeric = false;
    bool bold = false;
};

/** A merged area, indices from zero, inclusive. */
struct WorkbookMerge {
    int firstRow;
    int firstColumn;
    int lastRow;
    int lastColumn;
};

/**
 * One sheet. Rows are sparse: a missing row or cell is an empty cell.
 * Widths are column widths in characters (as in Excel).
 */
struct WorkbookSheet {
    QString name;
    QList<QList<WorkbookCell>> rows;
    int columns = 0;
    QList<double> widths;
    QList<WorkbookMerge> merges;
};

/**
 * Sheets to look at — values already formatted for showing, without
 * formulas and without editing. Ported from ARMA Files (viewer/table).
 */
struct Workbook {
    QList<WorkbookSheet> sheets;
    /** Only the beginning is shown: too many rows or cells. */
    bool truncated = false;

    /** Column names as in spreadsheets: A…Z, AA…ZZ, AAA… */
    static QString columnName(int index);

    static bool isSpreadsheet(const QString &fileName, const QString &mimeType);

    /** Reads an .xlsx, .csv or .tsv file; false with @p error set if it cannot. */
    static bool readFile(const QString &fileName, const QString &mimeType, Workbook *book, QString *error);

    static constexpr int MaxRows = 100000;
    static constexpr int MaxColumns = 1000;
    static constexpr qint64 MaxCells = 2000000;
};

/**
 * CSV and TSV as a table. Encoding as in the text viewer, delimiter guessed
 * from the first rows — Polish Excel writes ";", as the comma is the
 * decimal separator.
 */
namespace CsvReader
{
QChar guessDelimiter(const QString &text);
QList<QList<WorkbookCell>> parse(const QString &text, QChar delimiter, bool *truncated);
/** A number written the Polish or English way: "-1 234,50", "1,234.5", "12%". */
bool looksNumeric(const QString &value);
Workbook read(const QByteArray &bytes, const QString &name);
}

/**
 * An .xlsx file (Office Open XML): sheets, values, formula results saved by
 * Excel, merges, column widths, bold and number formats (dates, percents,
 * decimal places, thousands separator).
 */
namespace XlsxReader
{
bool readFile(const QString &fileName, Workbook *book, QString *error, const QLocale &locale = QLocale());

/** A number by the format of the file, with the separators of @p locale. */
QString formatValue(double value, const QString &code, const QLocale &locale, bool date1904);
}

#endif
