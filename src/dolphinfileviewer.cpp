/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "dolphinfileviewer.h"

#include "dolphin_generalsettings.h"
#include "dolphindebug.h"
#include "memorytrim.h"
#include "sheet/sheetdocument.h"
#include "sheet/sheetviewer.h"
#include "textview/tableviewer.h"
#include "textview/textviewer.h"

#include <KApplicationTrader>
#include <KIO/JobUiDelegateFactory>
#include <KIO/FileCopyJob>
#include <KIO/OpenUrlJob>
#include <KJobWidgets>
#include <KLocalizedString>
#include <KMessageBox>
#include <KParts/PartLoader>
#include <KParts/ReadOnlyPart>
#include <KSqueezedTextLabel>

#include <QAction>
#include <QApplication>
#include <QFile>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QMimeDatabase>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTimer>
#include <QVBoxLayout>

namespace
{
/**
 * Types shown by a KParts viewer. PDF and CAD are drawn by our own sheet
 * viewer, text and tables by our own text viewers.
 */
bool isPartViewableMimeType(const QString &mimeType)
{
    return mimeType.startsWith(QLatin1String("image/")) && mimeType != QLatin1String("image/vnd.djvu");
}

QList<KPluginMetaData> partsFor(const QString &mimeType)
{
    QList<KPluginMetaData> parts = KParts::PartLoader::partsForMimeType(mimeType);
    // Gwenview first; never Okular.
    parts.removeIf([](const KPluginMetaData &data) {
        return data.pluginId() == QLatin1String("okularpart");
    });
    std::stable_partition(parts.begin(), parts.end(), [](const KPluginMetaData &data) {
        return data.pluginId() == QLatin1String("gvpart");
    });
    return parts;
}
}

DolphinFileViewer::DolphinFileViewer(QWidget *parent)
    : QWidget(parent)
    , m_titleLabel(new KSqueezedTextLabel(this))
    , m_externalButton(new QToolButton(this))
{
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto header = new QWidget(this);
    auto headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(6, 2, 2, 2);

    auto folderButton = new QToolButton(header);
    folderButton->setIcon(QIcon::fromTheme(QStringLiteral("document-open-folder")));
    folderButton->setToolTip(i18nc("@info:tooltip", "Show the folder containing this file"));
    folderButton->setAutoRaise(true);
    connect(folderButton, &QToolButton::clicked, this, &DolphinFileViewer::showFolderRequested);

    // A long name must not keep the panels beside the file from growing.
    m_titleLabel->setTextElideMode(Qt::ElideMiddle);
    m_titleLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);

    m_externalButton->setAutoRaise(true);
    m_externalButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    connect(m_externalButton, &QToolButton::clicked, this, &DolphinFileViewer::openExternally);

    headerLayout->addWidget(folderButton);
    headerLayout->addWidget(m_titleLabel, 1);
    headerLayout->addWidget(m_externalButton);
    layout->addWidget(header);
    m_headerLayout = headerLayout;
}

DolphinFileViewer::~DolphinFileViewer()
{
    if (m_copyJob) {
        m_copyJob->kill(KJob::Quietly);
    }
    // The part owns its widget; delete it before our layout goes away.
    delete m_part;
    delete m_viewer;
    trimMemory();
}

bool DolphinFileViewer::canOpen(const KFileItem &item)
{
    if (item.isNull() || item.isDir()) {
        return false;
    }
    const QString mimeType = item.mimetype();
    if (SheetDocument::supports(mimeType)) {
        return true;
    }
    if (isPartViewableMimeType(mimeType)) {
        static QHash<QString, bool> hasPart;
        auto it = hasPart.constFind(mimeType);
        if (it == hasPart.constEnd()) {
            it = hasPart.insert(mimeType, !partsFor(mimeType).isEmpty());
        }
        if (it.value()) {
            return true;
        }
    }
    if (TableViewer::supports(item.name(), mimeType)) {
        return true;
    }
    // A .desktop file starts its application, that stays as it is.
    return !item.isDesktopFile() && TextViewer::supports(item.name(), mimeType);
}

bool DolphinFileViewer::opensInTab(const KFileItem &item)
{
    if (!canOpen(item)) {
        return false;
    }
    const QString mimeType = item.mimetype();
    if (mimeType == QLatin1String("application/pdf")) {
        return GeneralSettings::openPdfInTab();
    }
    if (SheetDocument::isDrawing(mimeType)) {
        return GeneralSettings::openDrawingsInTab();
    }
    if (isPartViewableMimeType(mimeType)) {
        return GeneralSettings::openImagesInTab();
    }
    if (TableViewer::supports(item.name(), mimeType)) {
        return GeneralSettings::openSpreadsheetsInTab();
    }
    return GeneralSettings::openTextInTab();
}

