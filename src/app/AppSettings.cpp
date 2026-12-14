#include "AppSettings.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QStandardPaths>

namespace pp {

namespace {

void copySettingsFile(const QString &source, const QString &destination)
{
    if (QFileInfo::exists(destination) || !QFileInfo::exists(source))
        return;
    if (!QDir().mkpath(QFileInfo(destination).absolutePath()) ||
        (!QFile::copy(source, destination) && !QFileInfo::exists(destination))) {
        qWarning() << "Could not migrate Printypo settings from" << source;
    }
}

} // namespace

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
    if (qEnvironmentVariableIsSet("PHOTOPRINT_NO_SETTINGS"))
        return;

    const QDir configRoot(QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation));
    copySettingsFile(configRoot.filePath(QStringLiteral("sprytnyk.dev/PhotoPrint/PhotoPrint.ini")),
                     QSettings().fileName());
    // Native Qt settings on Linux use the same syntax with a .conf suffix.
    copySettingsFile(configRoot.filePath(QStringLiteral("PhotoPrint/PhotoPrint.conf")),
                     QSettings().fileName());
    const QString calibration = QStringLiteral("paper-presets.json");
    copySettingsFile(configRoot.filePath(QStringLiteral("sprytnyk.dev/PhotoPrint/") + calibration),
                     directory.filePath(calibration));
    const QDir dataRoot(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation));
    copySettingsFile(dataRoot.filePath(QStringLiteral("PhotoPrint/PhotoPrint/") + calibration),
                     directory.filePath(calibration));
}

} // namespace pp
