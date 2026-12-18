/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dxfparser.h"

#include "cadgeometry.h"
#include "dxfreader.h"

#include <cmath>

namespace
{
/** Groups of one object: codes and values in file order. */
struct Groups {
    std::vector<int> codes;
    std::vector<double> numbers;
    std::vector<QString> strings;

    int size() const
    {
        return int(codes.size());
    }

    void clear()
    {
        codes.clear();
        numbers.clear();
        strings.clear();
    }

    void add(const DxfReader &reader, QHash<QString, QString> &names)
    {
        const int code = reader.code();
        codes.push_back(code);
        switch (DxfReader::valueType(code)) {
        case DxfReader::ValueType::String: {
            QString s = reader.string();
            // Names of layers, styles and blocks repeat thousands of times.
            if (code == 8 || code == 6 || code == 7 || code == 2) {
                auto it = names.constFind(s);
                if (it == names.constEnd()) {
                    it = names.insert(s, s);
                }
                s = it.value();
            }
            strings.push_back(s);
            numbers.push_back(0);
            break;
        }
        case DxfReader::ValueType::Binary:
            strings.emplace_back();
            numbers.push_back(0);
            break;
        default:
            numbers.push_back(reader.toDouble());
            strings.emplace_back();
        }
    }

    int index(int code) const
    {
        for (int i = 0; i < size(); ++i) {
            if (codes[i] == code) {
                return i;
            }
        }
        return -1;
    }

    double d(int code, double fallback = 0) const
    {
        const int i = index(code);
        return i < 0 ? fallback : numbers[i];
    }

    int i(int code, int fallback = 0) const
    {
        const int k = index(code);
        return k < 0 ? fallback : int(numbers[k]);
    }

    std::optional<QString> s(int code) const
    {
        const int k = index(code);
        if (k < 0) {
            return std::nullopt;
        }
        return strings[k];
    }

    bool has(int code) const
    {
        return index(code) >= 0;
    }
};

class Session
{
public:
    Session(DxfReader &reader, CadDrawing *drawing, const std::function<void(CadEntityPtr)> &onModel)
        : m_reader(reader)
        , m_drawing(drawing)
        , m_onModel(onModel)
    {
    }

    void run()
    {
        while (m_reader.next()) {
            if (m_reader.code() == 0 && m_reader.valueIs("SECTION")) {
                if (!m_reader.next()) {
                    break;
                }
                if (m_reader.valueIs("HEADER")) {
                    readHeader();
                } else if (m_reader.valueIs("TABLES")) {
                    readTables();
                } else if (m_reader.valueIs("BLOCKS")) {
                    readBlocks();
                } else if (m_reader.valueIs("ENTITIES")) {
                    readEntities();
                } else {
                    skipSection();
                }
            }
        }
    }

private:
    void skipSection()
    {
        while (m_reader.next()) {
            if (m_reader.code() == 0 && m_reader.valueIs("ENDSEC")) {
                return;
            }
        }
    }

    void readHeader()
    {
        CadHeader &header = m_drawing->header;
        QString codePage;
        QString variable;
        std::pair<double, double> extMin{0, 0};
        std::pair<double, double> extMax{0, 0};
        bool hasMin = false;
        bool hasMax = false;
        while (m_reader.next()) {
            const int code = m_reader.code();
            if (code == 0 && m_reader.valueIs("ENDSEC")) {
                break;
            }
            if (code == 9) {
                variable = m_reader.string();
                continue;
            }
            if (variable == QLatin1String("$ACADVER") && code == 1) {
                header.version = m_reader.string();
            } else if (variable == QLatin1String("$DWGCODEPAGE") && code == 3) {
                codePage = m_reader.string();
            } else if (variable == QLatin1String("$INSUNITS") && code == 70) {
                header.insUnits = m_reader.toInt();
            } else if (variable == QLatin1String("$LTSCALE") && code == 40) {
                const double scale = m_reader.toDouble();
                header.lineTypeScale = scale > 0 ? scale : 1;
            } else if (variable == QLatin1String("$MEASUREMENT") && code == 70) {
                header.measurementMetric = m_reader.toInt() == 1;
            } else if (variable == QLatin1String("$EXTMIN")) {
                hasMin = true;
                if (code == 10) {
                    extMin.first = m_reader.toDouble();
                } else if (code == 20) {
                    extMin.second = m_reader.toDouble();
                }
            } else if (variable == QLatin1String("$EXTMAX")) {
                hasMax = true;
                if (code == 10) {
                    extMax.first = m_reader.toDouble();
                } else if (code == 20) {
                    extMax.second = m_reader.toDouble();
                }
            }
        }
        if (hasMin) {
            header.extMin = extMin;
        }
        if (hasMax) {
            header.extMax = extMax;
        }
        m_reader.setCodePage(codePage, header.version);
    }

