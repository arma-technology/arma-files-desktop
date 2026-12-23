/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheettools.h"

#include "sheetcomments.h"

#include <KLocalizedString>
#include <KMessageBox>

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalBlocker>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <cmath>

namespace
{
// Colours of ARMA Files (viewer/sheet/SheetMeasure.kt, SheetViewer.kt).
const QColor MeasureColor(0xC6, 0x28, 0x28);
const QColor CursorColor(0x15, 0x65, 0xC0);
const QColor SnapColor(0x00, 0xC8, 0x53);
const QColor GuideColor(0xFF, 0x6D, 0x00);
const QColor MatchColor(0xFF, 0xD6, 0x00, 0x66);
const QColor ActiveMatchColor(0xFF, 0x91, 0x00, 0x80);
const QColor ActiveMatchOutline(0xE6, 0x51, 0x00);

/** Snap radius on screen, as in ARMA Files. */
constexpr qreal SnapRadius = 22;

/** Pages whose lines are kept for snapping. */
constexpr int MaxGeometryPages = 4;

QToolButton *barButton(const QString &icon, const QString &toolTip, QWidget *parent)
{
    auto button = new QToolButton(parent);
    button->setIcon(QIcon::fromTheme(icon));
    button->setToolTip(toolTip);
    button->setAutoRaise(true);
    return button;
}

QWidget *makeBar(QWidget *bar)
{
    bar->setAutoFillBackground(true);
    bar->setBackgroundRole(QPalette::Window);
    return bar;
}

/** Text in a rounded rectangle centred at @p at. */
void pill(QPainter &painter, const QString &text, QPointF at, const QColor &background, const QColor &foreground)
{
    const QFontMetricsF metrics(painter.font());
    const qreal width = metrics.horizontalAdvance(text);
    const QRectF rect(at.x() - width / 2 - 6, at.y() - metrics.height() / 2 - 3, width + 12, metrics.height() + 6);
    painter.setPen(Qt::NoPen);
    painter.setBrush(background);
    painter.drawRoundedRect(rect, 6, 6);
    painter.setPen(foreground);
    painter.drawText(rect, Qt::AlignCenter, text);
}

/** Dimension line with ticks at its ends. */
void dimension(QPainter &painter, QPointF a, QPointF b, const QColor &color, bool dashed)
{
    QPen pen(color, 2);
    if (dashed) {
        pen.setDashPattern({5, 4});
    }
    painter.setPen(pen);
    painter.drawLine(a, b);
    pen.setStyle(Qt::SolidLine);
    painter.setPen(pen);
    const qreal angle = std::atan2(b.y() - a.y(), b.x() - a.x());
    const QPointF tick(-std::sin(angle) * 7, std::cos(angle) * 7);
    painter.drawLine(a - tick, a + tick);
    painter.drawLine(b - tick, b + tick);
}

/** Markers as in CAD programs: square, cross, triangle, circle, ⊥. */
void snapMarker(QPainter &painter, SnapKind kind, QPointF at)
{
    constexpr qreal r = 8;
    painter.setPen(QPen(SnapColor, 2.5));
    painter.setBrush(Qt::NoBrush);
    switch (kind) {
    case SnapKind::End:
        painter.drawRect(QRectF(at.x() - r, at.y() - r, 2 * r, 2 * r));
        break;
    case SnapKind::Intersection:
    case SnapKind::AxisIntersection:
        painter.drawLine(at + QPointF(-r, -r), at + QPointF(r, r));
        painter.drawLine(at + QPointF(-r, r), at + QPointF(r, -r));
        break;
    case SnapKind::Midpoint: {
        QPainterPath path;
        path.moveTo(at + QPointF(0, -r));
        path.lineTo(at + QPointF(r, r * .8));
        path.lineTo(at + QPointF(-r, r * .8));
        path.closeSubpath();
        painter.drawPath(path);
        break;
    }
    case SnapKind::Center:
        painter.drawEllipse(at, r, r);
        break;
    case SnapKind::Insertion:
        painter.drawRect(QRectF(at.x() - r, at.y() - r, 2 * r, 2 * r));
        painter.setBrush(SnapColor);
        painter.drawEllipse(at, r * .35, r * .35);
        break;
    case SnapKind::Perpendicular:
        painter.drawLine(at + QPointF(-r, r), at + QPointF(r, r));
        painter.drawLine(at + QPointF(-r, r), at + QPointF(-r, -r));
        painter.drawLine(at + QPointF(-r, 0), at);
        painter.drawLine(at, at + QPointF(0, r));
        break;
    case SnapKind::Nearest: {
        QPainterPath path;
        path.moveTo(at + QPointF(-r, -r));
        path.lineTo(at + QPointF(r, -r));
        path.lineTo(at + QPointF(-r, r));
        path.lineTo(at + QPointF(r, r));
        path.closeSubpath();
        painter.drawPath(path);
        break;
    }
    case SnapKind::Axis:
        painter.drawEllipse(at, r * .6, r * .6);
        break;
    case SnapKind::None:
        break;
    }
}

QString snapLabel(SnapKind kind)
{
    switch (kind) {
    case SnapKind::End:
        return i18nc("@label snap point", "end");
    case SnapKind::Intersection:
        return i18nc("@label snap point", "intersection");
    case SnapKind::Center:
        return i18nc("@label snap point", "centre");
    case SnapKind::Insertion:
        return i18nc("@label snap point", "insertion point");
    case SnapKind::Perpendicular:
        return i18nc("@label snap point", "perpendicular");
    case SnapKind::AxisIntersection:
        return i18nc("@label snap point", "axis × line");
    case SnapKind::Midpoint:
        return i18nc("@label snap point", "midpoint");
    case SnapKind::Nearest:
        return i18nc("@label snap point", "on line");
    case SnapKind::Axis:
        return i18nc("@label snap point", "axis");
    case SnapKind::None:
        break;
    }
    return {};
}
}

