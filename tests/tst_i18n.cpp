#include "AppSettings.h"
#include "MainWindow.h"
#include "Translation.h"

#include <QAction>
#include <QCoreApplication>
#include <QFile>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QSettings>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTranslator>
#include <QXmlStreamReader>
#include <QtTest>

#include <tuple>

using namespace pp;

namespace {

const QString kPrint = QStringLiteral("Print");
const QString kAbout = QStringLiteral("About");

const QString kPages = QStringLiteral("Print %n page");
const QString kPageTooltip = QStringLiteral("%1 · %n photo");

const QString kPhotoIndex = QStringLiteral("Photo %1");

QString translated(const char *context, const QString &source)
{
    return QCoreApplication::translate(context, source.toUtf8().constData());
}

QString translatedWithCount(const char *context, const QString &source, int count)
{
    return QCoreApplication::translate(context, source.toUtf8().constData(), nullptr, count);
}

QString cataloguePath(const QString &code) { return QStringLiteral(":/l10n/%1.qm").arg(code); }

class InstalledCatalogue
{
public:
    explicit InstalledCatalogue(const QString &code)
        : m_loaded(m_translator.load(cataloguePath(code)))
    {
        if (m_loaded)
            QCoreApplication::installTranslator(&m_translator);
    }

    ~InstalledCatalogue()
    {
        if (m_loaded)
            QCoreApplication::removeTranslator(&m_translator);
    }

    InstalledCatalogue(const InstalledCatalogue &) = delete;
    InstalledCatalogue &operator=(const InstalledCatalogue &) = delete;

    bool loaded() const { return m_loaded; }
    bool contains(const QString &source, int count = -1) const
    {
        return !m_translator.translate("Printypo", source.toUtf8().constData(), nullptr, count)
                    .isEmpty();
    }

private:
    QTranslator m_translator;
    bool m_loaded = false;
};

}

class TestI18n : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void translationFileLoads_data();
    void translationFileLoads();
    void sourceMessagesHaveTranslations();
    void languageSettingRoundTrips();
    void retiredLanguageFallsBackToEnglish();
    void englishIsTheDefault();
    void unsupportedLocaleFallsBackToEnglish_data();
    void unsupportedLocaleFallsBackToEnglish();
    void installedTranslatorChangesTheInterface();
    void languageMenuIsInFile();
    void choosingALanguageAppliesImmediately_data();
    void choosingALanguageAppliesImmediately();
    void singularFormIsUsedForOne_data();
    void singularFormIsUsedForOne();
    void pageTooltipKeepsThePaperAndPluralises();
    void everyCatalogueTranslatesCountedMessages_data();
    void everyCatalogueTranslatesCountedMessages();
    void everyCatalogueTranslatesThePhotoIndex_data();
    void everyCatalogueTranslatesThePhotoIndex();
    void everyCatalogueTranslatesTheLayoutMessages_data();
    void everyCatalogueTranslatesTheLayoutMessages();
    void everyCatalogueTranslatesTheSlotUiMessages_data();
    void everyCatalogueTranslatesTheSlotUiMessages();
    void everyCataloguePluralisesTheSlotCounts_data();
    void everyCataloguePluralisesTheSlotCounts();
    void everyCatalogueTranslatesTheSheetToolMessages_data();
    void everyCatalogueTranslatesTheSheetToolMessages();
    void everyCataloguePluralisesTheSheetToolCounts_data();
    void everyCataloguePluralisesTheSheetToolCounts();
    void everyCatalogueDroppedTheClippedBadge_data();
    void everyCatalogueDroppedTheClippedBadge();
    void hungarianInstallsTheQtCatalogue();
    void hungarianCatalogueSubstitutesTheCount();
    void repeatedLanguageSwitchingLeavesTranslatorsUnparented();

private:
    QTemporaryDir m_settingsDir;
};

void TestI18n::initTestCase()
{
    QVERIFY(m_settingsDir.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("PrintypoTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PrintypoTest"));
    appSettings().clear();
}

void TestI18n::translationFileLoads_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::translationFileLoads()
{
    QFETCH(QString, code);

    QTranslator translator;
    const QString path = cataloguePath(code);
    QVERIFY2(translator.load(path), qPrintable(QStringLiteral("cannot load %1").arg(path)));

    for (const QString &source : {kPrint, kAbout}) {
        const QString text = translator.translate("Printypo", source.toUtf8().constData());
        QVERIFY2(!text.isEmpty(),
                 qPrintable(QStringLiteral("%1: empty translation of %2").arg(code, source)));
        QVERIFY2(text != source,
                 qPrintable(QStringLiteral("%1: %2 is still English").arg(code, source)));
    }

    QVERIFY2(translator.translate("Printypo", "Language") != QStringLiteral("Language"),
             qPrintable(QStringLiteral("%1: language menu title missing").arg(code)));
    QVERIFY(translator.translate("Printypo", "&Help") != QStringLiteral("&Help"));
}

