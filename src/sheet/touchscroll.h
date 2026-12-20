/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef TOUCH_SCROLL_H
#define TOUCH_SCROLL_H

class QAbstractScrollArea;

namespace TouchScroll
{
/**
 * A finger on the touch screen scrolls @p area with momentum, as on a phone,
 * without selecting text; a tap is a click and a long press opens the context
 * menu. The mouse keeps selecting as before. Item views scroll by pixels, not
 * by rows, so the content follows the finger.
 */
void enable(QAbstractScrollArea *area);
}

#endif
