/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "snap.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
constexpr int Start = 1;
constexpr int EndFlag = 2;
constexpr int Curve = 4;
constexpr int MaxIntersectionCandidates = 48;

/** This many evenly spaced parallel lines are hatching, not a wall. */
constexpr int HatchMinLines = 5;
constexpr float HatchSpacingTolerance = .12f;
constexpr float HatchParallelSine = .01f;

/**
 * Characteristic points (end, intersection, centre) compete by distance from
 * the cursor, as in CAD programs. Absolute priority of ends picked the end of
 * a broken dimension line instead of the dimension tick 3 mm away.
 */
int tier(SnapKind kind)
{
    switch (kind) {
    case SnapKind::End:
    case SnapKind::Intersection:
    case SnapKind::Center:
    case SnapKind::Insertion:
    case SnapKind::AxisIntersection:
        return 0;
    case SnapKind::Perpendicular:
    case SnapKind::Midpoint:
        return 1;
    case SnapKind::Nearest:
        return 2;
    default:
        return 3;
    }
}

std::pair<float, float> nearestOnSegment(float px, float py, float x1, float y1, float x2, float y2)
{
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float len2 = dx * dx + dy * dy;
    if (len2 == 0) {
        return {x1, y1};
    }
    const float t = std::clamp(((px - x1) * dx + (py - y1) * dy) / len2, 0.f, 1.f);
    return {x1 + t * dx, y1 + t * dy};
}

/** Foot of the perpendicular from a point onto a segment; none if outside it. */
std::optional<std::pair<float, float>> foot(float px, float py, float x1, float y1, float x2, float y2)
{
    const float dx = x2 - x1;
    const float dy = y2 - y1;
    const float len2 = dx * dx + dy * dy;
    if (len2 == 0) {
        return std::nullopt;
    }
    const float t = ((px - x1) * dx + (py - y1) * dy) / len2;
    if (t < 0 || t > 1) {
        return std::nullopt;
    }
    return std::make_pair(x1 + t * dx, y1 + t * dy);
}

std::optional<std::pair<float, float>> intersect(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy)
{
    // In double precision: CAD drawings have coordinates around 10^5 and
    // products in float would lose millimetres.
    const double rX = double(bx) - ax;
    const double rY = double(by) - ay;
    const double sX = double(dx) - cx;
    const double sY = double(dy) - cy;
    const double denominator = rX * sY - rY * sX;
    if (std::abs(denominator) < 1e-12) {
        return std::nullopt;
    }
    const double qpX = double(cx) - ax;
    const double qpY = double(cy) - ay;
    const double t = (qpX * sY - qpY * sX) / denominator;
    const double u = (qpX * rY - qpY * rX) / denominator;
    constexpr double eps = 1e-6;
    if (t < -eps || t > 1 + eps || u < -eps || u > 1 + eps) {
        return std::nullopt;
    }
    // Two segments touching with their ends (sides of a polyline, pieces of
    // an arc) are not an intersection — there is an "end" or nothing.
    const bool tEnd = t < 1e-4 || t > 1 - 1e-4;
    const bool uEnd = u < 1e-4 || u > 1 - 1e-4;
    if (tEnd && uEnd) {
        return std::nullopt;
    }
    return std::make_pair(float(ax + t * rX), float(ay + t * rY));
}
}

float SnapGeometry::distanceToSegment(float px, float py, float x1, float y1, float x2, float y2)
{
    const auto [nx, ny] = nearestOnSegment(px, py, x1, y1, x2, y2);
    return std::hypot(px - nx, py - ny);
}

/** Uniform grid over the page for finding segments near the cursor. */
class SnapGeometry::Grid
{
public:
    float minX = 0;
    float minY = 0;
    float cell = 1;
    int columns = 0;
    int rows = 0;
    std::vector<int> starts{0};
    std::vector<int> items;
    std::vector<int> pointStarts{0};
    std::vector<int> pointItems;
    mutable std::vector<int> stamp;
    mutable int generation = 0;

