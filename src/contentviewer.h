/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef CONTENT_VIEWER_H
#define CONTENT_VIEWER_H

#include <QList>
#include <QUrl>
#include <QWidget>

class QAction;

/**
 * A viewer shown in a file tab by DolphinFileViewer: sheets (PDF, CAD),
 * text and technical files, spreadsheets. The file is read on a worker
 * thread; loaded() tells when the tool bar and the side panel are ready.
 */
class ContentViewer : public QWidget
{
    Q_OBJECT

public:
    using QWidget::QWidget;

    /** Starts reading @p url; loaded() tells how it went. */
    virtual void openFile(const QUrl &url, const QString &mimeType) = 0;

    /** Panel for the left side of the window, or nullptr. Owned by the viewer. */
    virtual QWidget *sidePanel() const
    {
        return nullptr;
    }

    /** Controls for the header of the tab; empty until loaded. */
    virtual QWidget *toolBar() const = 0;

    /** Changes not saved into the file yet. */
    virtual bool hasUnsavedChanges() const
    {
        return false;
    }

    /** Saves the changes; tells the user if it fails. */
    virtual bool save()
    {
        return true;
    }

    /** What is not saved, for the question before closing (a rich text). */
    virtual QString unsavedChangesText() const
    {
        return QString();
    }

    /**
     * Actions of the viewer with shortcuts (an embedded editor); the window
     * switches off its own actions with the same shortcuts while it is shown.
     */
    virtual QList<QAction *> shortcutActions() const
    {
        return {};
    }

Q_SIGNALS:
    /** The file was read (@p ok) or could not be (@p error). */
    void loaded(bool ok, const QString &error);

    /** sidePanel() is another widget now (it appeared after loading). */
    void sidePanelChanged();
};

#endif
