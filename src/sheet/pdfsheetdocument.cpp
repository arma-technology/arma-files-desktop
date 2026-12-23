/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "pdfsheetdocument.h"

#include <QFileInfo>

#include "cad/caddocument.h"
#include "mupdfstructure.h"

#include "../cachedir.h"
#include "dolphindebug.h"

#include <KLocalizedString>

#include <QCoreApplication>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QDir>
#include <QFile>
#include <QLocale>
#include <QPainter>
#include <QTemporaryDir>
#include <QThread>
#include <QPdfDocument>
#include <QPdfDocumentRenderOptions>
#include <QPdfSelection>

#include <algorithm>

namespace
{
/** Pages whose lines are kept; a dense drawing takes tens of megabytes each. */
constexpr int MaxGeometryPages = 4;
}

std::unique_ptr<SheetDocument> SheetDocument::open(const QString &fileName, const QString &mimeType, QString *error)
{
    if (mimeType == QLatin1String("application/pdf")) {
        auto document = std::make_unique<PdfSheetDocument>();
        if (document->load(fileName, error)) {
            return document;
        }
        return nullptr;
    }
    if (isDrawing(mimeType)) {
        return CadDocument::open(fileName, mimeType.contains(QLatin1String("dwg")) || mimeType == QLatin1String("application/acad"), error);
    }
    *error = i18nc("@info", "Unsupported file type %1", mimeType);
    return nullptr;
}

bool SheetDocument::isDrawing(const QString &mimeType)
{
    static const QStringList drawings = {
        QStringLiteral("image/vnd.dxf"),
        QStringLiteral("image/x-dxf"),
        QStringLiteral("application/dxf"),
        QStringLiteral("image/vnd.dwg"),
        QStringLiteral("image/x-dwg"),
        QStringLiteral("application/acad"),
    };
    return drawings.contains(mimeType);
}

bool SheetDocument::supports(const QString &mimeType)
{
    return mimeType == QLatin1String("application/pdf") || isDrawing(mimeType);
}

PdfSheetDocument::PdfSheetDocument()
    : m_pdf(new QPdfDocument)
{
}

PdfSheetDocument::~PdfSheetDocument()
{
    discard(m_pdf);
}

bool PdfSheetDocument::load(const QString &fileName, QString *error)
{
    m_fileName = fileName;
    const QPdfDocument::Error result = m_pdf->load(fileName);
    switch (result) {
    case QPdfDocument::Error::None:
        break;
    case QPdfDocument::Error::IncorrectPassword:
        *error = i18nc("@info", "The document is protected with a password.");
        return false;
    case QPdfDocument::Error::FileNotFound:
        *error = i18nc("@info", "The file does not exist.");
        return false;
    default:
        *error = i18nc("@info", "The file is not a valid PDF document.");
        return false;
    }

    // Loaded on a worker thread that ends soon; the document lives on.
    m_pdf->moveToThread(QCoreApplication::instance()->thread());

    m_structure = std::make_unique<MuPdfStructure>(fileName);
    for (const MuPdfStructure::Layer &layer : m_structure->layers()) {
        m_layers.append(MuPdfStructureLayer{layer.name, layer.defaultOn});
    }

    const int count = m_pdf->pageCount();
    m_pageSizes.reserve(count);
    m_pageLabels.reserve(count);
    for (int page = 0; page < count; ++page) {
        // Points already include the page rotation.
        m_pageSizes.append(m_pdf->pagePointSize(page));
        m_pageLabels.append(m_pdf->pageLabel(page));
    }
    return true;
}

QString PdfSheetDocument::kindLabel() const
{
    return QStringLiteral("PDF");
}

QList<QSizeF> PdfSheetDocument::pageSizes() const
{
    return m_pageSizes;
}

QString PdfSheetDocument::pageLabel(int page) const
{
    const QString label = m_pageLabels.value(page);
    return label.isEmpty() ? SheetDocument::pageLabel(page) : label;
}