void TestI18n::sourceMessagesHaveTranslations()
{
    QFile source(QStringLiteral(PRINTYPO_SOURCE_MESSAGES));
    QVERIFY2(source.open(QIODevice::ReadOnly), qPrintable(source.errorString()));
    QXmlStreamReader xml(&source);
    struct Message {
        QByteArray context;
        QString source;
        QByteArray disambiguation;
        bool counted;
    };
    QList<Message> messages;
    QByteArray context;
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement)
            continue;
        if (xml.name() == QLatin1String("name"))
            context = xml.readElementText().toUtf8();
        if (xml.name() != QLatin1String("message"))
            continue;

        const bool counted =
            xml.attributes().value(QLatin1String("numerus")) == QLatin1String("yes");
        Message message{context, {}, {}, counted};
        while (xml.readNextStartElement()) {
            if (xml.name() == QLatin1String("source"))
                message.source = xml.readElementText();
            else if (xml.name() == QLatin1String("comment"))
                message.disambiguation = xml.readElementText().toUtf8();
            else
                xml.skipCurrentElement();
        }
        messages.append(message);
    }
    QVERIFY2(!xml.hasError(), qPrintable(xml.errorString()));
    QVERIFY2(messages.size() > 300,
             qPrintable(QStringLiteral("only %1 source messages extracted").arg(messages.size())));

    const QSet<QString> existingUntranslatedPaperLabels{
        QStringLiteral("Automatic selection"),
        QStringLiteral("Generic photo paper"),
        QStringLiteral("Glossy Photo Paper (GP-501)"),
        QStringLiteral("Hagaki"),
        QStringLiteral("Hagaki (A)"),
        QStringLiteral("Hagaki K"),
        QStringLiteral("Hagaki K (A)"),
        QStringLiteral("Ink Jet Hagaki"),
        QStringLiteral("Ink Jet Hagaki (A)"),
        QStringLiteral("Photo Paper Plus Glossy II (PP-201)"),
        QStringLiteral("Plain paper"),
        QStringLiteral("Square (%1)"),
    };

    const QRegularExpression placeholders(QStringLiteral("%n|%L?[0-9]+"));
    const auto placeholderSet = [&placeholders](const QString &text) {
        QSet<QString> found;
        auto matches = placeholders.globalMatch(text);
        while (matches.hasNext())
            found.insert(matches.next().captured());
        return found;
    };
    QStringList codes = i18n::targetCodes();
    codes.prepend(QStringLiteral("en"));
    for (const QString &code : codes) {
        QTranslator translator;
        QVERIFY2(translator.load(cataloguePath(code)), qPrintable(code));
        for (const Message &message : messages) {
            const auto &[context, key, disambiguation, counted] = message;
            const QByteArray sourceText = key.toUtf8();
            const QList<int> counts = counted ? QList<int>{0, 1, 2, 5, 21} : QList<int>{-1};
            for (int count : counts) {
                const QString translated = translator.translate(
                    context.constData(), sourceText.constData(), disambiguation.constData(), count);
                const QString where = QStringLiteral("%1: %2 (count %3)").arg(code, key).arg(count);
                if (code == QLatin1String("en") && !counted) {
                    QVERIFY2(translated.isEmpty(), qPrintable(where));
                    continue;
                }
                if (translated.isEmpty() && !counted && context == "Printypo" &&
                    disambiguation.isEmpty() && existingUntranslatedPaperLabels.contains(key))
                    continue;
                QVERIFY2(!translated.isEmpty(), qPrintable(where));
                QVERIFY2(placeholderSet(translated) == placeholderSet(key), qPrintable(where));
            }
        }
    }
}

void TestI18n::languageSettingRoundTrips()
{
    i18n::saveLanguage(QStringLiteral("de"));
    QCOMPARE(i18n::selectedLanguage(), QStringLiteral("de"));
    QCOMPARE(appSettings().value(QStringLiteral("language")).toString(), QStringLiteral("de"));

    i18n::saveLanguage(QStringLiteral("zh_CN"));
    QCOMPARE(i18n::selectedLanguage(), QStringLiteral("zh_CN"));

    i18n::saveLanguage(QStringLiteral("hu"));
    QCOMPARE(i18n::selectedLanguage(), QStringLiteral("hu"));
    QCOMPARE(appSettings().value(QStringLiteral("language")).toString(), QStringLiteral("hu"));

    appSettings().remove(QStringLiteral("language"));
    QVERIFY(!appSettings().contains(QStringLiteral("language")));
    appSettings().setValue(QStringLiteral("language"), QString());
    QCOMPARE(i18n::selectedLanguage(), QStringLiteral("hu"));
    appSettings().remove(QStringLiteral("language"));
}

