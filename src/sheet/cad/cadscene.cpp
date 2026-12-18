/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "cadscene.h"

#include <QHashFunctions>

#include <algorithm>
#include <cmath>
#include <limits>

namespace
{
constexpr int MaxDepth = 24;
constexpr int MaxHatchLines = 4000;
constexpr int MaxHatchSegments = 20'000;
constexpr float FloatMax = std::numeric_limits<float>::max();

double radians(double degrees)
{
    return degrees * M_PI / 180;
}
}

size_t qHash(const StrokeStyle &style, size_t seed)
{
    QtPrivate::QHashCombine combine;
    seed = combine(seed, style.color);
    seed = combine(seed, qHash(style.widthMm));
    for (float dash : style.dashes) {
        seed = combine(seed, qHash(dash));
    }
    return seed;
}

void Shapes::begin(int styleIndex, int layerIndex, int flag)
{
    start.push_back(points);
    length.push_back(0);
    style.push_back(styleIndex);
    layer.push_back(layerIndex);
    flags.push_back(quint8(flag));
    box.insert(box.end(), {FloatMax, FloatMax, -FloatMax, -FloatMax});
}

void Shapes::point(float x, float y, bool isVertex)
{
    coords.push_back(x);
    coords.push_back(y);
    vertex.push_back(isVertex);
    ++points;
    ++length.back();
    float *b = &box[4 * count];
    b[0] = std::min(b[0], x);
    b[1] = std::min(b[1], y);
    b[2] = std::max(b[2], x);
    b[3] = std::max(b[3], y);
}

void Shapes::end()
{
    const int n = length.back();
    const bool dot = flags.back() & Dot;
    if (n == 0 || (n == 1 && !dot)) {
        points -= n;
        coords.resize(points * 2);
        vertex.resize(points);
        start.pop_back();
        length.pop_back();
        style.pop_back();
        layer.pop_back();
        flags.pop_back();
        box.resize(box.size() - 4);
        return;
    }
    ++count;
}

std::shared_ptr<const SnapGeometry> CadScene::snapGeometry(const std::vector<bool> &visible) const
{
    SnapGeometry::Builder b;
    const Shapes &s = strokes;
    for (int i = 0; i < s.count; ++i) {
        if (!visible[s.layer[i]]) {
            continue;
        }
        const int f = s.flags[i];
        if (f & Shapes::NoSnap) {
            continue;
        }
        const int start = s.start[i];
        const int n = s.length[i];
        if (f & Shapes::Dot) {
            b.center(pageX(s.coords[2 * start]), pageY(s.coords[2 * start + 1]));
            continue;
        }
        for (int k = 0; k < n - 1; ++k) {
            const int p = start + k;
            b.segment(pageX(s.coords[2 * p]), pageY(s.coords[2 * p + 1]), pageX(s.coords[2 * p + 2]), pageY(s.coords[2 * p + 3]), s.vertex[p], s.vertex[p + 1]);
        }
        if ((f & Shapes::Closed) && n > 2) {
            const int a = start + n - 1;
            b.segment(pageX(s.coords[2 * a]), pageY(s.coords[2 * a + 1]), pageX(s.coords[2 * start]), pageY(s.coords[2 * start + 1]), s.vertex[a], s.vertex[start]);
        }
    }
    for (size_t c = 0; c + 1 < centers.size(); c += 2) {
        b.center(pageX(centers[c]), pageY(centers[c + 1]));
    }
    for (size_t c = 0; c + 1 < insertions.size(); c += 2) {
        b.insertion(pageX(insertions[c]), pageY(insertions[c + 1]));
    }
    return b.build();
}

std::optional<double> CadScene::unitsToMm(int code)
{
    switch (code) {
    case 1:
        return 25.4;
    case 2:
        return 304.8;
    case 3:
        return 1'609'344.0;
    case 4:
        return 1.0;
    case 5:
        return 10.0;
    case 6:
        return 1000.0;
    case 7:
        return 1'000'000.0;
    case 8:
        return 25.4e-6;
    case 9:
        return 0.0254;
    case 10:
        return 914.4;
    case 11:
        return 1e-7;
    case 12:
        return 1e-6;
    case 13:
        return 1e-3;
    case 14:
        return 100.0;
    case 15:
        return 10'000.0;
    case 16:
        return 100'000.0;
    default:
        return std::nullopt;
    }
}

/** Maps points through a block matrix into a shape list. */
class CadSceneBuilder::Emitter : public PointSink
{
public:
    Emitter(CadSceneBuilder &builder, Shapes &target, const Matrix &m)
        : m_builder(builder)
        , m_target(target)
        , m_m(m)
    {
    }

    void add(double x, double y, bool vertex) override
    {
        const double wx = m_m[0] * x + m_m[2] * y + m_m[4];
        const double wy = m_m[1] * x + m_m[3] * y + m_m[5];
        m_builder.setOrigin(wx, wy);
        m_target.point(float(wx - m_builder.m_ox), float(wy - m_builder.m_oy), vertex);
    }

private:
    CadSceneBuilder &m_builder;
    Shapes &m_target;
    Matrix m_m;
};

CadSceneBuilder::CadSceneBuilder(qint64 maxShapePoints)
    : m_maxShapePoints(maxShapePoints)
    , m_scene(std::make_unique<CadScene>())
{
}

void CadSceneBuilder::collect(CadEntityPtr entity)
{
    m_pending.push_back(std::move(entity));
}

std::unique_ptr<CadScene> CadSceneBuilder::build(const CadDrawing &drawing)
{
    m_drawing = &drawing;
    double t = tolerance(drawing.header);
    if (std::isnan(t)) {
        t = toleranceFromEntities();
    }
    CadGeometry::setTolerance(t);
    m_dimensionTextLimit = dimensionTextLimit(drawing);
    for (const QString &layer : drawing.layerOrder) {
        layerIndexOf(layer);
    }
    const Context root{{1, 0, 0, 1, 0, 0}, std::nullopt, StrokeStyle::Foreground, QStringLiteral("CONTINUOUS"), 25, 0};
    for (const CadEntityPtr &entity : m_pending) {
        if (m_truncated) {
            break;
        }
        emitEntity(entity, root);
    }
    m_pending.clear();
    m_pending.shrink_to_fit();
    CadGeometry::setTolerance(NAN);
    finish(drawing, *m_scene);
    return std::move(m_scene);
}

