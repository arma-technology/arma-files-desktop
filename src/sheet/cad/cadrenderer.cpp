/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cadrenderer.h"

#include <QFont>
#include <QFontMetricsF>
#include <QPainter>
#include <QPainterPath>

#include <cmath>

namespace
{
/** Height of capitals as a part of the font size; CAD text height is the capital height. */
constexpr float CapHeight = 0.72f;
constexpr int Batch = 8192;

std::vector<std::vector<int>> group(const Shapes &shapes, size_t styles)
{
    std::vector<std::vector<int>> out(styles);
    for (int i = 0; i < shapes.count; ++i) {
        out[shapes.style[i]].push_back(i);
    }
    return out;
}

/** Pale yellows and whites meant for a dark background would vanish on white. */
QRgb darkenIfPale(QRgb argb)
{
    const int r = qRed(argb), g = qGreen(argb), b = qBlue(argb);
    const double luma = (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255.0;
    if (luma < 0.78) {
        return argb;
    }
    constexpr double k = 0.62;
    return qRgba(int(r * k), int(g * k), int(b * k), qAlpha(argb));
}

QStringList wrapLines(const QStringList &lines, const QFontMetricsF &metrics, qreal width)
{
    QStringList out;
    for (const QString &line : lines) {
        if (metrics.horizontalAdvance(line) <= width * 1.02) {
            out.append(line);
            continue;
        }
        QString current;
        for (const QString &word : line.split(QLatin1Char(' '))) {
            const QString candidate = current.isEmpty() ? word : current + QLatin1Char(' ') + word;
            if (metrics.horizontalAdvance(candidate) > width * 1.02 && !current.isEmpty()) {
                out.append(current);
                current = word;
            } else {
                current = candidate;
            }
        }
        out.append(current);
    }
    return out;
}
}

CadRenderer::CadRenderer(const CadScene &scene)
    : m_scene(scene)
    , m_strokesByStyle(group(scene.strokes, scene.styles.size()))
    , m_fillsByStyle(group(scene.fills, scene.styles.size()))
{
}

QRgb CadRenderer::paper(CadBackground background)
{
    return background == CadBackground::Dark ? qRgb(0x1E, 0x22, 0x27) : qRgb(255, 255, 255);
}

float CadRenderer::approximateWidth(int characters, float height, float widthFactor)
{
    return characters * height * 0.78f * widthFactor;
}

QRgb CadRenderer::color(quint32 argb, CadBackground background) const
{
    if (argb == StrokeStyle::Background) {
        return paper(background);
    }
    if (background == CadBackground::Mono) {
        return qRgb(0, 0, 0);
    }
    if (argb == StrokeStyle::Foreground) {
        return background == CadBackground::Dark ? qRgb(255, 255, 255) : qRgb(0, 0, 0);
    }
    return background == CadBackground::Light ? darkenIfPale(argb) : argb;
}

void CadRenderer::render(QImage &image, float scale, float offsetX, float offsetY, const std::vector<bool> &visible, CadBackground background) const
{
    image.fill(paper(background));
    const float *b = m_scene.bounds;
    // Scene (Y up) → page (Y down) → pixel.
    auto px = [&](float x) {
        return (x - b[0]) * scale - offsetX;
    };
    auto py = [&](float y) {
        return (b[3] - y) * scale - offsetY;
    };
    // The frame in scene coordinates, with room for line widths.
    const float pixel = 1.f / scale;
    const float view[4] = {b[0] + offsetX / scale - 2 * pixel,
                           b[3] - (offsetY + image.height()) / scale - 2 * pixel,
                           b[0] + (offsetX + image.width()) / scale + 2 * pixel,
                           b[3] - offsetY / scale + 2 * pixel};
    auto inView = [&](const Shapes &shapes, int i) {
        const float *box = &shapes.box[4 * i];
        return box[0] <= view[2] && box[2] >= view[0] && box[1] <= view[3] && box[3] >= view[1];
    };

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);