void TestI18n::englishIsTheDefault()
{
    appSettings().remove(QStringLiteral("language"));
    QCOMPARE(i18n::selectedLanguage(), QStringLiteral("en"));
    QCOMPARE(i18n::resolveLocale(QStringLiteral("ko_KR")), QStringLiteral("en"));
}

void TestI18n::retiredLanguageFallsBackToEnglish()
{
    appSettings().setValue(QStringLiteral("language"), QStringLiteral("ru"));
    QCOMPARE(i18n::selectedLanguage(), QStringLiteral("en"));
    QVERIFY(!QTranslator().load(cataloguePath(QStringLiteral("ru"))));
    appSettings().remove(QStringLiteral("language"));

    const InstalledCatalogue ukrainian(QStringLiteral("uk"));
    QVERIFY(ukrainian.loaded());
}

void TestI18n::unsupportedLocaleFallsBackToEnglish_data()
{
    QTest::addColumn<QString>("locale");
    QTest::addColumn<QString>("expected");

    QTest::newRow("korean") << QStringLiteral("ko_KR") << QStringLiteral("en");
    QTest::newRow("hungarian") << QStringLiteral("hu_HU") << QStringLiteral("hu");
    QTest::newRow("traditional chinese") << QStringLiteral("zh_TW") << QStringLiteral("en");
    QTest::newRow("empty") << QString() << QStringLiteral("en");
    QTest::newRow("german plain") << QStringLiteral("de") << QStringLiteral("de");
    QTest::newRow("austrian") << QStringLiteral("de_AT") << QStringLiteral("de");
    QTest::newRow("brazilian") << QStringLiteral("pt_BR") << QStringLiteral("pt");
    QTest::newRow("simplified chinese") << QStringLiteral("zh_CN") << QStringLiteral("zh_CN");
    QTest::newRow("chinese hans") << QStringLiteral("zh_Hans") << QStringLiteral("zh_CN");
    QTest::newRow("english uk") << QStringLiteral("en_GB") << QStringLiteral("en");
    QTest::newRow("ukrainian") << QStringLiteral("uk_UA") << QStringLiteral("uk");
    QTest::newRow("russian") << QStringLiteral("ru_RU") << QStringLiteral("en");
}

void TestI18n::unsupportedLocaleFallsBackToEnglish()
{
    QFETCH(QString, locale);
    QFETCH(QString, expected);
    QCOMPARE(i18n::resolveLocale(locale), expected);

    QVERIFY(i18n::installLanguage(locale));
    QCOMPARE(i18n::activeLanguage(), expected);
    if (expected == QStringLiteral("en"))
        QCOMPARE(translated("Printypo", kPrint), kPrint);
    i18n::installLanguage(QString());
    QCOMPARE(i18n::activeLanguage(), QStringLiteral("en"));
    QCOMPARE(translated("Printypo", kPrint), kPrint);
}

void TestI18n::installedTranslatorChangesTheInterface()
{
    QVERIFY(i18n::installLanguage(QStringLiteral("de")));
    QCOMPARE(i18n::activeLanguage(), QStringLiteral("de"));
    QCOMPARE(translated("Printypo", kPrint), QStringLiteral("Drucken"));
    QCOMPARE(translated("Printypo", kAbout), QStringLiteral("Über"));

    QVERIFY(i18n::installLanguage(QStringLiteral("ja")));
    QCOMPARE(i18n::activeLanguage(), QStringLiteral("ja"));
    QVERIFY(translated("Printypo", kPrint) != kPrint);
    QVERIFY(translated("Printypo", kAbout) != kAbout);

    QVERIFY(i18n::installLanguage(QString()));
    QCOMPARE(i18n::activeLanguage(), QStringLiteral("en"));
    QCOMPARE(translated("Printypo", kPrint), kPrint);
}

void TestI18n::languageMenuIsInFile()
{
    appSettings().remove(QStringLiteral("language"));
    MainWindow window;
    window.show();
    QTest::qWait(50);

    QMenu *languageMenu = window.findChild<QMenu *>(QStringLiteral("languageMenu"));
    QVERIFY2(languageMenu, "the Nyelv menu is missing");
    QVERIFY(!window.menuBar()->actions().contains(languageMenu->menuAction()));
    QVERIFY(window.menuBar()->actions().first()->menu()->actions().contains(
        languageMenu->menuAction()));

    QMenu *helpMenu = nullptr;
    for (QAction *action : window.menuBar()->actions()) {
        if (action->menu() && action->menu()->objectName() == QStringLiteral("helpMenu"))
            helpMenu = action->menu();
    }
    QVERIFY2(helpMenu, "the Help menu is missing");
    QVERIFY(!helpMenu->actions().contains(languageMenu->menuAction()));

    const QList<QAction *> languages = languageMenu->actions();
    QCOMPARE(languages.size(), i18n::targetCodes().size() + 1);
    QCOMPARE(languages.first()->text(), QStringLiteral("English"));
    QCOMPARE(languages.at(1)->text(), QStringLiteral("Українська"));
    QCOMPARE(languages.last()->text(), QStringLiteral("Magyar"));

    int checked = 0;
    QString checkedCode;
    for (QAction *action : languages) {
        if (!action->isChecked())
            continue;
        ++checked;
        checkedCode = action->data().toString();
    }
    QCOMPARE(checked, 1);
    QCOMPARE(i18n::resolveLocale(checkedCode), i18n::selectedLanguage());
}