// ---------------------------------------------------------------- search

SheetSearch::SheetSearch(std::shared_ptr<SheetDocument> document, SheetView *view, QWidget *parent)
    : QWidget(parent)
    , m_document(std::move(document))
    , m_view(view)
    , m_field(new QLineEdit(this))
    , m_label(new QLabel(this))
{
    makeBar(this);
    auto layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 3, 3, 3);

    m_field->setPlaceholderText(i18nc("@info:placeholder", "Search in the document…"));
    m_field->setClearButtonEnabled(true);
    m_field->installEventFilter(this);
    layout->addWidget(m_field, 1);
    layout->addWidget(m_label);

    auto previousButton = barButton(QStringLiteral("go-up"), i18nc("@info:tooltip", "Previous match (Shift+F3)"), this);
    connect(previousButton, &QToolButton::clicked, this, &SheetSearch::previous);
    layout->addWidget(previousButton);
    auto nextButton = barButton(QStringLiteral("go-down"), i18nc("@info:tooltip", "Next match (F3)"), this);
    connect(nextButton, &QToolButton::clicked, this, &SheetSearch::next);
    layout->addWidget(nextButton);
    auto closeButton = barButton(QStringLiteral("dialog-close"), i18nc("@info:tooltip", "Close search (Esc)"), this);
    connect(closeButton, &QToolButton::clicked, this, &SheetSearch::close);
    layout->addWidget(closeButton);

    m_delay.setSingleShot(true);
    m_delay.setInterval(250);
    connect(&m_delay, &QTimer::timeout, this, &SheetSearch::start);
    connect(m_field, &QLineEdit::textChanged, &m_delay, qOverload<>(&QTimer::start));
    hide();
}

void SheetSearch::open()
{
    show();
    m_view->addOverlay(this);
    m_field->setFocus();
    m_field->selectAll();
}

void SheetSearch::close()
{
    stop();
    m_matches.clear();
    m_current = -1;
    hide();
    m_view->removeOverlay(this);
    m_view->setFocus();
}

void SheetSearch::stop()
{
    // A page being searched now is finished in the background and dropped.
    ++m_generation;
    m_running = false;
}

void SheetSearch::start()
{
    stop();
    m_matches.clear();
    m_current = -1;
    m_searchedPages = 0;
    const QString needle = m_field->text().trimmed();
    if (needle.isEmpty() || m_view->pageCount() == 0) {
        updateLabel();
        m_view->viewport()->update();
        return;
    }
    m_running = true;
    searchPage(0, needle, m_view->currentPage());
    updateLabel();
}

void SheetSearch::searchPage(int page, const QString &needle, int startPage)
{
    QtConcurrent::run([document = m_document, page, needle]() {
        return document->search(page, needle);
    }).then(this, [this, page, needle, startPage, generation = m_generation](const QList<SheetMatch> &found) {
        if (m_generation != generation) {
            return;
        }
        m_matches.append(found);
        m_searchedPages = page + 1;
        // Jump to the first hit at or after the page in view.
        if (m_current < 0 && !found.isEmpty() && page >= startPage) {
            m_current = m_matches.size() - found.size();
            showCurrent();
        }
        if (page + 1 < m_view->pageCount()) {
            searchPage(page + 1, needle, startPage);
        } else {
            m_running = false;
            if (m_current < 0 && !m_matches.isEmpty()) {
                m_current = 0;
                showCurrent();
            }
        }
        updateLabel();
        m_view->viewport()->update();
    });
}

void SheetSearch::next()
{
    if (m_matches.isEmpty()) {
        if (!isVisible()) {
            open();
        }
        return;
    }
    m_current = (m_current + 1) % m_matches.size();
    showCurrent();
    updateLabel();
}