    void readGroups()
    {
        m_groups.clear();
        while (m_reader.next()) {
            if (m_reader.code() == 0) {
                m_reader.pushBack();
                return;
            }
            m_groups.add(m_reader, m_names);
        }
    }

    void readTables()
    {
        const Groups &g = m_groups;
        while (m_reader.next()) {
            if (m_reader.code() != 0) {
                continue;
            }
            if (m_reader.valueIs("ENDSEC")) {
                return;
            }
            if (m_reader.valueIs("LAYER")) {
                readGroups();
                const auto name = g.s(2);
                if (!name) {
                    continue;
                }
                const int color = g.i(62, 7);
                const int flags = g.i(70);
                CadLayer layer;
                layer.name = *name;
                layer.color = std::abs(color) == 0 ? 7 : std::abs(color);
                if (g.has(420)) {
                    layer.trueColor = g.i(420) & 0xFFFFFF;
                }
                layer.lineType = g.s(6).value_or(QStringLiteral("CONTINUOUS"));
                layer.lineWeight = g.i(370, -3);
                layer.off = color < 0;
                layer.frozen = flags & 1;
                layer.locked = flags & 4;
                layer.plot = g.i(290, 1) != 0;
                if (!m_drawing->layers.contains(*name)) {
                    m_drawing->layerOrder.append(*name);
                }
                m_drawing->layers.insert(*name, layer);
            } else if (m_reader.valueIs("LTYPE")) {
                readGroups();
                const auto name = g.s(2);
                if (!name) {
                    continue;
                }
                CadLineType lineType{*name, {}};
                for (int k = 0; k < g.size(); ++k) {
                    if (g.codes[k] == 49) {
                        lineType.pattern.push_back(g.numbers[k]);
                    }
                }
                m_drawing->lineTypes.insert(name->toUpper(), lineType);
            } else if (m_reader.valueIs("STYLE")) {
                readGroups();
                const auto name = g.s(2);
                if (!name) {
                    continue;
                }
                const double width = g.d(41, 1);
                m_drawing->styles.insert(name->toUpper(), CadTextStyle{*name, g.s(3).value_or(QString()), g.d(40), width <= 0 ? 1 : width, g.d(50)});
            }
        }
    }

    void readBlocks()
    {
        std::shared_ptr<CadBlock> current;
        while (m_reader.next()) {
            if (m_reader.code() != 0) {
                continue;
            }
            if (m_reader.valueIs("ENDSEC")) {
                return;
            }
            if (m_reader.valueIs("BLOCK")) {
                readGroups();
                current = std::make_shared<CadBlock>();
                current->name = m_groups.s(2).value_or(m_groups.s(3).value_or(QString()));
                current->baseX = m_groups.d(10);
                current->baseY = m_groups.d(20);
                current->flags = m_groups.i(70);
                m_drawing->blocks.insert(current->name.toUpper(), current);
            } else if (m_reader.valueIs("ENDBLK")) {
                readGroups();
                current.reset();
            } else {
                const QString type = m_reader.string();
                CadEntityPtr entity = readEntity(type);
                if (entity && current) {
                    current->entities.push_back(entity);
                }
            }
        }
    }

