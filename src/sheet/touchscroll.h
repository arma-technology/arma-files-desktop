/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef TOUCH_SCROLL_H
#define TOUCH_SCROLL_H

#include <QList>

#include <functional>

class QAbstractScrollArea;
class QScrollBar;
class QWidget;

namespace TouchScroll
{
/**
 * A finger on the touch screen scrolls @p area with momentum, as on a phone,
 * without selecting text; a tap is a click and a long press opens the context
 * menu. The mouse keeps selecting as before. Item views scroll by pixels, not
 * by rows, so the content follows the finger.
 */
void enable(QAbstractScrollArea *area);

/**
 * The same for a widget that scrolls itself with its own scroll bars and is
 * not a QAbstractScrollArea (the editor of Kate). @p vertical may count rows
 * instead of pixels: a step is then a page divided by its page step.
 * @p horizontal counts pixels; either may be nullptr.
 */
void enable(QWidget *viewport, QScrollBar *vertical, QScrollBar *horizontal);

/**
 * A widget that scrolls by whole rows only (the editor of Kate) still moves
 * smoothly under the finger: between two rows @p moving (the text and its
 * line numbers) are shifted by the part of a row, and when the finger stops
 * the text settles on the nearest row.
 */
struct Rows {
    /** Height of a row in pixels. */
    std::function<qreal()> height;
    /** Widgets shifted together; their parent clips them. */
    QList<QWidget *> moving;
};
void enable(QWidget *viewport, QScrollBar *vertical, QScrollBar *horizontal, const Rows &rows);
}

#endif
