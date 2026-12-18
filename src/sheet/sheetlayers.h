/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_LAYERS_H
#define SHEET_LAYERS_H

#include <QWidget>

class QLineEdit;
class QListWidget;
class SheetDocument;

/**
 * Layers of a drawing with switches, a filter and "all / none", as in
 * ARMA Files. Shown in the left panel of the window for CAD drawings.
 */
class SheetLayers : public QWidget
{
    Q_OBJECT

public:
    explicit SheetLayers(SheetDocument *document, QWidget *parent = nullptr);

    QSize sizeHint() const override;

Q_SIGNALS:
    /** Visibility of layers changed; the drawing has to be drawn again. */
    void layersChanged();

private:
    void fill();
    void setAll(bool visible);

    SheetDocument *m_document;
    QLineEdit *m_filter;
    QListWidget *m_list;
    bool m_filling = false;
};

#endif