void TestI18n::choosingALanguageAppliesImmediately_data()
{
    QTest::addColumn<bool>("maximized");
    QTest::addColumn<QFont>("font");
    QTest::newRow("maximized") << true << QApplication::font();
    QTest::newRow("windowed") << false << QApplication::font();
    QTest::newRow("windowed-dejavu") << false << QFont(QStringLiteral("DejaVu Sans"), 9);
}

void TestI18n::choosingALanguageAppliesImmediately()
{
    QFETCH(bool, maximized);
    QFETCH(QFont, font);
    const QFont originalFont = QApplication::font();
    const auto restoreFont = qScopeGuard([&] { QApplication::setFont(originalFont); });
    QApplication::setFont(font);
    appSettings().remove(QStringLiteral("language"));
    QVERIFY(i18n::installLanguage(QString()));
    const auto restoreLanguage = qScopeGuard([] {
        i18n::installLanguage(QString());
        appSettings().remove(QStringLiteral("language"));
    });
    MainWindow window;
    window.setGeometry(35, 45, 750, 735);
    if (maximized)
        window.showMaximized();
    else
        window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QCOMPARE(window.isMaximized(), maximized);
    const QRect geometry = window.geometry();
    const QRect normalGeometry = window.normalGeometry();

    QMenu *languageMenu = window.findChild<QMenu *>(QStringLiteral("languageMenu"));
    QVERIFY(languageMenu);
    QAction *german = nullptr;
    for (QAction *action : languageMenu->actions()) {
        if (action->text() == QStringLiteral("Deutsch")) {
            german = action;
            break;
        }
    }
    QVERIFY2(german, "Deutsch is missing from the language menu");

    const QString warning = QStringLiteral("Check the printer.");
    window.statusBar()->showMessage(warning);
    german->trigger();

    const QPushButton *printButton = nullptr;
    QVERIFY(QTest::qWaitFor([&] {
        printButton = window.findChild<QPushButton *>(QStringLiteral("printButton"));
        return printButton && printButton->isVisible() &&
               printButton->text() == QStringLiteral("Drucken");
    }));

    QCOMPARE(i18n::selectedLanguage(), QStringLiteral("de"));
    QCOMPARE(appSettings().value(QStringLiteral("language")).toString(), QStringLiteral("de"));
    QVERIFY(window.isVisible());
    QCOMPARE(window.isMaximized(), maximized);
    QCOMPARE(window.geometry(), geometry);
    QCOMPARE(window.normalGeometry(), normalGeometry);

    const QRect printButtonRect(printButton->mapTo(&window, QPoint()), printButton->size());
    QVERIFY(window.rect().contains(printButtonRect));

    const auto *statusMessage = window.findChild<QLabel *>(QStringLiteral("statusMessage"));
    QVERIFY(statusMessage);
    QCOMPARE(window.statusBar()->currentMessage(), warning);
    QCOMPARE(statusMessage->text(), warning);
    QVERIFY(statusMessage->isVisible());

    const QString nextStatus = QStringLiteral("Drucker nicht verfügbar.");
    window.statusBar()->showMessage(nextStatus);
    QCOMPARE(statusMessage->text(), nextStatus);
    QVERIFY(statusMessage->isVisible());
    window.statusBar()->clearMessage();
    QVERIFY(!statusMessage->isVisible());

    bool helpTranslated = false;
    bool languageTranslated = false;
    for (QAction *action : window.menuBar()->actions()) {
        if (action->text() == QStringLiteral("&Hilfe"))
            helpTranslated = true;
        if (action->menu()) {
            for (QAction *child : action->menu()->actions())
                languageTranslated |= child->text() == QStringLiteral("Sprache");
        }
    }
    QVERIFY2(helpTranslated, "Expected the Help menu to read &Hilfe");
    QVERIFY2(languageTranslated, "Expected the Language menu to read Sprache");

    QMenu *rebuilt = window.findChild<QMenu *>(QStringLiteral("languageMenu"));
    QVERIFY(rebuilt);
    int checked = 0;
    for (QAction *action : rebuilt->actions())
        checked += action->isChecked() ? 1 : 0;
    QCOMPARE(checked, 1);
    QVERIFY2(!window.document().pages.isEmpty(), "Switching languages left the document empty");
}

