/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cadgeometry.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
thread_local double s_tolerance = NAN;

double radians(double degrees)
{
    return degrees * M_PI / 180;
}
}

int CadGeometry::segmentsFor(double sweep)
{
    return std::clamp(int(std::ceil(std::abs(sweep) / (2 * M_PI) * FullCircleSegments)), 4, FullCircleSegments);
}

int CadGeometry::segmentsFor(double sweep, double radius, double tolerance)
{
    // A small arc in a large drawing does not need 128 segments, and such
    // arcs come in hundreds of thousands.
    if (std::isnan(tolerance) || tolerance <= 0 || radius <= 0) {
        return segmentsFor(sweep);
    }
    if (tolerance >= radius) {
        return 2;
    }
    const double step = 2 * std::acos(1 - tolerance / radius);
    return std::clamp(int(std::ceil(std::abs(sweep) / step)), 2, segmentsFor(sweep));
}

double CadGeometry::tolerance()
{
    return s_tolerance;
}

void CadGeometry::setTolerance(double tolerance)
{
    s_tolerance = tolerance;
}

void CadGeometry::ellipseArc(double cx, double cy, double rx, double ry, double rotation, double t0, double t1, PointSink &sink, bool skipFirst)
{
    const int n = segmentsFor(t1 - t0, std::max(std::abs(rx), std::abs(ry)), s_tolerance);
    const double cr = std::cos(rotation);
    const double sr = std::sin(rotation);
    for (int i = skipFirst ? 1 : 0; i <= n; ++i) {
        const double t = t0 + (t1 - t0) * i / n;
        const double ex = rx * std::cos(t);
        const double ey = ry * std::sin(t);
        sink.add(cx + ex * cr - ey * sr, cy + ex * sr + ey * cr, i == 0 || i == n);
    }
}

void CadGeometry::arc(double cx, double cy, double r, double startDeg, double endDeg, PointSink &sink)
{
    const double a0 = radians(startDeg);
    double a1 = radians(endDeg);
    while (a1 <= a0) {
        a1 += 2 * M_PI;
    }
    if (a1 - a0 > 2 * M_PI) {
        a1 -= 2 * M_PI;
    }
    ellipseArc(cx, cy, r, r, 0, a0, a1, sink);
}

void CadGeometry::arcPoints(double cx, double cy, double r, double startDeg, double endDeg, bool ccw, PointSink &sink)
{
    if (ccw) {
        const double a0 = radians(startDeg);
        double a1 = radians(endDeg);
        while (a1 <= a0) {
            a1 += 2 * M_PI;
        }
        ellipseArc(cx, cy, r, r, 0, a0, a1, sink);
    } else {
        const double a0 = -radians(startDeg);
        double a1 = -radians(endDeg);
        while (a1 >= a0) {
            a1 -= 2 * M_PI;
        }
        ellipseArc(cx, cy, r, r, 0, a0, a1, sink);
    }
}

void CadGeometry::ellipseEdge(double cx, double cy, double mx, double my, double ratio, double startDeg, double endDeg, bool ccw, PointSink &sink)
{
    const double rx = std::hypot(mx, my);
    const double rotation = std::atan2(my, mx);
    if (ccw) {
        const double t0 = radians(startDeg);
        double t1 = radians(endDeg);
        while (t1 <= t0) {
            t1 += 2 * M_PI;
        }
        ellipseArc(cx, cy, rx, rx * ratio, rotation, t0, t1, sink);
    } else {
        const double t0 = -radians(startDeg);
        double t1 = -radians(endDeg);
        while (t1 >= t0) {
            t1 -= 2 * M_PI;
        }
        ellipseArc(cx, cy, rx, rx * ratio, rotation, t0, t1, sink);
    }
}

void CadGeometry::ellipse(double cx, double cy, double mx, double my, double ratio, double start, double end, PointSink &sink)
{
    const double rx = std::hypot(mx, my);
    const double rotation = std::atan2(my, mx);
    double t1 = end;
    while (t1 <= start) {
        t1 += 2 * M_PI;
    }
    if (t1 - start > 2 * M_PI + 1e-9) {
        t1 -= 2 * M_PI;
    }
    ellipseArc(cx, cy, rx, rx * ratio, rotation, start, t1, sink);
}