    void readEntities()
    {
        while (m_reader.next()) {
            if (m_reader.code() != 0) {
                continue;
            }
            if (m_reader.valueIs("ENDSEC")) {
                return;
            }
            const QString type = m_reader.string();
            CadEntityPtr entity = readEntity(type);
            if (entity && !entity->paperSpace) {
                m_onModel(entity);
            }
        }
    }

    void common(CadEntity &e) const
    {
        const Groups &g = m_groups;
        e.layer = g.s(8).value_or(QStringLiteral("0"));
        e.color = g.i(62, 256);
        if (g.has(420)) {
            e.trueColor = g.i(420) & 0xFFFFFF;
        }
        e.lineType = g.s(6).value_or(QStringLiteral("BYLAYER"));
        e.lineWeight = g.i(370, -1);
        e.lineTypeScale = g.d(48, 1);
        e.invisible = g.i(60) == 1;
        if (g.has(440)) {
            const int t = g.i(440);
            // 0x020000TT: transparency set directly, TT is the opacity.
            if (t & 0x02000000) {
                e.alpha = t & 0xFF;
            }
        }
        e.paperSpace = g.i(67) == 1;
        if (g.has(210) || g.has(220) || g.has(230)) {
            e.ex = g.d(210);
            e.ey = g.d(220);
            e.ez = g.d(230, 1);
        }
    }

    CadEntityPtr readEntity(const QString &type)
    {
        readGroups();
        const Groups &g = m_groups;
        CadEntityPtr entity;
        if (type == QLatin1String("LINE")) {
            entity = std::make_shared<CadLine>(g.d(10), g.d(20), g.d(11), g.d(21));
        } else if (type == QLatin1String("POINT")) {
            entity = std::make_shared<CadPoint>(g.d(10), g.d(20));
        } else if (type == QLatin1String("CIRCLE")) {
            entity = std::make_shared<CadCircle>(g.d(10), g.d(20), g.d(40));
        } else if (type == QLatin1String("ARC")) {
            entity = std::make_shared<CadArc>(g.d(10), g.d(20), g.d(40), g.d(50), g.d(51));
        } else if (type == QLatin1String("ELLIPSE")) {
            entity = std::make_shared<CadEllipse>(g.d(10), g.d(20), g.d(11), g.d(21), g.d(40, 1), g.d(41), g.d(42, 2 * M_PI));
        } else if (type == QLatin1String("LWPOLYLINE")) {
            entity = lwPolyline();
        } else if (type == QLatin1String("POLYLINE")) {
            entity = polyline();
        } else if (type == QLatin1String("SPLINE")) {
            entity = spline();
        } else if (type == QLatin1String("TEXT") || type == QLatin1String("ATTRIB")) {
            entity = text();
        } else if (type == QLatin1String("ATTDEF")) {
            return nullptr;
        } else if (type == QLatin1String("MTEXT")) {
            entity = mtext();
        } else if (type == QLatin1String("INSERT")) {
            entity = insert();
        } else if (type == QLatin1String("ACAD_TABLE")) {
            if (const auto name = g.s(2)) {
                auto table = std::make_shared<CadInsert>();
                table->block = *name;
                table->x = g.d(10);
                table->y = g.d(20);
                entity = table;
            }
        } else if (type == QLatin1String("DIMENSION") || type == QLatin1String("ARC_DIMENSION") || type == QLatin1String("LARGE_RADIAL_DIMENSION")) {
            if (const auto name = g.s(2)) {
                auto dimension = std::make_shared<CadDimension>();
                dimension->block = *name;
                dimension->text = g.s(1).value_or(QString());
                entity = dimension;
            }
        } else if (type == QLatin1String("LEADER")) {
            entity = leader();
        } else if (type == QLatin1String("MULTILEADER") || type == QLatin1String("MLEADER")) {
            entity = mleader();
        } else if (type == QLatin1String("HATCH") || type == QLatin1String("MPOLYGON")) {
            entity = hatch();
        } else if (type == QLatin1String("SOLID") || type == QLatin1String("TRACE")) {
            auto solid = std::make_shared<CadSolid>();
            const double xs[4] = {g.d(10), g.d(11), g.d(13, g.d(12)), g.d(12)};
            const double ys[4] = {g.d(20), g.d(21), g.d(23, g.d(22)), g.d(22)};
            std::copy(xs, xs + 4, solid->xs);
            std::copy(ys, ys + 4, solid->ys);
            entity = solid;
        } else if (type == QLatin1String("3DFACE")) {
            auto face = std::make_shared<CadSolid>();
            const double xs[4] = {g.d(10), g.d(11), g.d(12), g.d(13, g.d(12))};
            const double ys[4] = {g.d(20), g.d(21), g.d(22), g.d(23, g.d(22))};
            std::copy(xs, xs + 4, face->xs);
            std::copy(ys, ys + 4, face->ys);
            face->filled = false;
            entity = face;
        } else if (type == QLatin1String("WIPEOUT")) {
            entity = wipeout();
        } else if (type == QLatin1String("IMAGE")) {
            entity = imageFrame();
        } else if (type == QLatin1String("SEQEND") || type == QLatin1String("VIEWPORT") || type == QLatin1String("XLINE") || type == QLatin1String("RAY")) {
            return nullptr;
        } else {
            m_drawing->skipped[type]++;
            return nullptr;
        }
        if (entity) {
            common(*entity);
        }
        return entity;
    }

