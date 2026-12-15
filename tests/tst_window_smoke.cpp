#include "AppSettings.h"
#include "MainWindow.h"
#include "PaperCatalog.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace pp;

namespace {

QString evidenceDir()
{
#ifdef PRINTYPO_EVIDENCE_DIR
    const QString dir = QStringLiteral(PRINTYPO_EVIDENCE_DIR);
#else
    const QString dir = QDir::currentPath() + QStringLiteral("/build/evidence");
#endif
    QDir().mkpath(dir);
    return dir;
}

const QString kRealPhoto =
    qEnvironmentVariable("PRINTYPO_TEST_PHOTO", QStringLiteral("/tmp/printypo-test-photo.jpg"));

} // namespace

class TestWindowSmoke : public QObject
{
    Q_OBJECT

private slots:
    void windowShowsTheRealPhoto();
    void emptyStateUsesPlainLanguage();
    void landscapePhotoPaperChangesTheSheet();
    void printChoicesReachTheDocument();
    void rememberedChoicesComeBack();
};

void TestWindowSmoke::windowShowsTheRealPhoto()
{
    QVERIFY(QFileInfo::exists(kRealPhoto));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(150);

    const bool invoked = QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                                   Q_ARG(QStringList, QStringList{kRealPhoto}));
    QVERIFY(invoked);
    QTest::qWait(400);

    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 1);

    const QPixmap shot = window.grab();
    QVERIFY(!shot.isNull());
    QVERIFY(shot.save(evidenceDir() + QStringLiteral("/window-slice1.png")));

    const QImage image = shot.toImage();
    QSet<QRgb> colours;
    for (int y = 0; y < image.height(); y += 4) {
        for (int x = 0; x < image.width(); x += 4)
            colours.insert(image.pixel(x, y));
    }
    QVERIFY2(colours.size() > 100,
             qPrintable(QStringLiteral("distinct window colours %1").arg(colours.size())));

    QListWidgetItem *firstItem = window.findChildren<QListWidget *>().first()->item(0);
    QVERIFY(firstItem);
    QVERIFY2(!firstItem->toolTip().isEmpty(), "the thumbnail keeps the file name as a tooltip");
}

void TestWindowSmoke::emptyStateUsesPlainLanguage()
{
    MainWindow window;
    window.show();
    QTest::qWait(100);
    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 0);
    // No technical vocabulary belongs to the starting surface.
    const QString forbidden = QStringLiteral("ICC sRGB P3 DPI PPI CUPS driver profil render");
    const QStringList words = forbidden.split(QLatin1Char(' '));
    for (QWidget *widget : window.findChildren<QWidget *>()) {
        const QString text = widget->property("text").toString() +
                             widget->property("windowTitle").toString() + widget->toolTip();
        for (const QString &word : words) {
            const QRegularExpression expression(
                QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(word)),
                QRegularExpression::CaseInsensitiveOption);
            QVERIFY2(!text.contains(expression),
                     qPrintable(QStringLiteral("technical word '%1' on screen").arg(word)));
        }
    }
}

void TestWindowSmoke::landscapePhotoPaperChangesTheSheet()
{
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    const QList<QComboBox *> combos = window.findChildren<QComboBox *>();
    QVERIFY(combos.size() >= 3);
    QComboBox *paper = combos.at(1);
    QComboBox *orientation = combos.at(2);
    QCOMPARE(paper->currentIndex(), 0);
    int photoIndex = -1;
    for (int i = 0; i < paper->count(); ++i) {
        if (paper->itemText(i).startsWith(QStringLiteral("10 × 15 cm")))
            photoIndex = i;
    }
    QVERIFY2(photoIndex >= 0, "10 × 15 cm paper missing");
    paper->setCurrentIndex(photoIndex);
    orientation->setCurrentIndex(1);
    QTest::qWait(100);

    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{kRealPhoto})));
    QTest::qWait(250);

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(view->pageMm().width() > view->pageMm().height());
    QVERIFY(std::abs(view->pageMm().width() - 150.0) < 0.01);
    QVERIFY(std::abs(view->pageMm().height() - 100.0) < 0.01);

    const QPixmap shot = window.grab();
    QVERIFY(shot.save(evidenceDir() + QStringLiteral("/window-slice3.png")));
}

void TestWindowSmoke::printChoicesReachTheDocument()
{
    MainWindow window;
    window.show();
    QTest::qWait(80);

    QComboBox *quality = nullptr;
    QComboBox *colour = nullptr;
    for (QComboBox *combo : window.findChildren<QComboBox *>()) {
        for (int i = 0; i < combo->count(); ++i) {
            if (combo->itemText(i) == QStringLiteral("Best"))
                quality = combo;
            if (combo->itemText(i) == QStringLiteral("Greyscale"))
                colour = combo;
        }
    }
    QVERIFY(quality);
    QVERIFY(colour);
    // Everyday defaults: best quality and colour.
    QCOMPARE(quality->currentIndex(), 0);
    QCOMPARE(colour->currentIndex(), 0);

    quality->setCurrentIndex(1);
    colour->setCurrentIndex(1);
    QTest::qWait(50);

    const DocumentSnapshot document = window.document();
    QVERIFY(!document.fineQuality);
    QVERIFY(document.recipe.grayscale);
}

