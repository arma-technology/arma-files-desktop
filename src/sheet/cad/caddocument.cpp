/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "caddocument.h"

#include "dxfparser.h"

#include <KLocalizedString>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cmath>

namespace
{
/** LibreDWG finishes a 2 MB drawing in about 2 s; give big ones time. */
constexpr int Dwg2DxfTimeout = 180'000;

QString normalize(const QString &text)
{
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) {
        if (!c.isSpace()) {
            out.append(c.toLower());
        }
    }
    return out;
}
}

QString CadDocument::dwg2dxf()
{
    // Next to Dolphin ARMA first (copied with it), then the one built for
    // ARMA CAD, then the system.
    const QString exe = QStringLiteral("dwg2dxf");
    const QStringList candidates = {
        qEnvironmentVariable("DOLPHIN_ARMA_DWG2DXF"),
        QCoreApplication::applicationDirPath() + QStringLiteral("/../libexec/libredwg/bin/") + exe,
        QDir::homePath() + QStringLiteral("/.local/dolphin-arma/libexec/libredwg/bin/") + exe,
        QDir::homePath() + QStringLiteral("/projekty/aplikacje/desktop/arma-cad/tools/libredwg/bin/") + exe,
    };
    for (const QString &candidate : candidates) {
        if (!candidate.isEmpty() && QFileInfo(candidate).isExecutable()) {
            return QFileInfo(candidate).canonicalFilePath();
        }
    }
    return QStandardPaths::findExecutable(exe);
}

std::unique_ptr<CadDocument> CadDocument::open(const QString &fileName, bool dwg, QString *error)
{
    QString dxfFile = fileName;
    QTemporaryDir work;
    if (!dwg) {
        // A DWG with a .dxf name happens (ARMA CAD caches, renamed files):
        // DWG starts with its version, "AC1015" and so on.
        QFile probe(fileName);
        if (probe.open(QIODevice::ReadOnly) && probe.read(4) == "AC10") {
            dwg = true;
        }
    }
    if (dwg) {
        const QString converter = dwg2dxf();
        if (converter.isEmpty()) {
            *error = i18nc("@info", "DWG drawings need LibreDWG (dwg2dxf), which is not installed.");
            return nullptr;
        }
        dxfFile = work.filePath(QStringLiteral("drawing.dxf"));
        QProcess process;
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        // The library lies next to the program it was built with.
        const QString libraries = QFileInfo(converter).absolutePath() + QStringLiteral("/../lib");
        environment.insert(QStringLiteral("LD_LIBRARY_PATH"), libraries + QLatin1Char(':') + environment.value(QStringLiteral("LD_LIBRARY_PATH")));
        process.setProcessEnvironment(environment);
        process.start(converter, {QStringLiteral("-y"), QStringLiteral("-o"), dxfFile, fileName});
        if (!process.waitForFinished(Dwg2DxfTimeout)) {
            process.kill();
            process.waitForFinished();
            *error = i18nc("@info", "LibreDWG did not finish converting the drawing.");
            return nullptr;
        }
        // LibreDWG reports warnings with a non-zero code but writes the file.
        if (QFileInfo(dxfFile).size() == 0) {
            *error = i18nc("@info", "LibreDWG could not read the drawing: %1", QString::fromLocal8Bit(process.readAllStandardError()).trimmed().right(200));
            return nullptr;
        }
    }

    QFile file(dxfFile);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = i18nc("@info", "The file cannot be read.");
        return nullptr;
    }
    const QByteArray data = file.readAll();
    file.close();

    CadDrawing drawing;
    CadSceneBuilder builder;
    if (!DxfParser::parse(data, &drawing, [&builder](CadEntityPtr entity) {
            builder.collect(std::move(entity));
        })) {
        *error = i18nc("@info", "The file is not a valid DXF drawing.");
        return nullptr;
    }
    std::unique_ptr<CadScene> scene = builder.build(drawing);
    if (scene->strokes.count + scene->fills.count + int(scene->texts.size()) == 0) {
        *error = i18nc("@info", "The drawing has nothing to show in the model space.");
        return nullptr;
    }
    return std::unique_ptr<CadDocument>(new CadDocument(std::move(scene), dwg ? QStringLiteral("DWG") : QStringLiteral("DXF"), builder.truncated()));
}

