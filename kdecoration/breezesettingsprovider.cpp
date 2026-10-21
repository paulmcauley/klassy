/*
 * SPDX-FileCopyrightText: 2014 Hugo Pereira Da Costa <hugo.pereira@free.fr>
 * SPDX-FileCopyrightText: 2022-2026 Paul A McAuley <kde@paulmcauley.com>
 *
 * SPDX-License-Identifier: GPL-2.0-only OR GPL-3.0-only OR LicenseRef-KDE-Accepted-GPL
 */

#include "breezesettingsprovider.h"
#include "dbusmessages.h"
#include "decorationexceptionlist.h"
#include "presetsmodel.h"

#include <QRegularExpression>
#include <QTextStream>

#include <mutex>

namespace Klassy
{

SettingsProvider *SettingsProvider::s_self = nullptr;

//__________________________________________________________________
SettingsProvider::SettingsProvider()
    : m_config(KSharedConfig::openConfig(QStringLiteral("klassy/klassyrc")))
    , m_presetsConfig(KSharedConfigPtr())
{
    m_defaultSettings = InternalSettingsPtr(new InternalSettings());
}

//__________________________________________________________________
SettingsProvider::~SettingsProvider()
{
    s_self = nullptr;
}

//__________________________________________________________________
SettingsProvider *SettingsProvider::self()
{
    // TODO: this is not thread safe!
    if (!s_self) {
        s_self = new SettingsProvider();
    }

    return s_self;
}

//__________________________________________________________________
void SettingsProvider::reconfigure()
{
    m_defaultSettings->load();

    DecorationExceptionList exceptions;
    exceptions.readConfig(m_config);
    m_exceptions = exceptions.getBundled();
    m_exceptions.append(exceptions.get());
    migratePre674();
}

//__________________________________________________________________
InternalSettingsPtr SettingsProvider::internalSettings(Decoration *decoration)
{
    // get the client
    auto client = decoration->window();

    for (auto internalSettings : std::as_const(m_exceptions)) {
        // discard disabled exceptions
        if (!internalSettings->enabled()) {
            continue;
        }

        // discard exceptions with empty exception pattern
        if (internalSettings->exceptionWindowPropertyPattern().isEmpty()) {
            continue;
        }

        /*
        decide which windowPropertyValue is to be compared
        to the regular expression, based on exception type
        */
        QString windowPropertyValue;
        switch (internalSettings->exceptionWindowPropertyType()) {
        case InternalSettings::EnumExceptionWindowPropertyType::ExceptionWindowTitle: {
            windowPropertyValue = client->caption();
            break;
        }

        default:
        case InternalSettings::EnumExceptionWindowPropertyType::ExceptionWindowClassName: {
            windowPropertyValue = client->windowClass(); // windowClass() available from KDecoration 5.27 onwards
            break;
        }
        }

        // check matching
        QRegularExpression rx(internalSettings->exceptionWindowPropertyPattern(), QRegularExpression::MultilineOption);
        if (rx.match(windowPropertyValue).hasMatch()) {
            // load preset if set
            if (!internalSettings->exceptionPreset().isEmpty()) {
                if (!m_presetsConfig) {
                    KSharedConfigPtr presetsConfig = KSharedConfig::openConfig(QStringLiteral("klassy/windecopresetsrc"));
                    m_presetsConfig.swap(presetsConfig);
                }
                if (!m_presetsConfig) {
                    return internalSettings;
                }

                // load the preset values into internalSettings if a preset is set as an exception
                PresetsModel::loadPreset(internalSettings.data(), m_presetsConfig.data(), internalSettings->exceptionPreset());

                // if a border size exception is not set then replace it with the KwinBorderSize value from the preset
                if ((!internalSettings->exceptionBorder())) {
                    if (PresetsModel::presetHasKwinBorderSizeKey(m_presetsConfig.data(), internalSettings->exceptionPreset())) {
                        PresetsModel::copyKwinBorderSizeFromPresetToExceptionBorderSize(internalSettings.data(),
                                                                                        m_presetsConfig.data(),
                                                                                        internalSettings->exceptionPreset());
                        internalSettings->setExceptionBorder(true);
                    }
                }
                internalSettings->setProperty("noCacheException",
                                              true); // this property is to indicate not to cache shadows or colours for an exception with a Preset
                                                     // -- this is because the Preset exception can alter shadows and colours
            }
            if (internalSettings->opaqueTitleBar()) {
                internalSettings->setProperty("noCacheException", true);
            }
            if (internalSettings->exceptionMatchTitleBarToApplicationColor()) {
                internalSettings->setProperty("noCacheException", true);
                internalSettings->setMatchTitleBarToApplicationColor(true);
            }
            return internalSettings;
        }
    }

    return m_defaultSettings;
}

// function for migrating configs pre-6.7.4 -- delete in 2 releases time
void SettingsProvider::migratePre674()
{
    if (m_defaultSettings->migratedPre674()) {
        return;
    }

    if (!m_presetsConfig) {
        KSharedConfigPtr presetsConfig = KSharedConfig::openConfig(QStringLiteral("klassy/windecopresetsrc"));
        m_presetsConfig.swap(presetsConfig);
    }
        if (!m_presetsConfig || !m_config) {
            exitMigratePre674();
            return;
        }

        if (!m_presetsConfig->hasGroup("Global")) {
            exitMigratePre674();
            return;
        }
        auto presetsGlobal = m_presetsConfig->group("Global");
        if (!presetsGlobal.hasKey("BundledWindecoPresetsImportedVersion")) {
            exitMigratePre674();
            return;
        }
        QString presetsImportedVersion = presetsGlobal.readEntry("BundledWindecoPresetsImportedVersion");
        QRegularExpression rx("(\\d)\\.(\\d)\\.(\\d).*");
        QRegularExpressionMatch match = rx.match(presetsImportedVersion);
        if (!match.hasMatch()) {
            exitMigratePre674();
            return;
        }
        int major = match.captured(1).toInt();
        int minor = match.captured(2).toInt();
        int patch = match.captured(3).toInt();

        if (!(major <= 6 && minor <= 7 && patch < 4)) {
            exitMigratePre674();
            return;
        }

        if (m_config->hasGroup(QStringLiteral("ButtonSizing"))) {
            auto buttonSizingGroup = m_config->group(QStringLiteral("ButtonSizing"));
            int fullHeightButtonWidthMarginLeft = buttonSizingGroup.readEntry(QStringLiteral("FullHeightButtonWidthMarginLeft"), -1);
            int fullHeightButtonWidthMarginRight = buttonSizingGroup.readEntry(QStringLiteral("FullHeightButtonWidthMarginRight"), -1);
            if (fullHeightButtonWidthMarginLeft > -1) {
                buttonSizingGroup.writeEntry(QStringLiteral("FullHeightButtonWidthMarginLeft"),
                                             qRound(static_cast<qreal>(fullHeightButtonWidthMarginLeft) / 2) + 1);
            }
            if (fullHeightButtonWidthMarginRight > -1) {
                buttonSizingGroup.writeEntry(QStringLiteral("FullHeightButtonWidthMarginRight"),
                                             qRound(static_cast<qreal>(fullHeightButtonWidthMarginRight) / 2) + 1);
            }
        }

        struct OldNewEnumValue {
            QString oldValue;
            QString newValue;
        };

        std::vector<OldNewEnumValue> oldNewButtonIconStyles = {OldNewEnumValue{"StyleSystemIconTheme", "SystemIconTheme"},
                                                               OldNewEnumValue{"StyleMaterialDynamic", "CairnDynamic"},
                                                               OldNewEnumValue{"StyleMaterialCentered", "CairnCentered"},
                                                               OldNewEnumValue{"StyleMaterial", "Cairn"},
                                                               OldNewEnumValue{"StyleOxygen", "Oxygen"},
                                                               OldNewEnumValue{"StyleKiteDynamic", "CairnDynamic"},
                                                               OldNewEnumValue{"StyleKite", "Cairn"},
                                                               OldNewEnumValue{"StyleTraditionalDynamic", "CairnDynamic"},
                                                               OldNewEnumValue{"StyleTraditional", "Cairn"},
                                                               OldNewEnumValue{"StyleMetro", "CairnCentered"},
                                                               OldNewEnumValue{"StyleFluent", "CairnCentered"},
                                                               OldNewEnumValue{"StyleArk", "Ark"},
                                                               OldNewEnumValue{"StyleKisweetDynamic", "CairnDynamic"},
                                                               OldNewEnumValue{"StyleKisweet", "Cairn"}};

        std::vector<OldNewEnumValue> oldNewIconSizes = {OldNewEnumValue{"IconTiny", "Tiny"},
                                                        OldNewEnumValue{"IconVerySmall", "VerySmall"},
                                                        OldNewEnumValue{"IconSmall", "Small"},
                                                        OldNewEnumValue{"IconSmallMedium", "SmallMedium"},
                                                        OldNewEnumValue{"IconMedium", "Medium"},
                                                        OldNewEnumValue{"IconLargeMedium", "LargeMedium"},
                                                        OldNewEnumValue{"IconLarge", "Large"},
                                                        OldNewEnumValue{"IconVeryLarge", "VeryLarge"},
                                                        OldNewEnumValue{"IconGiant", "Giant"},
                                                        OldNewEnumValue{"IconHumongous", "Humongous"}};

        std::vector<OldNewEnumValue> oldNewBoldButtonIcons = {OldNewEnumValue{"BoldIconsBold", "Bold"},
                                                              OldNewEnumValue{"BoldIconsFine", "Fine"},
                                                              OldNewEnumValue{"BoldIconsHiDpiOnly", "BoldHiDpiOnly"},
                                                              OldNewEnumValue{"BoldIconsActive", "BoldActive"},
                                                              OldNewEnumValue{"BoldIconsActiveHiDpi", "BoldActiveHiDpi"}};

        std::vector<OldNewEnumValue> oldNewButtonShapes = {OldNewEnumValue{"ShapeFullHeightRectangle", "FullHeightRectangle"},
                                                           OldNewEnumValue{"ShapeFullHeightRoundedRectangle", "FullHeightRoundedRectangle"},
                                                           OldNewEnumValue{"ShapeIntegratedRoundedRectangle", "IntegratedRoundedRectangle"},
                                                           OldNewEnumValue{"ShapeIntegratedRoundedRectangleGrouped", "IntegratedRoundedRectangleGrouped"},
                                                           OldNewEnumValue{"ShapeSmallCircle", "SmallCircle"},
                                                           OldNewEnumValue{"ShapeSmallSquare", "SmallSquare"},
                                                           OldNewEnumValue{"ShapeSmallRoundedSquare", "SmallRoundedSquare"}};

        std::vector<OldNewEnumValue> oldNewWindowOutlineStyleActives = {
            OldNewEnumValue{"WindowOutlineNone", "None"},
            OldNewEnumValue{"WindowOutlineShadowColor", "ShadowColor"},
            OldNewEnumValue{"WindowOutlineContrast", "Contrast"},
            OldNewEnumValue{"WindowOutlineAccentColor", "AccentColor"},
            OldNewEnumValue{"WindowOutlineAccentWithContrast", "AccentWithContrast"},
            OldNewEnumValue{"WindowOutlineCustomColor", "CustomColor"},
            OldNewEnumValue{"WindowOutlineAccentWithContrast", "AccentWithContrast"},
            OldNewEnumValue{"WindowOutlineCustomWithContrast", "CustomWithContrast"},
        };

        std::vector<OldNewEnumValue> oldNewShadowSizeActives = {
            OldNewEnumValue{"ShadowNone", "None"},
            OldNewEnumValue{"ShadowSmall", "Small"},
            OldNewEnumValue{"ShadowMedium", "Medium"},
            OldNewEnumValue{"ShadowLarge", "Large"},
            OldNewEnumValue{"ShadowVeryLarge", "VeryLarge"},
        };

        if (m_config->hasGroup("Windeco")) {
            auto windeco = m_config->group("Windeco");

            QString buttonIconStyle = windeco.readEntry(QStringLiteral("ButtonIconStyle"), QStringLiteral(""));
            if (!buttonIconStyle.isEmpty()) {
                for (auto oldNewButtonIconStyle : oldNewButtonIconStyles) {
                    if (oldNewButtonIconStyle.oldValue == buttonIconStyle) {
                        windeco.writeEntry(QStringLiteral("ButtonIconStyle"), oldNewButtonIconStyle.newValue);
                    }
                }
            }

            QString iconSize = windeco.readEntry(QStringLiteral("IconSize"), QStringLiteral(""));
            if (!iconSize.isEmpty()) {
                for (auto oldNewIconSize : oldNewIconSizes) {
                    if (oldNewIconSize.oldValue == iconSize) {
                        windeco.writeEntry(QStringLiteral("IconSize"), oldNewIconSize.newValue);
                    }
                }
            }

            QString boldButtonIcons = windeco.readEntry(QStringLiteral("BoldButtonIcons"), QStringLiteral(""));
            if (!boldButtonIcons.isEmpty()) {
                for (auto oldNewBoldButtonIcon : oldNewBoldButtonIcons) {
                    if (oldNewBoldButtonIcon.oldValue == boldButtonIcons) {
                        windeco.writeEntry(QStringLiteral("BoldButtonIcons"), oldNewBoldButtonIcon.newValue);
                    }
                }
            }

            QString buttonShapes = windeco.readEntry(QStringLiteral("ButtonShape"), QStringLiteral(""));
            if (!buttonShapes.isEmpty()) {
                for (auto oldNewButtonShape : oldNewButtonShapes) {
                    if (oldNewButtonShape.oldValue == buttonShapes) {
                        windeco.writeEntry(QStringLiteral("ButtonShape"), oldNewButtonShape.newValue);
                    }
                }
            }
        }
        if (m_config->hasGroup("WindowOutlineStyle")) {
            auto windowOutlineStyle = m_config->group("WindowOutlineStyle");

            QString windowOutlineStyleActives = windowOutlineStyle.readEntry(QStringLiteral("WindowOutlineStyleActive"), QStringLiteral(""));
            if (!windowOutlineStyleActives.isEmpty()) {
                for (auto oldNewWindowOutlineStyleActive : oldNewWindowOutlineStyleActives) {
                    if (oldNewWindowOutlineStyleActive.oldValue == windowOutlineStyleActives) {
                        windowOutlineStyle.writeEntry(QStringLiteral("WindowOutlineStyleActive"), oldNewWindowOutlineStyleActive.newValue);
                    }
                }
            }

            QString windowOutlineStyleInactives = windowOutlineStyle.readEntry(QStringLiteral("WindowOutlineStyleInactive"), QStringLiteral(""));
            if (!windowOutlineStyleInactives.isEmpty()) {
                for (auto oldNewWindowOutlineStyleActive : oldNewWindowOutlineStyleActives) {
                    if (oldNewWindowOutlineStyleActive.oldValue == windowOutlineStyleInactives) {
                        windowOutlineStyle.writeEntry(QStringLiteral("WindowOutlineStyleInactive"), oldNewWindowOutlineStyleActive.newValue);
                    }
                }
            }
        }

        if (m_config->hasGroup("ShadowStyle")) {
            auto shadowStyle = m_config->group("ShadowStyle");

            QString shadowSizeActives = shadowStyle.readEntry(QStringLiteral("ShadowSizeActive"), QStringLiteral(""));
            if (!shadowSizeActives.isEmpty()) {
                for (auto oldNewShadowSizeActive : oldNewShadowSizeActives) {
                    if (oldNewShadowSizeActive.oldValue == shadowSizeActives) {
                        shadowStyle.writeEntry(QStringLiteral("ShadowSizeActive"), oldNewShadowSizeActive.newValue);
                    }
                }
            }

            QString shadowSizeInactives = shadowStyle.readEntry(QStringLiteral("ShadowSizeInactive"), QStringLiteral(""));
            if (!shadowSizeInactives.isEmpty()) {
                for (auto oldNewShadowSizeActive : oldNewShadowSizeActives) {
                    if (oldNewShadowSizeActive.oldValue == shadowSizeInactives) {
                        shadowStyle.writeEntry(QStringLiteral("ShadowSizeInactive"), oldNewShadowSizeActive.newValue);
                    }
                }
            }
        }

        auto presetsGroups = m_presetsConfig->groupList();
        for (QString presetsGroupString : presetsGroups) {
            auto presetsGroup = m_presetsConfig->group(presetsGroupString);
            QString buttonIconStyle = presetsGroup.readEntry(QStringLiteral("ButtonIconStyle"), QStringLiteral(""));
            if (!buttonIconStyle.isEmpty()) {
                for (auto oldNewButtonIconStyle : oldNewButtonIconStyles) {
                    if (oldNewButtonIconStyle.oldValue == buttonIconStyle) {
                        presetsGroup.writeEntry(QStringLiteral("ButtonIconStyle"), oldNewButtonIconStyle.newValue);
                    }
                }
            }

            QString iconSize = presetsGroup.readEntry(QStringLiteral("IconSize"), QStringLiteral(""));
            if (!iconSize.isEmpty()) {
                for (auto oldNewIconSize : oldNewIconSizes) {
                    if (oldNewIconSize.oldValue == iconSize) {
                        presetsGroup.writeEntry(QStringLiteral("IconSize"), oldNewIconSize.newValue);
                    }
                }
            }

            QString boldButtonIcons = presetsGroup.readEntry(QStringLiteral("BoldButtonIcons"), QStringLiteral(""));
            if (!boldButtonIcons.isEmpty()) {
                for (auto oldNewBoldButtonIcon : oldNewBoldButtonIcons) {
                    if (oldNewBoldButtonIcon.oldValue == boldButtonIcons) {
                        presetsGroup.writeEntry(QStringLiteral("BoldButtonIcons"), oldNewBoldButtonIcon.newValue);
                    }
                }
            }

            QString buttonShapes = presetsGroup.readEntry(QStringLiteral("ButtonShape"), QStringLiteral(""));
            if (!buttonShapes.isEmpty()) {
                for (auto oldNewButtonShape : oldNewButtonShapes) {
                    if (oldNewButtonShape.oldValue == buttonShapes) {
                        presetsGroup.writeEntry(QStringLiteral("ButtonShape"), oldNewButtonShape.newValue);
                    }
                }
            }

            QString windowOutlineStyleActives = presetsGroup.readEntry(QStringLiteral("WindowOutlineStyleActive"), QStringLiteral(""));
            if (!windowOutlineStyleActives.isEmpty()) {
                for (auto oldNewWindowOutlineStyleActive : oldNewWindowOutlineStyleActives) {
                    if (oldNewWindowOutlineStyleActive.oldValue == windowOutlineStyleActives) {
                        presetsGroup.writeEntry(QStringLiteral("WindowOutlineStyleActive"), oldNewWindowOutlineStyleActive.newValue);
                    }
                }
            }

            QString windowOutlineStyleInactives = presetsGroup.readEntry(QStringLiteral("WindowOutlineStyleInactive"), QStringLiteral(""));
            if (!windowOutlineStyleInactives.isEmpty()) {
                for (auto oldNewWindowOutlineStyleActive : oldNewWindowOutlineStyleActives) {
                    if (oldNewWindowOutlineStyleActive.oldValue == windowOutlineStyleInactives) {
                        presetsGroup.writeEntry(QStringLiteral("WindowOutlineStyleInactive"), oldNewWindowOutlineStyleActive.newValue);
                    }
                }
            }

            QString shadowSizeActives = presetsGroup.readEntry(QStringLiteral("ShadowSizeActive"), QStringLiteral(""));
            if (!shadowSizeActives.isEmpty()) {
                for (auto oldNewShadowSizeActive : oldNewShadowSizeActives) {
                    if (oldNewShadowSizeActive.oldValue == shadowSizeActives) {
                        presetsGroup.writeEntry(QStringLiteral("ShadowSizeActive"), oldNewShadowSizeActive.newValue);
                    }
                }
            }

            QString shadowSizeInactives = presetsGroup.readEntry(QStringLiteral("ShadowSizeInactive"), QStringLiteral(""));
            if (!shadowSizeInactives.isEmpty()) {
                for (auto oldNewShadowSizeActive : oldNewShadowSizeActives) {
                    if (oldNewShadowSizeActive.oldValue == shadowSizeInactives) {
                        presetsGroup.writeEntry(QStringLiteral("ShadowSizeInactive"), oldNewShadowSizeActive.newValue);
                    }
                }
            }
        }

        exitMigratePre674();
}

void SettingsProvider::exitMigratePre674()
{
    auto globalGroup = m_config->group(QStringLiteral("Global"));
    globalGroup.writeEntry(QStringLiteral("MigratedPre674"), true);
    m_config->sync();

    m_presetsConfig->sync();

    m_defaultSettings->load();
}
}
