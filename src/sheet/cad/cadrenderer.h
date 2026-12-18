/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CAD_RENDERER_H
#define CAD_RENDERER_H

#include "cadscene.h"

#include <QImage>

/** Background of the drawing: light (as printed), dark (as in a CAD program) or black and white. */
enum class CadBackground {
    Light,
    Dark,
    Mono,
};

/**
 * Draws a CadScene onto an image. Only what is in the frame is drawn, and
 * objects smaller than a pixel become a dot — with the whole drawing in view
 * that is most of them.
 *
 * Ported from ARMA Files (viewer/cad/CadRenderer.kt).
 */
class CadRenderer
{
public:
    explicit CadRenderer(const CadScene &scene);

    /**
     * Draws a part of the page: page point (px, py) lands on pixel
     * (px·scale − offsetX, py·scale − offsetY).
     */
    void render(QImage &image, float scale, float offsetX, float offsetY, const std::vector<bool> &visible, CadBackground background) const;

    static QRgb paper(CadBackground background);

    /** Approximate text width in drawing units — for search rectangles. */
    static float approximateWidth(int characters, float height, float widthFactor);

private:
    QRgb color(quint32 argb, CadBackground background) const;

    const CadScene &m_scene;
    std::vector<std::vector<int>> m_strokesByStyle;
    std::vector<std::vector<int>> m_fillsByStyle;
};

#endif