    CadEntityPtr lwPolyline()
    {
        const Groups &g = m_groups;
        auto p = std::make_shared<CadPolyline>();
        for (int k = 0; k < g.size(); ++k) {
            switch (g.codes[k]) {
            case 10:
                p->xs.push_back(g.numbers[k]);
                p->bulges.push_back(0);
                break;
            case 20:
                p->ys.push_back(g.numbers[k]);
                break;
            case 42:
                if (!p->bulges.empty()) {
                    p->bulges.back() = g.numbers[k];
                }
                break;
            default:
                break;
            }
        }
        const size_t n = std::min(p->xs.size(), p->ys.size());
        p->xs.resize(n);
        p->ys.resize(n);
        p->bulges.resize(n);
        p->closed = g.i(70) & 1;
        p->width = g.d(43);
        return p;
    }

    /** POLYLINE with VERTEX objects up to SEQEND. */
    CadEntityPtr polyline()
    {
        const int flags = m_groups.i(70);
        const bool hasLayer = m_groups.has(8);
        const Groups saved = m_groups;
        auto p = std::make_shared<CadPolyline>();
        while (m_reader.next()) {
            if (m_reader.code() != 0) {
                continue;
            }
            if (m_reader.valueIs("VERTEX")) {
                readGroups();
                const int vf = m_groups.i(70);
                // Control points of a curve frame and faces of a polyface mesh
                // are not polyline vertices.
                if ((vf & 16) || ((vf & 128) && !(vf & 64))) {
                    continue;
                }
                p->xs.push_back(m_groups.d(10));
                p->ys.push_back(m_groups.d(20));
                p->bulges.push_back(m_groups.d(42));
            } else if (m_reader.valueIs("SEQEND")) {
                readGroups();
                break;
            } else {
                m_reader.pushBack();
                break;
            }
        }
        m_groups = saved;
        if (!hasLayer && p->xs.empty()) {
            return nullptr;
        }
        // 3D meshes (16) and polyface meshes (64) are drawn as a polyline of their vertices.
        p->closed = flags & 1;
        p->width = m_groups.d(40);
        p->world = flags & (8 | 16 | 64);
        return p;
    }