    template<typename F>
    void forCells(float x, float y, float r, F block) const
    {
        const int c0 = std::clamp(int((x - r - minX) / cell), 0, columns - 1);
        const int c1 = std::clamp(int((x + r - minX) / cell), 0, columns - 1);
        const int r0 = std::clamp(int((y - r - minY) / cell), 0, rows - 1);
        const int r1 = std::clamp(int((y + r - minY) / cell), 0, rows - 1);
        for (int row = r0; row <= r1; ++row) {
            for (int col = c0; col <= c1; ++col) {
                block(row * columns + col);
            }
        }
    }

    std::vector<int> segmentsNear(float x, float y, float r) const
    {
        std::vector<int> out;
        if (columns == 0) {
            return out;
        }
        ++generation;
        forCells(x, y, r, [&](int c) {
            for (int k = starts[c]; k < starts[c + 1]; ++k) {
                const int i = items[k];
                if (stamp[i] != generation) {
                    stamp[i] = generation;
                    out.push_back(i);
                }
            }
        });
        return out;
    }

    /**
     * As segmentsNear(), into a reused buffer and with the caller's own
     * stamps, so it can run on another thread than snapping.
     */
    void collectNear(float x, float y, float r, std::vector<int> &out, std::vector<int> &ownStamp, int &ownGeneration) const
    {
        out.clear();
        if (columns == 0) {
            return;
        }
        ++ownGeneration;
        forCells(x, y, r, [&](int c) {
            for (int k = starts[c]; k < starts[c + 1]; ++k) {
                const int i = items[k];
                if (ownStamp[i] != ownGeneration) {
                    ownStamp[i] = ownGeneration;
                    out.push_back(i);
                }
            }
        });
    }

    std::vector<int> pointsNear(float x, float y, float r) const
    {
        std::vector<int> out;
        if (columns == 0) {
            return out;
        }
        forCells(x, y, r, [&](int c) {
            for (int k = pointStarts[c]; k < pointStarts[c + 1]; ++k) {
                out.push_back(pointItems[k]);
            }
        });
        return out;
    }

    static std::unique_ptr<Grid> build(const std::vector<float> &c, const std::vector<float> &p)
    {
        auto grid = std::make_unique<Grid>();
        const int n = int(c.size() / 4);
        const int pn = int(p.size() / 2);
        grid->stamp.assign(n, 0);
        if (n == 0 && pn == 0) {
            return grid;
        }
        float minX = std::numeric_limits<float>::max();
        float minY = minX;
        float maxX = -minX;
        float maxY = -minX;
        for (size_t k = 0; k < c.size(); k += 2) {
            minX = std::min(minX, c[k]);
            maxX = std::max(maxX, c[k]);
            minY = std::min(minY, c[k + 1]);
            maxY = std::max(maxY, c[k + 1]);
        }
        for (size_t k = 0; k < p.size(); k += 2) {
            minX = std::min(minX, p[k]);
            maxX = std::max(maxX, p[k]);
            minY = std::min(minY, p[k + 1]);
            maxY = std::max(maxY, p[k + 1]);
        }
        const float w = std::max(maxX - minX, 1e-3f);
        const float h = std::max(maxY - minY, 1e-3f);
        // About one segment per cell, but no more than 512×512.
        const int target = std::clamp(int(std::sqrt(double(std::max(n, 1)))), 1, 512);
        const float cell = std::max(w, h) / target;
        const int columns = int(w / cell) + 1;
        const int rows = int(h / cell) + 1;
        grid->minX = minX;
        grid->minY = minY;
        grid->cell = cell;
        grid->columns = columns;
        grid->rows = rows;

        auto cellsOf = [&](float x1, float y1, float x2, float y2, auto block) {
            const int c0 = std::clamp(int((std::min(x1, x2) - minX) / cell), 0, columns - 1);
            const int c1 = std::clamp(int((std::max(x1, x2) - minX) / cell), 0, columns - 1);
            const int r0 = std::clamp(int((std::min(y1, y2) - minY) / cell), 0, rows - 1);
            const int r1 = std::clamp(int((std::max(y1, y2) - minY) / cell), 0, rows - 1);
            // A long diagonal line crosses only some cells of its rectangle.
            const bool diagonal = c1 > c0 && r1 > r0;
            for (int row = r0; row <= r1; ++row) {
                for (int col = c0; col <= c1; ++col) {
                    if (diagonal) {
                        const float cx = minX + (col + .5f) * cell;
                        const float cy = minY + (row + .5f) * cell;
                        if (distanceToSegment(cx, cy, x1, y1, x2, y2) > cell * .71f) {
                            continue;
                        }
                    }
                    block(row * columns + col);
                }
            }
        };

        const int cells = columns * rows;
        std::vector<int> counts(cells + 1, 0);
        for (int i = 0; i < n; ++i) {
            cellsOf(c[4 * i], c[4 * i + 1], c[4 * i + 2], c[4 * i + 3], [&](int k) {
                counts[k]++;
            });
        }
        grid->starts.assign(cells + 1, 0);
        for (int k = 0; k < cells; ++k) {
            grid->starts[k + 1] = grid->starts[k] + counts[k];
        }
        std::vector<int> fill = grid->starts;
        grid->items.assign(grid->starts[cells], 0);
        for (int i = 0; i < n; ++i) {
            cellsOf(c[4 * i], c[4 * i + 1], c[4 * i + 2], c[4 * i + 3], [&](int k) {
                grid->items[fill[k]++] = i;
            });
        }

        auto pointCell = [&](int k) {
            const int col = std::clamp(int((p[2 * k] - minX) / cell), 0, columns - 1);
            const int row = std::clamp(int((p[2 * k + 1] - minY) / cell), 0, rows - 1);
            return row * columns + col;
        };
        std::vector<int> pc(cells + 1, 0);
        for (int k = 0; k < pn; ++k) {
            pc[pointCell(k)]++;
        }
        grid->pointStarts.assign(cells + 1, 0);
        for (int k = 0; k < cells; ++k) {
            grid->pointStarts[k + 1] = grid->pointStarts[k] + pc[k];
        }
        std::vector<int> pFill = grid->pointStarts;
        grid->pointItems.assign(pn, 0);
        for (int k = 0; k < pn; ++k) {
            grid->pointItems[pFill[pointCell(k)]++] = k;
        }
        return grid;
    }
};

