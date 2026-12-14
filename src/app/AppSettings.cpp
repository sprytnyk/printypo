#include "AppSettings.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace pp {

QString settingsDirectory()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation))
        .filePath(QStringLiteral("sprytnyk.dev/Printypo"));
}

QString settingsFilePath()
{
    const QSettings settings(QSettings::IniFormat, QSettings::UserScope,
                             QCoreApplication::organizationName(), QStringLiteral("settings"));
    return settings.fileName();
}

// Open the file directly so Qt doesn't also read organization-wide defaults.
QSettings appSettings() { return QSettings(settingsFilePath(), QSettings::IniFormat); }

void configureSettings()
{
    // QSettings appends the organization and application names to this base.
    const QDir directory(settingsDirectory());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QFileInfo(directory.absolutePath()).absolutePath());
    QSettings::setDefaultFormat(QSettings::IniFormat);
}

} // namespace pp
