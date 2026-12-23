/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_TOOLS_H
#define SHEET_TOOLS_H

#include "measure.h"
#include "sheetdocument.h"
#include "sheetview.h"

#include <QHash>
#include <QSet>
#include <QTimer>
#include <QWidget>

#include <atomic>
#include <memory>
#include <optional>

class QCheckBox;
class QLabel;
class QLineEdit;
class QToolButton;

/**
 * Search bar under the pages: hits of all pages highlighted, the current
 * one in orange, Enter / F3 to the next one. Pages are searched on a worker
 * thread, results come page by page.
 */
class SheetSearch : public QWidget, public SheetOverlay
{
    Q_OBJECT

public:
    SheetSearch(std::shared_ptr<SheetDocument> document, SheetView *view, QWidget *parent = nullptr);

    void paintOverlay(QPainter &painter, const SheetView &view) override;

public Q_SLOTS:
    void open();
    void close();
    void next();
    void previous();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void start();
    void stop();
    /** Searches @p page on a worker thread, then the next one. */
    void searchPage(int page, const QString &needle, int startPage);
    void showCurrent();
    void updateLabel();

    std::shared_ptr<SheetDocument> m_document;
    SheetView *m_view;
    QLineEdit *m_field;
    QLabel *m_label;
    QTimer m_delay;

    QList<SheetMatch> m_matches;
    int m_current = -1;
    int m_searchedPages = 0;
    bool m_running = false;
    int m_generation = 0; ///< Results of an older search are dropped.
};

/**
 * Measuring as in ARMA Files: the cursor snaps to ends, intersections,
 * midpoints and perpendiculars of the drawing lines; Shift leads it along an
 * axis (distance from a wall), Alt switches snapping off for a moment.
 */
class SheetMeasure : public QWidget, public SheetTool
{
    Q_OBJECT

public:
    SheetMeasure(std::shared_ptr<SheetDocument> document, SheetView *view, QWidget *parent = nullptr);
    ~SheetMeasure() override;

    void paintOverlay(QPainter &painter, const SheetView &view) override;
    void hover(QPointF position, Qt::KeyboardModifiers modifiers) override;
    void click(QPointF position, Qt::KeyboardModifiers modifiers) override;
    void leave() override;
    bool key(QKeyEvent *event) override;
    void touchChanged(bool touch) override;

    bool isActive() const;

    /** The drawing changed (layers): its lines are read again. */
    void contentChanged();

public Q_SLOTS:
    void setActive(bool active);
    void undo();
    void chooseScale();
    /** Adds the measurements to the document as dimension annotations. */
    void measurementsToFile();

Q_SIGNALS:
    void activeChanged(bool active);
    /** Measurements were written into the document as annotations. */
    void documentChanged();

private:
    struct PagePoint {
        int page = 0;
        SnapResult snap;
    };

    enum class GuideKind {
        None,
        Parallel,
        Perpendicular,
    };

    /** A guide through the first point, parallel or perpendicular to a line. */
    struct Guide {
        int page = 0;
        std::array<float, 4> line;
        float dx = 1;
        float dy = 0;
    };

    void startGuide(GuideKind kind, bool on);

    std::optional<SheetScale> scaleFor(int page) const;
    void loadGeometry(int page);
    void detectScale(int page);
    void recognizeHatching(int page);
    void updateReadout();
    QString lengthText(int page, double units) const;

    std::shared_ptr<SheetDocument> m_document;
    SheetView *m_view;
    QLabel *m_readout;
    QToolButton *m_scaleButton;
    QCheckBox *m_snapping;
    QCheckBox *m_edgesOnly;
    QToolButton *m_parallel;
    QToolButton *m_perpendicular;
    QToolButton *m_axis; ///< As Shift, for a finger without a keyboard.
    bool m_touch = false;
    GuideKind m_pickingGuide = GuideKind::None;
    std::optional<std::pair<int, std::array<float, 4>>> m_pickLine;
    std::optional<Guide> m_guide;
    bool m_active = false;

    QHash<int, std::shared_ptr<const SnapGeometry>> m_geometry;
    QSet<int> m_loadingGeometry;
    int m_geometryGeneration = 0; ///< Lines read before the last change are dropped.
    QSet<int> m_recognizingHatching;
    QHash<int, std::optional<SheetScale>> m_detectedScales;
    QSet<int> m_detectingScales;
    QHash<int, SheetScale> m_scales;
    std::optional<SheetScale> m_lastScale;

    std::optional<PagePoint> m_cursor;
    std::optional<PagePoint> m_first;
    QList<Measurement> m_measurements;
    QPointF m_lastPosition;
    Qt::KeyboardModifiers m_lastModifiers;

    std::shared_ptr<std::atomic<bool>> m_alive;
};

#endif