    CadEntityPtr spline()
    {
        const Groups &g = m_groups;
        auto s = std::make_shared<CadSpline>();
        for (int k = 0; k < g.size(); ++k) {
            switch (g.codes[k]) {
            case 40:
                s->knots.push_back(g.numbers[k]);
                break;
            case 10:
                s->controlX.push_back(g.numbers[k]);
                break;
            case 20:
                s->controlY.push_back(g.numbers[k]);
                break;
            case 41:
                s->weights.push_back(g.numbers[k]);
                break;
            case 11:
                s->fitX.push_back(g.numbers[k]);
                break;
            case 21:
                s->fitY.push_back(g.numbers[k]);
                break;
            default:
                break;
            }
        }
        s->controlY.resize(std::min(s->controlY.size(), s->controlX.size()));
        s->fitY.resize(std::min(s->fitY.size(), s->fitX.size()));
        s->degree = g.i(71, 3);
        s->closed = g.i(70) & 1;
        return s;
    }

    std::shared_ptr<CadText> text()
    {
        const Groups &g = m_groups;
        auto t = std::make_shared<CadText>();
        const int flags = g.i(71);
        t->x = g.d(10);
        t->y = g.d(20);
        if (g.has(11)) {
            t->ax = g.d(11);
        }
        if (g.has(21)) {
            t->ay = g.d(21);
        }
        t->height = g.d(40, 1);
        t->rotation = g.d(50);
        const double width = g.d(41, 1);
        t->widthFactor = width <= 0 ? 1 : width;
        t->oblique = g.d(51);
        t->text = DxfText::specialCodes(g.s(1).value_or(QString()));
        t->hAlign = g.i(72);
        t->vAlign = g.i(g.has(74) ? 74 : 73);
        t->style = g.s(7).value_or(QStringLiteral("STANDARD"));
        t->mirrorX = flags & 2;
        t->mirrorY = flags & 4;
        return t;
    }

    CadEntityPtr mtext()
    {
        const Groups &g = m_groups;
        auto t = std::make_shared<CadMText>();
        QString raw;
        for (int k = 0; k < g.size(); ++k) {
            if (g.codes[k] == 3) {
                raw.append(g.strings[k]);
            }
        }
        raw.append(g.s(1).value_or(QString()));
        t->x = g.d(10);
        t->y = g.d(20);
        t->height = g.d(40, 1);
        t->width = g.d(41);
        t->attachment = g.i(71, 1);
        t->rotation = g.has(11) ? std::atan2(g.d(21), g.d(11)) : g.d(50) * M_PI / 180;
        t->text = DxfText::mtextPlain(raw);
        const double spacing = g.d(44, 1);
        t->lineSpacing = spacing <= 0 ? 1 : spacing;
        t->style = g.s(7).value_or(QStringLiteral("STANDARD"));
        return t;
    }

    CadEntityPtr insert()
    {
        const auto block = m_groups.s(2);
        if (!block) {
            return nullptr;
        }
        const bool hasAttributes = m_groups.i(66) == 1;
        const Groups saved = m_groups;
        auto insert = std::make_shared<CadInsert>();
        if (hasAttributes) {
            while (m_reader.next()) {
                if (m_reader.code() != 0) {
                    continue;
                }
                if (m_reader.valueIs("ATTRIB")) {
                    auto attribute = std::static_pointer_cast<CadText>(readEntity(QStringLiteral("ATTRIB")));
                    if (attribute && !attribute->invisible && !(m_groups.i(70) & 1)) {
                        insert->attributes.append(attribute);
                    }
                } else if (m_reader.valueIs("SEQEND")) {
                    readGroups();
                    break;
                } else {
                    m_reader.pushBack();
                    break;
                }
            }
        }
        m_groups = saved;
        const Groups &g = m_groups;
        insert->block = *block;
        insert->x = g.d(10);
        insert->y = g.d(20);
        insert->sx = g.d(41, 1);
        insert->sy = g.d(42, 1);
        insert->rotation = g.d(50);
        insert->columns = std::max(1, g.i(70, 1));
        insert->rows = std::max(1, g.i(71, 1));
        insert->columnSpacing = g.d(44);
        insert->rowSpacing = g.d(45);
        return insert;
    }

