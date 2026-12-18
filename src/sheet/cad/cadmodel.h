/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CAD_MODEL_H
#define CAD_MODEL_H

#include <QHash>
#include <QList>
#include <QString>

#include <memory>
#include <optional>
#include <vector>

/**
 * Drawing objects almost as they are in DXF. Coordinates of planar objects
 * (arc, polyline, text, insert, hatch) are in the object coordinate system
 * (OCS) given by the extrusion vector.
 *
 * Ported from ARMA Files (viewer/cad/CadModel.kt).
 */
struct CadEntity {
    enum class Type {
        Line,
        Point,
        Circle,
        Arc,
        Ellipse,
        Polyline,
        Spline,
        Text,
        MText,
        Insert,
        Dimension,
        Leader,
        Hatch,
        Solid,
        Wipeout,
    };

    explicit CadEntity(Type type)
        : type(type)
    {
    }
    virtual ~CadEntity() = default;

    const Type type;
    QString layer = QStringLiteral("0");
    /** ACI colour: 0 = BYBLOCK, 256 = BYLAYER. */
    int color = 256;
    /** RGB from group 420; wins over ACI. */
    std::optional<int> trueColor;
    QString lineType = QStringLiteral("BYLAYER");
    /** Hundredths of a millimetre; -1 BYLAYER, -2 BYBLOCK, -3 default. */
    int lineWeight = -1;
    double lineTypeScale = 1.0;
    bool invisible = false;
    /** Opacity 0–255 from group 440. */
    int alpha = 255;
    /** Object of the paper space (group 67). */
    bool paperSpace = false;
    double ex = 0;
    double ey = 0;
    double ez = 1;

    bool hasOcs() const
    {
        return !(ex == 0 && ey == 0 && ez > 0);
    }
};

using CadEntityPtr = std::shared_ptr<CadEntity>;

struct CadLine : CadEntity {
    CadLine(double x1, double y1, double x2, double y2)
        : CadEntity(Type::Line)
        , x1(x1)
        , y1(y1)
        , x2(x2)
        , y2(y2)
    {
    }
    double x1, y1, x2, y2;
};

struct CadPoint : CadEntity {
    CadPoint(double x, double y)
        : CadEntity(Type::Point)
        , x(x)
        , y(y)
    {
    }
    double x, y;
};

struct CadCircle : CadEntity {
    CadCircle(double cx, double cy, double r)
        : CadEntity(Type::Circle)
        , cx(cx)
        , cy(cy)
        , r(r)
    {
    }
    double cx, cy, r;
};

/** Counter-clockwise arc from start to end, in degrees. */
struct CadArc : CadEntity {
    CadArc(double cx, double cy, double r, double start, double end)
        : CadEntity(Type::Arc)
        , cx(cx)
        , cy(cy)
        , r(r)
        , start(start)
        , end(end)
    {
    }
    double cx, cy, r, start, end;
};

/** Ellipse in world coordinates: major axis as a vector, parameters in radians. */
struct CadEllipse : CadEntity {
    CadEllipse(double cx, double cy, double mx, double my, double ratio, double start, double end)
        : CadEntity(Type::Ellipse)
        , cx(cx)
        , cy(cy)
        , mx(mx)
        , my(my)
        , ratio(ratio)
        , start(start)
        , end(end)
    {
    }
    double cx, cy, mx, my, ratio, start, end;
};

/** Planar or 3D polyline; bulges describe arcs between vertices. */
struct CadPolyline : CadEntity {
    CadPolyline()
        : CadEntity(Type::Polyline)
    {
    }
    std::vector<double> xs, ys, bulges;
    bool closed = false;
    /** Constant width (group 43): a wide polyline is drawn as a band. */
    double width = 0;
    /** World coordinates, not OCS (3D polyline). */
    bool world = false;
};

struct CadSpline : CadEntity {
    CadSpline()
        : CadEntity(Type::Spline)
    {
    }
    int degree = 3;
    std::vector<double> knots, controlX, controlY, weights, fitX, fitY;
    bool closed = false;
};