void SnapGeometry::Builder::line(float x1, float y1, float x2, float y2)
{
    add(x1, y1, x2, y2, Start | EndFlag);
}

void SnapGeometry::Builder::curve(const std::vector<float> &xy)
{
    const int n = int(xy.size() / 2);
    for (int i = 0; i < n - 1; ++i) {
        int f = Curve;
        if (i == 0) {
            f |= Start;
        }
        if (i == n - 2) {
            f |= EndFlag;
        }
        add(xy[2 * i], xy[2 * i + 1], xy[2 * i + 2], xy[2 * i + 3], f);
    }
}

void SnapGeometry::Builder::segment(float x1, float y1, float x2, float y2, bool startVertex, bool endVertex)
{
    int f = 0;
    if (startVertex) {
        f |= Start;
    }
    if (endVertex) {
        f |= EndFlag;
    }
    if (!(startVertex && endVertex)) {
        f |= Curve;
    }
    add(x1, y1, x2, y2, f);
}

void SnapGeometry::Builder::center(float x, float y)
{
    point(x, y, SnapKind::Center);
}

void SnapGeometry::Builder::insertion(float x, float y)
{
    point(x, y, SnapKind::Insertion);
}

void SnapGeometry::Builder::point(float x, float y, SnapKind kind)
{
    m_points.push_back(x);
    m_points.push_back(y);
    m_pointKinds.push_back(quint8(kind));
}

void SnapGeometry::Builder::add(float x1, float y1, float x2, float y2, int flags)
{
    if (!(std::isfinite(x1) && std::isfinite(y1) && std::isfinite(x2) && std::isfinite(y2))) {
        return;
    }
    if (x1 == x2 && y1 == y2) {
        return;
    }
    m_coords.insert(m_coords.end(), {x1, y1, x2, y2});
    m_flags.push_back(quint8(flags));
}