    // Fills, then wipeouts over them.
    const Shapes &fills = m_scene.fills;
    for (int pass = 0; pass < 2; ++pass) {
        const bool wipeouts = pass == 1;
        for (size_t styleIndex = 0; styleIndex < m_fillsByStyle.size(); ++styleIndex) {
            const std::vector<int> &items = m_fillsByStyle[styleIndex];
            if (items.empty()) {
                continue;
            }
            const QRgb rgb = wipeouts ? paper(background) : color(m_scene.styles[styleIndex].color, background);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor::fromRgba(rgb));
            QPainterPath path;
            path.setFillRule(Qt::OddEvenFill);
            bool open = false;
            auto flush = [&]() {
                if (open) {
                    painter.drawPath(path);
                }
                path.clear();
                path.setFillRule(Qt::OddEvenFill);
                open = false;
            };
            for (int i : items) {
                const int flags = fills.flags[i];
                if (bool(flags & Shapes::Wipeout) != wipeouts) {
                    continue;
                }
                if (!visible[fills.layer[i]] || !inView(fills, i)) {
                    continue;
                }
                // The outlines of one hatch form one path with holes.
                if (!(flags & Shapes::HoleGroup) || (flags & Shapes::GroupStart)) {
                    flush();
                }
                const float *box = &fills.box[4 * i];
                if (box[2] - box[0] < pixel * .5f && box[3] - box[1] < pixel * .5f) {
                    continue;
                }
                const int start = fills.start[i];
                const int n = fills.length[i];
                path.moveTo(px(fills.coords[2 * start]), py(fills.coords[2 * start + 1]));
                for (int k = 1; k < n; ++k) {
                    path.lineTo(px(fills.coords[2 * (start + k)]), py(fills.coords[2 * (start + k) + 1]));
                }
                path.closeSubpath();
                open = true;
            }
            flush();
        }
    }

    // Lines.
    const Shapes &strokes = m_scene.strokes;
    painter.setBrush(Qt::NoBrush);
    std::vector<QLineF> lines;
    lines.reserve(Batch);
    QPolygonF polyline;
    for (size_t styleIndex = 0; styleIndex < m_strokesByStyle.size(); ++styleIndex) {
        const std::vector<int> &items = m_strokesByStyle[styleIndex];
        if (items.empty()) {
            continue;
        }
        const StrokeStyle &st = m_scene.styles[styleIndex];
        // Drawing widths in screen pixels: thin ones as one pixel, thicker
        // ones in proportion, but with restraint.
        const qreal width = st.widthMm <= 0.3f ? 1.0 : std::min(st.widthMm * 2.4, 6.0);
        QPen pen(QColor::fromRgba(color(st.color, background)), width, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin);
        // Dashes shorter than a few pixels are only grey fog and slow: solid then.
        bool dashed = false;
        if (!st.dashes.empty()) {
            float period = 0;
            for (float d : st.dashes) {
                period += std::abs(d);
            }
            if (period * scale >= 6) {
                QList<qreal> pattern;
                const size_t count = st.dashes.size() % 2 == 0 ? st.dashes.size() : st.dashes.size() * 2;
                for (size_t k = 0; k < count; ++k) {
                    const float v = std::abs(st.dashes[k % st.dashes.size()]);
                    // A dot has length zero — it gets a fraction of the period.
                    const qreal length = (v == 0 ? period * 0.01f : v) * scale / width;
                    pattern.append(std::max<qreal>(length, 0.5));
                }
                pen.setDashPattern(pattern);
                dashed = true;
            }
        }
        painter.setPen(pen);
        for (int i : items) {
            if (!visible[strokes.layer[i]] || !inView(strokes, i)) {
                continue;
            }
            const float *box = &strokes.box[4 * i];
            const bool small = box[2] - box[0] < pixel && box[3] - box[1] < pixel;
            const int start = strokes.start[i];
            const int n = strokes.length[i];
            const bool closed = strokes.flags[i] & Shapes::Closed;
            if (small || n == 1) {
                // An object smaller than a pixel: one dot instead of a polyline.
                const qreal x = px(strokes.coords[2 * start]);
                const qreal y = py(strokes.coords[2 * start + 1]);
                lines.emplace_back(x, y, x + 1, y);
            } else if (dashed) {
                polyline.clear();
                for (int k = 0; k < n; ++k) {
                    polyline.append(QPointF(px(strokes.coords[2 * (start + k)]), py(strokes.coords[2 * (start + k) + 1])));
                }
                if (closed) {
                    polyline.append(polyline.first());
                }
                painter.drawPolyline(polyline);
                continue;
            } else {
                const int segments = n - 1 + (closed ? 1 : 0);
                for (int k = 0; k < segments; ++k) {
                    const int a = start + k;
                    const int c = k == n - 1 ? start : a + 1;
                    lines.emplace_back(px(strokes.coords[2 * a]), py(strokes.coords[2 * a + 1]), px(strokes.coords[2 * c]), py(strokes.coords[2 * c + 1]));
                }
            }
            if (lines.size() >= Batch) {
                painter.drawLines(lines.data(), int(lines.size()));
                lines.clear();
            }
        }
        if (!lines.empty()) {
            painter.drawLines(lines.data(), int(lines.size()));
            lines.clear();
        }
    }

    // Texts.
    QFont font(QStringLiteral("Sans Serif"));
    for (const SceneText &t : m_scene.texts) {
        if (!visible[t.layer]) {
            continue;
        }
        const float sizePx = t.height * scale;
        // Lower than one and a half pixel would be unreadable anyway.
        if (sizePx < 1.5f) {
            continue;
        }
        int longest = 1;
        for (const QString &line : t.lines) {
            longest = std::max(longest, int(line.size()));
        }
        const float reach = t.height * longest * std::max(1.f, t.widthFactor) + t.lineAdvance * t.lines.size() + t.wrapWidth;
        if (t.x + reach < view[0] || t.x - reach > view[2] || t.y + reach < view[1] || t.y - reach > view[3]) {
            continue;
        }
        font.setPixelSize(std::max(1, qRound(sizePx / CapHeight)));
        painter.setFont(font);
        painter.setPen(QColor::fromRgba(color(t.color, background)));
        const QFontMetricsF metrics(font);
        const qreal capHeight = sizePx;
        const qreal descent = metrics.descent();
        const qreal degrees = -t.rotation * 180 / M_PI;
        const qreal widthFactor = std::clamp(t.widthFactor, 0.1f, 10.f);

        painter.save();
        painter.translate(px(t.x), py(t.y));
        // Counter-clockwise in the world is clockwise on screen.
        painter.rotate(degrees);
        if (t.lineAdvance == 0) {
            // TEXT: one line aligned to the point.
            const QString &line = t.lines.first();
            const bool stretched = (t.hAlign == 3 || t.hAlign == 5) && (t.x2 != t.x || t.y2 != t.y);
            if (stretched) {
                // Text between two points: starts at the first one; "fit"
                // narrows the letters, "aligned" changes their size.
                const QPointF a(px(t.x), py(t.y));
                const QPointF second(px(t.x2), py(t.y2));
                const qreal wanted = std::hypot(a.x() - second.x(), a.y() - second.y());
                const qreal width = metrics.horizontalAdvance(line) * widthFactor;
                painter.restore();
                painter.save();
                painter.translate(second);
                painter.rotate(degrees);
                qreal sx = widthFactor;
                if (width > 0) {
                    if (t.hAlign == 5) {
                        sx = widthFactor * wanted / width;
                    } else {
                        const qreal k = std::clamp(wanted / width, 0.2, 5.0);
                        painter.scale(k, k);
                    }
                }
                painter.scale(sx, 1);
                painter.shear(-t.skew, 0);
                painter.drawText(QPointF(0, 0), line);
            } else {
                painter.scale(widthFactor, 1);
                painter.shear(-t.skew, 0);
                const qreal width = metrics.horizontalAdvance(line);
                const qreal dx = t.hAlign == 1 || t.hAlign == 4 ? -width / 2 : t.hAlign == 2 ? -width : 0;
                qreal baseline = 0;
                if (t.hAlign == 4 || t.vAlign == 2) {
                    baseline = capHeight / 2;
                } else if (t.vAlign == 1) {
                    baseline = -descent;
                } else if (t.vAlign == 3) {
                    baseline = capHeight;
                }
                painter.drawText(QPointF(dx, baseline), line);
            }
        } else {
            // MTEXT: lines going down, wrapped to the frame width.
            painter.scale(widthFactor, 1);
            const qreal wrap = t.wrapWidth * scale / widthFactor;
            const QStringList lines = wrap > 0 ? wrapLines(t.lines, metrics, wrap) : t.lines;
            const qreal advance = t.lineAdvance * scale;
            const qreal block = capHeight + advance * (lines.size() - 1);
            qreal baseline = t.vAlign == 3 ? capHeight : t.vAlign == 2 ? capHeight - block / 2 : capHeight - block;
            for (const QString &line : lines) {
                const qreal width = metrics.horizontalAdvance(line);
                const qreal dx = t.hAlign == 1 ? -width / 2 : t.hAlign == 2 ? -width : 0;
                painter.drawText(QPointF(dx, baseline), line);
                baseline += advance;
            }
        }
        painter.restore();
    }
}