bool DolphinFileViewer::openFile(const QUrl &url, const QString &mimeType)
{
    delete m_part;
    delete m_viewer;
    delete m_viewerToolBar;
    if (m_copyJob) {
        m_copyJob->kill(KJob::Quietly);
    }
    delete m_copyStatus;
    m_openWhenShown = nullptr;

    m_url = url;
    m_mimeType = mimeType;
    m_titleLabel->setText(url.fileName());

    const KService::Ptr service = KApplicationTrader::preferredService(mimeType);
    if (service) {
        m_externalButton->setText(i18nc("@action:button %1 is an application name", "Open in %1", service->name()));
        m_externalButton->setIcon(QIcon::fromTheme(service->icon()));
    } else {
        m_externalButton->setText(i18nc("@action:button", "Open With…"));
        m_externalButton->setIcon(QIcon::fromTheme(QStringLiteral("document-open")));
    }
    m_externalButton->setToolTip(m_externalButton->text()); // in a narrow window only the icon is shown

    // The text editor reads through KIO itself; the others read a local file,
    // so a file from inside an archive or from the network is copied first.
    bool needsLocalFile = true;
    if (SheetDocument::supports(mimeType)) {
        m_viewer = new SheetViewer(this);
    } else if (!isPartViewableMimeType(mimeType) || partsFor(mimeType).isEmpty()) {
        if (TableViewer::supports(url.fileName(), mimeType)) {
            m_viewer = new TableViewer(this);
        } else if (TextViewer::supports(url.fileName(), mimeType)) {
            m_viewer = new TextViewer(this);
            needsLocalFile = false;
        }
    }
    if (m_viewer) {
        connect(m_viewer, &ContentViewer::loaded, this, [this](bool ok) {
            if (!ok) {
                return; // the viewer says why; "Open in…" stays at hand
            }
            m_viewerToolBar = m_viewer->toolBar();
            if (m_viewerToolBar) {
                m_headerLayout->insertWidget(m_headerLayout->indexOf(m_externalButton), m_viewerToolBar);
                updateHeader();
            }
            if (hasFocus() || isAncestorOf(QApplication::focusWidget())) {
                m_viewer->setFocus();
            }
            Q_EMIT sidePanelChanged();
        });
        connect(m_viewer, &ContentViewer::sidePanelChanged, this, &DolphinFileViewer::sidePanelChanged);
        static_cast<QVBoxLayout *>(layout())->addWidget(m_viewer, 1);
        setFocusProxy(m_viewer);
        auto open = [this, url, mimeType, needsLocalFile]() {
            if (needsLocalFile && !url.isLocalFile()) {
                openCopy(url, mimeType);
            } else {
                m_viewer->openFile(url, mimeType);
            }
        };
        if (isVisible()) {
            open();
        } else {
            // Tabs of a restored session are read when they are looked at.
            m_openWhenShown = open;
        }
        return true;
    }

    for (const KPluginMetaData &data : partsFor(mimeType)) {
        const auto result = KParts::PartLoader::instantiatePart<KParts::ReadOnlyPart>(data, this, this);
        if (result) {
            m_part = result.plugin;
            break;
        }
        qCWarning(DolphinDebug) << "Cannot load part" << data.pluginId() << result.errorString;
    }
    if (!m_part) {
        return false;
    }
    static_cast<QVBoxLayout *>(layout())->addWidget(m_part->widget(), 1);
    setFocusProxy(m_part->widget());
    return m_part->openUrl(url);
}

void DolphinFileViewer::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // Restoring a session shows every tab for a moment; only the one that
    // stays in view is read.
    QTimer::singleShot(0, this, [this]() {
        if (!isVisible()) {
            return;
        }
        if (const auto open = std::exchange(m_openWhenShown, nullptr)) {
            open();
        }
    });
}

void DolphinFileViewer::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateHeader();
}

void DolphinFileViewer::updateHeader()
{
    QWidget *header = m_headerLayout->parentWidget();
    // Buttons that have an icon and a text; those with an icon alone stay.
    static const char hasText[] = "armaHasText";
    QList<QToolButton *> buttons;
    const auto all = header->findChildren<QToolButton *>();
    for (QToolButton *button : all) {
        if (button->toolButtonStyle() == Qt::ToolButtonTextBesideIcon && !button->icon().isNull()) {
            button->setProperty(hasText, true);
        }
        if (button->property(hasText).toBool()) {
            buttons.append(button);
        }
    }
    // What kind of file it is: nice to know, but the first thing to go.
    auto info = header->findChild<QLabel *>(QStringLiteral("FileInfoLabel"));
    auto minimumWidth = [this, info, &buttons](Qt::ToolButtonStyle style, bool withInfo) {
        for (QToolButton *button : std::as_const(buttons)) {
            button->setToolButtonStyle(style);
        }
        if (info) {
            info->setVisible(withInfo);
        }
        if (m_viewerToolBar && m_viewerToolBar->layout()) {
            m_viewerToolBar->layout()->invalidate();
        }
        m_headerLayout->invalidate();
        return m_headerLayout->minimumSize().width();
    };
    const int compact = minimumWidth(Qt::ToolButtonIconOnly, false);
    if (minimumWidth(Qt::ToolButtonTextBesideIcon, true) > width() && minimumWidth(Qt::ToolButtonIconOnly, true) > width()) {
        minimumWidth(Qt::ToolButtonIconOnly, false);
    }
    if (header->minimumWidth() != compact) {
        header->setMinimumWidth(compact);
    }
}