double CadSceneBuilder::tolerance(const CadHeader &h) const
{
    // 1/50000 of the drawing diagonal: a few pixels at full zoom, and far
    // fewer points.
    if (!h.extMin || !h.extMax) {
        return NAN;
    }
    const double w = h.extMax->first - h.extMin->first;
    const double hh = h.extMax->second - h.extMin->second;
    if (!(std::isfinite(w) && std::isfinite(hh)) || w <= 0 || hh <= 0 || w > 1e9 || hh > 1e9) {
        return NAN;
    }
    return std::hypot(w, hh) / 50'000;
}

double CadSceneBuilder::toleranceFromEntities() const
{
    // Without an extent in the header (AutoCAD writes ±1e20 then) it comes
    // from characteristic points — the middle 98%, so that stray objects do
    // not blow it up.
    std::vector<double> xs, ys;
    const size_t stride = std::max<size_t>(1, m_pending.size() / 50'000);
    for (size_t i = 0; i < m_pending.size(); i += stride) {
        const CadEntity *e = m_pending[i].get();
        switch (e->type) {
        case CadEntity::Type::Line:
            xs.push_back(static_cast<const CadLine *>(e)->x1);
            ys.push_back(static_cast<const CadLine *>(e)->y1);
            break;
        case CadEntity::Type::Circle:
            xs.push_back(static_cast<const CadCircle *>(e)->cx);
            ys.push_back(static_cast<const CadCircle *>(e)->cy);
            break;
        case CadEntity::Type::Arc:
            xs.push_back(static_cast<const CadArc *>(e)->cx);
            ys.push_back(static_cast<const CadArc *>(e)->cy);
            break;
        case CadEntity::Type::Ellipse:
            xs.push_back(static_cast<const CadEllipse *>(e)->cx);
            ys.push_back(static_cast<const CadEllipse *>(e)->cy);
            break;
        case CadEntity::Type::Polyline: {
            const auto *p = static_cast<const CadPolyline *>(e);
            if (!p->xs.empty()) {
                xs.push_back(p->xs[0]);
                ys.push_back(p->ys[0]);
            }
            break;
        }
        case CadEntity::Type::Spline: {
            const auto *p = static_cast<const CadSpline *>(e);
            if (!p->controlX.empty() && !p->controlY.empty()) {
                xs.push_back(p->controlX[0]);
                ys.push_back(p->controlY[0]);
            }
            break;
        }
        case CadEntity::Type::Insert:
            xs.push_back(static_cast<const CadInsert *>(e)->x);
            ys.push_back(static_cast<const CadInsert *>(e)->y);
            break;
        case CadEntity::Type::Text:
            xs.push_back(static_cast<const CadText *>(e)->x);
            ys.push_back(static_cast<const CadText *>(e)->y);
            break;
        default:
            break;
        }
    }
    if (xs.size() < 2) {
        return NAN;
    }
    std::sort(xs.begin(), xs.end());
    std::sort(ys.begin(), ys.end());
    const size_t lo = size_t(xs.size() * .01);
    const size_t hi = std::min(size_t(xs.size() * .99), xs.size() - 1);
    const double w = xs[hi] - xs[lo];
    const double h = ys[hi] - ys[lo];
    if (w <= 0 && h <= 0) {
        return NAN;
    }
    return std::hypot(w, h) / 50'000;
}

double CadSceneBuilder::dimensionTextLimit(const CadDrawing &d) const
{
    // Dimension blocks (*D…) of some files have texts hundreds of times
    // taller than the other dimensions — the CAD program recomputes them from
    // the dimension style, we draw the block. Texts taller than four times
    // the median are brought down to the median.
    std::vector<double> heights;
    for (const auto &block : d.blocks) {
        if (!block->name.startsWith(QLatin1String("*D"), Qt::CaseInsensitive)) {
            continue;
        }
        for (const CadEntityPtr &e : block->entities) {
            if (e->type == CadEntity::Type::MText) {
                heights.push_back(static_cast<const CadMText *>(e.get())->height);
            } else if (e->type == CadEntity::Type::Text) {
                heights.push_back(static_cast<const CadText *>(e.get())->height);
            }
        }
    }
    if (heights.size() < 5) {
        return 1e300;
    }
    std::sort(heights.begin(), heights.end());
    return heights[heights.size() / 2] * 4;
}

double CadSceneBuilder::textHeight(double h) const
{
    return m_inDimension > 0 && h > m_dimensionTextLimit ? m_dimensionTextLimit / 4 : h;
}

QString CadSceneBuilder::effectiveLayer(const CadEntity &e, const Context &ctx) const
{
    return e.layer == QLatin1String("0") && ctx.layer ? *ctx.layer : e.layer;
}

int CadSceneBuilder::layerIndexOf(const QString &name)
{
    auto it = m_layerIndex.constFind(name);
    if (it == m_layerIndex.constEnd()) {
        it = m_layerIndex.insert(name, m_layerOrder.size());
        m_layerOrder.append(name);
    }
    return it.value();
}

quint32 CadSceneBuilder::resolveColor(const CadEntity &e, const QString &layer, const Context &ctx) const
{
    const quint32 opaque = resolveOpaque(e, layer, ctx);
    if (e.alpha >= 255 || opaque == StrokeStyle::Foreground) {
        return opaque;
    }
    // Translucent hatches: otherwise full coloured areas hide the drawing.
    return (opaque & 0x00FFFFFF) | (quint32(std::clamp(e.alpha, 20, 255)) << 24);
}

quint32 CadSceneBuilder::resolveOpaque(const CadEntity &e, const QString &layer, const Context &ctx) const
{
    auto aci = [](int index) -> quint32 {
        if (index == 7 || index == 255) {
            return StrokeStyle::Foreground;
        }
        return 0xFF000000u | quint32(CadGeometry::aciRgb(index));
    };
    if (e.trueColor) {
        return 0xFF000000u | quint32(*e.trueColor);
    }
    if (e.color == 0) {
        return ctx.color;
    }
    if (e.color == 256) {
        const auto it = m_drawing->layers.constFind(layer);
        if (it == m_drawing->layers.constEnd()) {
            return StrokeStyle::Foreground;
        }
        return it->trueColor ? 0xFF000000u | quint32(*it->trueColor) : aci(it->color);
    }
    return aci(e.color);
}

QString CadSceneBuilder::resolveLineType(const CadEntity &e, const QString &layer, const Context &ctx) const
{
    const QString upper = e.lineType.toUpper();
    if (upper == QLatin1String("BYLAYER")) {
        const auto it = m_drawing->layers.constFind(layer);
        return it == m_drawing->layers.constEnd() ? QStringLiteral("CONTINUOUS") : it->lineType;
    }
    if (upper == QLatin1String("BYBLOCK")) {
        return ctx.lineType;
    }
    return e.lineType;
}

int CadSceneBuilder::resolveWeight(const CadEntity &e, const QString &layer, const Context &ctx) const
{
    switch (e.lineWeight) {
    case -1: {
        const auto it = m_drawing->layers.constFind(layer);
        return it != m_drawing->layers.constEnd() && it->lineWeight >= 0 ? it->lineWeight : 25;
    }
    case -2:
        return ctx.lineWeight;
    case -3:
        return 25;
    default:
        return e.lineWeight;
    }
}

int CadSceneBuilder::style(const CadEntity &e, const QString &layer, const Context &ctx)
{
    StrokeStyle key;
    key.color = resolveColor(e, layer, ctx);
    key.widthMm = resolveWeight(e, layer, ctx) / 100.f;
    const QString lineType = resolveLineType(e, layer, ctx).toUpper();
    const auto it = m_drawing->lineTypes.constFind(lineType);
    if (it != m_drawing->lineTypes.constEnd()) {
        const std::vector<double> &p = it->pattern;
        if (p.size() >= 2 && std::any_of(p.begin(), p.end(), [](double v) {
                return v < 0;
            })) {
            const double scale = m_drawing->header.lineTypeScale * e.lineTypeScale;
            for (double v : p) {
                key.dashes.push_back(float(v * scale));
            }
        }
    }
    auto found = m_styleIndex.constFind(key);
    if (found == m_styleIndex.constEnd()) {
        m_scene->styles.push_back(key);
        found = m_styleIndex.insert(key, int(m_scene->styles.size()) - 1);
    }
    return found.value();
}

CadSceneBuilder::Matrix CadSceneBuilder::multiply(const Matrix &p, const Matrix &q)
{
    return {p[0] * q[0] + p[2] * q[1],
            p[1] * q[0] + p[3] * q[1],
            p[0] * q[2] + p[2] * q[3],
            p[1] * q[2] + p[3] * q[3],
            p[0] * q[4] + p[2] * q[5] + p[4],
            p[1] * q[4] + p[3] * q[5] + p[5]};
}

std::optional<CadSceneBuilder::Matrix> CadSceneBuilder::ocs(const CadEntity &e)
{
    // Object coordinate system projected onto XY — the "arbitrary axis" algorithm.
    if (!e.hasOcs()) {
        return std::nullopt;
    }
    const double len = std::sqrt(e.ex * e.ex + e.ey * e.ey + e.ez * e.ez);
    if (len == 0) {
        return std::nullopt;
    }
    const double nx = e.ex / len, ny = e.ey / len, nz = e.ez / len;
    double ax, ay, az;
    if (std::abs(nx) < 1.0 / 64 && std::abs(ny) < 1.0 / 64) {
        ax = nz, ay = 0, az = -nx; // (0,1,0) × N
    } else {
        ax = -ny, ay = nx, az = 0; // (0,0,1) × N
    }
    const double al = std::sqrt(ax * ax + ay * ay + az * az);
    ax /= al, ay /= al, az /= al;
    // Ay = N × Ax
    const double bx = ny * az - nz * ay;
    const double by = nz * ax - nx * az;
    return Matrix{ax, ay, bx, by, 0, 0};
}

bool CadSceneBuilder::budget()
{
    if (qint64(m_scene->strokes.points) + m_scene->fills.points > m_maxShapePoints) {
        m_truncated = true;
        return false;
    }
    return true;
}

void CadSceneBuilder::setOrigin(double wx, double wy)
{
    if (!m_originSet) {
        m_ox = wx;
        m_oy = wy;
        m_originSet = true;
    }
}

void CadSceneBuilder::insertion(const Matrix &m, double x, double y)
{
    const double wx = m[0] * x + m[2] * y + m[4];
    const double wy = m[1] * x + m[3] * y + m[5];
    setOrigin(wx, wy);
    m_scene->insertions.push_back(float(wx - m_ox));
    m_scene->insertions.push_back(float(wy - m_oy));
}

void CadSceneBuilder::center(const Matrix &m, double x, double y)
{
    const double wx = m[0] * x + m[2] * y + m[4];
    const double wy = m[1] * x + m[3] * y + m[5];
    setOrigin(wx, wy);
    m_scene->centers.push_back(float(wx - m_ox));
    m_scene->centers.push_back(float(wy - m_oy));
}

void CadSceneBuilder::emitEntity(const CadEntityPtr &entity, const Context &ctx)
{
    const CadEntity &e = *entity;
    if (e.invisible || !budget()) {
        return;
    }
    const QString layer = effectiveLayer(e, ctx);
    const int li = layerIndexOf(layer);
    const std::optional<Matrix> objectSystem = ocs(e);
    const Matrix local = objectSystem ? multiply(ctx.m, *objectSystem) : ctx.m;
    Shapes &strokes = m_scene->strokes;
    Shapes &fills = m_scene->fills;

    auto stroke = [&](const Matrix &m, int flag, auto body) {
        strokes.begin(style(e, layer, ctx), li, flag);
        Emitter emitter(*this, strokes, m);
        body(emitter);
        strokes.end();
    };

    switch (e.type) {
    case CadEntity::Type::Line: {
        const auto &l = static_cast<const CadLine &>(e);
        stroke(ctx.m, 0, [&](PointSink &s) {
            s.add(l.x1, l.y1, true);
            s.add(l.x2, l.y2, true);
        });
        break;
    }
    case CadEntity::Type::Point: {
        const auto &p = static_cast<const CadPoint &>(e);
        strokes.begin(style(e, layer, ctx), li, Shapes::Dot | Shapes::NoSnap);
        Emitter(*this, strokes, ctx.m).add(p.x, p.y, true);
        strokes.end();
        center(ctx.m, p.x, p.y);
        break;
    }
    case CadEntity::Type::Circle: {
        const auto &c = static_cast<const CadCircle &>(e);
        stroke(local, Shapes::Closed | Shapes::Curve, [&](PointSink &s) {
            CadGeometry::ellipseArc(c.cx, c.cy, c.r, c.r, 0, 0, 2 * M_PI, s);
        });
        center(local, c.cx, c.cy);
        break;
    }
    case CadEntity::Type::Arc: {
        const auto &a = static_cast<const CadArc &>(e);
        stroke(local, Shapes::Curve, [&](PointSink &s) {
            CadGeometry::arc(a.cx, a.cy, a.r, a.start, a.end, s);
        });
        center(local, a.cx, a.cy);
        break;
    }
    case CadEntity::Type::Ellipse: {
        const auto &el = static_cast<const CadEllipse &>(e);
        stroke(ctx.m, Shapes::Curve, [&](PointSink &s) {
            CadGeometry::ellipse(el.cx, el.cy, el.mx, el.my, el.ratio, el.start, el.end, s);
        });
        center(ctx.m, el.cx, el.cy);
        break;
    }
    case CadEntity::Type::Polyline: {
        const auto &p = static_cast<const CadPolyline &>(e);
        const Matrix &m = p.world ? ctx.m : local;
        if (p.width > 0 && p.xs.size() >= 2) {
            widePolyline(p, layer, li, ctx, m);
        } else {
            stroke(m, p.closed ? Shapes::Closed : 0, [&](PointSink &s) {
                CadGeometry::bulgePolyline(p.xs, p.ys, p.bulges, false, s);
            });
        }
        bulgeCenters(p, m);
        break;
    }
    case CadEntity::Type::Spline: {
        const auto &sp = static_cast<const CadSpline &>(e);
        stroke(ctx.m, Shapes::Curve | (sp.closed ? Shapes::Closed : 0), [&](PointSink &s) {
            if (!sp.controlX.empty()) {
                CadGeometry::nurbs(sp.degree, sp.knots, sp.controlX, sp.controlY, sp.weights, s);
            } else {
                CadGeometry::throughPoints(sp.fitX, sp.fitY, sp.closed, s);
            }
        });
        break;
    }
    case CadEntity::Type::Leader: {
        const auto &l = static_cast<const CadLeader &>(e);
        stroke(ctx.m, 0, [&](PointSink &s) {
            for (size_t k = 0; k < l.xs.size(); ++k) {
                s.add(l.xs[k], l.ys[k], true);
            }
        });
        if (l.arrow && l.xs.size() >= 2) {
            arrowHead(l, layer, li, ctx);
        }
        break;
    }
    case CadEntity::Type::Solid: {
        const auto &so = static_cast<const CadSolid &>(e);
        const int n = so.xs[2] == so.xs[3] && so.ys[2] == so.ys[3] ? 3 : 4;
        if (so.filled) {
            fills.begin(style(e, layer, ctx), li, Shapes::Closed);
            Emitter emitter(*this, fills, local);
            for (int k = 0; k < n; ++k) {
                emitter.add(so.xs[k], so.ys[k], true);
            }
            fills.end();
        } else {
            stroke(ctx.m, Shapes::Closed, [&](PointSink &s) {
                for (int k = 0; k < n; ++k) {
                    s.add(so.xs[k], so.ys[k], true);
                }
            });
        }
        break;
    }
    case CadEntity::Type::Wipeout: {
        const auto &w = static_cast<const CadWipeout &>(e);
        fills.begin(style(e, layer, ctx), li, Shapes::Closed | Shapes::Wipeout);
        Emitter emitter(*this, fills, ctx.m);
        for (size_t k = 0; k < w.xs.size(); ++k) {
            emitter.add(w.xs[k], w.ys[k], true);
        }
        fills.end();
        break;
    }
    case CadEntity::Type::Hatch:
        hatch(static_cast<const CadHatch &>(e), layer, li, ctx, local);
        break;
    case CadEntity::Type::Text:
        text(static_cast<const CadText &>(e), layer, li, ctx, local);
        break;
    case CadEntity::Type::MText:
        mtext(static_cast<const CadMText &>(e), layer, li, ctx);
        break;
    case CadEntity::Type::Insert:
        insert(static_cast<const CadInsert &>(e), layer, ctx, local);
        break;
    case CadEntity::Type::Dimension: {
        const auto &d = static_cast<const CadDimension &>(e);
        const auto block = m_drawing->blocks.value(d.block.toUpper());
        if (!block) {
            break;
        }
        ++m_inDimension;
        expand(*block, ctx.m, layer, resolveColor(e, layer, ctx), e, ctx);
        --m_inDimension;
        break;
    }
    }
}

void CadSceneBuilder::widePolyline(const CadPolyline &e, const QString &layer, int li, const Context &ctx, const Matrix &m)
{
    // A polyline with a constant width: a filled band along its axis.
    CadPoints axis;
    CadGeometry::bulgePolyline(e.xs, e.ys, e.bulges, e.closed, axis);
    const double half = e.width / 2;
    const int st = style(e, layer, ctx);
    Shapes &fills = m_scene->fills;
    const std::vector<double> &a = axis.data;
    for (size_t k = 0; k + 3 < a.size(); k += 2) {
        const double x1 = a[k], y1 = a[k + 1], x2 = a[k + 2], y2 = a[k + 3];
        const double len = std::hypot(x2 - x1, y2 - y1);
        if (len == 0) {
            continue;
        }
        const double nx = -(y2 - y1) / len * half;
        const double ny = (x2 - x1) / len * half;
        fills.begin(st, li, Shapes::Closed);
        Emitter emitter(*this, fills, m);
        emitter.add(x1 + nx, y1 + ny, true);
        emitter.add(x2 + nx, y2 + ny, true);
        emitter.add(x2 - nx, y2 - ny, true);
        emitter.add(x1 - nx, y1 - ny, true);
        fills.end();
    }
    // The axis too, for snapping and as a thin line when zoomed out.
    Shapes &strokes = m_scene->strokes;
    strokes.begin(st, li, e.closed ? Shapes::Closed : 0);
    Emitter emitter(*this, strokes, m);
    CadGeometry::bulgePolyline(e.xs, e.ys, e.bulges, false, emitter);
    strokes.end();
}

void CadSceneBuilder::arrowHead(const CadLeader &e, const QString &layer, int li, const Context &ctx)
{
    const double x0 = e.xs[0], y0 = e.ys[0];
    const double dx = e.xs[1] - x0, dy = e.ys[1] - y0;
    const double len = std::hypot(dx, dy);
    if (len == 0) {
        return;
    }
    const double size = std::min(len / 3, 2.5);
    const double ux = dx / len, uy = dy / len;
    Shapes &fills = m_scene->fills;
    fills.begin(style(e, layer, ctx), li, Shapes::Closed | Shapes::NoSnap);
    Emitter emitter(*this, fills, ctx.m);
    emitter.add(x0, y0, true);
    emitter.add(x0 + ux * size - uy * size / 3, y0 + uy * size + ux * size / 3, true);
    emitter.add(x0 + ux * size + uy * size / 3, y0 + uy * size - ux * size / 3, true);
    fills.end();
}

void CadSceneBuilder::bulgeCenters(const CadPolyline &e, const Matrix &m)
{
    // Centres of polyline arcs — a dimension dot or a round column is often
    // a polyline with arcs.
    const size_t n = e.xs.size();
    if (n == 0) {
        return;
    }
    const size_t last = e.closed ? n : n - 1;
    std::vector<float> &centers = m_scene->centers;
    for (size_t i = 0; i < last; ++i) {
        if (i >= e.bulges.size()) {
            break;
        }
        const double b = e.bulges[i];
        if (std::abs(b) < 1e-9) {
            continue;
        }
        const size_t j = (i + 1) % n;
        const double chord = std::hypot(e.xs[j] - e.xs[i], e.ys[j] - e.ys[i]);
        if (chord < 1e-12) {
            continue;
        }
        const double theta = 4 * std::atan(b);
        const double d = chord / (2 * std::sin(theta / 2)) * std::cos(theta / 2);
        const double cx = (e.xs[i] + e.xs[j]) / 2 - (e.ys[j] - e.ys[i]) / chord * d;
        const double cy = (e.ys[i] + e.ys[j]) / 2 + (e.xs[j] - e.xs[i]) / chord * d;
        // Consecutive arcs of the same circle would give the same centre again.
        const size_t k = centers.size();
        if (k >= 2 && std::abs(centers[k - 2] - float(m[0] * cx + m[2] * cy + m[4] - m_ox)) < 1e-3f
            && std::abs(centers[k - 1] - float(m[1] * cx + m[3] * cy + m[5] - m_oy)) < 1e-3f) {
            continue;
        }
        center(m, cx, cy);
    }
}

void CadSceneBuilder::insert(const CadInsert &e, const QString &layer, const Context &ctx, const Matrix &local)
{
    const auto block = m_drawing->blocks.value(e.block.toUpper());
    if (!block || ctx.depth > MaxDepth) {
        return;
    }
    insertion(local, e.x, e.y);
    const double rot = radians(e.rotation);
    const double cr = std::cos(rot);
    const double sr = std::sin(rot);
    const quint32 color = resolveColor(e, layer, ctx);
    for (int row = 0; row < e.rows; ++row) {
        for (int column = 0; column < e.columns; ++column) {
            // M = OCS·T(insertion)·R(rotation)·T(array)·S(scale)·T(−base)
            const double tx = column * e.columnSpacing;
            const double ty = row * e.rowSpacing;
            const Matrix m{cr * e.sx,
                           sr * e.sx,
                           -sr * e.sy,
                           cr * e.sy,
                           e.x + cr * (tx - block->baseX * e.sx) - sr * (ty - block->baseY * e.sy),
                           e.y + sr * (tx - block->baseX * e.sx) + cr * (ty - block->baseY * e.sy)};
            expand(*block, multiply(local, m), layer, color, e, ctx);
            if (m_truncated) {
                return;
            }
        }
    }
    for (const auto &attribute : e.attributes) {
        emitEntity(attribute, ctx);
    }
}

void CadSceneBuilder::expand(const CadBlock &block, const Matrix &m, const QString &layer, quint32 color, const CadEntity &owner, const Context &ctx)
{
    if (ctx.depth > MaxDepth) {
        return;
    }
    const Context child{m, layer, color, resolveLineType(owner, layer, ctx), resolveWeight(owner, layer, ctx), ctx.depth + 1};
    for (const CadEntityPtr &entity : block.entities) {
        emitEntity(entity, child);
        if (m_truncated) {
            return;
        }
    }
}

void CadSceneBuilder::hatch(const CadHatch &e, const QString &layer, int li, const Context &ctx, const Matrix &m)
{
    if (e.loops.empty()) {
        return;
    }
    const int st = style(e, layer, ctx);
    Shapes &fills = m_scene->fills;
    Shapes &strokes = m_scene->strokes;
    if (e.solid) {
        // All outlines in one shape: holes are cut by the even-odd rule.
        const int first = fills.count;
        for (const std::vector<double> &loop : e.loops) {
            fills.begin(st, li, Shapes::Closed | Shapes::NoSnap | Shapes::HoleGroup);
            Emitter emitter(*this, fills, m);
            for (size_t k = 0; k + 1 < loop.size(); k += 2) {
                emitter.add(loop[k], loop[k + 1], false);
            }
            fills.end();
        }
        if (fills.count > first) {
            fills.flags[first] |= Shapes::GroupStart;
        }
        return;
    }
    // The outline always, the pattern when it can be computed in reasonable time.
    for (const std::vector<double> &loop : e.loops) {
        strokes.begin(st, li, Shapes::Closed | Shapes::NoSnap);
        Emitter emitter(*this, strokes, m);
        for (size_t k = 0; k + 1 < loop.size(); k += 2) {
            emitter.add(loop[k], loop[k + 1], false);
        }
        strokes.end();
    }
    Emitter emitter(*this, strokes, m);
    int produced = 0;
    for (const HatchLine &line : e.pattern) {
        produced += patternLines(line, e.loops, st, li, emitter, MaxHatchSegments - produced);
        if (produced >= MaxHatchSegments) {
            break;
        }
    }
}

int CadSceneBuilder::patternLines(const HatchLine &line, const std::vector<std::vector<double>> &loops, int st, int li, Emitter &emitter, int budget)
{
    // One line family of the pattern clipped to the outlines by the even-odd
    // rule, with dashes from the definition.
    const double a = radians(line.angle);
    const double dx = std::cos(a), dy = std::sin(a);
    const double nx = -dy, ny = dx;
    const double spacing = line.offsetX * nx + line.offsetY * ny;
    if (std::abs(spacing) < 1e-9 || budget <= 0) {
        return 0;
    }
    const double shift = line.offsetX * dx + line.offsetY * dy;
    double lo = std::numeric_limits<double>::max();
    double hi = -lo;
    for (const auto &loop : loops) {
        for (size_t k = 0; k + 1 < loop.size(); k += 2) {
            const double s = (loop[k] - line.baseX) * nx + (loop[k + 1] - line.baseY) * ny;
            lo = std::min(lo, s);
            hi = std::max(hi, s);
        }
    }
    const int k0 = int(std::floor(std::min(lo, hi) / spacing));
    const int k1 = int(std::ceil(std::max(lo, hi) / spacing));
    const int first = std::min(k0, k1);
    const int last = std::max(k0, k1);
    if (last - first > MaxHatchLines) {
        return 0;
    }
    double period = 0;
    for (double d : line.dashes) {
        period += std::abs(d);
    }
    int produced = 0;
    std::vector<double> hits;
    for (int k = first; k <= last; ++k) {
        const double px = line.baseX + k * line.offsetX;
        const double py = line.baseY + k * line.offsetY;
        hits.clear();
        for (const auto &loop : loops) {
            const size_t n = loop.size() / 2;
            for (size_t i = 0; i < n; ++i) {
                const size_t j = (i + 1) % n;
                const double ax = loop[2 * i], ay = loop[2 * i + 1];
                const double bx = loop[2 * j], by = loop[2 * j + 1];
                const double sa = (ax - px) * nx + (ay - py) * ny;
                const double sb = (bx - px) * nx + (by - py) * ny;
                if ((sa > 0) == (sb > 0)) {
                    continue;
                }
                const double t = sa / (sa - sb);
                const double ix = ax + (bx - ax) * t;
                const double iy = ay + (by - ay) * t;
                hits.push_back((ix - px) * dx + (iy - py) * dy);
            }
        }
        if (hits.size() < 2) {
            continue;
        }
        std::sort(hits.begin(), hits.end());
        for (size_t h = 0; h + 1 < hits.size(); h += 2) {
            const double t0 = hits[h], t1 = hits[h + 1];
            if (period <= 0 || line.dashes.empty()) {
                segment(emitter, st, li, px + dx * t0, py + dy * t0, px + dx * t1, py + dy * t1);
                ++produced;
            } else {
                // Dash phase from the line's base point, shifted by the
                // along-line part of the offset.
                const double phase = k * shift;
                double cycle = std::floor((t0 - phase) / period) * period + phase;
                while (cycle < t1 && produced < budget) {
                    double cursor = cycle;
                    for (double d : line.dashes) {
                        const double len = std::abs(d);
                        if (d >= 0) {
                            const double s0 = std::max(cursor, t0);
                            const double s1 = std::min(cursor + std::max(len, period * 1e-3), t1);
                            if (s1 > s0) {
                                segment(emitter, st, li, px + dx * s0, py + dy * s0, px + dx * s1, py + dy * s1);
                                ++produced;
                            }
                        }
                        cursor += len;
                    }
                    cycle += period;
                }
            }
            if (produced >= budget) {
                return produced;
            }
        }
    }
    return produced;
}

void CadSceneBuilder::segment(Emitter &emitter, int st, int li, double x1, double y1, double x2, double y2)
{
    Shapes &strokes = m_scene->strokes;
    strokes.begin(st, li, Shapes::NoSnap);
    emitter.add(x1, y1, false);
    emitter.add(x2, y2, false);
    strokes.end();
}

std::pair<float, float> CadSceneBuilder::transformText(const Matrix &m, double x, double y)
{
    const double wx = m[0] * x + m[2] * y + m[4];
    const double wy = m[1] * x + m[3] * y + m[5];
    setOrigin(wx, wy);
    return {float(wx - m_ox), float(wy - m_oy)};
}

void CadSceneBuilder::text(const CadText &e, const QString &layer, int li, const Context &ctx, const Matrix &m)
{
    if (e.text.trimmed().isEmpty()) {
        return;
    }
    const bool useAlign = (e.hAlign != 0 || e.vAlign != 0) && e.ax && e.ay;
    const auto [x, y] = transformText(m, useAlign ? *e.ax : e.x, useAlign ? *e.ay : e.y);
    const auto [x0, y0] = transformText(m, e.x, e.y);
    const double rot = radians(e.rotation);
    // Direction and scale of the text axes after the block transformation.
    const double ux = m[0] * std::cos(rot) + m[2] * std::sin(rot);
    const double uy = m[1] * std::cos(rot) + m[3] * std::sin(rot);
    const double vx = -m[0] * std::sin(rot) + m[2] * std::cos(rot);
    const double vy = -m[1] * std::sin(rot) + m[3] * std::cos(rot);
    const double scaleV = std::hypot(vx, vy);
    const double scaleU = std::hypot(ux, uy);
    const auto styleIt = m_drawing->styles.constFind(e.style.toUpper());
    const double styleWidth = styleIt == m_drawing->styles.constEnd() ? 1.0 : styleIt->widthFactor;
    SceneText t;
    t.x = x;
    t.y = y;
    const bool between = e.hAlign == 3 || e.hAlign == 5;
    t.x2 = between ? x0 : x;
    t.y2 = between ? y0 : y;
    t.height = float(textHeight(e.height) * scaleV);
    t.rotation = float(std::atan2(uy, ux));
    t.widthFactor = float(e.widthFactor * (e.widthFactor == 1.0 ? styleWidth : 1.0) * scaleU / std::max(scaleV, 1e-12));
    t.skew = float(CadGeometry::obliqueSkew(e.oblique));
    t.lines = QStringList{e.text};
    t.hAlign = e.hAlign;
    t.vAlign = e.vAlign;
    t.color = resolveColor(e, layer, ctx);
    t.layer = li;
    m_scene->texts.push_back(std::move(t));
}

void CadSceneBuilder::mtext(const CadMText &e, const QString &layer, int li, const Context &ctx)
{
    if (e.text.trimmed().isEmpty()) {
        return;
    }
    const Matrix &m = ctx.m;
    const auto [x, y] = transformText(m, e.x, e.y);
    const double ux = m[0] * std::cos(e.rotation) + m[2] * std::sin(e.rotation);
    const double uy = m[1] * std::cos(e.rotation) + m[3] * std::sin(e.rotation);
    const double scale = std::hypot(ux, uy);
    const int attachment = std::clamp(e.attachment - 1, 0, 8);
    const auto styleIt = m_drawing->styles.constFind(e.style.toUpper());
    SceneText t;
    t.x = t.x2 = x;
    t.y = t.y2 = y;
    t.height = float(textHeight(e.height) * scale);
    t.rotation = float(std::atan2(uy, ux));
    t.widthFactor = styleIt == m_drawing->styles.constEnd() ? 1.f : float(styleIt->widthFactor);
    t.lines = e.text.split(QLatin1Char('\n'));
    // MTEXT line spacing is 5/3 of the height times the factor.
    t.lineAdvance = float(t.height * 5.0 / 3.0 * e.lineSpacing);
    t.wrapWidth = float(e.width * scale);
    t.hAlign = attachment % 3;
    // Anchor: 1–3 top, 4–6 middle, 7–9 bottom.
    t.vAlign = attachment / 3 == 0 ? 3 : attachment / 3 == 1 ? 2 : 1;
    t.color = resolveColor(e, layer, ctx);
    t.layer = li;
    m_scene->texts.push_back(std::move(t));
}

void CadSceneBuilder::finish(const CadDrawing &d, CadScene &scene)
{
    scene.originX = m_ox;
    scene.originY = m_oy;
    scene.layerNames = m_layerOrder;
    for (const QString &name : std::as_const(m_layerOrder)) {
        const auto it = d.layers.constFind(name);
        if (it == d.layers.constEnd()) {
            scene.layerColors.push_back(0xFF000000u);
            scene.layerInitiallyVisible.push_back(true);
        } else {
            scene.layerColors.push_back(0xFF000000u | quint32(it->trueColor.value_or(CadGeometry::aciRgb(it->color))));
            scene.layerInitiallyVisible.push_back(!it->off && !it->frozen);
        }
    }
    extents(scene.layerInitiallyVisible, scene.bounds);
    scene.skipped = d.skipped;
    scene.mmPerUnit = CadScene::unitsToMm(d.header.insUnits);
}

namespace
{
/**
 * Bounds of the connected cluster (on a 64×64 grid over the drawing) that
 * holds at least 90% of the samples; none if there is no such cluster.
 */
std::optional<std::array<float, 4>> mainCluster(const std::vector<std::pair<float, float>> &samples, float minX, float minY, float maxX, float maxY)
{
    constexpr int Grid = 64;
    if (samples.size() < 50 || maxX <= minX || maxY <= minY) {
        return std::nullopt;
    }
    auto cellOf = [&](float x, float y) {
        const int cx = std::clamp(int((x - minX) / (maxX - minX) * Grid), 0, Grid - 1);
        const int cy = std::clamp(int((y - minY) / (maxY - minY) * Grid), 0, Grid - 1);
        return cy * Grid + cx;
    };
    std::vector<int> counts(Grid * Grid, 0);
    for (const auto &[x, y] : samples) {
        ++counts[cellOf(x, y)];
    }
    std::vector<int> component(Grid * Grid, -1);
    std::vector<int> sizes;
    for (int start = 0; start < Grid * Grid; ++start) {
        if (counts[start] == 0 || component[start] >= 0) {
            continue;
        }
        const int id = int(sizes.size());
        int total = 0;
        std::vector<int> stack{start};
        component[start] = id;
        while (!stack.empty()) {
            const int cell = stack.back();
            stack.pop_back();
            total += counts[cell];
            const int cx = cell % Grid;
            const int cy = cell / Grid;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = cx + dx;
                    const int ny = cy + dy;
                    if (nx < 0 || ny < 0 || nx >= Grid || ny >= Grid) {
                        continue;
                    }
                    const int next = ny * Grid + nx;
                    if (counts[next] > 0 && component[next] < 0) {
                        component[next] = id;
                        stack.push_back(next);
                    }
                }
            }
        }
        sizes.push_back(total);
    }
    const int best = int(std::max_element(sizes.begin(), sizes.end()) - sizes.begin());
    if (sizes[best] < int(samples.size() * 0.9)) {
        return std::nullopt;
    }
    std::array<float, 4> box{FloatMax, FloatMax, -FloatMax, -FloatMax};
    for (const auto &[x, y] : samples) {
        if (component[cellOf(x, y)] == best) {
            box[0] = std::min(box[0], x);
            box[1] = std::min(box[1], y);
            box[2] = std::max(box[2], x);
            box[3] = std::max(box[3], y);
        }
    }
    return box;
}
}