QImage PdfSheetDocument::render(int page, QSize pageSize, QRect clip)
{
    updateRenderCopy();
    QMutexLocker locker(&m_pdfMutex);
    QPdfDocumentRenderOptions options;
    options.setRenderFlags(QPdfDocumentRenderOptions::RenderFlag::Annotations);
    QSize imageSize = pageSize;
    if (!clip.isEmpty()) {
        options.setScaledSize(pageSize);
        options.setScaledClipRect(clip);
        imageSize = clip.size();
    }
    QImage image = m_pdf->render(page, imageSize, options);
    if (image.isNull()) {
        return image;
    }
    // PDFium leaves pages without a background transparent.
    if (image.hasAlphaChannel()) {
        QImage opaque(image.size(), QImage::Format_RGB32);
        opaque.fill(Qt::white);
        QPainter painter(&opaque);
        painter.drawImage(0, 0, image);
        painter.end();
        return opaque;
    }
    return image;
}

QList<SheetMatch> PdfSheetDocument::search(int page, const QString &needle)
{
    QList<SheetMatch> matches;
    if (needle.isEmpty()) {
        return matches;
    }
    QMutexLocker locker(&m_pdfMutex);
    // Indices of the page text are the character indices PDFium selects by.
    const QString text = m_pdf->getAllText(page).text();
    for (qsizetype at = text.indexOf(needle, 0, Qt::CaseInsensitive); at >= 0; at = text.indexOf(needle, at + needle.size(), Qt::CaseInsensitive)) {
        const QPdfSelection selection = m_pdf->getSelectionAtIndex(page, int(at), int(needle.size()));
        SheetMatch match{page, {}};
        for (const QPolygonF &polygon : selection.bounds()) {
            match.rects.append(polygon.boundingRect());
        }
        if (!match.rects.isEmpty()) {
            matches.append(match);
        }
    }
    locker.unlock();

    // Texts drawn with AutoCAD SHX fonts are lines on the page; their words
    // are in invisible "AutoCAD SHX Text" annotations.
    auto normalize = [](const QString &text) {
        QString out;
        for (const QChar c : text) {
            if (!c.isSpace()) {
                out.append(c.toLower());
            }
        }
        return out;
    };
    const QString wanted = normalize(needle);
    for (const MuPdfStructure::Annotation &a : m_structure->annotations(page)) {
        if (a.shx && normalize(a.contents).contains(wanted)) {
            matches.append(SheetMatch{page, {a.rect}});
        }
    }
    return matches;
}

std::shared_ptr<const SnapGeometry> PdfSheetDocument::snapGeometry(int page)
{
    {
        QMutexLocker locker(&m_cacheMutex);
        for (const auto &[known, geometry] : std::as_const(m_geometry)) {
            if (known == page) {
                return geometry;
            }
        }
        if (!m_structure) {
            m_structure = std::make_unique<MuPdfStructure>(m_fileName);
        }
    }
    auto geometry = m_structure->geometry(page);
    QMutexLocker locker(&m_cacheMutex);
    m_geometry.append({page, geometry});
    if (m_geometry.size() > MaxGeometryPages) {
        m_geometry.removeFirst();
    }
    return geometry;
}

std::optional<SheetScale> PdfSheetDocument::detectScale(int page)
{
    {
        QMutexLocker locker(&m_cacheMutex);
        if (const auto it = m_scales.constFind(page); it != m_scales.constEnd()) {
            return it.value();
        }
        if (!m_structure) {
            m_structure = std::make_unique<MuPdfStructure>(m_fileName);
        }
    }
    std::optional<SheetScale> scale = m_structure->viewportScale(page);
    if (!scale) {
        QMutexLocker pdfLocker(&m_pdfMutex);
        const QString text = m_pdf->getAllText(page).text();
        pdfLocker.unlock();
        if (const auto ratio = MeasureFormat::detectScale(text)) {
            scale = SheetScale::pdfRatio(*ratio, ScaleSource::TitleBlock);
        }
    }
    QMutexLocker locker(&m_cacheMutex);
    m_scales.insert(page, scale);
    return scale;
}