void SheetSearch::previous()
{
    if (m_matches.isEmpty()) {
        return;
    }
    m_current = (m_current - 1 + m_matches.size()) % m_matches.size();
    showCurrent();
    updateLabel();
}

void SheetSearch::showCurrent()
{
    if (m_current < 0 || m_current >= m_matches.size()) {
        return;
    }
    const SheetMatch &match = m_matches.at(m_current);
    QRectF bounds;
    for (const QRectF &rect : match.rects) {
        bounds = bounds.united(rect);
    }
    m_view->showRect(match.page, bounds);
}

void SheetSearch::updateLabel()
{
    if (m_field->text().trimmed().isEmpty()) {
        m_label->clear();
    } else if (m_running && m_matches.isEmpty()) {
        m_label->setText(i18nc("@info search progress", "Searching… page %1 of %2", m_searchedPages + 1, m_view->pageCount()));
    } else if (m_matches.isEmpty()) {
        m_label->setText(i18nc("@info", "Not found"));
    } else {
        m_label->setText(i18nc("@info match %1 of %2", "%1 of %2", m_current + 1, m_matches.size()) + (m_running ? QStringLiteral("…") : QString()));
    }
}

bool SheetSearch::eventFilter(QObject *watched, QEvent *event)
{
    if (watched == m_field && event->type() == QEvent::KeyPress) {
        auto keyEvent = static_cast<QKeyEvent *>(event);
        switch (keyEvent->key()) {
        case Qt::Key_Escape:
            close();
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            if (m_delay.isActive()) {
                m_delay.stop();
                start();
            } else if (keyEvent->modifiers() & Qt::ShiftModifier) {
                previous();
            } else {
                next();
            }
            return true;
        default:
            break;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void SheetSearch::paintOverlay(QPainter &painter, const SheetView &view)
{
    const QRectF visible(view.viewport()->rect());
    for (int i = 0; i < m_matches.size(); ++i) {
        const SheetMatch &match = m_matches.at(i);
        const qreal unit = view.screenPerUnit(match.page);
        const bool current = i == m_current;
        for (const QRectF &rect : match.rects) {
            const QRectF onScreen(view.toScreen(match.page, rect.topLeft()), rect.size() * unit);
            const QRectF padded = onScreen.adjusted(-1, -1, 1, 1);
            if (!padded.intersects(visible)) {
                continue;
            }
            painter.setPen(current ? QPen(ActiveMatchOutline, 2) : Qt::NoPen);
            painter.setBrush(current ? ActiveMatchColor : MatchColor);
            painter.drawRect(padded);
        }
    }
}

// ---------------------------------------------------------------- measure

SheetMeasure::SheetMeasure(std::shared_ptr<SheetDocument> document, SheetView *view, QWidget *parent)
    : QWidget(parent)
    , m_document(std::move(document))
    , m_view(view)
    , m_readout(new QLabel(this))
    , m_scaleButton(new QToolButton(this))
    , m_snapping(new QCheckBox(i18nc("@option:check", "Snapping"), this))
    , m_edgesOnly(new QCheckBox(i18nc("@option:check", "Skip hatching"), this))
    , m_parallel(new QToolButton(this))
    , m_perpendicular(new QToolButton(this))
    , m_axis(new QToolButton(this))
    , m_alive(std::make_shared<std::atomic<bool>>(true))
{
    makeBar(this);
    auto layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 3, 3, 3);

    QFont bold = m_readout->font();
    bold.setBold(true);
    m_readout->setFont(bold);
    m_readout->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_readout, 1);

    m_scaleButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_scaleButton->setIcon(QIcon::fromTheme(QStringLiteral("measure")));
    m_scaleButton->setAutoRaise(true);
    m_scaleButton->setToolTip(i18nc("@info:tooltip", "Scale of the measurement"));
    connect(m_scaleButton, &QToolButton::clicked, this, &SheetMeasure::chooseScale);
    layout->addWidget(m_scaleButton);

    m_snapping->setChecked(true);
    m_snapping->setToolTip(i18nc("@info:tooltip", "Snap to ends, intersections and midpoints of lines. Hold Alt to measure without snapping."));
    connect(m_snapping, &QCheckBox::toggled, this, [this]() {
        hover(m_lastPosition, m_lastModifiers);
        m_view->viewport()->update();
    });
    layout->addWidget(m_snapping);
    m_edgesOnly->setToolTip(i18nc("@info:tooltip", "Do not snap to hatching lines, only to edges of shapes"));
    connect(m_edgesOnly, &QCheckBox::toggled, this, [this](bool on) {
        if (on) {
            for (auto it = m_geometry.cbegin(); it != m_geometry.cend(); ++it) {
                recognizeHatching(it.key());
            }
        }
        hover(m_lastPosition, m_lastModifiers);
        m_view->viewport()->update();
    });
    layout->addWidget(m_edgesOnly);

    // Guides: the measurement runs parallel or perpendicular to a chosen line.
    m_parallel->setText(QStringLiteral("∥"));
    m_parallel->setToolTip(i18nc("@info:tooltip", "Guide parallel to a line: click the line, then measure from the first point along it"));
    m_perpendicular->setText(QStringLiteral("⊥"));
    m_perpendicular->setToolTip(i18nc("@info:tooltip", "Guide perpendicular to a line: click the line, then measure from the first point across it"));
    for (QToolButton *button : {m_parallel, m_perpendicular}) {
        button->setCheckable(true);
        button->setAutoRaise(true);
        layout->addWidget(button);
    }
    connect(m_parallel, &QToolButton::toggled, this, [this](bool on) {
        startGuide(GuideKind::Parallel, on);
    });
    connect(m_perpendicular, &QToolButton::toggled, this, [this](bool on) {
        startGuide(GuideKind::Perpendicular, on);
    });
    m_axis->setText(i18nc("@option:check measure only horizontally or vertically", "Axis"));
    m_axis->setToolTip(i18nc("@info:tooltip", "Measure from the first point only horizontally or vertically (as holding Shift)"));
    m_axis->setCheckable(true);
    m_axis->setAutoRaise(true);
    connect(m_axis, &QToolButton::toggled, this, [this]() {
        hover(m_lastPosition, m_lastModifiers);
        m_view->viewport()->update();
    });
    layout->addWidget(m_axis);

    if (m_document->canAnnotate()) {
        auto toFile = barButton(QStringLiteral("document-save-as"), i18nc("@info:tooltip", "Add the measurements to the file as dimension annotations"), this);
        toFile->setText(i18nc("@action:button", "To File"));
        toFile->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        connect(toFile, &QToolButton::clicked, this, &SheetMeasure::measurementsToFile);
        layout->addWidget(toFile);
    }

    auto undoButton = barButton(QStringLiteral("edit-undo"), i18nc("@info:tooltip", "Remove the last measurement (Backspace)"), this);
    connect(undoButton, &QToolButton::clicked, this, &SheetMeasure::undo);
    layout->addWidget(undoButton);
    auto closeButton = barButton(QStringLiteral("dialog-close"), i18nc("@info:tooltip", "Stop measuring (Esc)"), this);
    connect(closeButton, &QToolButton::clicked, this, [this]() {
        setActive(false);
    });
    layout->addWidget(closeButton);
    hide();
}

SheetMeasure::~SheetMeasure()
{
    // Work in progress shares the document and ends on its own.
    *m_alive = false;
    if (m_view->tool() == this) {
        m_view->setTool(nullptr);
    }
}

bool SheetMeasure::isActive() const
{
    return m_active;
}

void SheetMeasure::startGuide(GuideKind kind, bool on)
{
    QToolButton *other = kind == GuideKind::Parallel ? m_perpendicular : m_parallel;
    if (on) {
        const QSignalBlocker blocker(other);
        other->setChecked(false);
        m_guide.reset();
        m_pickingGuide = kind;
    } else if (m_pickingGuide == kind || (m_guide && !other->isChecked())) {
        m_pickingGuide = GuideKind::None;
        m_guide.reset();
    }
    m_pickLine.reset();
    hover(m_lastPosition, m_lastModifiers);
    m_view->viewport()->update();
}

void SheetMeasure::contentChanged()
{
    // Lines being read now belong to the old state; they are dropped too.
    ++m_geometryGeneration;
    m_geometry.clear();
    m_loadingGeometry.clear();
    m_recognizingHatching.clear();
    if (m_active) {
        hover(m_lastPosition, m_lastModifiers);
        m_view->viewport()->update();
    }
}

void SheetMeasure::setActive(bool active)
{
    if (m_active == active) {
        return;
    }
    m_active = active;
    setVisible(active);
    m_first.reset();
    m_cursor.reset();
    m_view->setTool(active ? this : nullptr);
    if (active) {
        detectScale(m_view->currentPage());
        loadGeometry(m_view->currentPage());
        m_view->setFocus();
    }
    updateReadout();
    Q_EMIT activeChanged(active);
}

std::optional<SheetScale> SheetMeasure::scaleFor(int page) const
{
    if (const auto it = m_scales.constFind(page); it != m_scales.constEnd()) {
        return it.value();
    }
    if (const auto detected = m_detectedScales.value(page)) {
        return detected;
    }
    return m_lastScale;
}

void SheetMeasure::loadGeometry(int page)
{
    if (m_geometry.contains(page) || m_loadingGeometry.contains(page)) {
        return;
    }
    m_loadingGeometry.insert(page);
    QtConcurrent::run([document = m_document, page]() {
        return document->snapGeometry(page);
    }).then(this, [this, page, generation = m_geometryGeneration](const std::shared_ptr<const SnapGeometry> &geometry) {
        if (m_geometryGeneration != generation) {
            return; // the drawing changed meanwhile
        }
        m_loadingGeometry.remove(page);
        m_geometry.insert(page, geometry);
        if (m_geometry.size() > MaxGeometryPages) {
            // The farthest page goes; coming back to it reads it again.
            int farthest = page;
            for (auto it = m_geometry.cbegin(); it != m_geometry.cend(); ++it) {
                if (std::abs(it.key() - page) > std::abs(farthest - page)) {
                    farthest = it.key();
                }
            }
            m_geometry.remove(farthest);
        }
        if (m_edgesOnly->isChecked()) {
            recognizeHatching(page);
        }
        if (m_active) {
            hover(m_lastPosition, m_lastModifiers);
            m_view->viewport()->update();
        }
    });
}

void SheetMeasure::recognizeHatching(int page)
{
    const auto geometry = m_geometry.value(page);
    if (!geometry || geometry->hatchingRecognized() || m_recognizingHatching.contains(page)) {
        return;
    }
    m_recognizingHatching.insert(page);
    updateReadout();
    QtConcurrent::run([geometry, alive = m_alive]() {
        geometry->recognizeHatching(*alive);
    }).then(this, [this, page]() {
        m_recognizingHatching.remove(page);
        hover(m_lastPosition, m_lastModifiers);
        m_view->viewport()->update();
    });
}

void SheetMeasure::detectScale(int page)
{
    if (m_detectedScales.contains(page) || m_detectingScales.contains(page)) {
        return;
    }
    m_detectingScales.insert(page);
    QtConcurrent::run([document = m_document, page]() {
        return document->detectScale(page);
    }).then(this, [this, page](const std::optional<SheetScale> &scale) {
        m_detectingScales.remove(page);
        m_detectedScales.insert(page, scale);
        updateReadout();
        m_view->viewport()->update();
    });
}

void SheetMeasure::hover(QPointF position, Qt::KeyboardModifiers modifiers)
{
    m_lastPosition = position;
    m_lastModifiers = modifiers;
    if (!m_active || m_view->pageCount() == 0) {
        return;
    }
    const int page = m_view->pageAtScreen(position);
    const QPointF point = m_view->toPage(page, position);
    loadGeometry(page);
    detectScale(page);

    std::optional<SnapResult> from;
    if (m_first && m_first->page == page) {
        from = m_first->snap;
    }
    const bool axisLock = ((modifiers & Qt::ShiftModifier) || m_axis->isChecked()) && from;
    const bool free = (modifiers & Qt::AltModifier) || !m_snapping->isChecked();
    const auto geometry = m_geometry.value(page);
    const float radius = float(SnapRadius / m_view->screenPerUnit(page));

    SnapResult snap{float(point.x()), float(point.y()), SnapKind::None};
    if (m_pickingGuide != GuideKind::None) {
        // Choosing the reference line: the one under the cursor lights up.
        m_pickLine.reset();
        if (geometry) {
            if (const auto line = geometry->nearestSegment(snap.x, snap.y, radius, m_edgesOnly->isChecked())) {
                m_pickLine = std::make_pair(page, *line);
            }
        }
        m_cursor = PagePoint{page, snap};
        updateReadout();
        return;
    }
    if (m_guide && from && m_guide->page == page) {
        if (geometry && !free) {
            snap = geometry->snapOnLine(snap.x, snap.y, radius, *from, m_guide->dx, m_guide->dy, m_edgesOnly->isChecked());
        } else {
            const float t = (snap.x - from->x) * m_guide->dx + (snap.y - from->y) * m_guide->dy;
            snap = SnapResult{from->x + t * m_guide->dx, from->y + t * m_guide->dy, SnapKind::Axis};
        }
    } else if (geometry && !free) {
        snap = geometry->snap(snap.x, snap.y, radius, from, axisLock, m_edgesOnly->isChecked());
    } else if (axisLock) {
        // Along the nearer axis through the first point.
        if (std::abs(snap.x - from->x) >= std::abs(snap.y - from->y)) {
            snap.y = from->y;
        } else {
            snap.x = from->x;
        }
        snap.kind = SnapKind::Axis;
    }
    m_cursor = PagePoint{page, snap};
    updateReadout();
}

void SheetMeasure::click(QPointF position, Qt::KeyboardModifiers modifiers)
{
    hover(position, modifiers);
    if (m_pickingGuide != GuideKind::None) {
        if (m_pickLine) {
            const auto &[page, line] = *m_pickLine;
            float dx = line[2] - line[0];
            float dy = line[3] - line[1];
            const float length = std::hypot(dx, dy);
            dx /= length;
            dy /= length;
            if (m_pickingGuide == GuideKind::Perpendicular) {
                std::swap(dx, dy);
                dx = -dx;
            }
            m_guide = Guide{page, line, dx, dy};
            m_pickingGuide = GuideKind::None;
            m_pickLine.reset();
            hover(position, modifiers);
        }
        return;
    }
    if (!m_cursor) {
        return;
    }
    if (!m_first || m_first->page != m_cursor->page) {
        m_first = m_cursor;
    } else {
        const QPointF a(m_first->snap.x, m_first->snap.y);
        const QPointF b(m_cursor->snap.x, m_cursor->snap.y);
        if (a != b) {
            m_measurements.append({m_cursor->page, a, b});
        }
        m_first.reset();
    }
    hover(position, modifiers);
}

void SheetMeasure::leave()
{
    m_cursor.reset();
    updateReadout();
}

bool SheetMeasure::key(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_Escape:
        if (m_first) {
            m_first.reset();
            hover(m_lastPosition, m_lastModifiers);
        } else if (m_pickingGuide != GuideKind::None || m_guide) {
            m_parallel->setChecked(false);
            m_perpendicular->setChecked(false);
        } else {
            setActive(false);
        }
        return true;
    case Qt::Key_Backspace:
        undo();
        return true;
    case Qt::Key_Z:
        if (event->modifiers() & Qt::ControlModifier) {
            undo();
            return true;
        }
        break;
    default:
        break;
    }
    return false;
}

