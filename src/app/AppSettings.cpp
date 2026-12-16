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

QSettings appSettings() { return QSettings(settingsFilePath(), QSettings::IniFormat); }

void configureSettings()
{
    const QDir directory(settingsDirectory());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QFileInfo(directory.absolutePath()).absolutePath());
    QSettings::setDefaultFormat(QSettings::IniFormat);
}

}
