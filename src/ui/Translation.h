#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace pp::i18n {

struct Language {
    QString code;
    QString nativeName;
};

/// Translations in menu order. English is the source language and is listed separately.
const QVector<Language> &targetLanguages();
QStringList targetCodes();
QString nativeName(const QString &code);

/// Maps a locale to a supported language, falling back to English.
QString resolveLocale(const QString &localeName);

/// The saved language, or English when no language has been saved.
QString selectedLanguage();
void saveLanguage(const QString &code);

/// Installs the application and Qt catalogues for the chosen language.
/// The English catalogue provides plural forms for English source strings.
bool installLanguage(const QString &code);
QString activeLanguage();
QString installedQtBaseLanguage();

} // namespace pp::i18n