QList<SheetLayer> PdfSheetDocument::layers() const
{
    QList<SheetLayer> out;
    QMutexLocker locker(&m_layersMutex);
    for (const MuPdfStructureLayer &layer : m_layers) {
        out.append(SheetLayer{layer.name, qRgb(0x90, 0x90, 0x90), layer.on});
    }
    return out;
}

void PdfSheetDocument::setLayerVisible(int index, bool visible)
{
    {
        QMutexLocker locker(&m_layersMutex);
        if (index < 0 || index >= m_layers.size() || m_layers[index].on == visible) {
            return;
        }
        m_layers[index].on = visible;
    }
    refreshRendering();
}

void PdfSheetDocument::refreshRendering()
{
    m_copyOutdated = true;
}

void PdfSheetDocument::updateRenderCopy()
{
    QMutexLocker copyLocker(&m_copyMutex);
    if (!m_copyOutdated.exchange(false)) {
        return;
    }
    QList<bool> on;
    {
        QMutexLocker locker(&m_layersMutex);
        for (const MuPdfStructureLayer &layer : std::as_const(m_layers)) {
            on.append(layer.on);
        }
    }
    const QTemporaryDir directory(cacheDirTemplate());
    const QString path = directory.filePath(QStringLiteral("render.pdf"));
    auto copy = new QPdfDocument;
    if (!directory.isValid() || !m_structure->writeRenderCopy(path, on) || copy->load(path) != QPdfDocument::Error::None) {
        qCWarning(DolphinDebug) << "Cannot draw the changes of" << m_fileName;
        delete copy;
        return;
    }
    // PDFium reads the open file on demand; its name is not needed any more,
    // so nothing stays on the disk even if the program is killed.
    QFile::remove(path);
    copy->moveToThread(QCoreApplication::instance()->thread());
    QMutexLocker locker(&m_pdfMutex);
    discard(std::exchange(m_pdf, copy));
}

void PdfSheetDocument::discard(QPdfDocument *document)
{
    // The last owner of a document can be a worker thread.
    if (document->thread() == QThread::currentThread()) {
        delete document;
    } else {
        document->deleteLater();
    }
}

QList<SheetComment> PdfSheetDocument::comments()
{
    auto typeLabel = [](const MuPdfStructure::Annotation &a) {
        const QString &t = a.type;
        if (t == QLatin1String("Text")) {
            return i18nc("@label annotation type", "Note");
        }
        if (t == QLatin1String("FreeText")) {
            return i18nc("@label annotation type", "Text");
        }
        if (t == QLatin1String("Line")) {
            return a.dimension ? i18nc("@label annotation type", "Dimension") : i18nc("@label annotation type", "Line");
        }
        if (t == QLatin1String("Square")) {
            return i18nc("@label annotation type", "Rectangle");
        }
        if (t == QLatin1String("Circle")) {
            return i18nc("@label annotation type", "Ellipse");
        }
        if (t == QLatin1String("Polygon")) {
            return a.dimension ? i18nc("@label annotation type", "Area") : i18nc("@label annotation type", "Polygon");
        }
        if (t == QLatin1String("PolyLine")) {
            return a.dimension ? i18nc("@label annotation type", "Perimeter") : i18nc("@label annotation type", "Polyline");
        }
        if (t == QLatin1String("Highlight")) {
            return i18nc("@label annotation type", "Highlight");
        }
        if (t == QLatin1String("Ink")) {
            return i18nc("@label annotation type", "Drawing");
        }
        if (t == QLatin1String("Stamp")) {
            return i18nc("@label annotation type", "Stamp");
        }
        return t;
    };
    const QList<MuPdfStructure::Annotation> annotations = m_structure->annotations();
    // Replies point at object numbers; the list uses ids.
    QHash<int, int> idOfObject;
    for (const MuPdfStructure::Annotation &a : annotations) {
        if (a.object > 0) {
            idOfObject.insert(a.object, a.id);
        }
    }
    // The state of a comment is its latest Review entry (as in Acrobat).
    QHash<int, std::pair<qint64, QString>> states;
    for (const MuPdfStructure::Annotation &a : annotations) {
        if (!a.state.isEmpty() && a.replyTo > 0) {
            const auto previous = states.constFind(a.replyTo);
            if (previous == states.constEnd() || a.modified >= previous->first) {
                states.insert(a.replyTo, {a.modified, a.state});
            }
        }
    }
    QList<SheetComment> out;
    for (const MuPdfStructure::Annotation &a : annotations) {
        if (a.shx || !a.state.isEmpty()) {
            continue;
        }
        const QString modified = a.modified > 0 ? QLocale().toString(QDateTime::fromSecsSinceEpoch(a.modified), QLocale::ShortFormat) : QString();
        SheetComment comment{a.id, a.page, a.rect, a.photo ? i18nc("@label annotation type", "Photo") : typeLabel(a), a.author, a.contents, modified};
        comment.replyTo = a.replyTo > 0 ? idOfObject.value(a.replyTo, -1) : -1;
        const QString state = states.value(a.object).second;
        comment.resolved = state == QLatin1String("Completed") || state == QLatin1String("Accepted");
        comment.photo = a.photo;
        out.append(comment);
    }
    return out;
}

