#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace pp::i18n {

struct Language {
    QString code;
    QString nativeName;
};

const QVector<Language> &targetLanguages();
QStringList targetCodes();
QString nativeName(const QString &code);

QString resolveLocale(const QString &localeName);

QString selectedLanguage();
void saveLanguage(const QString &code);

bool installLanguage(const QString &code);
QString activeLanguage();
QString installedQtBaseLanguage();

}