void DolphinFileViewer::openCopy(const QUrl &url, const QString &mimeType)
{
    m_copyDir = std::make_unique<QTemporaryDir>();
    const QString fileName = url.fileName().isEmpty() ? QStringLiteral("file") : url.fileName();
    const QUrl copy = QUrl::fromLocalFile(m_copyDir->filePath(fileName));
    auto status = new QLabel(i18nc("@info", "Copying the file…"), this);
    status->setAlignment(Qt::AlignCenter);
    static_cast<QVBoxLayout *>(layout())->insertWidget(layout()->indexOf(m_viewer), status, 1);
    m_viewer->hide();
    m_copyStatus = status;
    KIO::FileCopyJob *job = KIO::file_copy(url, copy, -1, KIO::HideProgressInfo | KIO::Overwrite);
    m_copyJob = job;
    KJobWidgets::setWindow(job, this);
    connect(job, &KJob::result, this, [this, job, copy, mimeType, status]() {
        if (!m_viewer) {
            return;
        }
        if (job->error()) {
            status->setText(i18nc("@info", "The file cannot be shown here: %1", job->errorString()));
            return;
        }
        delete status;
        // A copy: changes would not reach the original, so it stays read-only.
        QFile::setPermissions(copy.toLocalFile(), QFileDevice::ReadOwner | QFileDevice::ReadUser);
        m_viewer->show();
        m_viewer->openFile(copy, mimeType);
    });
}

QUrl DolphinFileViewer::url() const
{
    return m_url;
}

QString DolphinFileViewer::mimeType() const
{
    return m_mimeType;
}

KParts::ReadOnlyPart *DolphinFileViewer::part() const
{
    return m_part;
}

QWidget *DolphinFileViewer::sidePanel() const
{
    return m_viewer ? m_viewer->sidePanel() : nullptr;
}

QList<QAction *> DolphinFileViewer::shortcutActions() const
{
    return m_viewer ? m_viewer->shortcutActions() : QList<QAction *>();
}

bool DolphinFileViewer::hasUnsavedChanges() const
{
    return m_viewer && m_viewer->hasUnsavedChanges();
}

bool DolphinFileViewer::confirmClose()
{
    if (!hasUnsavedChanges()) {
        return true;
    }
    QString text = m_viewer->unsavedChangesText();
    if (text.isEmpty()) {
        text = xi18nc("@info", "<filename>%1</filename> has comments that are not saved in the file.", m_url.fileName());
    }
    const auto answer = KMessageBox::warningTwoActionsCancel(this,
                                                             text,
                                                             i18nc("@title:window", "Unsaved Changes"),
                                                             KStandardGuiItem::save(),
                                                             KStandardGuiItem::discard());
    if (answer == KMessageBox::PrimaryAction) {
        return m_viewer->save();
    }
    return answer == KMessageBox::SecondaryAction;
}

void DolphinFileViewer::openExternally()
{
    auto job = new KIO::OpenUrlJob(m_url, m_mimeType);
    job->setUiDelegate(KIO::createDefaultJobUiDelegate(KJobUiDelegate::AutoHandlingEnabled, this));
    job->start();
}

DolphinActionLock::DolphinActionLock(QObject *parent)
    : QObject(parent)
{
}

DolphinActionLock::~DolphinActionLock()
{
    unlock();
}

void DolphinActionLock::lock(const QList<QAction *> &actions)
{
    unlock();
    m_entries.reserve(actions.size());
    for (QAction *action : actions) {
        const int index = m_entries.size();
        m_entries.append({action, action->isEnabled(), {}});
        m_entries[index].connection = connect(action, &QAction::enabledChanged, this, [this, index](bool enabled) {
            if (m_changing) {
                return;
            }
            Entry &entry = m_entries[index];
            entry.wantedEnabled = enabled;
            if (enabled && entry.action) {
                m_changing = true;
                entry.action->setEnabled(false);
                m_changing = false;
            }
        });
        m_changing = true;
        action->setEnabled(false);
        m_changing = false;
    }
}

void DolphinActionLock::unlock()
{
    const QList<Entry> entries = std::exchange(m_entries, {});
    for (const Entry &entry : entries) {
        disconnect(entry.connection);
        if (entry.action) {
            entry.action->setEnabled(entry.wantedEnabled);
        }
    }
}

#include "moc_dolphinfileviewer.cpp"
