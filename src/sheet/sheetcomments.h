/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef SHEET_COMMENTS_H
#define SHEET_COMMENTS_H

#include "sheetdocument.h"
#include "sheetview.h"

#include <QWidget>

#include <functional>
#include <optional>

class QListWidget;
class QToolButton;

/** Name of the user for annotations: full name, else login. */
QString sheetAuthor();

/**
 * Comments of a PDF as in ARMA Files: threads (replies under their
 * comment), done marks, notes, rectangles and photos placed on the page,
 * moving and deleting. The chosen comment is outlined on the page.
 */
class SheetComments : public QWidget, public SheetOverlay
{
    Q_OBJECT

public:
    SheetComments(SheetDocument *document, SheetView *view, QWidget *parent = nullptr);
    ~SheetComments() override;

    void paintOverlay(QPainter &painter, const SheetView &view) override;
    QSize sizeHint() const override;

public Q_SLOTS:
    /** Reads the comments again (after a change). */
    void refresh();

Q_SIGNALS:
    /** The next click on a page places a note. */
    void addNoteRequested();
    /** Two clicks on a page outline an area. */
    void addRectangleRequested();
    /** A picture file was chosen; the next click places it. */
    void addPhotoRequested(const QString &imageFile);
    /** The next click on a page is the new centre of comment @p id. */
    void moveRequested(int id);
    /** The document changed; the pages are drawn again. */
    void documentChanged();

private:
    void deleteSelected();
    void replyToSelected();
    void toggleResolved();
    void showPhoto();
    void choosePhoto();
    void updateButtons();

    SheetDocument *m_document;
    SheetView *m_view;
    QListWidget *m_list;
    QToolButton *m_reply;
    QToolButton *m_resolve;
    QToolButton *m_move;
    QToolButton *m_delete;
    QToolButton *m_photo;
    QList<SheetComment> m_comments;
    std::optional<SheetComment> m_selected;
};

/**
 * One click on a page does something there: places a note or a photo,
 * or moves a comment. @p act gets the page and the point; @p done is called
 * when the tool is finished, with false if nothing changed (cancelled with Esc).
 */
class SheetClickTool : public SheetTool
{
public:
    using Action = std::function<bool(int page, QPointF point)>;

    SheetClickTool(SheetView *view, QSizeF marker, Action act, std::function<void(bool changed)> done);

    void paintOverlay(QPainter &painter, const SheetView &view) override;
    void hover(QPointF position, Qt::KeyboardModifiers modifiers) override;
    void click(QPointF position, Qt::KeyboardModifiers modifiers) override;
    bool key(QKeyEvent *event) override;

private:
    SheetView *m_view;
    QSizeF m_marker;
    Action m_act;
    std::function<void(bool)> m_done;
    QPointF m_position;
};

/** Two clicks outline an area; then colour and text are asked for. */
class SheetRectangleTool : public SheetTool
{
public:
    SheetRectangleTool(SheetDocument *document, SheetView *view, std::function<void(bool added)> done);

    void paintOverlay(QPainter &painter, const SheetView &view) override;
    void hover(QPointF position, Qt::KeyboardModifiers modifiers) override;
    void click(QPointF position, Qt::KeyboardModifiers modifiers) override;
    bool key(QKeyEvent *event) override;

private:
    SheetDocument *m_document;
    SheetView *m_view;
    std::function<void(bool)> m_done;
    std::optional<std::pair<int, QPointF>> m_first;
    QPointF m_position;
};

#endif
