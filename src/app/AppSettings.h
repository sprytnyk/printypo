#pragma once

#include <QString>

class QSettings;

namespace pp {

QString settingsDirectory();
QString settingsFilePath();
QSettings appSettings();
void configureSettings();

} // namespace pp
