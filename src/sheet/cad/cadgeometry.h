/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CAD_GEOMETRY_H
#define CAD_GEOMETRY_H

#include <vector>

/** Receiver of polyline points; @p vertex tells whether it is a real vertex. */
class PointSink
{
public:
    virtual ~PointSink() = default;
    virtual void add(double x, double y, bool vertex) = 0;
};

/** Growing array of coordinates. */
class CadPoints : public PointSink
{
public:
    void add(double x, double y, bool) override
    {
        data.push_back(x);
        data.push_back(y);
    }
    bool empty() const
    {
        return data.empty();
    }
    std::vector<double> data;
};

/**
 * Arcs, ellipses and curves as polylines.
 * Ported from ARMA Files (viewer/cad/CadGeometry.kt).
 */
namespace CadGeometry
{
/** Segments per full circle — at deep zoom facets are a fraction of the radius. */
constexpr int FullCircleSegments = 128;

int segmentsFor(double sweep);

/** Segments for an arc of @p radius with chord deviation @p tolerance. */
int segmentsFor(double sweep, double radius, double tolerance);

/** Allowed arc deviation for the scene being built on this thread; NaN = none. */
double tolerance();
void setTolerance(double tolerance);

/** Elliptic arc from parameter t0 to t1 (positive = counter-clockwise). Ends are vertices. */
void ellipseArc(double cx, double cy, double rx, double ry, double rotation, double t0, double t1, PointSink &sink, bool skipFirst = false);

/** Counter-clockwise circular arc, angles in degrees (as in ARC). */
void arc(double cx, double cy, double r, double startDeg, double endDeg, PointSink &sink);

/** Arc edge of a hatch; clockwise arcs have mirrored angles in DXF. */
void arcPoints(double cx, double cy, double r, double startDeg, double endDeg, bool ccw, PointSink &sink);

void ellipseEdge(double cx, double cy, double mx, double my, double ratio, double startDeg, double endDeg, bool ccw, PointSink &sink);

/** ELLIPSE: parameters in radians, counter-clockwise. */
void ellipse(double cx, double cy, double mx, double my, double ratio, double start, double end, PointSink &sink);

/** Polyline with bulges: a bulge is the tangent of a quarter of the arc's central angle. */
void bulgePolyline(const std::vector<double> &xs, const std::vector<double> &ys, const std::vector<double> &bulges, bool closed, PointSink &sink);

/** NURBS curve sampled with de Boor's algorithm. */
void nurbs(int degree, const std::vector<double> &knots, const std::vector<double> &cx, const std::vector<double> &cy, const std::vector<double> &weights, PointSink &sink);

/** Curve through fit points (no control points): Catmull-Rom. */
void throughPoints(const std::vector<double> &xs, const std::vector<double> &ys, bool closed, PointSink &sink);

/** Text slant as a tangent — for skewing the font. */
double obliqueSkew(double degrees);

/** AutoCAD Color Index as 0xRRGGBB. */
int aciRgb(int index);
}

#endif