bool PdfSheetDocument::canAnnotate() const
{
    // A read-only file (also the copy of a file from inside an archive) cannot
    // take comments.
    return QFileInfo(m_fileName).isWritable();
}

bool PdfSheetDocument::addComment(int page, QPointF at, const QString &text, const QString &author)
{
    if (!m_structure->addNote(page, at, text, author)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::addMeasurement(const Measurement &measurement, const QString &caption, const QString &author)
{
    if (!m_structure->addMeasurement(measurement.page, measurement.a, measurement.b, caption, author)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::deleteComment(int id)
{
    const QList<MuPdfStructure::Annotation> annotations = m_structure->annotations();
    QSet<int> objects;
    QList<int> ids{id};
    for (const MuPdfStructure::Annotation &a : annotations) {
        if (a.id == id && a.object > 0) {
            objects.insert(a.object);
        }
    }
    // Replies point at the object they answer; follow them down.
    for (bool grown = true; grown;) {
        grown = false;
        for (const MuPdfStructure::Annotation &a : annotations) {
            if (a.object > 0 && a.replyTo > 0 && objects.contains(a.replyTo) && !objects.contains(a.object)) {
                objects.insert(a.object);
                ids.append(a.id);
                grown = true;
            }
        }
    }
    if (!m_structure->deleteAnnotations(ids)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::addReply(int id, const QString &text, const QString &author)
{
    if (!m_structure->addReply(id, text, author)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::setResolved(int id, bool resolved, const QString &author)
{
    if (!m_structure->setResolved(id, resolved, author)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::addRectangle(int page, const QRectF &rect, QRgb color, const QString &text, const QString &author)
{
    if (!m_structure->addRectangle(page, rect, color, text, author)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::addPhoto(int page, QPointF center, const QString &imageFile, const QString &text, const QString &author)
{
    if (!m_structure->addPhoto(page, center, imageFile, text, author)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::moveComment(int id, int page, QPointF center)
{
    if (!m_structure->moveAnnotation(id, page, center)) {
        return false;
    }
    refreshRendering();
    return true;
}

bool PdfSheetDocument::isDirty()
{
    return m_structure->isDirty();
}

bool PdfSheetDocument::changedOnDisk()
{
    return m_structure->changedOnDisk();
}

bool PdfSheetDocument::save(QString *error, const QString &fileName)
{
    return m_structure->save(error, fileName);
}
