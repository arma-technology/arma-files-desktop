/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_SNAP_H
#define SHEET_SNAP_H

#include <QList>
#include <QPointF>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

/** Kind of point the measuring cursor snapped to. Order = tie-break order. */
enum class SnapKind {
    End,
    Intersection,
    Center,
    Insertion,
    Perpendicular,
    AxisIntersection,
    Midpoint,
    Nearest,
    Axis,
    None,
};

/** Snap result in page units. */
struct SnapResult {
    float x = 0;
    float y = 0;
    SnapKind kind = SnapKind::None;
};

/**
 * Lines and special points of a page for snapping, in page units (Y down).
 * Curves come in as polylines, but their inner vertices are not "ends" —
 * otherwise a door arc would pull the cursor every few millimetres.
 *
 * Ported from ARMA Files (viewer/sheet/Snap.kt).
 */
class SnapGeometry
{
public:
    class Builder
    {
    public:
        /** Straight segment: both ends and the middle snap. */
        void line(float x1, float y1, float x2, float y2);
        /** Curve flattened to a polyline: snaps only at its ends and "on the line". */
        void curve(const std::vector<float> &xy);
        /**
         * Segment with its ends described: a real vertex snaps as "end", and
         * a segment without two vertices is a piece of a curve (no midpoint).
         */
        void segment(float x1, float y1, float x2, float y2, bool startVertex, bool endVertex);
        /** Centre of a circle. */
        void center(float x, float y);
        /** Insertion point of a block. */
        void insertion(float x, float y);

        int size() const
        {
            return int(m_flags.size());
        }

        std::shared_ptr<const SnapGeometry> build();

    private:
        void add(float x1, float y1, float x2, float y2, int flags);
        void point(float x, float y, SnapKind kind);

        std::vector<float> m_coords;
        std::vector<quint8> m_flags;
        std::vector<float> m_points;
        std::vector<quint8> m_pointKinds;
    };

    int segmentCount() const
    {
        return int(m_flags.size());
    }

    /**
     * Best point within @p radius of the cursor (@p x, @p y).
     * @param from first point of the measurement, enables perpendicular snapping
     * @param axisLock cursor led along the horizontal or vertical axis through @p from
     * @param edgesOnly skips hatching lines, leaving shape edges
     */
    SnapResult snap(float x, float y, float radius, const std::optional<SnapResult> &from = std::nullopt, bool axisLock = false, bool edgesOnly = false) const;

    static float distanceToSegment(float px, float py, float x1, float y1, float x2, float y2);

    /**
     * Cursor on the line through @p from with direction (@p dirX, @p dirY) —
     * a guide parallel or perpendicular to a chosen line. As on an axis, an
     * intersection with a drawing line is looked for on it.
     */
    SnapResult snapOnLine(float x, float y, float radius, const SnapResult &from, float dirX, float dirY, bool edgesOnly = false) const;

    /** Segment nearest to the cursor within @p radius — the reference line of a guide. */
    std::optional<std::array<float, 4>> nearestSegment(float x, float y, float radius, bool edgesOnly = false) const;

    /**
     * Finds hatching lines (needed only to skip them). Slow on dense
     * drawings — a million segments take minutes — so it runs once, on a
     * worker thread, when the user asks for it. Until then edgesOnly is ignored.
     * Stops early (and can be run again) once @p keepGoing turns false.
     */
    void recognizeHatching(const std::atomic<bool> &keepGoing) const;
    bool hatchingRecognized() const;

private:
    class Grid;

    SnapGeometry() = default;
    bool markHatching(const std::atomic<bool> &keepGoing) const;
    bool sharesVertex(int self, float x, float y, float ux, float uy, float tolerance, std::vector<int> &buffer, std::vector<int> &stamp, int &generation) const;

    std::vector<float> m_coords;
    std::vector<quint8> m_flags;
    /** Hatching marks, valid once m_hatchingRecognized is set. */
    mutable std::vector<quint8> m_hatch;
    std::vector<float> m_points;
    std::vector<quint8> m_pointKinds;
    std::unique_ptr<Grid> m_grid;
    mutable std::mutex m_hatchingMutex;
    mutable std::atomic<bool> m_hatchingRecognized{false};

    friend class Builder;
};

#endif
