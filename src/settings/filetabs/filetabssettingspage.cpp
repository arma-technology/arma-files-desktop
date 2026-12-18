/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "filetabssettingspage.h"

#include "dolphin_generalsettings.h"

#include <KLocalizedString>

#include <QCheckBox>
#include <QLabel>
#include <QVBoxLayout>

FileTabsSettingsPage::FileTabsSettingsPage(QWidget *parent)
    : SettingsPageBase(parent)
    , m_pdf(new QCheckBox(i18nc("@option:check", "PDF documents"), this))
    , m_images(new QCheckBox(i18nc("@option:check", "Images"), this))
    , m_drawings(new QCheckBox(i18nc("@option:check", "CAD drawings (DXF, DWG)"), this))
    , m_text(new QCheckBox(i18nc("@option:check", "Text and technical files (Markdown, code, JSON, XML, YAML, logs…)"), this))
    , m_spreadsheets(new QCheckBox(i18nc("@option:check", "Spreadsheets and tables (XLSX, CSV, TSV)"), this))
{
    auto layout = new QVBoxLayout(this);
    auto intro = new QLabel(i18nc("@info",
                                  "Files of the checked kinds open inside Dolphin, in a new tab next to the folder. "
                                  "The others open in their application. Shift+double-click and \"Open With\" always "
                                  "open the application; \"Open in Tab\" in the context menu is always available."),
                            this);
    intro->setWordWrap(true);
    layout->addWidget(intro);
    layout->addSpacing(8);
    layout->addWidget(m_pdf);
    layout->addWidget(m_images);
    layout->addWidget(m_drawings);
    layout->addWidget(m_text);
    layout->addWidget(m_spreadsheets);
    layout->addStretch();

    loadSettings();
    for (QCheckBox *box : {m_pdf, m_images, m_drawings, m_text, m_spreadsheets}) {
        connect(box, &QCheckBox::toggled, this, &FileTabsSettingsPage::changed);
    }
}

void FileTabsSettingsPage::applySettings()
{
    GeneralSettings *settings = GeneralSettings::self();
    settings->setOpenPdfInTab(m_pdf->isChecked());
    settings->setOpenImagesInTab(m_images->isChecked());
    settings->setOpenDrawingsInTab(m_drawings->isChecked());
    settings->setOpenTextInTab(m_text->isChecked());
    settings->setOpenSpreadsheetsInTab(m_spreadsheets->isChecked());
    settings->save();
}

void FileTabsSettingsPage::restoreDefaults()
{
    GeneralSettings *settings = GeneralSettings::self();
    settings->useDefaults(true);
    m_pdf->setChecked(settings->openPdfInTab());
    m_images->setChecked(settings->openImagesInTab());
    m_drawings->setChecked(settings->openDrawingsInTab());
    m_text->setChecked(settings->openTextInTab());
    m_spreadsheets->setChecked(settings->openSpreadsheetsInTab());
    settings->useDefaults(false);
}

void FileTabsSettingsPage::loadSettings()
{
    m_pdf->setChecked(GeneralSettings::openPdfInTab());
    m_images->setChecked(GeneralSettings::openImagesInTab());
    m_drawings->setChecked(GeneralSettings::openDrawingsInTab());
    m_text->setChecked(GeneralSettings::openTextInTab());
    m_spreadsheets->setChecked(GeneralSettings::openSpreadsheetsInTab());
}

#include "moc_filetabssettingspage.cpp"