std::shared_ptr<const SnapGeometry> SnapGeometry::Builder::build()
{
    std::shared_ptr<SnapGeometry> geometry(new SnapGeometry);
    geometry->m_coords = std::move(m_coords);
    geometry->m_flags = std::move(m_flags);
    geometry->m_points = std::move(m_points);
    geometry->m_pointKinds = std::move(m_pointKinds);
    geometry->m_grid = Grid::build(geometry->m_coords, geometry->m_points);
    return geometry;
}

SnapResult SnapGeometry::snap(float x, float y, float radius, const std::optional<SnapResult> &from, bool axisLock, bool edgesOnly) const
{
    if (axisLock && from) {
        const bool horizontal = std::abs(x - from->x) >= std::abs(y - from->y);
        return horizontal ? snapOnLine(x, y, radius, *from, 1, 0, edgesOnly) : snapOnLine(x, y, radius, *from, 0, 1, edgesOnly);
    }

    const bool skipHatching = edgesOnly && hatchingRecognized();
    const std::vector<int> candidates = m_grid->segmentsNear(x, y, radius);
    std::optional<SnapResult> best;
    int bestPriority = std::numeric_limits<int>::max();
    float bestDistance = std::numeric_limits<float>::max();

    auto offer = [&](float px, float py, SnapKind kind, bool strong = true) {
        const float raw = std::hypot(px - x, py - y);
        if (raw > radius) {
            return;
        }
        // An intersection counts as twice as close: the "+" of a dimension
        // has its ends a millimetre from the centre, and the centre is what
        // the dimension measures. The same for circle centres and insertion
        // points — the outline of a dimension dot crosses the line 1–2 mm away.
        const bool bonus = strong
            && (kind == SnapKind::Intersection || kind == SnapKind::AxisIntersection || kind == SnapKind::Center || kind == SnapKind::Insertion);
        const float d = bonus ? raw * .5f : raw;
        const int priority = tier(kind);
        // Within one tier the closer one wins; on a tie (the same point found
        // twice) the more important kind — "perpendicular" before "midpoint".
        const bool better = priority < bestPriority
            || (priority == bestPriority
                && (d < bestDistance - 1e-4f || (d <= bestDistance + 1e-4f && int(kind) < (best ? int(best->kind) : std::numeric_limits<int>::max()))));
        if (better) {
            best = SnapResult{px, py, kind};
            bestPriority = priority;
            bestDistance = d;
        }
    };

    for (int i : m_grid->pointsNear(x, y, radius)) {
        offer(m_points[2 * i], m_points[2 * i + 1], SnapKind(m_pointKinds[i]));
    }

    // Intersections only between segments near the cursor, and a limited
    // number of the nearest: a dense drawing has hundreds.
    std::vector<int> near;
    near.reserve(candidates.size());
    for (int i : candidates) {
        const float *s = &m_coords[i * 4];
        if (distanceToSegment(x, y, s[0], s[1], s[2], s[3]) > radius) {
            continue;
        }
        const int f = m_flags[i];
        if (skipHatching && m_hatch[i]) {
            continue;
        }
        near.push_back(i);
        if (f & Start) {
            offer(s[0], s[1], SnapKind::End);
        }
        if (f & EndFlag) {
            offer(s[2], s[3], SnapKind::End);
        }
        if (!(f & Curve)) {
            offer((s[0] + s[2]) / 2, (s[1] + s[3]) / 2, SnapKind::Midpoint);
        }
        const auto [nx, ny] = nearestOnSegment(x, y, s[0], s[1], s[2], s[3]);
        offer(nx, ny, SnapKind::Nearest);
        if (from && !(f & Curve)) {
            if (const auto p = foot(from->x, from->y, s[0], s[1], s[2], s[3])) {
                offer(p->first, p->second, SnapKind::Perpendicular);
            }
        }
    }
    if (int(near.size()) > MaxIntersectionCandidates) {
        std::sort(near.begin(), near.end(), [&](int a, int b) {
            const float *sa = &m_coords[a * 4];
            const float *sb = &m_coords[b * 4];
            return distanceToSegment(x, y, sa[0], sa[1], sa[2], sa[3]) < distanceToSegment(x, y, sb[0], sb[1], sb[2], sb[3]);
        });
    }
    const int limit = std::min(int(near.size()), MaxIntersectionCandidates);
    for (int a = 0; a < limit; ++a) {
        const float *s = &m_coords[near[a] * 4];
        for (int b = a + 1; b < limit; ++b) {
            const float *t = &m_coords[near[b] * 4];
            if (const auto hit = intersect(s[0], s[1], s[2], s[3], t[0], t[1], t[2], t[3])) {
                // An intersection with a curve (the outline of a dimension
                // dot) gets no bonus — the dimension point is the dot's centre.
                const bool curve = (m_flags[near[a]] | m_flags[near[b]]) & Curve;
                offer(hit->first, hit->second, SnapKind::Intersection, !curve);
            }
        }
    }
    return best.value_or(SnapResult{x, y, SnapKind::None});
}

