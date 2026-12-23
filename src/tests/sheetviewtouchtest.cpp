/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "sheet/sheetdocument.h"
#include "sheet/sheetrenderer.h"
#include "sheet/sheetview.h"
#include "sheet/touchscroll.h"
#include "textview/textviewer.h"

#include <KTextEditor/View>

#include <QApplication>
#include <QFile>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QPointingDevice>
#include <QStandardItemModel>
#include <QTableView>
#include <QScrollBar>
#include <QScroller>
#include <QTest>
#include <QToolButton>

namespace
{
/** Three A4 pages of plain paper. */
class PaperDocument : public SheetDocument
{
public:
    QString kindLabel() const override
    {
        return QStringLiteral("PDF");
    }
    QList<QSizeF> pageSizes() const override
    {
        return {QSizeF(595, 842), QSizeF(595, 842), QSizeF(595, 842)};
    }
    QImage render(int, QSize pageSize, QRect clip) override
    {
        QImage image(clip.isEmpty() ? pageSize : clip.size(), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::white);
        return image;
    }
};

/** Records what the view gives to a tool. */
class RecordingTool : public SheetTool
{
public:
    void paintOverlay(QPainter &, const SheetView &) override
    {
    }
    void hover(QPointF position, Qt::KeyboardModifiers) override
    {
        hovered = position;
    }
    void click(QPointF position, Qt::KeyboardModifiers) override
    {
        clicks.append(position);
    }
    void touchChanged(bool on) override
    {
        touch = on;
    }
    QPointF hovered{-1, -1};
    QList<QPointF> clicks;
    bool touch = false;
};
}

class SheetViewTouchTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init();
    void cleanup();

    void testFingerPans();
    void testFlingKeepsMoving();
    void testPinchZooms();
    void testDoubleTapZooms();
    void testTouchpadIsNotTouchScreen();
    void testToolAimFollowsFinger();
    void testToolTapMovesAim();
    void testPlaceButtonClicksAtAim();
    void testMouseEndsTouchAim();
    void testTextScrollsWithFinger();
    void testEditorScrollsWithFinger();
    void testTableScrollsWithFinger();
    void testTableTapAndLongPress();

private:
    QWidget *area() const
    {
        return m_view->viewport();
    }
    /** One finger from @p from to @p to in @p steps moves, @p pause ms apart. */
    void drag(QPointF from, QPointF to, int steps = 20, int pause = 0, bool release = true);
    void tapAt(QPointF at);
    int scrollY() const
    {
        return m_view->verticalScrollBar()->value();
    }
    QToolButton *placeButton() const
    {
        const auto buttons = area()->findChildren<QToolButton *>();
        return buttons.isEmpty() ? nullptr : buttons.constFirst();
    }

    std::shared_ptr<PaperDocument> m_document;
    SheetRenderer *m_renderer = nullptr;
    SheetView *m_view = nullptr;
    QPointingDevice *m_screen = nullptr;
};

void SheetViewTouchTest::init()
{
    if (!m_screen) {
        m_screen = QTest::createTouchDevice(QInputDevice::DeviceType::TouchScreen);
    }
    m_document = std::make_shared<PaperDocument>();
    m_renderer = new SheetRenderer(m_document);
    m_view = new SheetView(m_document.get(), m_renderer);
    m_view->resize(800, 600);
    m_view->show();
    QVERIFY(QTest::qWaitForWindowExposed(m_view));
    // Several pages open at the width of the view: there is room to scroll.
    QVERIFY(m_view->verticalScrollBar()->maximum() > 1000);
}

void SheetViewTouchTest::cleanup()
{
    delete m_view;
    delete m_renderer;
    m_document.reset();
}

void SheetViewTouchTest::drag(QPointF from, QPointF to, int steps, int pause, bool release)
{
    QTest::touchEvent(area(), m_screen).press(0, from.toPoint());
    for (int i = 1; i <= steps; ++i) {
        if (pause > 0) {
            QTest::qWait(pause);
        }
        QTest::touchEvent(area(), m_screen).move(0, (from + (to - from) * i / steps).toPoint());
    }
    if (release) {
        QTest::touchEvent(area(), m_screen).release(0, to.toPoint());
    }
}

void SheetViewTouchTest::tapAt(QPointF at)
{
    QTest::touchEvent(area(), m_screen).press(0, at.toPoint());
    QTest::touchEvent(area(), m_screen).release(0, at.toPoint());
}

void SheetViewTouchTest::testFingerPans()
{
    const int before = scrollY();
    // Finger up by 300 px: the pages follow it up. The first steps within
    // the slop only tell a pan from a tap.
    drag(QPointF(400, 450), QPointF(400, 150), 30);
    const int moved = scrollY() - before;
    QVERIFY2(moved > 270 && moved <= 300, qPrintable(QString::number(moved)));
}