void SheetMeasure::measurementsToFile()
{
    if (m_measurements.isEmpty()) {
        return;
    }
    const QString author = sheetAuthor();
    QList<Measurement> left;
    int withoutScale = 0;
    for (const Measurement &measurement : std::as_const(m_measurements)) {
        if (!scaleFor(measurement.page)) {
            // Its caption would say "set the scale" instead of a length.
            ++withoutScale;
            left.append(measurement);
        } else if (!m_document->addMeasurement(measurement, lengthText(measurement.page, measurement.lengthUnits()), author)) {
            left.append(measurement);
        }
    }
    const bool written = left.size() < m_measurements.size();
    const bool failed = left.size() > withoutScale;
    // The written ones are drawn by the document now.
    m_measurements = left;
    if (written) {
        Q_EMIT documentChanged();
    }
    m_view->viewport()->update();
    if (failed) {
        KMessageBox::error(this, i18nc("@info", "Some measurements could not be added to the file."));
    } else if (withoutScale > 0) {
        KMessageBox::information(this, i18nc("@info", "The drawing has no scale yet, so the lengths are not known. Set the scale, then add the measurements to the file."));
        chooseScale();
    }
}

void SheetMeasure::undo()
{
    if (m_first) {
        m_first.reset();
    } else if (!m_measurements.isEmpty()) {
        m_measurements.removeLast();
    }
    hover(m_lastPosition, m_lastModifiers);
    m_view->viewport()->update();
}