void CadGeometry::bulgePolyline(const std::vector<double> &xs, const std::vector<double> &ys, const std::vector<double> &bulges, bool closed, PointSink &sink)
{
    const size_t n = xs.size();
    if (n == 0) {
        return;
    }
    sink.add(xs[0], ys[0], true);
    const size_t last = closed ? n : n - 1;
    for (size_t i = 0; i < last; ++i) {
        const size_t j = (i + 1) % n;
        const double b = i < bulges.size() ? bulges[i] : 0;
        if (std::abs(b) < 1e-9) {
            sink.add(xs[j], ys[j], true);
            continue;
        }
        const double x1 = xs[i], y1 = ys[i], x2 = xs[j], y2 = ys[j];
        const double chord = std::hypot(x2 - x1, y2 - y1);
        if (chord < 1e-12) {
            continue;
        }
        const double theta = 4 * std::atan(b);
        const double r = chord / (2 * std::sin(theta / 2));
        // The centre lies on the chord's bisector at r·cos(θ/2).
        const double mx = (x1 + x2) / 2;
        const double my = (y1 + y2) / 2;
        const double d = r * std::cos(theta / 2);
        const double nx = -(y2 - y1) / chord;
        const double ny = (x2 - x1) / chord;
        const double cx = mx + nx * d;
        const double cy = my + ny * d;
        const double a0 = std::atan2(y1 - cy, x1 - cx);
        const double radius = std::abs(r);
        const int steps = segmentsFor(theta, radius, s_tolerance);
        for (int s = 1; s <= steps; ++s) {
            const double t = a0 + theta * s / steps;
            sink.add(cx + radius * std::cos(t), cy + radius * std::sin(t), s == steps);
        }
    }
}

void CadGeometry::nurbs(int degree,
                        const std::vector<double> &knots,
                        const std::vector<double> &cx,
                        const std::vector<double> &cy,
                        const std::vector<double> &weights,
                        PointSink &sink)
{
    const int n = int(std::min(cx.size(), cy.size()));
    if (n == 0) {
        return;
    }
    const int p = std::max(degree, 1);
    // Without a valid knot vector we draw the control polygon — better than nothing.
    auto polygon = [&]() {
        for (int i = 0; i < n; ++i) {
            sink.add(cx[i], cy[i], i == 0 || i == n - 1);
        }
    };
    if (n <= p || int(knots.size()) != n + p + 1) {
        polygon();
        return;
    }
    const bool rational = int(weights.size()) == n && std::any_of(weights.begin(), weights.end(), [](double w) {
                              return std::abs(w - 1) > 1e-12;
                          });
    const double t0 = knots[p];
    const double t1 = knots[n];
    if (t1 <= t0) {
        polygon();
        return;
    }
    // Samples from the length of the control polygon and the allowed
    // deviation: small ornaments get a few points, large curves more.
    double length = 0;
    for (int i = 1; i < n; ++i) {
        length += std::hypot(cx[i] - cx[i - 1], cy[i] - cy[i - 1]);
    }
    const int cap = std::clamp(n * 8, 16, 512);
    const int samples = std::isnan(s_tolerance) || s_tolerance <= 0 ? cap : std::clamp(int(std::ceil(length / (40 * s_tolerance))), 4, cap);
    std::vector<double> dx(p + 1), dy(p + 1), dw(p + 1);
    for (int s = 0; s <= samples; ++s) {
        const double t = s == samples ? t1 : t0 + (t1 - t0) * s / samples;
        int k = p;
        while (k < n - 1 && t >= knots[k + 1]) {
            ++k;
        }
        for (int j = 0; j <= p; ++j) {
            const int idx = k - p + j;
            const double w = rational ? weights[idx] : 1;
            dx[j] = cx[idx] * w;
            dy[j] = cy[idx] * w;
            dw[j] = w;
        }
        for (int r = 1; r <= p; ++r) {
            for (int j = p; j >= r; --j) {
                const int i = k - p + j;
                const double denominator = knots[i + p - r + 1] - knots[i];
                const double alpha = denominator == 0 ? 0 : (t - knots[i]) / denominator;
                dx[j] = (1 - alpha) * dx[j - 1] + alpha * dx[j];
                dy[j] = (1 - alpha) * dy[j - 1] + alpha * dy[j];
                dw[j] = (1 - alpha) * dw[j - 1] + alpha * dw[j];
            }
        }
        const double w = dw[p] == 0 ? 1 : dw[p];
        sink.add(dx[p] / w, dy[p] / w, s == 0 || s == samples);
    }
}