void TestI18n::singularFormIsUsedForOne_data()
{
    QTest::addColumn<QString>("code");
    QTest::addColumn<QString>("singular");
    QTest::addColumn<QString>("plural");

    QTest::newRow("en") << QStringLiteral("en") << QStringLiteral("Print 1 page")
                        << QStringLiteral("Print 2 pages");
    QTest::newRow("de") << QStringLiteral("de") << QStringLiteral("1 Seite drucken")
                        << QStringLiteral("2 Seiten drucken");
}

void TestI18n::singularFormIsUsedForOne()
{
    QFETCH(QString, code);
    QFETCH(QString, singular);
    QFETCH(QString, plural);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    QCOMPARE(translatedWithCount("Printypo", kPages, 1), singular);
    QCOMPARE(translatedWithCount("Printypo", kPages, 2), plural);
    QVERIFY(translatedWithCount("Printypo", kPages, 11) != singular);
}

void TestI18n::pageTooltipKeepsThePaperAndPluralises()
{
    for (const auto &[code, one, two] :
         {std::tuple<QString, QString, QString>{QStringLiteral("en"),
                                                QStringLiteral("A4 · 1 photo"),
                                                QStringLiteral("A4 · 2 photos")},
          std::tuple<QString, QString, QString>{QStringLiteral("de"), QStringLiteral("A4 · 1 Foto"),
                                                QStringLiteral("A4 · 2 Fotos")}}) {
        InstalledCatalogue catalogue(code);
        QVERIFY2(catalogue.loaded(), qPrintable(code));
        const QString singular =
            QCoreApplication::translate("Printypo", kPageTooltip.toUtf8().constData(), nullptr, 1)
                .arg(QStringLiteral("A4"));
        const QString plural =
            QCoreApplication::translate("Printypo", kPageTooltip.toUtf8().constData(), nullptr, 2)
                .arg(QStringLiteral("A4"));
        QCOMPARE(singular, one);
        QCOMPARE(plural, two);
    }
}

void TestI18n::everyCatalogueTranslatesCountedMessages_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCatalogueTranslatesCountedMessages()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    for (const QString &source : {kPages, kPageTooltip}) {
        for (const int count : {1, 2, 5, 22}) {
            const QString text = translatedWithCount("Printypo", source, count);
            const QString where =
                QStringLiteral("%1, count %2, %3").arg(code).arg(count).arg(source);
            QVERIFY2(!text.isEmpty(), qPrintable(where + QStringLiteral(": empty")));
            QVERIFY2(catalogue.contains(source, count),
                     qPrintable(where + QStringLiteral(": catalogue entry is missing")));
            const QString withoutPaper = QString(text).replace(QStringLiteral("%1"), QString());
            QVERIFY2(withoutPaper.contains(QString::number(count)),
                     qPrintable(where + QStringLiteral(": the count is missing")));
            QCOMPARE(text.contains(QStringLiteral("%1")), source.contains(QStringLiteral("%1")));
        }
    }
}

void TestI18n::everyCatalogueTranslatesThePhotoIndex_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCatalogueTranslatesThePhotoIndex()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    const QString text = translated("Printypo", kPhotoIndex).arg(4);
    const QString where = QStringLiteral("%1: %2").arg(code, kPhotoIndex);
    QVERIFY2(!text.isEmpty(), qPrintable(where + QStringLiteral(" is empty")));
    QVERIFY2(catalogue.contains(kPhotoIndex),
             qPrintable(where + QStringLiteral(" is missing from the catalogue")));
    QVERIFY2(text.contains(QLatin1Char('4')),
             qPrintable(where + QStringLiteral(" lost the index")));
    QVERIFY2(!text.contains(QStringLiteral("%1")),
             qPrintable(where + QStringLiteral(" left the %1 placeholder in the text")));
}

void TestI18n::everyCatalogueTranslatesTheLayoutMessages_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCatalogueTranslatesTheLayoutMessages()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    for (const QString &source : {
             QStringLiteral("A template must have exactly one slot for every photo."),
             QStringLiteral("One of the template's slots is invalid."),
             QStringLiteral("This page does not have a layout yet."),
             QStringLiteral("This page already uses a different layout."),
             QStringLiteral("That slot no longer exists."),
             QStringLiteral("A photo on this page cannot be found."),
             QStringLiteral("The photo has no source file."),
             QStringLiteral("The layout cannot be built on this page."),
             QStringLiteral("A slot identifier is empty or repeated."),
             QStringLiteral("A slot falls outside the page."),
             QStringLiteral("A photo refers to a slot that does not exist."),
             QStringLiteral("Two photos cannot occupy the same slot."),
             QStringLiteral("The margin, gap or corner radius value is invalid."),
         }) {
        const QString text = translated("Printypo", source);
        const QString where = QStringLiteral("%1: %2").arg(code, source);
        QVERIFY2(!text.isEmpty(), qPrintable(where + QStringLiteral(" is empty")));
        QVERIFY2(catalogue.contains(source),
                 qPrintable(where + QStringLiteral(" is missing from the catalogue")));
    }
}

