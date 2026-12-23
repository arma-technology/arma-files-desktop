/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_DOCUMENT_H
#define SHEET_DOCUMENT_H

#include "measure.h"
#include "snap.h"

#include <QImage>
#include <QRgb>
#include <QStringList>
#include <QList>
#include <QRectF>
#include <QSizeF>
#include <QString>

#include <memory>
#include <optional>

/** A layer of a drawing that can be switched on and off. */
struct SheetLayer {
    QString name;
    QRgb color = 0;
    bool visible = true;
};

/** A comment (annotation) of a document, in page units. */
struct SheetComment {
    int id = 0;
    int page = 0;
    QRectF rect;
    QString type;
    QString author;
    QString text;
    QString modified;
    /** Id of the comment this one answers, or -1. */
    int replyTo = -1;
    /** Marked done (Acrobat "Completed"). */
    bool resolved = false;
    /** A picture pinned to the page. */
    bool photo = false;
};

/** One hit of a text search, in page units. */
struct SheetMatch {
    int page = 0;
    QList<QRectF> rects;
};

/**
 * A document made of sheets the viewer can draw: a PDF now, CAD drawings
 * later. Page coordinates are document units (PDF points) with the origin
 * in the top left corner and the Y axis going down.
 *
 * render() is called from the render thread; search(), snapGeometry() and
 * detectScale() from worker threads. Implementations lock what they share.
 */
class SheetDocument
{
public:
    virtual ~SheetDocument() = default;

    /** Opens @p fileName, or returns nullptr with @p error set. */
    static std::unique_ptr<SheetDocument> open(const QString &fileName, const QString &mimeType, QString *error);

    /** @return True if open() can handle @p mimeType. */
    static bool supports(const QString &mimeType);

    /** @return True for CAD drawings (DXF, DWG). */
    static bool isDrawing(const QString &mimeType);

    /** Short name of the kind for messages: "PDF", "DXF", "DWG". */
    virtual QString kindLabel() const = 0;

    virtual QList<QSizeF> pageSizes() const = 0;

    /** Human readable page label, e.g. "iii" or "12". */
    virtual QString pageLabel(int page) const
    {
        return QString::number(page + 1);
    }

    /**
     * Renders @p clip of page @p page scaled to @p pageSize pixels. An empty
     * @p clip renders the whole page.
     */
    virtual QImage render(int page, QSize pageSize, QRect clip) = 0;

    /** Case-insensitive occurrences of @p needle on @p page. */
    virtual QList<SheetMatch> search(int page, const QString &needle)
    {
        Q_UNUSED(page)
        Q_UNUSED(needle)
        return {};
    }

    /** Lines of @p page for snapping the measuring cursor. */
    virtual std::shared_ptr<const SnapGeometry> snapGeometry(int page)
    {
        Q_UNUSED(page)
        return SnapGeometry::Builder().build();
    }

    /** Scale read from the document or its units; none if unknown. */
    virtual std::optional<SheetScale> detectScale(int page)
    {
        Q_UNUSED(page)
        return std::nullopt;
    }

    /** True if scale numbers are drawing units (CAD), not a paper scale (PDF). */
    virtual bool modelUnits() const
    {
        return false;
    }

    /** Layers; empty if the document has none to switch. */
    virtual QList<SheetLayer> layers() const
    {
        return {};
    }

    /** Changes what render() draws; the caller renders again. */
    virtual void setLayerVisible(int index, bool visible)
    {
        Q_UNUSED(index)
        Q_UNUSED(visible)
    }

    /** Comments of the document; empty if it has none or cannot have any. */
    virtual QList<SheetComment> comments()
    {
        return {};
    }

    /** True if comments and measurements can be added and saved into the file. */
    virtual bool canAnnotate() const
    {
        return false;
    }

    virtual bool addComment(int page, QPointF at, const QString &text, const QString &author)
    {
        Q_UNUSED(page)
        Q_UNUSED(at)
        Q_UNUSED(text)
        Q_UNUSED(author)
        return false;
    }

    virtual bool addMeasurement(const Measurement &measurement, const QString &caption, const QString &author)
    {
        Q_UNUSED(measurement)
        Q_UNUSED(caption)
        Q_UNUSED(author)
        return false;
    }

    /** Deletes comment @p id with its whole thread: replies, their replies and done marks. */
    virtual bool deleteComment(int id)
    {
        Q_UNUSED(id)
        return false;
    }

    virtual bool addReply(int id, const QString &text, const QString &author)
    {
        Q_UNUSED(id)
        Q_UNUSED(text)
        Q_UNUSED(author)
        return false;
    }

    virtual bool setResolved(int id, bool resolved, const QString &author)
    {
        Q_UNUSED(id)
        Q_UNUSED(resolved)
        Q_UNUSED(author)
        return false;
    }

    virtual bool addRectangle(int page, const QRectF &rect, QRgb color, const QString &text, const QString &author)
    {
        Q_UNUSED(page)
        Q_UNUSED(rect)
        Q_UNUSED(color)
        Q_UNUSED(text)
        Q_UNUSED(author)
        return false;
    }

    virtual bool addPhoto(int page, QPointF center, const QString &imageFile, const QString &text, const QString &author)
    {
        Q_UNUSED(page)
        Q_UNUSED(center)
        Q_UNUSED(imageFile)
        Q_UNUSED(text)
        Q_UNUSED(author)
        return false;
    }

    /** Moves comment @p id so that its centre stands at @p center of @p page. */
    virtual bool moveComment(int id, int page, QPointF center)
    {
        Q_UNUSED(id)
        Q_UNUSED(page)
        Q_UNUSED(center)
        return false;
    }

    /** Changes (comments) not saved into the file yet. */
    virtual bool isDirty()
    {
        return false;
    }

    /** True if another program changed or replaced the file since it was opened. */
    virtual bool changedOnDisk()
    {
        return false;
    }

    /** Saves the changes into the file, or into @p fileName if it is given. */
    virtual bool save(QString *error, const QString &fileName = QString())
    {
        Q_UNUSED(fileName)
        Q_UNUSED(error)
        return false;
    }

    /** Names of background modes (CAD: light, dark, black and white); empty if none. */
    virtual QStringList backgroundModes() const
    {
        return {};
    }

    virtual int backgroundMode() const
    {
        return 0;
    }

    /** Changes what render() draws; the caller renders again. */
    virtual void setBackgroundMode(int mode)
    {
        Q_UNUSED(mode)
    }

    /** Colour of the paper under the pages. */
    virtual QRgb paperColor() const
    {
        return qRgb(255, 255, 255);
    }

    /** Messages about the document, e.g. object kinds that are not shown. */
    virtual QStringList notes() const
    {
        return {};
    }
};

#endif
