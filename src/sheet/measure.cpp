/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "measure.h"

#include <KLocalizedString>

#include <QHash>
#include <QLocale>
#include <QRegularExpression>

#include <cmath>

SheetScale SheetScale::pdfRatio(double denominator, ScaleSource source)
{
    return {MmPerPoint * denominator, QStringLiteral("1:") + formatRatio(denominator), source};
}

QString SheetScale::formatRatio(double value)
{
    if (std::abs(value - std::round(value)) < 1e-6) {
        return QString::number(qRound64(value));
    }
    QString text = QString::number(value, 'f', 2);
    while (text.endsWith(QLatin1Char('0'))) {
        text.chop(1);
    }
    if (text.endsWith(QLatin1Char('.'))) {
        text.chop(1);
    }
    return text;
}

QString SheetScale::sourceLabel(ScaleSource source)
{
    switch (source) {
    case ScaleSource::Document:
        return i18nc("@label scale source", "from the file");
    case ScaleSource::TitleBlock:
        return i18nc("@label scale source", "from the title block");
    case ScaleSource::Units:
        return i18nc("@label scale source", "drawing units");
    case ScaleSource::User:
        return i18nc("@label scale source", "set");
    case ScaleSource::Calibration:
        return i18nc("@label scale source", "calibration");
    }
    return {};
}

double Measurement::lengthUnits() const
{
    return std::hypot(b.x() - a.x(), b.y() - a.y());
}

QString MeasureFormat::length(double mm)
{
    if (std::isnan(mm)) {
        return QStringLiteral("—");
    }
    // Decimal separator of the user's language: "2,997 m" in Polish.
    const QLocale locale;
    if (std::abs(mm) < 1000) {
        return locale.toString(mm, 'f', 0) + QStringLiteral(" mm");
    }
    return locale.toString(mm / 1000.0, 'f', 3) + QStringLiteral(" m");
}

namespace
{
/** "Scale" in the languages title blocks are written in. */
const QString ScaleWords = QStringLiteral(
    "skala|scale|sk\\.|maßstab|massstab|měřítko|meritko|mierka|méretarány|meretarany|"
    "масштаб|scara|merilo|mjerilo|razmera|размера|mastelis|mērogs|merogs|mõõtkava|shkalla|мерило");

const QList<int> Typical = {1, 2, 5, 10, 20, 25, 50, 75, 100, 200, 250, 500, 1000, 2000, 2500, 5000};

std::optional<int> mostCommon(const QList<int> &values)
{
    if (values.isEmpty()) {
        return std::nullopt;
    }
    // On a tie the value seen first wins, as in ARMA Files.
    QList<int> order;
    QHash<int, int> counts;
    for (int value : values) {
        if (counts[value]++ == 0) {
            order.append(value);
        }
    }
    int best = order.first();
    for (int value : std::as_const(order)) {
        if (counts.value(value) > counts.value(best)) {
            best = value;
        }
    }
    return best;
}
}

std::optional<int> MeasureFormat::detectScale(const QString &text)
{
    static const QRegularExpression labelled(QStringLiteral("(?:%1)\\s*[:=]?\\s*1\\s*[:/]\\s*(\\d{1,5})").arg(ScaleWords),
                                             QRegularExpression::CaseInsensitiveOption | QRegularExpression::UseUnicodePropertiesOption);
    QList<int> found;
    for (auto it = labelled.globalMatch(text); it.hasNext();) {
        const int value = it.next().captured(1).toInt();
        if (value > 0) {
            found.append(value);
        }
    }
    if (!found.isEmpty()) {
        return mostCommon(found);
    }

    static const QRegularExpression bare(QStringLiteral("(?<![\\d.,:])1\\s*:\\s*(\\d{1,4})(?!\\d|[.,:]\\d)"));
    for (auto it = bare.globalMatch(text); it.hasNext();) {
        const int value = it.next().captured(1).toInt();
        if (Typical.contains(value)) {
            found.append(value);
        }
    }
    return mostCommon(found);
}

QList<int> MeasureFormat::commonScales()
{
    return {1, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000};
}

std::optional<double> MeasureFormat::parseLength(const QString &input, const QString &defaultUnit)
{
    static const QRegularExpression pattern(QStringLiteral("^\\s*([0-9]+(?:[.,][0-9]+)?)\\s*(mm|cm|dm|m)?\\s*$"), QRegularExpression::CaseInsensitiveOption);
    const auto match = pattern.match(input);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    bool ok = false;
    const double value = match.captured(1).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
    if (!ok) {
        return std::nullopt;
    }
    const QString unit = match.captured(2).isEmpty() ? defaultUnit : match.captured(2).toLower();
    if (unit == QLatin1String("m")) {
        return value * 1000;
    }
    if (unit == QLatin1String("dm")) {
        return value * 100;
    }
    if (unit == QLatin1String("cm")) {
        return value * 10;
    }
    return value;
}

std::optional<double> MeasureFormat::mmPerUnit(const QString &unit)
{
    QString u = unit.trimmed().toLower();
    while (u.endsWith(QLatin1Char('.'))) {
        u.chop(1);
    }
    static const QHash<QString, double> units = {
        {QStringLiteral("mm"), 1.0},
        {QStringLiteral("millimeter"), 1.0},
        {QStringLiteral("millimeters"), 1.0},
        {QStringLiteral("millimetre"), 1.0},
        {QStringLiteral("cm"), 10.0},
        {QStringLiteral("centimeter"), 10.0},
        {QStringLiteral("centimeters"), 10.0},
        {QStringLiteral("dm"), 100.0},
        {QStringLiteral("m"), 1000.0},
        {QStringLiteral("meter"), 1000.0},
        {QStringLiteral("meters"), 1000.0},
        {QStringLiteral("metre"), 1000.0},
        {QStringLiteral("metres"), 1000.0},
        {QStringLiteral("km"), 1'000'000.0},
        {QStringLiteral("in"), 25.4},
        {QStringLiteral("inch"), 25.4},
        {QStringLiteral("inches"), 25.4},
        {QStringLiteral("\""), 25.4},
        {QStringLiteral("ft"), 304.8},
        {QStringLiteral("foot"), 304.8},
        {QStringLiteral("feet"), 304.8},
        {QStringLiteral("'"), 304.8},
        {QStringLiteral("yd"), 914.4},
        {QStringLiteral("yard"), 914.4},
        {QStringLiteral("yards"), 914.4},
        {QStringLiteral("mi"), 1'609'344.0},
        {QStringLiteral("mile"), 1'609'344.0},
        {QStringLiteral("miles"), 1'609'344.0},
        {QStringLiteral("pt"), SheetScale::MmPerPoint},
        {QStringLiteral("point"), SheetScale::MmPerPoint},
        {QStringLiteral("points"), SheetScale::MmPerPoint},
    };
    const auto it = units.constFind(u);
    if (it == units.constEnd()) {
        return std::nullopt;
    }
    return it.value();
}