void TestI18n::everyCatalogueTranslatesTheSlotUiMessages_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCatalogueTranslatesTheSlotUiMessages()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    for (const QString &source : {
             QStringLiteral("Drag a photo here"),
             QStringLiteral("Insert photo"),
             QStringLiteral("Move photo"),
             QStringLiteral("Swap photos"),
             QStringLiteral("Detach photo"),
             QStringLiteral("Clear cell"),
             QStringLiteral("Current layout: %1"),
             QStringLiteral("Current layout"),
             QStringLiteral("This layout is already on the page."),
             QStringLiteral("Replace"),
             QStringLiteral("Layout"),
             QStringLiteral("Photo"),
             QStringLiteral("Settings"),
             QStringLiteral("An empty section is a cut-out on the page; a photo goes here."),
             QStringLiteral("Custom layout"),
             QStringLiteral("Outer margin"),
             QStringLiteral("Automatic"),
             QStringLiteral("Gap between photos"),
             QStringLiteral(
                 "The outer margin is the space between the paper edge and the photos. The gap is "
                 "between photos. Auto matches the outer margin, and 0 mm makes the photos touch."),
             QStringLiteral("Add cell"),
             QStringLiteral("Delete cell"),
             QStringLiteral("Dissolve layout"),
             QStringLiteral("Templates"),
             QStringLiteral("Status"),
             QStringLiteral("Empty"),
             QStringLiteral("Occupied"),
             QStringLiteral("Clipping"),
             QStringLiteral("Layout: %1"),
             QStringLiteral("The photos stay where they are."),
             QStringLiteral("The other cells stay where they are."),
             QStringLiteral("The photo stays on the page as a free photo. The other cells stay "
                            "where they are."),
             QStringLiteral("The layout is gone."),
             QStringLiteral("The layout is gone and the photo stays on the page."),
             QStringLiteral(
                 "The layout goes away and the photos stay where they are as free photos."),
             QStringLiteral("Set margin"),
             QStringLiteral("Set gap"),
             QStringLiteral("Photo rotation"),
             QStringLiteral("Put the photo back"),
             QStringLiteral("Fits the photo back onto its place."),
             QStringLiteral("Part of the photo is clipped."),
             QStringLiteral("Part of the photo is outside the section."),
             QStringLiteral("The whole photo is inside the section."),
             QStringLiteral("There is no photo in the section."),
             QStringLiteral("Unused photo %1: %2"),
             QStringLiteral("Remove from library"),
             QStringLiteral("The library is full. Remove a photo from the list first."),
             QStringLiteral("Return photo to its cell"),
             QStringLiteral("Take the photo off the page"),
             QStringLiteral("Remove photo from library"),
             QStringLiteral("Drag to reposition. Scroll to zoom."),
             QStringLiteral("Photo zoom"),
             QStringLiteral("90° left"),
             QStringLiteral("90° right"),
             QStringLiteral("Reset"),
             QStringLiteral("Resets the photo's brightness, zoom, position and rotation."),
         }) {
        const QString text = translated("Printypo", source);
        const QString where = QStringLiteral("%1: %2").arg(code, source);
        QVERIFY2(!text.isEmpty(), qPrintable(where + QStringLiteral(" is empty")));
        QVERIFY2(catalogue.contains(source),
                 qPrintable(where + QStringLiteral(" is missing from the catalogue")));
    }
}

void TestI18n::everyCataloguePluralisesTheSlotCounts_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCataloguePluralisesTheSlotCounts()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    for (const QString &source :
         {QStringLiteral("%n empty cell remains."), QStringLiteral("%n photo stays free."),
          QStringLiteral("%n cell")}) {
        for (const int count : {1, 2, 5}) {
            const QString text = translatedWithCount("Printypo", source, count);
            const QString where =
                QStringLiteral("%1, count %2, %3").arg(code).arg(count).arg(source);
            QVERIFY2(!text.isEmpty(), qPrintable(where + QStringLiteral(": empty")));
            QVERIFY2(catalogue.contains(source, count),
                     qPrintable(where + QStringLiteral(": catalogue entry is missing")));
            QVERIFY2(text.contains(QString::number(count)),
                     qPrintable(where + QStringLiteral(": the count is missing")));
            QVERIFY2(!text.contains(QStringLiteral("%n")),
                     qPrintable(where + QStringLiteral(": %n was left in the text")));
        }
        const bool hasPluralForms = code != QStringLiteral("ja") &&
                                    code != QStringLiteral("zh_CN") && code != QStringLiteral("hu");
        if (hasPluralForms) {
            QVERIFY2(
                translatedWithCount("Printypo", source, 1) !=
                    translatedWithCount("Printypo", source, 2),
                qPrintable(QStringLiteral("%1: %2 has no numerus difference").arg(code, source)));
        }
    }
}

