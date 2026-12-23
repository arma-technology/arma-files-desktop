/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef MUPDF_STRUCTURE_H
#define MUPDF_STRUCTURE_H

#include "measure.h"
#include "snap.h"

#include <QList>
#include <QMutex>
#include <QRectF>
#include <QRgb>
#include <QString>

#include <atomic>
#include <memory>
#include <optional>

/**
 * What PDFium (Qt PDF) does not expose: vector lines of a page and the
 * measure dictionaries written by CAD programs. Read with MuPDF, the engine
 * ARMA CAD uses as well. Plays the role PdfBox has in ARMA Files.
 */
class MuPdfStructure
{
public:
    /** An annotation of a page, in page coordinates (points, Y down). */
    struct Annotation {
        int id = 0;
        int page = 0;
        QString type;
        QString author;
        QString contents;
        QRectF rect;
        qint64 modified = 0;
        /** "AutoCAD SHX Text": invisible text standing for lines drawn as SHX. */
        bool shx = false;
        bool dimension = false;
        /** Object number; replies point at it. 0 for inline annotations. */
        int object = 0;
        /** Object number of the annotation this one replies to (IRT), or 0. */
        int replyTo = 0;
        /** State of a review entry (Acrobat: StateModel Review), else empty. */
        QString state;
        /** Picture pinned to the drawing (ARMA Files: /ArmaPhoto). */
        bool photo = false;
    };

    struct Layer {
        QString name;
        bool defaultOn = true;
    };

    explicit MuPdfStructure(const QString &fileName);
    ~MuPdfStructure();

    /** Lines of @p page in points, top left origin, Y down, rotation applied. */
    std::shared_ptr<const SnapGeometry> geometry(int page);

    /**
     * Scale from a viewport saved by a CAD program (/VP with /Measure). With
     * several viewports the largest one wins — usually the plan, not a detail.
     */
    std::optional<SheetScale> viewportScale(int page);

    /** Optional content groups (layers) with their default state. */
    QList<Layer> layers();

    /** Annotations of all pages or of @p onlyPage; ids stay valid until the next change. */
    QList<Annotation> annotations(int onlyPage = -1);

    /** A note whose icon stands with its top left corner at @p at. */
    bool addNote(int page, QPointF at, const QString &text, const QString &author);

    /** A measurement as a dimension line annotation with @p caption. */
    bool addMeasurement(int page, QPointF a, QPointF b, const QString &caption, const QString &author);

    /** @return True if any of @p ids was deleted. */
    bool deleteAnnotations(QList<int> ids);

    /** A reply in the thread of @p id (In Reply To, read by Acrobat too). */
    bool addReply(int id, const QString &text, const QString &author);

    /** Marks @p id done (or not): a hidden Review reply, as Acrobat writes it. */
    bool setResolved(int id, bool resolved, const QString &author);

    /** A coloured rectangle around an area, with an optional text. */
    bool addRectangle(int page, const QRectF &rect, QRgb color, const QString &text, const QString &author);

    /** A picture pinned to the page with its centre at @p center. */
    bool addPhoto(int page, QPointF center, const QString &imageFile, const QString &text, const QString &author);

    /** Moves @p id so that its centre stands at @p center of @p page. */
    bool moveAnnotation(int id, int page, QPointF center);

    /** Changes not yet saved into the file. */
    bool isDirty();

    /** True if the file is not the one that was opened (changed, replaced or gone). */
    bool changedOnDisk();

    /**
     * Writes the document with its changes over the original file, keeping its
     * permissions and attributes, or into the new file @p fileName.
     */
    bool save(QString *error, const QString &fileName = QString());

    /**
     * Writes a copy to draw from: the changes, and layers switched as in
     * @p layersOn. The original keeps its own layer state.
     */
    bool writeRenderCopy(const QString &path, const QList<bool> &layersOn);

private:
    /** What tells one version of a file from another. */
    struct Stamp {
        quint64 device = 0;
        quint64 inode = 0;
        qint64 size = -1;
        qint64 modified = 0;
        bool operator==(const Stamp &other) const = default;
    };
    static Stamp stampOf(const QString &fileName);

    bool ensureOpen();

    QString m_fileName;
    Stamp m_stamp;
    QMutex m_mutex;
    struct fz_context *m_context = nullptr;
    struct fz_document *m_document = nullptr;
    bool m_failed = false;
    /** Read without waiting for a thread that reads the document. */
    std::atomic<bool> m_dirty = false;
};

#endif
