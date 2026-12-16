#include "Translation.h"

#include "AppSettings.h"

#include <QCoreApplication>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTranslator>

#include <memory>

namespace pp::i18n {

namespace {

constexpr auto kSettingsKey = "language";

std::unique_ptr<QTranslator> g_translator;
std::unique_ptr<QTranslator> g_qtTranslator;
QString g_active;
QString g_qtBase;

void installQtBase(QCoreApplication *application, const QString &code)
{
    if (!application || code.isEmpty())
        return;
    auto translator = std::make_unique<QTranslator>();
    const QLocale locale(code);
    if (!translator->load(locale, QStringLiteral("qtbase"), QStringLiteral("_"),
                          QLibraryInfo::path(QLibraryInfo::TranslationsPath))) {
        return;
    }
    application->installTranslator(translator.get());
    g_qtTranslator = std::move(translator);
    g_qtBase = code;
}

QString normalized(const QString &name)
{
    QString value = name.trimmed();
    value.replace(QLatin1Char('-'), QLatin1Char('_'));
    return value;
}

QString sourceLanguage() { return QStringLiteral("en"); }

}

const QVector<Language> &targetLanguages()
{
    static const QVector<Language> languages = {
        {QStringLiteral("uk"), QStringLiteral("Українська")},
        {QStringLiteral("zh_CN"), QStringLiteral("中文")},
        {QStringLiteral("hi"), QStringLiteral("हिन्दी")},
        {QStringLiteral("es"), QStringLiteral("Español")},
        {QStringLiteral("fr"), QStringLiteral("Français")},
        {QStringLiteral("pt"), QStringLiteral("Português")},
        {QStringLiteral("ja"), QStringLiteral("日本語")},
        {QStringLiteral("de"), QStringLiteral("Deutsch")},
        {QStringLiteral("it"), QStringLiteral("Italiano")},
        {QStringLiteral("hu"), QStringLiteral("Magyar")},
    };
    return languages;
}

QStringList targetCodes()
{
    QStringList codes;
    for (const Language &language : targetLanguages())
        codes.append(language.code);
    return codes;
}

QString nativeName(const QString &code)
{
    if (code.isEmpty() || code.compare(sourceLanguage(), Qt::CaseInsensitive) == 0)
        return QStringLiteral("English");
    const QString canonical = resolveLocale(code);
    for (const Language &language : targetLanguages()) {
        if (language.code == canonical)
            return language.nativeName;
    }
    return QStringLiteral("English");
}

QString resolveLocale(const QString &localeName)
{
    const QString name = normalized(localeName);
    if (name.isEmpty())
        return sourceLanguage();

    const QStringList parts = name.split(QLatin1Char('_'));
    const QString language = parts.first().toLower();
    if (language == sourceLanguage())
        return sourceLanguage();

    for (const Language &target : targetLanguages()) {
        if (target.code.compare(name, Qt::CaseInsensitive) == 0)
            return target.code;
    }

    if (language == QLatin1String("zh")) {
        const QString territory = parts.size() > 1 ? parts.at(1).toLower() : QString();
        if (territory.isEmpty() || territory == QLatin1String("cn") ||
            territory == QLatin1String("hans") || territory == QLatin1String("sg"))
            return QStringLiteral("zh_CN");
        return sourceLanguage();
    }

    for (const Language &target : targetLanguages()) {
        if (target.code.section(QLatin1Char('_'), 0, 0).compare(language, Qt::CaseInsensitive) == 0)
            return target.code;
    }
    return sourceLanguage();
}

QString selectedLanguage()
{
    QSettings settings = appSettings();
    const QVariant saved = settings.value(QString::fromLatin1(kSettingsKey));
    if (saved.isValid()) {
        const QString name = normalized(saved.toString());
        if (name.isEmpty())
            return QStringLiteral("hu");
        return resolveLocale(name);
    }
    return QStringLiteral("en");
}

void saveLanguage(const QString &code)
{
    QSettings settings = appSettings();
    settings.setValue(QString::fromLatin1(kSettingsKey), resolveLocale(code));
}

bool installLanguage(const QString &code)
{
    QCoreApplication *application = QCoreApplication::instance();
    if (application) {
        if (g_translator)
            application->removeTranslator(g_translator.get());
        if (g_qtTranslator)
            application->removeTranslator(g_qtTranslator.get());
    }
    g_translator.reset();
    g_qtTranslator.reset();
    g_active = sourceLanguage();
    g_qtBase.clear();

    const QString resolved = resolveLocale(code);
    if (!application)
        return false;

    auto translator = std::make_unique<QTranslator>();
    const QString path = QStringLiteral(":/l10n/%1.qm").arg(resolved);
    if (!translator->load(path))
        return false;

    installQtBase(application, resolved);

    application->installTranslator(translator.get());
    g_translator = std::move(translator);
    g_active = resolved;
    return true;
}

QString activeLanguage() { return g_active; }

QString installedQtBaseLanguage() { return g_qtBase; }

}
