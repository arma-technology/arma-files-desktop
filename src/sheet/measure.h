/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_MEASURE_H
#define SHEET_MEASURE_H

#include <QList>
#include <QPointF>
#include <QString>

#include <optional>

/** Where a scale came from. */
enum class ScaleSource {
    Document, ///< Measure dictionary written into the PDF by a CAD program.
    TitleBlock, ///< Read from the text of the title block — to be confirmed.
    Units, ///< Units stored in a CAD drawing.
    User,
    Calibration,
};

/**
 * Scale of a page: how many millimetres in reality one page unit (PDF
 * point or CAD drawing unit) stands for.
 *
 * Ported from ARMA Files (viewer/sheet/Measure.kt).
 */
struct SheetScale {
    double mmPerUnit = 0;
    QString label;
    ScaleSource source = ScaleSource::User;

    /** A PDF point is 1/72 inch on paper. */
    static constexpr double MmPerPoint = 25.4 / 72.0;

    /** Drawing scale "1:N" of a PDF page. */
    static SheetScale pdfRatio(double denominator, ScaleSource source);
    static QString formatRatio(double value);
    static QString sourceLabel(ScaleSource source);
};

/** Measured segment in page units. */
struct Measurement {
    int page = 0;
    QPointF a;
    QPointF b;

    double lengthUnits() const;
};

namespace MeasureFormat
{
/** Length readable on site: up to a metre in millimetres, then metres to the millimetre. */
QString length(double mm);

/**
 * Scale "1:N" from page text. First explicit ones ("skala 1:50",
 * "scale 1:100"), then a bare "1:N" — but only typical drawing scales,
 * because "1:3" also shows up in descriptions of mixtures.
 */
std::optional<int> detectScale(const QString &text);

/** Scales offered for choosing. */
QList<int> commonScales();

/** Millimetres from a number typed by a person: "3,25" with or without a unit. */
std::optional<double> parseLength(const QString &input, const QString &defaultUnit = QStringLiteral("mm"));

/** Millimetres in a length unit of a PDF or CAD file; none if unknown. */
std::optional<double> mmPerUnit(const QString &unit);
}

#endif