    CadEntityPtr leader()
    {
        const Groups &g = m_groups;
        auto leader = std::make_shared<CadLeader>();
        for (int k = 0; k < g.size(); ++k) {
            if (g.codes[k] == 10) {
                leader->xs.push_back(g.numbers[k]);
            } else if (g.codes[k] == 20) {
                leader->ys.push_back(g.numbers[k]);
            }
        }
        const size_t n = std::min(leader->xs.size(), leader->ys.size());
        leader->xs.resize(n);
        leader->ys.resize(n);
        leader->arrow = g.i(71, 1) == 1;
        return leader;
    }

    /**
     * MLEADER: leader lines from the "LEADER_LINE{" sections and MTEXT content
     * from group 304, drawn as a block of polylines and text.
     */
    CadEntityPtr mleader()
    {
        const Groups &g = m_groups;
        const QString name = QStringLiteral("*MLEADER%1").arg(m_mleaders++);
        auto block = std::make_shared<CadBlock>();
        block->name = name;
        bool inLine = false;
        bool inLeader = false;
        std::vector<double> xs;
        std::vector<double> ys;
        double leaderX = NAN;
        double leaderY = NAN;
        std::optional<QString> text;
        double textX = 0;
        double textY = 0;
        double height = NAN;
        for (int k = 0; k < g.size(); ++k) {
            const int c = g.codes[k];
            const QString &s = g.strings[k];
            if (c == 302 && s == QLatin1String("LEADER{")) {
                inLeader = true;
                leaderX = leaderY = NAN;
            } else if (c == 303) {
                inLeader = false;
            } else if (c == 304 && s == QLatin1String("LEADER_LINE{")) {
                inLine = true;
                xs.clear();
                ys.clear();
            } else if (c == 305) {
                inLine = false;
                if (!std::isnan(leaderX)) {
                    xs.push_back(leaderX);
                    ys.push_back(leaderY);
                }
                if (xs.size() >= 2) {
                    auto line = std::make_shared<CadPolyline>();
                    line->xs = xs;
                    line->ys.assign(ys.begin(), ys.begin() + std::min(ys.size(), xs.size()));
                    line->ys.resize(xs.size());
                    line->bulges.assign(xs.size(), 0);
                    block->entities.push_back(line);
                }
            } else if (c == 304 && !inLine) {
                text = s;
            } else if (c == 10 && inLine) {
                xs.push_back(g.numbers[k]);
            } else if (c == 20 && inLine) {
                ys.push_back(g.numbers[k]);
            } else if (c == 10 && inLeader && !inLine) {
                leaderX = g.numbers[k];
            } else if (c == 20 && inLeader && !inLine) {
                leaderY = g.numbers[k];
            } else if (c == 12) {
                textX = g.numbers[k];
            } else if (c == 22) {
                textY = g.numbers[k];
            } else if (c == 41 && std::isnan(height)) {
                height = g.numbers[k];
            }
        }
        if (text) {
            auto t = std::make_shared<CadMText>();
            t->x = textX;
            t->y = textY;
            t->height = std::isnan(height) || height <= 0 ? 2.5 : height;
            t->text = DxfText::mtextPlain(*text);
            block->entities.push_back(t);
        }
        if (block->entities.empty()) {
            return nullptr;
        }
        for (const CadEntityPtr &e : block->entities) {
            e->layer = QStringLiteral("0");
            e->color = 0;
        }
        m_drawing->blocks.insert(name, block);
        auto insert = std::make_shared<CadInsert>();
        insert->block = name;
        return insert;
    }