CadDocument::CadDocument(std::unique_ptr<CadScene> scene, QString kind, bool truncated)
    : m_scene(std::move(scene))
    , m_renderer(*m_scene)
    , m_kind(std::move(kind))
    , m_truncated(truncated)
    , m_visible(m_scene->layerInitiallyVisible)
{
}

QString CadDocument::kindLabel() const
{
    return m_kind;
}

QList<QSizeF> CadDocument::pageSizes() const
{
    return {QSizeF(m_scene->width(), m_scene->height())};
}

std::vector<bool> CadDocument::visibleLayers() const
{
    QMutexLocker locker(&m_mutex);
    return m_visible;
}

QImage CadDocument::render(int page, QSize pageSize, QRect clip)
{
    Q_UNUSED(page)
    const QRect region = clip.isEmpty() ? QRect(QPoint(0, 0), pageSize) : clip;
    QImage image(region.size(), QImage::Format_ARGB32_Premultiplied);
    if (image.isNull()) {
        return image;
    }
    const float scale = float(pageSize.width()) / std::max(m_scene->width(), 1e-6f);
    CadBackground background;
    {
        QMutexLocker locker(&m_mutex);
        background = m_background;
    }
    m_renderer.render(image, scale, region.left(), region.top(), visibleLayers(), background);
    return image;
}

QRectF CadDocument::textRect(const SceneText &t) const
{
    // Outline of the text in page coordinates (approximate, no font metrics).
    int longest = 1;
    for (const QString &line : t.lines) {
        longest = std::max(longest, int(line.size()));
    }
    float width = CadRenderer::approximateWidth(longest, t.height, t.widthFactor);
    if (t.wrapWidth > 0) {
        width = std::min(t.wrapWidth, width);
    }
    const float height = t.lineAdvance > 0 ? t.height + t.lineAdvance * (t.lines.size() - 1) : t.height;
    // In text coordinates: x to the right, y up from the baseline.
    const float left = t.hAlign == 1 || t.hAlign == 4 ? -width / 2 : t.hAlign == 2 ? -width : 0;
    float bottom;
    if (t.lineAdvance > 0) {
        bottom = t.vAlign == 3 ? -height : t.vAlign == 2 ? -height / 2 : 0;
    } else {
        bottom = t.hAlign == 4 || t.vAlign == 2 ? -t.height / 2 : t.vAlign == 3 ? -t.height : 0;
    }
    const float c = std::cos(t.rotation);
    const float s = std::sin(t.rotation);
    float minX = 1e30f, minY = 1e30f, maxX = -1e30f, maxY = -1e30f;
    const float corners[4][2] = {{left, bottom}, {left + width, bottom}, {left + width, bottom + height}, {left, bottom + height}};
    for (const auto &corner : corners) {
        const float x = t.x + corner[0] * c - corner[1] * s;
        const float y = t.y + corner[0] * s + corner[1] * c;
        minX = std::min(minX, x);
        maxX = std::max(maxX, x);
        minY = std::min(minY, y);
        maxY = std::max(maxY, y);
    }
    return QRectF(QPointF(m_scene->pageX(minX), m_scene->pageY(maxY)), QPointF(m_scene->pageX(maxX), m_scene->pageY(minY)));
}

QList<SheetMatch> CadDocument::search(int page, const QString &needle)
{
    // Texts of the drawing (TEXT, MTEXT, attributes, dimension texts). Spaces
    // and letter case do not matter, they vary in CAD.
    QList<SheetMatch> out;
    const QString wanted = normalize(needle);
    if (page != 0 || wanted.isEmpty()) {
        return out;
    }
    const std::vector<bool> visible = visibleLayers();
    for (const SceneText &t : m_scene->texts) {
        if (visible[t.layer] && normalize(t.text()).contains(wanted)) {
            out.append(SheetMatch{0, {textRect(t)}});
        }
    }
    // From the top left corner, in rows — the order one reads in.
    const float row = std::max(1.f, m_scene->height() / 40.f);
    std::sort(out.begin(), out.end(), [row](const SheetMatch &a, const SheetMatch &b) {
        const int ra = int(a.rects.first().top() / row);
        const int rb = int(b.rects.first().top() / row);
        return ra != rb ? ra < rb : a.rects.first().left() < b.rects.first().left();
    });
    return out;
}