void SheetViewTouchTest::testFlingKeepsMoving()
{
    const int before = scrollY();
    // Quick swipe: 200 px in ~80 ms, released while moving.
    drag(QPointF(400, 450), QPointF(400, 250), 8, 10);
    const int released = scrollY();
    QTest::qWait(400);
    const int later = scrollY();
    QVERIFY2(released - before > 150, qPrintable(QString::number(released - before)));
    QVERIFY2(later - released > 100, qPrintable(QStringLiteral("released %1, later %2").arg(released).arg(later)));

    // A new touch stops it.
    QTest::touchEvent(area(), m_screen).press(0, QPoint(400, 300));
    const int stopped = scrollY();
    QTest::qWait(100);
    QCOMPARE(scrollY(), stopped);
    QTest::touchEvent(area(), m_screen).release(0, QPoint(400, 300));
}

void SheetViewTouchTest::testPinchZooms()
{
    const int before = m_view->zoomPercent();
    QTest::touchEvent(area(), m_screen).press(0, QPoint(350, 300)).press(1, QPoint(450, 300));
    for (int i = 1; i <= 10; ++i) {
        QTest::touchEvent(area(), m_screen).move(0, QPoint(350 - 5 * i, 300)).move(1, QPoint(450 + 5 * i, 300));
    }
    QTest::touchEvent(area(), m_screen).release(0, QPoint(300, 300)).release(1, QPoint(500, 300));
    // Fingers 100 → 200 px apart: twice the zoom.
    const qreal ratio = qreal(m_view->zoomPercent()) / before;
    QVERIFY2(ratio > 1.9 && ratio < 2.1, qPrintable(QString::number(ratio)));
}

void SheetViewTouchTest::testDoubleTapZooms()
{
    const int before = m_view->zoomPercent();
    tapAt(QPointF(400, 300));
    QCOMPARE(m_view->zoomPercent(), before);
    tapAt(QPointF(405, 302));
    QVERIFY(m_view->zoomPercent() > before * 2);
}

void SheetViewTouchTest::testTouchpadIsNotTouchScreen()
{
    // Touches of a touchpad are left to Qt (it moves the pointer with them):
    // they do not switch a tool to the aim and its button.
    static QPointingDevice *pad = QTest::createTouchDevice(QInputDevice::DeviceType::TouchPad);
    RecordingTool tool;
    m_view->setTool(&tool);
    QTest::touchEvent(area(), pad).press(0, QPoint(400, 450));
    QTest::touchEvent(area(), pad).move(0, QPoint(400, 150));
    QTest::touchEvent(area(), pad).release(0, QPoint(400, 150));
    QVERIFY(!m_view->touchAim());
    QVERIFY(!tool.touch);
    QVERIFY(!placeButton()->isVisible());
    m_view->setTool(nullptr);
}

void SheetViewTouchTest::testToolAimFollowsFinger()
{
    RecordingTool tool;
    m_view->setTool(&tool);
    const int before = scrollY();
    // The finger far from the middle moves the aim, which starts in the middle.
    drag(QPointF(100, 500), QPointF(160, 460), 20);
    QVERIFY(m_view->touchAim());
    QVERIFY(tool.touch);
    const QPointF aim = m_view->aim();
    // Moved by the drag less the slop, in the same direction.
    QVERIFY2(aim.x() > 400 + 40 && aim.x() <= 460 && aim.y() < 300 - 25 && aim.y() >= 260,
             qPrintable(QStringLiteral("%1,%2").arg(aim.x()).arg(aim.y())));
    QCOMPARE(tool.hovered, aim);
    // The drawing stays; one finger only moves the aim.
    QCOMPARE(scrollY(), before);
    QVERIFY(tool.clicks.isEmpty());

    // Pushed against the bottom edge the aim scrolls the drawing.
    drag(QPointF(100, 100), QPointF(100, 500), 40);
    QVERIFY(scrollY() > before);
    QVERIFY(m_view->aim().y() <= area()->height() - 24 + 0.5);
    m_view->setTool(nullptr);
}

void SheetViewTouchTest::testToolTapMovesAim()
{
    RecordingTool tool;
    m_view->setTool(&tool);
    tapAt(QPointF(123, 234));
    QCOMPARE(m_view->aim(), QPointF(123, 234));
    QCOMPARE(tool.hovered, QPointF(123, 234));
    QVERIFY(tool.clicks.isEmpty());
    m_view->setTool(nullptr);
}

