/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CAD_DOCUMENT_H
#define CAD_DOCUMENT_H

#include "../sheetdocument.h"
#include "cadrenderer.h"
#include "cadscene.h"

#include <QMutex>

/**
 * A CAD drawing (DXF, or DWG converted to DXF) as one sheet: the model
 * space within the drawing extents. The page unit is the drawing unit.
 *
 * Ported from ARMA Files (viewer/cad/CadDocument.kt).
 */
class CadDocument : public SheetDocument
{
public:
    /** Reads @p fileName; DWG files are converted with LibreDWG first. */
    static std::unique_ptr<CadDocument> open(const QString &fileName, bool dwg, QString *error);

    /** dwg2dxf of LibreDWG, or empty if it is not installed. */
    static QString dwg2dxf();

    QString kindLabel() const override;
    QList<QSizeF> pageSizes() const override;
    QImage render(int page, QSize pageSize, QRect clip) override;
    QList<SheetMatch> search(int page, const QString &needle) override;
    std::shared_ptr<const SnapGeometry> snapGeometry(int page) override;
    std::optional<SheetScale> detectScale(int page) override;
    bool modelUnits() const override;
    QList<SheetLayer> layers() const override;
    void setLayerVisible(int index, bool visible) override;
    QStringList notes() const override;
    QStringList backgroundModes() const override;
    int backgroundMode() const override;
    void setBackgroundMode(int mode) override;
    QRgb paperColor() const override;

private:
    CadDocument(std::unique_ptr<CadScene> scene, QString kind, bool truncated);

    std::vector<bool> visibleLayers() const;
    QRectF textRect(const SceneText &t) const;

    std::unique_ptr<CadScene> m_scene;
    CadRenderer m_renderer;
    QString m_kind;
    bool m_truncated;
    mutable QMutex m_mutex;
    std::vector<bool> m_visible;
    int m_revision = 0;
    CadBackground m_background = CadBackground::Light;
    std::shared_ptr<const SnapGeometry> m_geometry;
    int m_geometryRevision = -1;
};

#endif