SnapResult SnapGeometry::snapOnLine(float x, float y, float radius, const SnapResult &from, float dirX, float dirY, bool edgesOnly) const
{
    // Cursor on the line through the first point; on it we look for an
    // intersection with a drawing line — exactly "distance from the wall".
    const float length = std::hypot(dirX, dirY);
    if (length == 0) {
        return {x, y, SnapKind::None};
    }
    const float ux = dirX / length;
    const float uy = dirY / length;
    const float t = (x - from.x) * ux + (y - from.y) * uy;
    const float ax = from.x + t * ux;
    const float ay = from.y + t * uy;
    std::optional<SnapResult> best;
    float bestDistance = std::numeric_limits<float>::max();
    const bool skipHatching = edgesOnly && hatchingRecognized();
    for (int i : m_grid->segmentsNear(ax, ay, radius)) {
        if (skipHatching && m_hatch[i]) {
            continue;
        }
        const float *s = &m_coords[i * 4];
        const auto hit = intersect(ax - radius * ux, ay - radius * uy, ax + radius * ux, ay + radius * uy, s[0], s[1], s[2], s[3]);
        if (!hit) {
            continue;
        }
        const float d = std::hypot(hit->first - ax, hit->second - ay);
        if (d < bestDistance) {
            bestDistance = d;
            best = SnapResult{hit->first, hit->second, SnapKind::AxisIntersection};
        }
    }
    return best.value_or(SnapResult{ax, ay, SnapKind::Axis});
}

std::optional<std::array<float, 4>> SnapGeometry::nearestSegment(float x, float y, float radius, bool edgesOnly) const
{
    const bool skipHatching = edgesOnly && hatchingRecognized();
    int best = -1;
    float bestDistance = radius;
    for (int i : m_grid->segmentsNear(x, y, radius)) {
        if (skipHatching && m_hatch[i]) {
            continue;
        }
        const float *s = &m_coords[i * 4];
        const float d = distanceToSegment(x, y, s[0], s[1], s[2], s[3]);
        if (d <= bestDistance) {
            bestDistance = d;
            best = i;
        }
    }
    if (best < 0) {
        return std::nullopt;
    }
    const float *s = &m_coords[best * 4];
    return std::array<float, 4>{s[0], s[1], s[2], s[3]};
}

void SnapGeometry::recognizeHatching(const std::atomic<bool> &keepGoing) const
{
    std::lock_guard locker(m_hatchingMutex);
    if (!m_hatchingRecognized && markHatching(keepGoing)) {
        m_hatchingRecognized = true;
    }
}

bool SnapGeometry::hatchingRecognized() const
{
    return m_hatchingRecognized;
}