std::shared_ptr<const SnapGeometry> CadDocument::snapGeometry(int page)
{
    Q_UNUSED(page)
    QMutexLocker locker(&m_mutex);
    if (!m_geometry || m_geometryRevision != m_revision) {
        m_geometry = m_scene->snapGeometry(m_visible);
        m_geometryRevision = m_revision;
    }
    return m_geometry;
}

std::optional<SheetScale> CadDocument::detectScale(int page)
{
    Q_UNUSED(page)
    if (const std::optional<double> mm = m_scene->mmPerUnit) {
        QString label;
        if (*mm == 1.0) {
            label = QStringLiteral("mm");
        } else if (*mm == 10.0) {
            label = QStringLiteral("cm");
        } else if (*mm == 1000.0) {
            label = QStringLiteral("m");
        } else if (*mm == 25.4) {
            label = i18nc("@label unit", "inch");
        } else if (*mm == 304.8) {
            label = i18nc("@label unit", "foot");
        } else {
            label = i18nc("@label %1 millimetres per drawing unit", "%1 mm per unit", *mm);
        }
        return SheetScale{*mm, label, ScaleSource::Units};
    }
    // A drawing without units: in Polish projects that is almost always millimetres.
    return SheetScale{1.0, i18nc("@label", "mm (assumed)"), ScaleSource::Units};
}

bool CadDocument::modelUnits() const
{
    return true;
}

QList<SheetLayer> CadDocument::layers() const
{
    QMutexLocker locker(&m_mutex);
    QList<SheetLayer> out;
    for (int i = 0; i < m_scene->layerNames.size(); ++i) {
        out.append(SheetLayer{m_scene->layerNames.at(i), m_scene->layerColors[i], bool(m_visible[i])});
    }
    return out;
}

void CadDocument::setLayerVisible(int index, bool visible)
{
    QMutexLocker locker(&m_mutex);
    if (index < 0 || index >= int(m_visible.size())) {
        return;
    }
    m_visible[index] = visible;
    ++m_revision;
}

QStringList CadDocument::notes() const
{
    QStringList out;
    if (m_truncated) {
        out.append(i18nc("@info", "The drawing is too large; only a part of it is shown."));
    }
    static const QStringList unsupportedKinds = {QStringLiteral("3DSOLID"),
                                                 QStringLiteral("REGION"),
                                                 QStringLiteral("BODY"),
                                                 QStringLiteral("SURFACE"),
                                                 QStringLiteral("MESH"),
                                                 QStringLiteral("OLE2FRAME"),
                                                 QStringLiteral("PROXY"),
                                                 QStringLiteral("ACAD_PROXY_ENTITY")};
    QStringList unsupported;
    for (auto it = m_scene->skipped.cbegin(); it != m_scene->skipped.cend(); ++it) {
        if (unsupportedKinds.contains(it.key())) {
            unsupported.append(QStringLiteral("%1 (%2)").arg(it.key()).arg(it.value()));
        }
    }
    if (!unsupported.isEmpty()) {
        out.append(i18nc("@info %1 list of object kinds", "Not shown: %1", unsupported.join(QStringLiteral(", "))));
    }
    return out;
}

QStringList CadDocument::backgroundModes() const
{
    return {i18nc("@item:inlistbox drawing background", "Light"),
            i18nc("@item:inlistbox drawing background", "Dark"),
            i18nc("@item:inlistbox drawing background", "Black and white")};
}

int CadDocument::backgroundMode() const
{
    QMutexLocker locker(&m_mutex);
    return int(m_background);
}

void CadDocument::setBackgroundMode(int mode)
{
    QMutexLocker locker(&m_mutex);
    m_background = CadBackground(std::clamp(mode, 0, 2));
}

QRgb CadDocument::paperColor() const
{
    QMutexLocker locker(&m_mutex);
    return CadRenderer::paper(m_background);
}
