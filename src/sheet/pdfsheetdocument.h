/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef PDF_SHEET_DOCUMENT_H
#define PDF_SHEET_DOCUMENT_H

#include "sheetdocument.h"

#include <QHash>
#include <QMutex>

#include <atomic>
#include <utility>

class QPdfDocument;
class MuPdfStructure;

struct MuPdfStructureLayer {
    QString name;
    bool on = true;
};

/**
 * PDF drawn by PDFium (through Qt PDF) — the engine behind Android's
 * PdfRenderer that ARMA Files uses, so pages look the same on both.
 */
class PdfSheetDocument : public SheetDocument
{
public:
    PdfSheetDocument();
    ~PdfSheetDocument() override;

    bool load(const QString &fileName, QString *error);

    QString kindLabel() const override;
    QList<QSizeF> pageSizes() const override;
    QString pageLabel(int page) const override;
    QImage render(int page, QSize pageSize, QRect clip) override;
    QList<SheetMatch> search(int page, const QString &needle) override;
    std::shared_ptr<const SnapGeometry> snapGeometry(int page) override;
    std::optional<SheetScale> detectScale(int page) override;
    QList<SheetLayer> layers() const override;
    void setLayerVisible(int index, bool visible) override;
    QList<SheetComment> comments() override;
    bool canAnnotate() const override;
    bool addComment(int page, QPointF at, const QString &text, const QString &author) override;
    bool addMeasurement(const Measurement &measurement, const QString &caption, const QString &author) override;
    bool deleteComment(int id) override;
    bool addReply(int id, const QString &text, const QString &author) override;
    bool setResolved(int id, bool resolved, const QString &author) override;
    bool addRectangle(int page, const QRectF &rect, QRgb color, const QString &text, const QString &author) override;
    bool addPhoto(int page, QPointF center, const QString &imageFile, const QString &text, const QString &author) override;
    bool moveComment(int id, int page, QPointF center) override;
    bool isDirty() override;
    bool changedOnDisk() override;
    bool save(QString *error, const QString &fileName = QString()) override;

private:
    /**
     * The changes and switched layers show from the next render() on. Writing
     * the copy it draws from takes seconds with a large file, so it is done
     * there, on the render thread, once for any number of changes.
     */
    void refreshRendering();
    void updateRenderCopy();
    static void discard(QPdfDocument *document);

    QPdfDocument *m_pdf;
    /** Guards m_pdf: it is replaced while the render thread may use it. */
    mutable QMutex m_pdfMutex;
    std::atomic<bool> m_copyOutdated = false;
    QMutex m_copyMutex;
    /** Guards m_layers. */
    mutable QMutex m_layersMutex;
    QList<MuPdfStructureLayer> m_layers;
    QString m_fileName;
    std::unique_ptr<MuPdfStructure> m_structure;
    QMutex m_cacheMutex;
    /** Lines of the pages measured last, the newest at the end. */
    QList<std::pair<int, std::shared_ptr<const SnapGeometry>>> m_geometry;
    QHash<int, std::optional<SheetScale>> m_scales;
    QList<QSizeF> m_pageSizes;
    QStringList m_pageLabels;
};

#endif