void CadGeometry::throughPoints(const std::vector<double> &xs, const std::vector<double> &ys, bool closed, PointSink &sink)
{
    const int n = int(std::min(xs.size(), ys.size()));
    if (n < 3) {
        for (int i = 0; i < n; ++i) {
            sink.add(xs[i], ys[i], true);
        }
        return;
    }
    auto index = [&](int i) {
        return closed ? (i + n) % n : std::clamp(i, 0, n - 1);
    };
    const int spans = closed ? n : n - 1;
    sink.add(xs[0], ys[0], true);
    for (int i = 0; i < spans; ++i) {
        for (int s = 1; s <= 8; ++s) {
            const double t = s / 8.0;
            const double t2 = t * t;
            const double t3 = t2 * t;
            auto cr = [&](double a, double b, double c, double d) {
                return .5 * (2 * b + (-a + c) * t + (2 * a - 5 * b + 4 * c - d) * t2 + (-a + 3 * b - 3 * c + d) * t3);
            };
            sink.add(cr(xs[index(i - 1)], xs[index(i)], xs[index(i + 1)], xs[index(i + 2)]),
                     cr(ys[index(i - 1)], ys[index(i)], ys[index(i + 1)], ys[index(i + 2)]),
                     s == 8);
        }
    }
}

double CadGeometry::obliqueSkew(double degrees)
{
    return std::tan(radians(degrees));
}

namespace
{
int hsv(double hue, double s, int v)
{
    const double h = std::fmod(hue / 60.0, 6);
    const int i = int(h);
    const double f = h - i;
    const int p = int(v * (1 - s));
    const int q = int(v * (1 - s * f));
    const int t = int(v * (1 - s * (1 - f)));
    int r, g, b;
    switch (i) {
    case 0:
        r = v, g = t, b = p;
        break;
    case 1:
        r = q, g = v, b = p;
        break;
    case 2:
        r = p, g = v, b = t;
        break;
    case 3:
        r = p, g = q, b = v;
        break;
    case 4:
        r = t, g = p, b = v;
        break;
    default:
        r = v, g = p, b = q;
    }
    return (r << 16) | (g << 8) | b;
}

std::array<int, 256> aciTable()
{
    std::array<int, 256> t{};
    const int fixed[] = {0x000000, 0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFFFFFF, 0x808080, 0xC0C0C0};
    for (int i = 0; i < 10; ++i) {
        t[i] = fixed[i];
    }
    // 10–249: 24 hues every 15°, 5 brightnesses each, odd ones at half saturation.
    const int values[] = {255, 204, 153, 127, 76};
    for (int i = 10; i <= 249; ++i) {
        const double hue = ((i - 10) / 10) * 15.0;
        const int shade = (i - 10) % 10;
        t[i] = hsv(hue, shade % 2 == 0 ? 1.0 : 0.5, values[shade / 2]);
    }
    const int grays[] = {0x333333, 0x505050, 0x696969, 0x828282, 0xBEBEBE, 0xFFFFFF};
    for (int k = 0; k < 6; ++k) {
        t[250 + k] = grays[k];
    }
    return t;
}
}

int CadGeometry::aciRgb(int index)
{
    static const std::array<int, 256> table = aciTable();
    return table[std::clamp(index, 0, 255)];
}
