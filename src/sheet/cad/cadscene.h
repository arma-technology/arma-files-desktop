/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CAD_SCENE_H
#define CAD_SCENE_H

#include "../snap.h"
#include "cadgeometry.h"
#include "cadmodel.h"

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <array>
#include <memory>
#include <optional>
#include <vector>

/** Line style: colour, width and dash pattern in drawing units. */
struct StrokeStyle {
    /** ARGB; Foreground means "white on dark, black on light" (ACI 7). */
    quint32 color = 0;
    float widthMm = 0.25f;
    std::vector<float> dashes;

    static constexpr quint32 Foreground = 0;
    static constexpr quint32 Background = 1;

    bool operator==(const StrokeStyle &other) const = default;
};

size_t qHash(const StrokeStyle &style, size_t seed = 0);

struct SceneText {
    /** Anchor in scene coordinates. */
    float x = 0, y = 0;
    /** Second point for text aligned or fitted between two points. */
    float x2 = 0, y2 = 0;
    float height = 1;
    /** Radians, counter-clockwise (world). */
    float rotation = 0;
    float widthFactor = 1;
    float skew = 0;
    QStringList lines;
    float lineAdvance = 0;
    /** MTEXT wrapping width; 0 without wrapping. */
    float wrapWidth = 0;
    /** 0 left, 1 centre, 2 right, 3 aligned, 4 middle, 5 fit. */
    int hAlign = 0;
    /** 0 baseline, 1 bottom, 2 middle, 3 top. */
    int vAlign = 0;
    quint32 color = 0;
    int layer = 0;

    QString text() const
    {
        return lines.join(QLatin1Char('\n'));
    }
};

/** Polylines in one array: starts, lengths and attributes. */
struct Shapes {
    std::vector<float> coords;
    std::vector<bool> vertex;
    int points = 0;
    int count = 0;
    std::vector<int> start, length, style, layer;
    std::vector<quint8> flags;
    std::vector<float> box;

    static constexpr int Closed = 1;
    static constexpr int NoSnap = 2;
    static constexpr int Dot = 4;
    static constexpr int Wipeout = 8;
    static constexpr int Curve = 16;
    /** A fill belonging to the outline group of one hatch (holes). */
    static constexpr int HoleGroup = 32;
    static constexpr int GroupStart = 64;

    void begin(int styleIndex, int layerIndex, int flag);
    void point(float x, float y, bool isVertex);
    /** Closes the current shape; an empty or one-point one (except a dot) is dropped. */
    void end();
};

/**
 * The drawing turned into what can be drawn: polylines, fills and texts in
 * world coordinates (Y up), with blocks expanded. Coordinates are floats
 * relative to the first point of the drawing: drawings sit hundreds of
 * kilometres from the origin, where floats would lose millimetres.
 *
 * Ported from ARMA Files (viewer/cad/CadScene.kt).
 */
class CadScene
{
public:
    double originX = 0, originY = 0;
    /** minX, minY, maxX, maxY relative to the origin. */
    float bounds[4] = {0, 0, 1, 1};
    Shapes strokes;
    Shapes fills;
    std::vector<SceneText> texts;
    std::vector<StrokeStyle> styles;
    QStringList layerNames;
    std::vector<quint32> layerColors;
    std::vector<bool> layerInitiallyVisible;
    QHash<QString, int> skipped;
    /** Millimetres per drawing unit from $INSUNITS; none without units. */
    std::optional<double> mmPerUnit;
    std::vector<float> centers;
    std::vector<float> insertions;

    float width() const
    {
        return bounds[2] - bounds[0];
    }
    float height() const
    {
        return bounds[3] - bounds[1];
    }
    /** Scene point → page point (top left origin, Y down). */
    float pageX(float x) const
    {
        return x - bounds[0];
    }
    float pageY(float y) const
    {
        return bounds[3] - y;
    }