QString SheetMeasure::lengthText(int page, double units) const
{
    const std::optional<SheetScale> scale = scaleFor(page);
    return scale ? MeasureFormat::length(units * scale->mmPerUnit) : i18nc("@info", "set the scale");
}

void SheetMeasure::updateReadout()
{
    const int page = m_cursor ? m_cursor->page : m_view->currentPage();
    const std::optional<SheetScale> scale = scaleFor(page);
    if (scale && m_document->modelUnits()) {
        m_scaleButton->setText(i18nc("@action:button %1 drawing unit, %2 where it comes from", "Unit %1 (%2)", scale->label, SheetScale::sourceLabel(scale->source)));
    } else if (scale) {
        m_scaleButton->setText(i18nc("@action:button %1 scale, %2 where it comes from", "Scale %1 (%2)", scale->label, SheetScale::sourceLabel(scale->source)));
    } else {
        m_scaleButton->setText(i18nc("@action:button", "Set the scale…"));
    }

    if (m_pickingGuide != GuideKind::None) {
        m_readout->setText(i18nc("@info", "Click the line the guide follows."));
        return;
    }
    if (m_loadingGeometry.contains(page)) {
        m_readout->setText(i18nc("@info", "Reading the lines of the drawing…"));
    } else if (m_recognizingHatching.contains(page) && !m_first) {
        m_readout->setText(i18nc("@info", "Recognizing hatching… snapping works meanwhile."));
    } else if (m_first && m_cursor && m_first->page == m_cursor->page) {
        const double dx = m_cursor->snap.x - m_first->snap.x;
        const double dy = m_cursor->snap.y - m_first->snap.y;
        if (scale) {
            const double k = scale->mmPerUnit;
            m_readout->setText(i18nc("@info length, then its horizontal and vertical part",
                                     "%1   ·   Δx %2   Δy %3",
                                     MeasureFormat::length(std::hypot(dx, dy) * k),
                                     MeasureFormat::length(std::abs(dx) * k),
                                     MeasureFormat::length(std::abs(dy) * k)));
        } else {
            m_readout->setText(i18nc("@info", "Set the scale to see lengths"));
        }
    } else if (m_first && m_touch) {
        m_readout->setText(i18nc("@info touch screen", "Move the aim to the second point and tap Place here."));
    } else if (m_first) {
        m_readout->setText(i18nc("@info", "Click the second point. Shift: along an axis, Esc: cancel."));
    } else if (m_touch) {
        m_readout->setText(i18nc("@info touch screen", "Move the aim with a finger, then tap Place here. Two fingers: move the drawing."));
    } else {
        m_readout->setText(i18nc("@info", "Click the first point. Alt: without snapping, drag: move the drawing."));
    }
}

