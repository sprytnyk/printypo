#include "AppSettings.h"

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

void configureSettings()
{
    // QSettings appends the organization and application names to this base.
    const QDir directory(settingsDirectory());
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       QFileInfo(directory.absolutePath()).absolutePath());
    QSettings::setDefaultFormat(QSettings::IniFormat);
}

} // namespace pp