    /** Lines for snapping in page coordinates; hatches and texts are left out. */
    std::shared_ptr<const SnapGeometry> snapGeometry(const std::vector<bool> &visible) const;

    /** $INSUNITS → millimetres per unit. */
    static std::optional<double> unitsToMm(int code);
};

/**
 * Builds the scene: expands blocks (with MINSERT arrays), inherits colour,
 * layer and line type, applies object coordinate systems, hatch patterns
 * and texts.
 */
class CadSceneBuilder
{
public:
    explicit CadSceneBuilder(qint64 maxShapePoints = 30'000'000);

    void collect(CadEntityPtr entity);
    std::unique_ptr<CadScene> build(const CadDrawing &drawing);

    bool truncated() const
    {
        return m_truncated;
    }

private:
    struct Context {
        /** a, b, c, d, e, f: x' = a x + c y + e; y' = b x + d y + f */
        std::array<double, 6> m;
        std::optional<QString> layer;
        quint32 color;
        QString lineType;
        int lineWeight;
        int depth;
    };
    using Matrix = std::array<double, 6>;

    class Emitter;

    double tolerance(const CadHeader &header) const;
    double toleranceFromEntities() const;
    double dimensionTextLimit(const CadDrawing &drawing) const;
    double textHeight(double h) const;

    QString effectiveLayer(const CadEntity &e, const Context &ctx) const;
    int layerIndexOf(const QString &name);
    quint32 resolveColor(const CadEntity &e, const QString &layer, const Context &ctx) const;
    quint32 resolveOpaque(const CadEntity &e, const QString &layer, const Context &ctx) const;
    QString resolveLineType(const CadEntity &e, const QString &layer, const Context &ctx) const;
    int resolveWeight(const CadEntity &e, const QString &layer, const Context &ctx) const;
    int style(const CadEntity &e, const QString &layer, const Context &ctx);

    static Matrix multiply(const Matrix &p, const Matrix &q);
    static std::optional<Matrix> ocs(const CadEntity &e);
    bool budget();
    void setOrigin(double wx, double wy);
    void insertion(const Matrix &m, double x, double y);
    void center(const Matrix &m, double x, double y);

    void emitEntity(const CadEntityPtr &e, const Context &ctx);
    void widePolyline(const CadPolyline &e, const QString &layer, int li, const Context &ctx, const Matrix &m);
    void arrowHead(const CadLeader &e, const QString &layer, int li, const Context &ctx);
    void bulgeCenters(const CadPolyline &e, const Matrix &m);
    void insert(const CadInsert &e, const QString &layer, const Context &ctx, const Matrix &local);
    void expand(const CadBlock &block, const Matrix &m, const QString &layer, quint32 color, const CadEntity &owner, const Context &ctx);
    void hatch(const CadHatch &e, const QString &layer, int li, const Context &ctx, const Matrix &m);
    int patternLines(const HatchLine &line, const std::vector<std::vector<double>> &loops, int st, int li, Emitter &emitter, int budget);
    void segment(Emitter &emitter, int st, int li, double x1, double y1, double x2, double y2);
    std::pair<float, float> transformText(const Matrix &m, double x, double y);
    void text(const CadText &e, const QString &layer, int li, const Context &ctx, const Matrix &m);
    void mtext(const CadMText &e, const QString &layer, int li, const Context &ctx);
    void finish(const CadDrawing &drawing, CadScene &scene);
    void extents(const std::vector<bool> &visible, float *bounds) const;

    qint64 m_maxShapePoints;
    std::unique_ptr<CadScene> m_scene;
    QHash<StrokeStyle, int> m_styleIndex;
    QHash<QString, int> m_layerIndex;
    QStringList m_layerOrder;
    bool m_originSet = false;
    double m_ox = 0, m_oy = 0;
    const CadDrawing *m_drawing = nullptr;
    std::vector<CadEntityPtr> m_pending;
    bool m_truncated = false;
    double m_dimensionTextLimit = 1e300;
    int m_inDimension = 0;
};

#endif