void SheetMeasure::touchChanged(bool touch)
{
    m_touch = touch;
    updateReadout();
}

void SheetMeasure::paintOverlay(QPainter &painter, const SheetView &view)
{
    const QColor dark(0x21, 0x21, 0x21, 0xE0);
    for (const Measurement &measurement : std::as_const(m_measurements)) {
        const QPointF a = view.toScreen(measurement.page, measurement.a);
        const QPointF b = view.toScreen(measurement.page, measurement.b);
        dimension(painter, a, b, MeasureColor, false);
        pill(painter, lengthText(measurement.page, measurement.lengthUnits()), (a + b) / 2, QColor(255, 255, 255, 0xE8), MeasureColor);
    }
    // Reference line of a guide: being chosen, or chosen.
    std::optional<std::pair<int, std::array<float, 4>>> reference = m_pickLine;
    if (!reference && m_guide) {
        reference = std::make_pair(m_guide->page, m_guide->line);
    }
    if (reference) {
        const auto &[page, line] = *reference;
        const QPointF a = view.toScreen(page, QPointF(line[0], line[1]));
        const QPointF b = view.toScreen(page, QPointF(line[2], line[3]));
        painter.setPen(QPen(Qt::white, 6, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(a, b);
        painter.setPen(QPen(GuideColor, 3, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(a, b);
    }
    if (!m_cursor) {
        return;
    }
    const QPointF at = view.toScreen(m_cursor->page, QPointF(m_cursor->snap.x, m_cursor->snap.y));
    if (m_first) {
        const QPointF a = view.toScreen(m_first->page, QPointF(m_first->snap.x, m_first->snap.y));
        if (m_guide && m_guide->page == m_first->page) {
            // The guide through the first point, across the whole view.
            const QPointF ahead = view.toScreen(m_first->page, QPointF(m_first->snap.x + m_guide->dx, m_first->snap.y + m_guide->dy));
            const QPointF d = ahead - a;
            const qreal length = std::hypot(d.x(), d.y());
            if (length > 0) {
                const qreal reach = (view.viewport()->width() + view.viewport()->height()) / length;
                QColor guide = GuideColor;
                guide.setAlpha(150);
                painter.setPen(QPen(guide, 1.5));
                painter.drawLine(a - d * reach, a + d * reach);
            }
        } else if (m_lastModifiers & Qt::ShiftModifier) {
            // Axis guides through the first point.
            painter.setPen(QPen(QColor(0x15, 0x65, 0xC0, 0x66), 1));
            painter.drawLine(QPointF(0, a.y()), QPointF(view.viewport()->width(), a.y()));
            painter.drawLine(QPointF(a.x(), 0), QPointF(a.x(), view.viewport()->height()));
        }
        if (m_first->page == m_cursor->page) {
            dimension(painter, a, at, CursorColor, true);
            const double units = std::hypot(m_cursor->snap.x - m_first->snap.x, m_cursor->snap.y - m_first->snap.y);
            pill(painter, lengthText(m_cursor->page, units), (a + at) / 2 - QPointF(0, 16), dark, Qt::white);
        }
        painter.setPen(Qt::NoPen);
        painter.setBrush(MeasureColor);
        painter.drawEllipse(a, 5, 5);
        painter.setBrush(Qt::white);
        painter.drawEllipse(a, 2, 2);
    }
    if (m_cursor->snap.kind != SnapKind::None) {
        snapMarker(painter, m_cursor->snap.kind, at);
        QString label = snapLabel(m_cursor->snap.kind);
        if (m_guide && m_first && m_first->page == m_guide->page) {
            if (m_cursor->snap.kind == SnapKind::Axis) {
                label = i18nc("@label snap point", "guide");
            } else if (m_cursor->snap.kind == SnapKind::AxisIntersection) {
                label = i18nc("@label snap point", "guide × line");
            }
        }
        pill(painter, label, at + QPointF(0, 26), dark, Qt::white);
    } else {
        painter.setPen(Qt::NoPen);
        painter.setBrush(CursorColor);
        painter.drawEllipse(at, 3, 3);
    }
}

void SheetMeasure::chooseScale()
{
    const int page = m_cursor ? m_cursor->page : m_view->currentPage();
    const std::optional<SheetScale> detected = m_detectedScales.value(page);
    const std::optional<SheetScale> current = scaleFor(page);
    std::optional<Measurement> lastMeasurement;
    for (const Measurement &measurement : std::as_const(m_measurements)) {
        if (measurement.page == page) {
            lastMeasurement = measurement;
        }
    }

    QDialog dialog(this);
    dialog.setWindowTitle(i18nc("@title:window", "Scale of the Measurement"));
    auto layout = new QVBoxLayout(&dialog);

    auto useDetected = new QRadioButton(&dialog);
    if (detected) {
        useDetected->setText(i18nc("@option:radio %1 scale, %2 where it comes from", "Scale %1 found %2", detected->label, SheetScale::sourceLabel(detected->source)));
        layout->addWidget(useDetected);
    }

    const bool units = m_document->modelUnits();
    auto useRatio = new QRadioButton(units ? i18nc("@option:radio", "Drawing unit:") : i18nc("@option:radio", "Drawing scale:"), &dialog);
    auto ratio = new QComboBox(&dialog);
    if (units) {
        // A CAD drawing is in real units; the question is which.
        ratio->addItem(QStringLiteral("mm"), 1.0);
        ratio->addItem(QStringLiteral("cm"), 10.0);
        ratio->addItem(QStringLiteral("m"), 1000.0);
        ratio->addItem(i18nc("@item:inlistbox unit", "inch"), 25.4);
        ratio->addItem(i18nc("@item:inlistbox unit", "foot"), 304.8);
        if (current) {
            const int index = ratio->findData(current->mmPerUnit);
            ratio->setCurrentIndex(index >= 0 ? index : 0);
        }
    } else {
        ratio->setEditable(true);
        for (int value : MeasureFormat::commonScales()) {
            ratio->addItem(QStringLiteral("1:%1").arg(value), value);
        }
        ratio->setCurrentText(current && current->label.startsWith(QLatin1String("1:")) ? current->label : QStringLiteral("1:50"));
    }
    auto ratioRow = new QHBoxLayout;
    ratioRow->addWidget(useRatio);
    ratioRow->addWidget(ratio, 1);
    layout->addLayout(ratioRow);

    // Calibration: a measured dimension whose real length is known.
    auto useCalibration = new QRadioButton(&dialog);
    auto known = new QLineEdit(&dialog);
    if (lastMeasurement) {
        useCalibration->setText(i18nc("@option:radio", "The last measurement is really:"));
        known->setPlaceholderText(i18nc("@info:placeholder", "e.g. 3,25 m or 900"));
        auto calibrationRow = new QHBoxLayout;
        calibrationRow->addWidget(useCalibration);
        calibrationRow->addWidget(known, 1);
        layout->addLayout(calibrationRow);
        connect(known, &QLineEdit::textEdited, useCalibration, [useCalibration]() {
            useCalibration->setChecked(true);
        });
    } else {
        useCalibration->hide();
        known->hide();
    }
    connect(ratio, &QComboBox::currentTextChanged, useRatio, [useRatio]() {
        useRatio->setChecked(true);
    });
    (detected ? useDetected : useRatio)->setChecked(true);

    auto buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    std::optional<SheetScale> chosen;
    if (detected && useDetected->isChecked()) {
        chosen = detected;
    } else if (useCalibration->isChecked() && lastMeasurement) {
        const std::optional<double> mm = MeasureFormat::parseLength(known->text());
        if (mm && *mm > 0 && lastMeasurement->lengthUnits() > 0) {
            const double mmPerUnit = *mm / lastMeasurement->lengthUnits();
            const QString label = units ? i18nc("@label %1 millimetres per drawing unit", "%1 mm per unit", QLocale().toString(mmPerUnit, 'g', 4))
                                        : QStringLiteral("1:") + SheetScale::formatRatio(mmPerUnit / SheetScale::MmPerPoint);
            chosen = SheetScale{mmPerUnit, label, ScaleSource::Calibration};
        }
    } else if (units) {
        chosen = SheetScale{ratio->currentData().toDouble(), ratio->currentText(), ScaleSource::User};
    } else {
        QString text = ratio->currentText().trimmed();
        if (text.startsWith(QLatin1String("1:"))) {
            text = text.mid(2);
        }
        bool ok = false;
        const double denominator = text.replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
        if (ok && denominator > 0) {
            chosen = SheetScale::pdfRatio(denominator, ScaleSource::User);
        }
    }
    if (chosen) {
        m_scales.insert(page, *chosen);
        m_lastScale = chosen;
    }
    updateReadout();
    m_view->viewport()->update();
    m_view->setFocus();
}

#include "moc_sheettools.cpp"