    CadEntityPtr hatch()
    {
        const Groups &g = m_groups;
        auto hatch = std::make_shared<CadHatch>();
        hatch->solid = g.i(70) == 1;
        int k = g.index(91);
        if (k >= 0) {
            const int loopCount = int(g.numbers[k]);
            ++k;
            for (int loop = 0; loop < loopCount; ++loop) {
                // Look for the loop type marker (92).
                while (k < g.size() && g.codes[k] != 92) {
                    ++k;
                }
                if (k >= g.size()) {
                    break;
                }
                const int pathType = int(g.numbers[k]);
                ++k;
                CadPoints pts;
                if (pathType & 2) {
                    // Outline as a polyline: 72 has arcs, 73 closed, 93 vertex count.
                    bool hasBulge = false;
                    int count = 0;
                    while (k < g.size() && g.codes[k] != 93) {
                        if (g.codes[k] == 72) {
                            hasBulge = g.numbers[k] != 0;
                        }
                        ++k;
                    }
                    if (k < g.size()) {
                        count = int(g.numbers[k]);
                        ++k;
                    }
                    std::vector<double> vx, vy, vb;
                    while (k < g.size() && int(vx.size()) <= count) {
                        const int code = g.codes[k];
                        if (code == 10) {
                            if (int(vx.size()) == count) {
                                break;
                            }
                            vx.push_back(g.numbers[k]);
                            vb.push_back(0);
                        } else if (code == 20) {
                            vy.push_back(g.numbers[k]);
                        } else if (code == 42) {
                            if (hasBulge && !vb.empty()) {
                                vb.back() = g.numbers[k];
                            }
                        } else if (code == 97 || code == 92 || code == 75) {
                            break;
                        }
                        ++k;
                    }
                    const size_t n = std::min(vx.size(), vy.size());
                    vx.resize(n);
                    vy.resize(n);
                    vb.resize(n);
                    CadGeometry::bulgePolyline(vx, vy, vb, true, pts);
                } else {
                    while (k < g.size() && g.codes[k] != 93) {
                        ++k;
                    }
                    const int edges = k < g.size() ? int(g.numbers[k++]) : 0;
                    auto next = [&](int code) {
                        while (k < g.size() && g.codes[k] != code) {
                            ++k;
                        }
                        return k < g.size() ? g.numbers[k++] : 0.0;
                    };
                    for (int edge = 0; edge < edges; ++edge) {
                        while (k < g.size() && g.codes[k] != 72) {
                            ++k;
                        }
                        if (k >= g.size()) {
                            break;
                        }
                        const int edgeType = int(g.numbers[k]);
                        ++k;
                        if (edgeType == 1) {
                            const double x1 = next(10), y1 = next(20), x2 = next(11), y2 = next(21);
                            if (pts.empty()) {
                                pts.add(x1, y1, true);
                            }
                            pts.add(x2, y2, true);
                        } else if (edgeType == 2) {
                            const double cx = next(10), cy = next(20), r = next(40);
                            const double a0 = next(50), a1 = next(51);
                            const bool ccw = next(73) != 0;
                            CadGeometry::arcPoints(cx, cy, r, a0, a1, ccw, pts);
                        } else if (edgeType == 3) {
                            const double cx = next(10), cy = next(20), mx = next(11), my = next(21);
                            const double ratio = next(40), a0 = next(50), a1 = next(51);
                            const bool ccw = next(73) != 0;
                            CadGeometry::ellipseEdge(cx, cy, mx, my, ratio, a0, a1, ccw, pts);
                        } else if (edgeType == 4) {
                            const int degree = int(next(94));
                            while (k < g.size() && g.codes[k] != 95) {
                                ++k;
                            }
                            const int knotCount = k < g.size() ? int(g.numbers[k++]) : 0;
                            const int controlCount = k < g.size() && g.codes[k] == 96 ? int(g.numbers[k++]) : 0;
                            std::vector<double> knots(knotCount);
                            for (double &knot : knots) {
                                knot = next(40);
                            }
                            std::vector<double> cxs(controlCount), cys(controlCount);
                            for (int c = 0; c < controlCount; ++c) {
                                cxs[c] = next(10);
                                cys[c] = next(20);
                            }
                            CadGeometry::nurbs(degree, knots, cxs, cys, {}, pts);
                        }
                    }
                }
                if (pts.data.size() >= 6) {
                    hatch->loops.push_back(pts.data);
                }
            }
        }
        if (!hatch->solid) {
            // Pattern definition: 78 line count, then 53/43/44/45/46/79/49.
            const int start = g.index(78);
            if (start >= 0) {
                int p = start + 1;
                const int lines = int(g.numbers[start]);
                for (int line = 0; line < lines; ++line) {
                    while (p < g.size() && g.codes[p] != 53) {
                        ++p;
                    }
                    if (p >= g.size()) {
                        break;
                    }
                    HatchLine h;
                    h.angle = g.numbers[p++];
                    auto next = [&](int code) {
                        return p < g.size() && g.codes[p] == code ? g.numbers[p++] : 0.0;
                    };
                    h.baseX = next(43);
                    h.baseY = next(44);
                    h.offsetX = next(45);
                    h.offsetY = next(46);
                    const int dashCount = int(next(79));
                    for (int d = 0; d < dashCount; ++d) {
                        h.dashes.push_back(next(49));
                    }
                    hatch->pattern.push_back(h);
                }
            }
        }
        return hatch;
    }