struct CadText : CadEntity {
    CadText()
        : CadEntity(Type::Text)
    {
    }
    double x = 0, y = 0;
    /** Second alignment point (11/21), used for alignments other than left-baseline. */
    std::optional<double> ax, ay;
    double height = 1;
    /** Degrees. */
    double rotation = 0;
    double widthFactor = 1;
    double oblique = 0;
    QString text;
    int hAlign = 0;
    int vAlign = 0;
    QString style = QStringLiteral("STANDARD");
    bool mirrorX = false;
    bool mirrorY = false;
};

struct CadMText : CadEntity {
    CadMText()
        : CadEntity(Type::MText)
    {
    }
    double x = 0, y = 0;
    double height = 1;
    double width = 0;
    /** 1..9: top-left, top-centre, top-right, … bottom-right. */
    int attachment = 1;
    /** Radians. */
    double rotation = 0;
    QString text;
    double lineSpacing = 1;
    QString style = QStringLiteral("STANDARD");
};

struct CadInsert : CadEntity {
    CadInsert()
        : CadEntity(Type::Insert)
    {
    }
    QString block;
    double x = 0, y = 0;
    double sx = 1, sy = 1;
    /** Degrees. */
    double rotation = 0;
    int columns = 1, rows = 1;
    double columnSpacing = 0, rowSpacing = 0;
    QList<std::shared_ptr<CadText>> attributes;
};

/** A dimension is drawn as the anonymous block (*D…) prepared by the CAD program. */
struct CadDimension : CadEntity {
    CadDimension()
        : CadEntity(Type::Dimension)
    {
    }
    QString block;
    QString text;
};

struct CadLeader : CadEntity {
    CadLeader()
        : CadEntity(Type::Leader)
    {
    }
    std::vector<double> xs, ys;
    bool arrow = true;
};

struct HatchLine {
    /** Degrees. */
    double angle = 0;
    double baseX = 0, baseY = 0;
    double offsetX = 0, offsetY = 0;
    std::vector<double> dashes;
};

/** Hatch: outlines and — for a pattern — line families from the definition in the file. */
struct CadHatch : CadEntity {
    CadHatch()
        : CadEntity(Type::Hatch)
    {
    }
    bool solid = false;
    std::vector<std::vector<double>> loops;
    std::vector<HatchLine> pattern;
};

/** SOLID/TRACE: filled triangle or quad (vertex order 1-2-4-3). */
struct CadSolid : CadEntity {
    CadSolid()
        : CadEntity(Type::Solid)
    {
    }
    double xs[4] = {};
    double ys[4] = {};
    bool filled = true;
};

/** Mask drawn in the background colour. */
struct CadWipeout : CadEntity {
    CadWipeout()
        : CadEntity(Type::Wipeout)
    {
    }
    std::vector<double> xs, ys;
};

struct CadLayer {
    QString name;
    int color = 7;
    std::optional<int> trueColor;
    QString lineType = QStringLiteral("CONTINUOUS");
    int lineWeight = -3;
    bool off = false;
    bool frozen = false;
    bool locked = false;
    bool plot = true;
};

/** Line pattern: dash (+) and gap (−) lengths in drawing units; 0 is a dot. */
struct CadLineType {
    QString name;
    std::vector<double> pattern;
};

struct CadTextStyle {
    QString name;
    QString font;
    double height = 0;
    double widthFactor = 1;
    double oblique = 0;
};

struct CadBlock {
    QString name;
    double baseX = 0, baseY = 0;
    int flags = 0;
    std::vector<CadEntityPtr> entities;

    /** External block (XREF): its content is in another file. */
    bool external() const
    {
        return flags & 4;
    }
};

struct CadHeader {
    QString version;
    int insUnits = 0;
    double lineTypeScale = 1;
    bool measurementMetric = true;
    std::optional<std::pair<double, double>> extMin, extMax;
};

/** The drawing without model space objects — those go straight to the scene builder. */
struct CadDrawing {
    CadHeader header;
    /** In file order (keys upper case where noted). */
    QList<QString> layerOrder;
    QHash<QString, CadLayer> layers;
    QHash<QString, CadLineType> lineTypes; ///< upper case names
    QHash<QString, CadTextStyle> styles; ///< upper case names
    QHash<QString, std::shared_ptr<CadBlock>> blocks; ///< upper case names
    /** Kinds of objects we cannot draw, with their counts. */
    QHash<QString, int> skipped;
};

#endif