void TestI18n::everyCatalogueTranslatesTheSheetToolMessages_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCatalogueTranslatesTheSheetToolMessages()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    for (const QString &source : {
             QStringLiteral("Print multiple copies"),
             QStringLiteral("Arrange photos"),
             QStringLiteral("Preview"),
             QStringLiteral("The same photo many times, in a straight grid."),
             QStringLiteral("Photo: %1"),
             QStringLiteral("Select a photo to duplicate."),
             QStringLiteral("Size"),
             QStringLiteral("Custom size"),
             QStringLiteral("Swap width and height"),
             QStringLiteral("Minimum margin"),
             QStringLiteral("Count"),
             QStringLiteral("As many as fit"),
             QStringLiteral("Cut guides"),
             QStringLiteral("None"),
             QStringLiteral("Placement"),
             QStringLiteral("On the current page"),
             QStringLiteral("On a new page"),
             QStringLiteral("On new pages"),
             QStringLiteral("Summary"),
             QStringLiteral("Create"),
             QStringLiteral("Into a grid"),
             QStringLiteral("Equalise gaps"),
             QStringLiteral("Columns"),
             QStringLiteral("Show the whole photo"),
             QStringLiteral("Automatic"),
             QStringLiteral("Side by side"),
             QStringLiteral("One below the other"),
             QStringLiteral("Direction"),
             QStringLiteral("Arrange"),
             QStringLiteral("Duplicate…"),
             QStringLiteral("Page"),
             QStringLiteral("Arrange photos…"),
             QStringLiteral("Replace photos"),
             QStringLiteral("Cut guides on the print"),
             QStringLiteral("The edges of the selected photo will be cropped."),
             QStringLiteral("Centre on page"),
             QStringLiteral("This page has a layout. Remove the layout to arrange the photos."),
             QStringLiteral("The preview is approximate"),
             QStringLiteral("The photos leave %1 mm on each side and %2 mm above and below."),
             QStringLiteral("The photos leave %1 mm on the left, %2 mm on the right, "
                            "%3 mm above and %4 mm below."),
             QStringLiteral("The shaded area shows the minimum margin. Centering the copies "
                            "can leave wider margins."),
             QStringLiteral("Cut guides will be printed on these pages: %1. Continue?"),
             QStringLiteral("The gap became %1 mm so the photos fit."),
             QStringLiteral("The selected photo cannot be read."),
             QStringLiteral("Swap size"),
             QStringLiteral("It also appears on the print; the cut runs along the line's centre, "
                            "and printing asks for confirmation."),
             QStringLiteral("There is no cut guide on screen or on the print."),
             QStringLiteral("The page's cut guide setting changes too: %1."),
             QStringLiteral("The grid crops more than half of some photos. Select \"Show the whole "
                            "photo\" or \"Equalise gaps\"."),
             QStringLiteral("The copies print at exactly the chosen size, with no enlargement."),
             QStringLiteral("At most %1 copies go on one sheet."),
             QStringLiteral("Page %1 of %2"),
             QStringLiteral("Previous page"),
             QStringLiteral("Next page"),
             QStringLiteral("Warning"),
             QStringLiteral("Borderless printing"),
             QStringLiteral("Off"),
             QStringLiteral("On"),
             QStringLiteral("The pages differ in borderless printing. Make them the same."),
         }) {
        const QString text = translated("Printypo", source);
        const QString where = QStringLiteral("%1: %2").arg(code, source);
        QVERIFY2(!text.isEmpty(), qPrintable(where + QStringLiteral(" is empty")));
        QVERIFY2(catalogue.contains(source),
                 qPrintable(where + QStringLiteral(" is missing from the catalogue")));
    }
}

void TestI18n::everyCataloguePluralisesTheSheetToolCounts_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCataloguePluralisesTheSheetToolCounts()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    for (const QString &source : {
             QStringLiteral("%n copy fits on one sheet."),
             QStringLiteral("Goes on %n sheet."),
             QStringLiteral("Replaces %n photo"),
             QStringLiteral("%n photo in a %1 × %2 grid. Each cell is %3 × %4 mm."),
             QStringLiteral("%n photo, %1 mm gap. The margin is %2 mm."),
             QStringLiteral("There is %n photo on the page. The copies will take its place. One "
                            "step, undoable."),
             QStringLiteral("Create (%n page)"),
         }) {
        for (const int count : {1, 2, 5}) {
            const QString text = translatedWithCount("Printypo", source, count);
            const QString where =
                QStringLiteral("%1, count %2, %3").arg(code).arg(count).arg(source);
            QVERIFY2(!text.isEmpty(), qPrintable(where + QStringLiteral(": empty")));
            QVERIFY2(catalogue.contains(source, count),
                     qPrintable(where + QStringLiteral(": catalogue entry is missing")));
            QVERIFY2(text.contains(QString::number(count)),
                     qPrintable(where + QStringLiteral(": the count is missing")));
            QVERIFY2(!text.contains(QStringLiteral("%n")),
                     qPrintable(where + QStringLiteral(": %n was left in the text")));
            QCOMPARE(text.contains(QStringLiteral("%1")), source.contains(QStringLiteral("%1")));
        }
        const bool hasPluralForms = code != QStringLiteral("ja") &&
                                    code != QStringLiteral("zh_CN") && code != QStringLiteral("hu");
        if (hasPluralForms) {
            QVERIFY2(
                translatedWithCount("Printypo", source, 1) !=
                    translatedWithCount("Printypo", source, 2),
                qPrintable(QStringLiteral("%1: %2 has no numerus difference").arg(code, source)));
        }
    }
}