void TestWindowSmoke::rememberedChoicesComeBack()
{
    QTemporaryDir profile;
    QVERIFY(profile.isValid());
    const QByteArray oldConfigHome = qgetenv("XDG_CONFIG_HOME");
    const auto restorePaths = qScopeGuard([&] {
        qputenv("XDG_CONFIG_HOME", oldConfigHome);
        qputenv("PRINTYPO_NO_SETTINGS", "1");
    });
    qunsetenv("PRINTYPO_NO_SETTINGS");
    qputenv("XDG_CONFIG_HOME", QFile::encodeName(profile.path()));
    QCoreApplication::setOrganizationName(QStringLiteral("Printypo"));
    QCoreApplication::setApplicationName(QStringLiteral("Printypo"));

    configureSettings();
    const QDir config(profile.filePath(QStringLiteral("sprytnyk.dev/Printypo")));
    const QString legacyPath = config.filePath(QStringLiteral("Printypo.ini"));
    QSettings legacy(legacyPath, QSettings::IniFormat);
    legacy.setValue(QStringLiteral("paper/name"), QStringLiteral("A5"));
    legacy.setValue(QStringLiteral("language"), QStringLiteral("de"));
    legacy.sync();
    QCOMPARE(legacy.status(), QSettings::NoError);

    QSettings organizationSettings(QSettings::IniFormat, QSettings::UserScope,
                                   QCoreApplication::organizationName());
    organizationSettings.setValue(QStringLiteral("language"), QStringLiteral("uk"));
    organizationSettings.sync();
    QCOMPARE(organizationSettings.status(), QSettings::NoError);

    PaperSpec custom;
    custom.name = QStringLiteral("Custom square");
    custom.physicalWidthMm = 150.0;
    custom.physicalHeightMm = 150.0;
    QVERIFY(CustomPaperStore(legacyPath).save(custom).ok());

    QCOMPARE(appSettings().fileName(), config.filePath(QStringLiteral("settings.ini")));
    QVERIFY(appSettings().allKeys().isEmpty());
    QVERIFY(CustomPaperStore().all().isEmpty());
    QVERIFY(!QFileInfo::exists(settingsFilePath()));

    custom.name = QStringLiteral("New square paper");
    QVERIFY(CustomPaperStore().save(custom).ok());
    QCOMPARE(appSettings().value(QStringLiteral("customPapers/1/name")).toString(), custom.name);

    {
        MainWindow window;
        window.show();
        QTest::qWait(80);
        const QList<QComboBox *> combos = window.findChildren<QComboBox *>();
        QVERIFY(combos.size() >= 3);
        QVERIFY(combos.at(1)->currentText().startsWith(QStringLiteral("A4")));
        for (int i = 0; i < combos.at(1)->count(); ++i) {
            if (combos.at(1)->itemText(i).startsWith(QStringLiteral("10 × 15 cm")))
                combos.at(1)->setCurrentIndex(i);
        }
        combos.at(2)->setCurrentIndex(1); // landscape
        QTest::qWait(80);

        Page other;
        other.id = makeId(QStringLiteral("page"));
        other.paper = CustomPaperStore().all().first();
        ApplyLayoutEdit insert;
        insert.newPages.append(other);
        insert.selectPage = 0;
        QVERIFY(window.applySheetEdit(insert).ok());
        QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 1)));
        const DocumentSnapshot before = window.document();
        QCOMPARE(before.currentPage, 1);
        QCOMPARE(before.pages.at(1).paper.name, custom.name);
        QVERIFY(!before.pages.at(1).landscape);

        auto *customPaper = window.findChild<QPushButton *>(QStringLiteral("customPaperButton"));
        QVERIFY(customPaper);
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            const auto close = qScopeGuard([dialog] { dialog->reject(); });
            auto *name = dialog->findChild<QLineEdit *>();
            auto *list = dialog->findChild<QListWidget *>();
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            QVERIFY(name && list && buttons);
            QPushButton *add = nullptr;
            QPushButton *remove = nullptr;
            for (QAbstractButton *button : buttons->buttons()) {
                if (button->text() == QStringLiteral("Add"))
                    add = qobject_cast<QPushButton *>(button);
                if (button->text() == QStringLiteral("Delete"))
                    remove = qobject_cast<QPushButton *>(button);
            }
            QVERIFY(add && remove);

            name->setText(QStringLiteral("Another custom size"));
            add->click();
            QVERIFY(window.document() == before);
            QCOMPARE(list->count(), 2);

            const auto used = list->findItems(custom.name, Qt::MatchStartsWith);
            QCOMPARE(used.size(), 1);
            list->setCurrentItem(used.first());
            remove->click();
            QVERIFY(window.document() == before);
            QCOMPARE(list->count(), 1);
            QCOMPARE(combos.at(1)->currentData().toString(), custom.name);
        });
        customPaper->click();
    }
    {
        MainWindow window;
        window.show();
        QTest::qWait(80);
        const QList<QComboBox *> combos = window.findChildren<QComboBox *>();
        QVERIFY(combos.size() >= 3);
        QVERIFY(combos.at(1)->currentText().startsWith(QStringLiteral("10 × 15 cm")));
        QCOMPARE(combos.at(2)->currentIndex(), 1);
        const DocumentSnapshot document = window.document();
        QCOMPARE(document.pages.first().paper.name, QStringLiteral("10 × 15 cm"));
        QVERIFY(document.pages.first().landscape);
    }
    QCOMPARE(appSettings().value(QStringLiteral("paper/name")).toString(),
             QStringLiteral("10 × 15 cm"));
    QCOMPARE(legacy.value(QStringLiteral("paper/name")).toString(), QStringLiteral("A5"));
    QCOMPARE(legacy.value(QStringLiteral("customPapers/1/name")).toString(),
             QStringLiteral("Custom square"));
}

QTEST_MAIN(TestWindowSmoke)
#include "tst_window_smoke.moc"