void SheetViewTouchTest::testPlaceButtonClicksAtAim()
{
    RecordingTool tool;
    m_view->setTool(&tool);
    QToolButton *button = placeButton();
    QVERIFY(button);
    QVERIFY(!button->isVisible());
    tapAt(QPointF(200, 150));
    QVERIFY(button->isVisible());
    // Big enough for a finger and out of the way, at the bottom.
    QVERIFY(button->height() >= 48);
    QVERIFY(button->geometry().bottom() > area()->height() - 80);

    // A tap on the button places the point at the aim, not under the finger.
    tapAt(button->geometry().center());
    QCOMPARE(tool.clicks.size(), 1);
    QCOMPARE(tool.clicks.constFirst(), QPointF(200, 150));
    QCOMPARE(m_view->aim(), QPointF(200, 150));

    // Finger slides off the button before lifting: nothing.
    QTest::touchEvent(area(), m_screen).press(0, button->geometry().center());
    QTest::touchEvent(area(), m_screen).move(0, QPoint(100, 100));
    QTest::touchEvent(area(), m_screen).release(0, QPoint(100, 100));
    QCOMPARE(tool.clicks.size(), 1);

    // Another tool: the aim waits for the next touch.
    m_view->setTool(nullptr);
    QVERIFY(!button->isVisible());
    QVERIFY(!m_view->touchAim());
}

void SheetViewTouchTest::testMouseEndsTouchAim()
{
    RecordingTool tool;
    m_view->setTool(&tool);
    tapAt(QPointF(200, 150));
    QVERIFY(m_view->touchAim());
    // QTest::mouseMove() on a widget moves the real pointer and is racy on a
    // shared display: send the move straight to the viewport.
    QMouseEvent move(QEvent::MouseMove, QPointF(300, 300), area()->mapToGlobal(QPointF(300, 300)), Qt::NoButton, Qt::NoButton, Qt::NoModifier,
                     QPointingDevice::primaryPointingDevice());
    QApplication::sendEvent(area(), &move);
    QVERIFY(!m_view->touchAim());
    QVERIFY(!tool.touch);
    QVERIFY(!placeButton()->isVisible());
    QCOMPARE(tool.hovered, QPointF(300, 300));
    m_view->setTool(nullptr);
}

void SheetViewTouchTest::testTextScrollsWithFinger()
{
    QPlainTextEdit text;
    QStringList lines;
    for (int i = 0; i < 500; ++i) {
        lines.append(QStringLiteral("line %1").arg(i));
    }
    text.setPlainText(lines.join(QLatin1Char('\n')));
    TouchScroll::enable(&text);
    text.resize(400, 300);
    text.show();
    QVERIFY(QTest::qWaitForWindowExposed(&text));
    QWidget *target = text.viewport();
    QTest::touchEvent(target, m_screen).press(0, QPoint(200, 250));
    for (int i = 1; i <= 20; ++i) {
        QTest::qWait(8);
        QTest::touchEvent(target, m_screen).move(0, QPoint(200, 250 - 10 * i));
    }
    QTest::touchEvent(target, m_screen).release(0, QPoint(200, 50));
    QTRY_VERIFY(text.verticalScrollBar()->value() > 5);
    // A finger does not select text, it scrolls.
    QVERIFY(!text.textCursor().hasSelection());
}