void TestI18n::everyCatalogueDroppedTheClippedBadge_data()
{
    QTest::addColumn<QString>("code");
    for (const QString &code : i18n::targetCodes())
        QTest::newRow(qPrintable(code)) << code;
}

void TestI18n::everyCatalogueDroppedTheClippedBadge()
{
    QFETCH(QString, code);

    InstalledCatalogue catalogue(code);
    QVERIFY2(catalogue.loaded(), qPrintable(code));

    QCOMPARE(translated("Printypo", QStringLiteral("Levágva")), QStringLiteral("Levágva"));
    QVERIFY(translated("Printypo", QStringLiteral("Part of the photo is clipped.")) !=
            QStringLiteral("Part of the photo is clipped."));
}

void TestI18n::hungarianInstallsTheQtCatalogue()
{
    QVERIFY(i18n::installLanguage(QStringLiteral("hu")));
    QCOMPARE(i18n::activeLanguage(), QStringLiteral("hu"));
    if (i18n::installedQtBaseLanguage().isEmpty())
        QSKIP("this system ships no qtbase_hu catalogue");
    QCOMPARE(i18n::installedQtBaseLanguage(), QStringLiteral("hu"));
    QCOMPARE(QCoreApplication::translate("QPlatformTheme", "&Yes"), QStringLiteral("&Igen"));
    QCOMPARE(QCoreApplication::translate("QPlatformTheme", "&No"), QStringLiteral("&Nem"));
    QVERIFY2(QCoreApplication::translate("QColorDialog", "Select Color") !=
                 QStringLiteral("Select Color"),
             "the colour picker is still English in Hungarian");
    QVERIFY2(QCoreApplication::translate("QColorDialog", "A&lpha channel:") !=
                 QStringLiteral("A&lpha channel:"),
             "the colour picker's alpha control is still English in Hungarian");

    QVERIFY(i18n::installLanguage(QStringLiteral("de")));
    QVERIFY(i18n::installedQtBaseLanguage() != QStringLiteral("hu"));
    QVERIFY(i18n::installLanguage(QStringLiteral("hu")));
    QCOMPARE(i18n::installedQtBaseLanguage(), QStringLiteral("hu"));
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
}

void TestI18n::hungarianCatalogueSubstitutesTheCount()
{
    QVERIFY(i18n::installLanguage(QStringLiteral("hu")));
    QCOMPARE(translatedWithCount("Printypo", kPages, 1), QStringLiteral("1 oldal nyomtatása"));
    QCOMPARE(translatedWithCount("Printypo", kPages, 2), QStringLiteral("2 oldal nyomtatása"));
    QCOMPARE(translated("Printypo", kPhotoIndex).arg(3), QStringLiteral("3. fotó"));
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
}

void TestI18n::repeatedLanguageSwitchingLeavesTranslatorsUnparented()
{
    QSet<QTranslator *> baseline;
    for (QTranslator *translator : QCoreApplication::instance()->findChildren<QTranslator *>())
        baseline.insert(translator);
    const auto parented = [&baseline] {
        for (QTranslator *translator :
             QCoreApplication::instance()->findChildren<QTranslator *>()) {
            if (!baseline.contains(translator))
                return true;
        }
        return false;
    };
    for (int round = 0; round < 3; ++round) {
        QVERIFY(i18n::installLanguage(QStringLiteral("de")));
        QCOMPARE(translated("Printypo", kPrint), QStringLiteral("Drucken"));
        QVERIFY2(!parented(), "a translator is parented to the application");
        QVERIFY(i18n::installLanguage(QStringLiteral("zh_CN")));
        QVERIFY(translated("Printypo", kPrint) != kPrint);
        QVERIFY2(!parented(), "a translator is parented to the application");
        QVERIFY(i18n::installLanguage(QString()));
        QCOMPARE(translated("Printypo", kPrint), kPrint);
        QVERIFY2(!parented(), "a translator is parented to the application");
    }
}

QTEST_MAIN(TestI18n)
#include "tst_i18n.moc"