    CadEntityPtr wipeout()
    {
        const Groups &g = m_groups;
        const double ix = g.d(10), iy = g.d(20);
        const double ux = g.d(11), uy = g.d(21);
        const double vx = g.d(12), vy = g.d(22);
        std::vector<double> bx, by;
        for (int k = 0; k < g.size(); ++k) {
            if (g.codes[k] == 14) {
                bx.push_back(g.numbers[k]);
            } else if (g.codes[k] == 24) {
                by.push_back(g.numbers[k]);
            }
        }
        if (bx.size() == 2 && by.size() >= 2) {
            // A rectangle given by two corners.
            const double x0 = bx[0], x1 = bx[1], y0 = by[0], y1 = by[1];
            bx = {x0, x1, x1, x0};
            by = {y0, y0, y1, y1};
        }
        const size_t n = std::min(bx.size(), by.size());
        if (n < 3) {
            return nullptr;
        }
        auto w = std::make_shared<CadWipeout>();
        for (size_t k = 0; k < n; ++k) {
            const double u = bx[k] + .5;
            const double v = .5 - by[k];
            w->xs.push_back(ix + ux * u + vx * v);
            w->ys.push_back(iy + uy * u + vy * v);
        }
        return w;
    }

    CadEntityPtr imageFrame()
    {
        const Groups &g = m_groups;
        const double ix = g.d(10), iy = g.d(20);
        const double ux = g.d(11), uy = g.d(21);
        const double vx = g.d(12), vy = g.d(22);
        const double w = g.d(13, 1), h = g.d(23, 1);
        auto p = std::make_shared<CadPolyline>();
        p->xs = {ix, ix + ux * w, ix + ux * w + vx * h, ix + vx * h};
        p->ys = {iy, iy + uy * w, iy + uy * w + vy * h, iy + vy * h};
        p->bulges.assign(4, 0);
        p->closed = true;
        p->world = true;
        return p;
    }

    DxfReader &m_reader;
    CadDrawing *m_drawing;
    const std::function<void(CadEntityPtr)> &m_onModel;
    QHash<QString, QString> m_names;
    Groups m_groups;
    int m_mleaders = 0;
};
}

bool DxfParser::parse(const QByteArray &data, CadDrawing *drawing, const std::function<void(CadEntityPtr)> &onModel)
{
    DxfReader reader(data);
    Session session(reader, drawing, onModel);
    session.run();
    return !reader.failed();
}