void CadSceneBuilder::extents(const std::vector<bool> &visible, float *bounds) const
{
    // Single objects far from the rest (a stray point kilometres away) would
    // shrink the drawing to a dot — when the full extent is many times the
    // extent of 99% of the objects, the latter wins.
    std::vector<float> xs, ys;
    std::vector<std::pair<float, float>> samples;
    float minX = FloatMax, minY = FloatMax, maxX = -FloatMax, maxY = -FloatMax;
    auto add = [&](const Shapes &shapes) {
        const int stride = std::max(1, shapes.count / 20'000);
        for (int i = 0; i < shapes.count; ++i) {
            if (!visible[shapes.layer[i]]) {
                continue;
            }
            const float *b = &shapes.box[4 * i];
            minX = std::min(minX, b[0]);
            minY = std::min(minY, b[1]);
            maxX = std::max(maxX, b[2]);
            maxY = std::max(maxY, b[3]);
            if (i % stride == 0) {
                xs.push_back((b[0] + b[2]) / 2);
                ys.push_back((b[1] + b[3]) / 2);
                samples.emplace_back((b[0] + b[2]) / 2, (b[1] + b[3]) / 2);
            }
        }
    };
    add(m_scene->strokes);
    add(m_scene->fills);
    for (const SceneText &t : m_scene->texts) {
        if (!visible[t.layer]) {
            continue;
        }
        minX = std::min(minX, t.x);
        maxX = std::max(maxX, t.x + t.height);
        minY = std::min(minY, t.y);
        maxY = std::max(maxY, t.y + t.height);
    }
    if (minX > maxX) {
        bounds[0] = 0, bounds[1] = 0, bounds[2] = 1, bounds[3] = 1;
        return;
    }
    if (xs.size() > 50) {
        std::sort(xs.begin(), xs.end());
        std::sort(ys.begin(), ys.end());
        const size_t lo = size_t(xs.size() * .005);
        const size_t hi = std::min(size_t(xs.size() * .995), xs.size() - 1);
        const float rw = xs[hi] - xs[lo];
        const float rh = ys[hi] - ys[lo];
        const float fw = maxX - minX;
        const float fh = maxY - minY;
        if (rw > 0 && rh > 0 && (fw > rw * 20 || fh > rh * 20)) {
            const float padX = rw * .1f, padY = rh * .1f;
            bounds[0] = xs[lo] - padX, bounds[1] = ys[lo] - padY, bounds[2] = xs[hi] + padX, bounds[3] = ys[hi] + padY;
            return;
        }
        // Not in ARMA Files: a small group of objects kilometres away (a few
        // per cent of the drawing, e.g. leftovers on layer 0 and Defpoints)
        // escapes the cut above. When one cluster holds nearly everything,
        // show that cluster.
        if (const auto cluster = mainCluster(samples, minX, minY, maxX, maxY)) {
            const float cw = (*cluster)[2] - (*cluster)[0];
            const float ch = (*cluster)[3] - (*cluster)[1];
            if (cw > 0 && ch > 0 && (fw > cw * 20 || fh > ch * 20)) {
                // Whole outlines of the shapes centred in the cluster, so
                // long lines at its edge are not cut.
                const float slack = std::max(cw, ch) * .05f;
                float box[4] = {FloatMax, FloatMax, -FloatMax, -FloatMax};
                auto take = [&](const Shapes &shapes) {
                    for (int i = 0; i < shapes.count; ++i) {
                        if (!visible[shapes.layer[i]]) {
                            continue;
                        }
                        const float *b = &shapes.box[4 * i];
                        const float x = (b[0] + b[2]) / 2;
                        const float y = (b[1] + b[3]) / 2;
                        if (x < (*cluster)[0] - slack || x > (*cluster)[2] + slack || y < (*cluster)[1] - slack || y > (*cluster)[3] + slack) {
                            continue;
                        }
                        box[0] = std::min(box[0], b[0]);
                        box[1] = std::min(box[1], b[1]);
                        box[2] = std::max(box[2], b[2]);
                        box[3] = std::max(box[3], b[3]);
                    }
                };
                take(m_scene->strokes);
                take(m_scene->fills);
                const float pad = std::max(box[2] - box[0], box[3] - box[1]) * .02f + 1e-3f;
                bounds[0] = box[0] - pad, bounds[1] = box[1] - pad, bounds[2] = box[2] + pad, bounds[3] = box[3] + pad;
                return;
            }
        }
    }
    const float pad = std::max(maxX - minX, maxY - minY) * .02f + 1e-3f;
    bounds[0] = minX - pad, bounds[1] = minY - pad, bounds[2] = maxX + pad, bounds[3] = maxY + pad;
}