bool SnapGeometry::markHatching(const std::atomic<bool> &keepGoing) const
{
    // A segment is hatching if it forms, with its neighbours, a family of at
    // least HatchMinLines parallel lines at equal spacing. An edge parallel
    // to the hatching may lie exactly one spacing from the first line; what
    // tells it apart is that it meets another line end to end in a corner.
    const int n = segmentCount();
    if (n < HatchMinLines) {
        m_hatch.assign(n, 0);
        return true;
    }
    // Marks are collected aside and published at the end: snapping goes on
    // meanwhile on the main thread.
    std::vector<quint8> hatch(n, 0);
    std::vector<float> offsets;
    std::vector<int> near;
    std::vector<int> buffer;
    std::vector<int> stamp(n, 0);
    int generation = 0;
    for (int i = 0; i < n; ++i) {
        if ((i & 4095) == 0 && !keepGoing) {
            return false;
        }
        if (m_flags[i] & Curve) {
            continue;
        }
        const float *s = &m_coords[i * 4];
        const float dx = s[2] - s[0];
        const float dy = s[3] - s[1];
        const float length = std::hypot(dx, dy);
        const float ux = dx / length;
        const float uy = dy / length;
        const float mx = (s[0] + s[2]) / 2;
        const float my = (s[1] + s[3]) / 2;
        float radius = m_grid->cell * 1.5f;
        float spacing = 0;
        int found = 0;
        for (int attempt = 0; attempt <= 1; ++attempt) {
            found = 0;
            offsets.clear();
            spacing = std::numeric_limits<float>::max();
            m_grid->collectNear(mx, my, radius, near, stamp, generation);
            for (int j : near) {
                if (j == i || (m_flags[j] & Curve)) {
                    continue;
                }
                const float *q = &m_coords[j * 4];
                const float ex = q[2] - q[0];
                const float ey = q[3] - q[1];
                const float other = std::hypot(ex, ey);
                if (std::abs(ux * ey - uy * ex) > HatchParallelSine * other) {
                    continue;
                }
                // Distance of the middle from the neighbour's line, signed.
                const float t = (q[0] - mx) * -uy + (q[1] - my) * ux;
                if (std::abs(t) > radius || std::abs(t) < radius * 1e-4f) {
                    continue;
                }
                // The perpendicular through the middle must hit the neighbour.
                const float a = (q[0] - mx) * ux + (q[1] - my) * uy;
                const float b = (q[2] - mx) * ux + (q[3] - my) * uy;
                const float slack = other * .05f;
                if (std::min(a, b) > slack || std::max(a, b) < -slack) {
                    continue;
                }
                offsets.push_back(t);
                ++found;
                spacing = std::min(spacing, std::abs(t));
            }
            // The family must fit into the searched circle; sparse hatching
            // gets a second, wider search.
            const float needed = spacing * (HatchMinLines - 1) * (1 + HatchSpacingTolerance);
            if (attempt == 1 || (found > 0 && needed <= radius)) {
                break;
            }
            radius = found > 0 ? needed : radius * 3;
        }
        if (found < HatchMinLines - 1) {
            continue;
        }
        auto lineAt = [&](int k) {
            const float wanted = k * spacing;
            return std::any_of(offsets.cbegin(), offsets.cend(), [&](float offset) {
                return std::abs(offset - wanted) <= HatchSpacingTolerance * spacing;
            });
        };
        int run = 1;
        for (int k = 1; run < HatchMinLines && lineAt(k); ++k) {
            ++run;
        }
        for (int k = -1; run < HatchMinLines && lineAt(k); --k) {
            ++run;
        }
        if (run < HatchMinLines) {
            continue;
        }
        const float tolerance = spacing * .05f;
        if (sharesVertex(i, s[0], s[1], ux, uy, tolerance, buffer, stamp, generation)
            || sharesVertex(i, s[2], s[3], ux, uy, tolerance, buffer, stamp, generation)) {
            continue;
        }
        hatch[i] = 1;
    }
    m_hatch = std::move(hatch);
    return true;
}

bool SnapGeometry::sharesVertex(int self,
                                float x,
                                float y,
                                float ux,
                                float uy,
                                float tolerance,
                                std::vector<int> &buffer,
                                std::vector<int> &stamp,
                                int &generation) const
{
    // A continuation of the same line is not a corner: a line is sometimes
    // written in several pieces.
    m_grid->collectNear(x, y, tolerance, buffer, stamp, generation);
    for (int j : buffer) {
        if (j == self) {
            continue;
        }
        const float *q = &m_coords[j * 4];
        if (std::hypot(q[0] - x, q[1] - y) > tolerance && std::hypot(q[2] - x, q[3] - y) > tolerance) {
            continue;
        }
        const float ex = q[2] - q[0];
        const float ey = q[3] - q[1];
        if (std::abs(ux * ey - uy * ex) > HatchParallelSine * std::hypot(ex, ey)) {
            return true;
        }
    }
    return false;
}
