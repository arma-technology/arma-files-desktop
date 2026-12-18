/*
 * SPDX-FileCopyrightText: 2026 ARMA <files@arma-technology.pl>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef FILETABSSETTINGSPAGE_H
#define FILETABSSETTINGSPAGE_H

#include "settings/settingspagebase.h"

class QCheckBox;

/**
 * @brief Page of the settings dialog choosing which files open inside
 *        Dolphin in a new tab and which in an external application.
 */
class FileTabsSettingsPage : public SettingsPageBase
{
    Q_OBJECT

public:
    explicit FileTabsSettingsPage(QWidget *parent);

    /** @see SettingsPageBase::applySettings() */
    void applySettings() override;

    /** @see SettingsPageBase::restoreDefaults() */
    void restoreDefaults() override;

private:
    void loadSettings();

    QCheckBox *m_pdf;
    QCheckBox *m_images;
    QCheckBox *m_drawings;
    QCheckBox *m_text;
    QCheckBox *m_spreadsheets;
};

#endif
