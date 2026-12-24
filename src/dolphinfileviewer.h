/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef DOLPHIN_FILE_VIEWER_H
#define DOLPHIN_FILE_VIEWER_H

#include <KFileItem>

#include <QPointer>
#include <QTemporaryDir>
#include <QUrl>
#include <QWidget>

#include <functional>
#include <memory>

class KSqueezedTextLabel;
class QAction;
class KJob;
class QHBoxLayout;
class ContentViewer;
class QLabel;
class QToolButton;

namespace KParts
{
class ReadOnlyPart;
}

/**
 * @brief Shows a file inside a Dolphin tab by its own viewers (PDF and CAD
 *        drawings, text, tables) or a KParts viewer (Gwenview for images).
 */
class DolphinFileViewer : public QWidget
{
    Q_OBJECT

public:
    explicit DolphinFileViewer(QWidget *parent = nullptr);
    ~DolphinFileViewer() override;

    /**
     * @return True if Dolphin can show @p item itself.
     */
    static bool canOpen(const KFileItem &item);

    /**
     * @return True if activating @p item (double click, Enter) should open
     *         it in a tab: Dolphin can show it and the settings ask for it.
     */
    static bool opensInTab(const KFileItem &item);

    /**
     * Loads @p url using a part matching @p mimeType.
     * @return False if no part could be created.
     */
    bool openFile(const QUrl &url, const QString &mimeType);

    QUrl url() const;
    QString mimeType() const;
    /** KParts viewer, or nullptr if the file is shown by our own viewer. */
    KParts::ReadOnlyPart *part() const;

    /**
     * Panel for the left side of the window (page pictures of a PDF),
     * or nullptr. Owned by the viewer.
     */
    QWidget *sidePanel() const;

    /**
     * Asks what to do with comments not saved into the file.
     * @return False if the user wants to keep the tab open.
     */
    bool confirmClose();

    /** Whether closing would lose something and confirmClose() asks. */
    bool hasUnsavedChanges() const;

    /** Actions of the viewer with shortcuts that the window has to give way to. */
    QList<QAction *> shortcutActions() const;

public Q_SLOTS:
    /** Opens the file in the application that Dolphin would normally use. */
    void openExternally();

Q_SIGNALS:
    /** The user wants to see the folder containing the file. */
    void showFolderRequested();

    /** sidePanel() changed (the file finished loading). */
    void sidePanelChanged();

protected:
    void showEvent(QShowEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    /** Shows the texts of the buttons above the file only if there is room for them. */
    void updateHeader();

    /** Copies a file that is not local, then shows the copy. */
    void openCopy(const QUrl &url, const QString &mimeType);

    /** Reads the file once the tab is shown, so that tabs of a restored session wait for it. */
    std::function<void()> m_openWhenShown;
    std::unique_ptr<QTemporaryDir> m_copyDir;
    QPointer<KJob> m_copyJob;
    QPointer<QLabel> m_copyStatus;
    QUrl m_url;
    QString m_mimeType;
    QPointer<KParts::ReadOnlyPart> m_part;
    QPointer<ContentViewer> m_viewer;
    QPointer<QWidget> m_viewerToolBar;
    QHBoxLayout *m_headerLayout;
    KSqueezedTextLabel *m_titleLabel;
    QToolButton *m_externalButton;
};

/**
 * @brief Keeps actions disabled while a file tab is active.
 *
 * Dolphin keeps enabling its actions as the (hidden) folder view changes.
 * The lock remembers the state Dolphin wants and restores it on unlock().
 */
class DolphinActionLock : public QObject
{
    Q_OBJECT

public:
    explicit DolphinActionLock(QObject *parent = nullptr);
    ~DolphinActionLock() override;

    void lock(const QList<QAction *> &actions);
    void unlock();

private:
    struct Entry {
        QPointer<QAction> action;
        bool wantedEnabled;
        QMetaObject::Connection connection;
    };
    QList<Entry> m_entries;
    bool m_changing = false;
};

#endif