void SheetViewTouchTest::testEditorScrollsWithFinger()
{
    QTemporaryDir dir;
    const QString fileName = dir.filePath(QStringLiteral("long.txt"));
    QFile file(fileName);
    QVERIFY(file.open(QIODevice::WriteOnly));
    for (int i = 0; i < 500; ++i) {
        file.write(QStringLiteral("line %1\n").arg(i).toUtf8());
    }
    file.close();

    TextViewer viewer;
    QSignalSpy loaded(&viewer, &ContentViewer::loaded);
    viewer.resize(400, 300);
    viewer.show();
    QVERIFY(QTest::qWaitForWindowExposed(&viewer));
    viewer.openFile(QUrl::fromLocalFile(fileName), QStringLiteral("text/plain"));
    QTRY_COMPARE(loaded.count(), 1);
    QVERIFY(loaded.first().at(0).toBool());
    auto view = viewer.findChild<KTextEditor::View *>();
    QVERIFY(view);
    QWidget *target = view->focusProxy();
    QVERIFY(target);
    QScrollBar *vertical = nullptr;
    for (QScrollBar *bar : view->findChildren<QScrollBar *>()) {
        if (bar->orientation() == Qt::Vertical) {
            vertical = bar;
        }
    }
    QVERIFY(vertical);
    QCOMPARE(vertical->value(), 0);

    // The editor lays out its line numbers after loading.
    QTest::qWait(200);
    const QRect base = target->geometry();
    const qreal row = view->cursorToCoordinate(KTextEditor::Cursor(1, 0)).y() - view->cursorToCoordinate(KTextEditor::Cursor(0, 0)).y();
    QVERIFY(row > 0);
    // Slow, a few pixels at a time: the text follows the finger smoothly, not
    // a whole row at a time.
    QList<qreal> positions;
    bool shifted = false;
    QTest::touchEvent(target, m_screen).press(0, QPoint(200, 250));
    for (int i = 1; i <= 60; ++i) {
        QTest::qWait(16);
        QTest::touchEvent(target, m_screen).move(0, QPoint(200, 250 - 3 * i));
        const int shift = base.y() - target->y();
        shifted = shifted || shift != 0;
        positions.append(vertical->value() * row + shift);
    }
    QVERIFY(shifted);
    for (int i = 1; i < positions.size(); ++i) {
        // Never back, never a jump of a whole row between two small moves.
        QVERIFY2(positions.at(i) >= positions.at(i - 1) - 1, qPrintable(QStringLiteral("%1 then %2").arg(positions.at(i - 1)).arg(positions.at(i))));
        QVERIFY2(positions.at(i) - positions.at(i - 1) < row, qPrintable(QStringLiteral("%1 then %2").arg(positions.at(i - 1)).arg(positions.at(i))));
    }
    QTest::touchEvent(target, m_screen).release(0, QPoint(200, 70));
    QTRY_VERIFY(vertical->value() > 5);
    // A finger does not select text, it scrolls.
    QVERIFY(!view->selection());
    // Settled on a row: the text is back in its place.
    QTRY_VERIFY(QScroller::scroller(target)->state() == QScroller::Inactive);
    QTRY_COMPARE(target->geometry(), base);

    // A tap puts the cursor where the finger is: on a line now on the screen.
    const int top = vertical->value();
    QTest::touchEvent(target, m_screen).press(0, QPoint(60, 40));
    QTest::touchEvent(target, m_screen).release(0, QPoint(60, 40));
    QTRY_VERIFY(view->cursorPosition().line() >= top);
    QVERIFY(view->cursorPosition().line() < top + vertical->pageStep());
}

void SheetViewTouchTest::testTableScrollsWithFinger()
{
    QStandardItemModel model(300, 5);
    for (int row = 0; row < 300; ++row) {
        model.setItem(row, 0, new QStandardItem(QString::number(row)));
    }
    QTableView table;
    table.setModel(&model);
    TouchScroll::enable(&table);
    QCOMPARE(table.verticalScrollMode(), QAbstractItemView::ScrollPerPixel);
    table.resize(400, 300);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    QWidget *target = table.viewport();
    QTest::touchEvent(target, m_screen).press(0, QPoint(200, 250));
    for (int i = 1; i <= 20; ++i) {
        QTest::qWait(8);
        QTest::touchEvent(target, m_screen).move(0, QPoint(200, 250 - 10 * i));
    }
    QTest::touchEvent(target, m_screen).release(0, QPoint(200, 50));
    QTRY_VERIFY(table.verticalScrollBar()->value() > 100);
}

void SheetViewTouchTest::testTableTapAndLongPress()
{
    QStandardItemModel model(50, 3);
    QTableView table;
    table.setModel(&model);
    table.setContextMenuPolicy(Qt::CustomContextMenu);
    TouchScroll::enable(&table);
    table.resize(400, 300);
    table.show();
    QVERIFY(QTest::qWaitForWindowExposed(&table));
    QWidget *target = table.viewport();
    const QRect cell = table.visualRect(model.index(3, 1));

    // A tap chooses the cell, as a click.
    QTest::touchEvent(target, m_screen).press(0, cell.center());
    QTest::touchEvent(target, m_screen).release(0, cell.center());
    QCOMPARE(table.currentIndex(), model.index(3, 1));

    // A long press opens the menu, for the cell under the finger.
    QSignalSpy menu(&table, &QWidget::customContextMenuRequested);
    const QRect other = table.visualRect(model.index(5, 2));
    QTest::touchEvent(target, m_screen).press(0, other.center());
    QTRY_COMPARE_WITH_TIMEOUT(menu.count(), 1, 2000);
    QTest::touchEvent(target, m_screen).release(0, other.center());
    QCOMPARE(table.currentIndex(), model.index(5, 2));
    // ...and no click after it.
    QCOMPARE(menu.count(), 1);
}

QTEST_MAIN(SheetViewTouchTest)

#include "sheetviewtouchtest.moc"
