#include "PaperCatalog.h"
#include "PrintTicket.h"

#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

#include <limits>

using namespace pp;

namespace {

QStringList paperNames(const QList<PaperSpec> &papers)
{
    QStringList names;
    for (const PaperSpec &paper : papers)
        names.append(paper.name);
    return names;
}

}

class TestPaperCatalog : public QObject
{
    Q_OBJECT

private slots:
    void defaultPaperSizes();
    void paperLabelsUseExpectedUnits();
    void printerFormatsHaveReadableLabels();
    void fixedPhotoSizesAreRecognised();
    void customPapersSurviveARestart();
    void customPaperWithTheSameNameIsReplaced();
    void customPaperKeepsEveryField();
    void namesAreTrimmedOnSave();
    void removingAnUnknownPaperFails();
    void storedPapersAreAlwaysCustom();
    void damagedPaperFileIsNotOverwritten();
    void unparsablePaperFileKeepsItsReadablePaper();
    void corruptPaperEntryIsNotDropped();
    void truncatedArrayCountIsNotTrusted();
    void nonCanonicalArrayIndexIsRejected();
    void nonFiniteOffsetsAreRejected();
    void nonFiniteSizesAreRejected();
    void settingsFailureIsNotSticky();
    void aConcurrentWriterIsRefused();
    void paperSizeComparisonAllowsRounding();
    void photoPaperChecksTheTypeAtBothSizes();
    void canonIppPaperLabels();
    void automaticAndLegacyMediaStillCheckTheSize();
};

void TestPaperCatalog::defaultPaperSizes()
{
    const QList<PaperSpec> papers = defaultPapers();
    QCOMPARE(papers.size(), 7);
    QCOMPARE(paperNames(papers),
             QStringList({QStringLiteral("A4"), QStringLiteral("A5"), QStringLiteral("A6"),
                          QStringLiteral("9 × 13 cm"), QStringLiteral("10 × 15 cm"),
                          QStringLiteral("10,16 × 15,24 cm"), QStringLiteral("13 × 18 cm")}));

    QCOMPARE(papers.at(0).type, PaperType::Plain);
    QVERIFY(!papers.at(0).isPhotoPaper());
    QCOMPARE(papers.at(1).sheetWidthMm, 148.0);
    QCOMPARE(papers.at(1).sheetHeightMm, 210.0);
    QCOMPARE(papers.at(2).sheetWidthMm, 105.0);
    QCOMPARE(papers.at(2).sheetHeightMm, 148.0);

    const PaperSpec &nine = papers.at(3);
    QCOMPARE(nine.sheetWidthMm, 88.9);
    QCOMPARE(nine.sheetHeightMm, 127.0);
    QCOMPARE(nine.driverPageWidthMm, 88.9);
    QCOMPARE(nine.driverPageHeightMm, 127.0);

    const PaperSpec &ten = papers.at(4);
    QCOMPARE(ten.sheetWidthMm, 100.0);
    QCOMPARE(ten.sheetHeightMm, 150.0);
    QCOMPARE(ten.driverPageWidthMm, 101.6);
    QCOMPARE(ten.driverPageHeightMm, 152.4);

    const PaperSpec &fourBySix = papers.at(5);
    QCOMPARE(fourBySix.sheetWidthMm, 101.6);
    QCOMPARE(fourBySix.sheetHeightMm, 152.4);
    QCOMPARE(fourBySix.driverPageWidthMm, 101.6);
    QCOMPARE(fourBySix.driverPageHeightMm, 152.4);

    const PaperSpec &thirteen = papers.at(6);
    QCOMPARE(thirteen.sheetWidthMm, 127.0);
    QCOMPARE(thirteen.sheetHeightMm, 177.8);

    for (const PaperSpec &photo : {nine, ten, fourBySix, thirteen}) {
        QCOMPARE(photo.type, PaperType::Glossy);
        QVERIFY(photo.isPhotoPaper());
        QVERIFY(!photo.custom);
    }
}

void TestPaperCatalog::paperLabelsUseExpectedUnits()
{
    const QList<PaperSpec> papers = defaultPapers();
    QCOMPARE(paperLabel(papers.at(0)), QStringLiteral("A4 (21 × 29,7 cm)"));
    QCOMPARE(paperLabel(papers.at(1)), QStringLiteral("A5 (14,8 × 21 cm)"));
    QCOMPARE(paperLabel(papers.at(2)), QStringLiteral("A6 (10,5 × 14,8 cm)"));
    QCOMPARE(paperLabel(papers.at(4)), QStringLiteral("10 × 15 cm"));
    QCOMPARE(paperLabel(papers.at(5)), QStringLiteral("4 × 6 in"));
    QCOMPARE(sizeLabelCm(120.0, 180.0), QStringLiteral("12 × 18 cm"));

    QCOMPARE(paperTypeLabel(PaperType::Glossy), QStringLiteral("Glossy"));
    QCOMPARE(paperTypeLabel(PaperType::Matte), QStringLiteral("Matte"));
    QCOMPARE(paperTypeLabel(PaperType::Plain), QStringLiteral("Normal"));
}

void TestPaperCatalog::printerFormatsHaveReadableLabels()
{
    PaperSpec square;
    square.name = QStringLiteral("12.7x12.7 · 12,7 × 12,7 cm");
    square.sheetWidthMm = 127.0;
    square.sheetHeightMm = 127.0;
    QCOMPARE(paperLabel(square), QStringLiteral("Square (12,7 × 12,7 cm)"));

    square.name = QStringLiteral("5x5a^3 · 12,7 × 12,7 cm");
    QCOMPARE(paperLabel(square), QStringLiteral("Square (12,7 × 12,7 cm)"));

    PaperSpec card;
    card.name = QStringLiteral("5x8 · 12,7 × 20,32 cm");
    card.sheetWidthMm = 127.0;
    card.sheetHeightMm = 203.2;
    QCOMPARE(paperLabel(card), QStringLiteral("12,7 × 20,32 cm"));
    QCOMPARE(paperLabel(card, QSizeF(203.2, 127.0)), QStringLiteral("20,32 × 12,7 cm"));

    card.name = QStringLiteral("Photo card · 12,7 × 20,32 cm");
    QCOMPARE(paperLabel(card), QStringLiteral("Photo card (12,7 × 20,32 cm)"));
    card.custom = true;
    QCOMPARE(paperLabel(card), card.name);
}

void TestPaperCatalog::fixedPhotoSizesAreRecognised()
{
    const QList<PaperSpec> papers = defaultPapers();
    QVERIFY(!isFixedPhotoSize(papers.at(0)));
    QVERIFY(isFixedPhotoSize(papers.at(3)));
    QVERIFY(isFixedPhotoSize(papers.at(4)));
    QVERIFY(isFixedPhotoSize(papers.at(5)));
    QVERIFY(isFixedPhotoSize(papers.at(6)));

    PaperSpec custom;
    custom.sheetWidthMm = 120.0;
    custom.sheetHeightMm = 180.0;
    QVERIFY(!isFixedPhotoSize(custom));

    PaperSpec rotated;
    rotated.sheetWidthMm = 150.0;
    rotated.sheetHeightMm = 100.0;
    QVERIFY(isFixedPhotoSize(rotated));
}

void TestPaperCatalog::customPapersSurviveARestart()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));

    PaperSpec custom;
    custom.name = QStringLiteral("12 × 18 cm (egyedi)");
    custom.sheetWidthMm = 120.0;
    custom.sheetHeightMm = 180.0;
    custom.type = PaperType::Matte;
    custom.custom = true;
    custom.borderlessSupported = false;
    {
        CustomPaperStore store(path);
        const auto saved = store.save(custom);
        if (!saved)
            QFAIL(qPrintable(saved.error().message));
        QCOMPARE(store.all().size(), 1);
    }
    {
        CustomPaperStore store(path);
        const QList<PaperSpec> papers = store.all();
        QCOMPARE(papers.size(), 1);
        const PaperSpec &restored = papers.first();
        QCOMPARE(restored.name, custom.name);
        QCOMPARE(restored.sheetWidthMm, 120.0);
        QCOMPARE(restored.sheetHeightMm, 180.0);
        QCOMPARE(restored.type, PaperType::Matte);
        QVERIFY(!restored.borderlessSupported);
        const auto removed = store.remove(custom.name);
        if (!removed)
            QFAIL(qPrintable(removed.error().message));
        QVERIFY(store.all().isEmpty());
    }
}

void TestPaperCatalog::customPaperWithTheSameNameIsReplaced()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    CustomPaperStore store(path);

    PaperSpec first;
    first.name = QStringLiteral("Négyzet");
    first.sheetWidthMm = 120.0;
    first.sheetHeightMm = 120.0;
    first.type = PaperType::Plain;
    QVERIFY(store.save(first).ok());

    PaperSpec second = first;
    second.sheetHeightMm = 150.0;
    second.type = PaperType::Glossy;
    QVERIFY(store.save(second).ok());

    QCOMPARE(store.all().size(), 1);
    QCOMPARE(store.all().first().sheetHeightMm, 150.0);
    QCOMPARE(store.all().first().type, PaperType::Glossy);

    auto unnamed = second;
    unnamed.name.clear();
    QVERIFY(!store.save(unnamed).ok());
}

void TestPaperCatalog::customPaperKeepsEveryField()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));

    PaperSpec custom;
    custom.name = QStringLiteral("Egyedi");
    custom.sheetWidthMm = 120.0;
    custom.sheetHeightMm = 180.0;
    custom.driverPageWidthMm = 121.5;
    custom.driverPageHeightMm = 181.5;
    custom.borderlessSupported = true;
    custom.hasCheckedOffset = true;
    custom.offsetXMm = 1.5;
    custom.offsetYMm = -2.5;
    custom.type = PaperType::Matte;
    custom.custom = true;
    {
        CustomPaperStore store(path);
        QVERIFY(store.save(custom).ok());
    }
    CustomPaperStore store(path);
    const QList<PaperSpec> papers = store.all();
    QCOMPARE(papers.size(), 1);
    const PaperSpec &restored = papers.first();
    QCOMPARE(restored.name, custom.name);
    QCOMPARE(restored.sheetWidthMm, custom.sheetWidthMm);
    QCOMPARE(restored.sheetHeightMm, custom.sheetHeightMm);
    QCOMPARE(restored.driverPageWidthMm, custom.driverPageWidthMm);
    QCOMPARE(restored.driverPageHeightMm, custom.driverPageHeightMm);
    QCOMPARE(restored.borderlessSupported, custom.borderlessSupported);
    QCOMPARE(restored.hasCheckedOffset, custom.hasCheckedOffset);
    QCOMPARE(restored.offsetXMm, custom.offsetXMm);
    QCOMPARE(restored.offsetYMm, custom.offsetYMm);
    QCOMPARE(restored.type, custom.type);
}

void TestPaperCatalog::namesAreTrimmedOnSave()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    CustomPaperStore store(path);

    PaperSpec custom;
    custom.name = QStringLiteral("  Négyzet  ");
    custom.sheetWidthMm = 120.0;
    custom.sheetHeightMm = 120.0;
    QVERIFY(store.save(custom).ok());
    QCOMPARE(store.all().size(), 1);
    QCOMPARE(store.all().first().name, QStringLiteral("Négyzet"));

    custom.name = QStringLiteral("Négyzet ");
    custom.sheetHeightMm = 130.0;
    QVERIFY(store.save(custom).ok());
    QCOMPARE(store.all().size(), 1);
    QCOMPARE(store.all().first().sheetHeightMm, 130.0);
}

void TestPaperCatalog::removingAnUnknownPaperFails()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    CustomPaperStore store(path);

    PaperSpec custom;
    custom.name = QStringLiteral("Marad");
    custom.sheetWidthMm = 100.0;
    custom.sheetHeightMm = 150.0;
    QVERIFY(store.save(custom).ok());

    const auto removed = store.remove(QStringLiteral("Nincs ilyen"));
    QVERIFY(!removed.ok());
    QCOMPARE(removed.error().code, QStringLiteral("paper-missing"));
    QCOMPARE(store.all().size(), 1);
}

void TestPaperCatalog::storedPapersAreAlwaysCustom()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    CustomPaperStore store(path);

    PaperSpec paper;
    paper.name = QStringLiteral("Saját négyzet");
    paper.sheetWidthMm = 90.0;
    paper.sheetHeightMm = 90.0;
    paper.custom = false;
    QVERIFY(store.save(paper).ok());

    const auto read = store.readAll();
    QVERIFY(read.ok());
    QCOMPARE(read.value().size(), 1);
    QVERIFY(read.value().first().custom);

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY2(!file.readAll().contains("custom="), "the custom flag is not stored");
}

void TestPaperCatalog::damagedPaperFileIsNotOverwritten()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    const QByteArray content =
        QByteArray("[customPapers]\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n");
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), qint64(content.size()));
    }

    CustomPaperStore store(path);
    const auto read = store.readAll();
    QVERIFY2(!read.ok(), "a damaged file must not look like an empty store");
    QCOMPARE(read.error().code, QStringLiteral("paper-corrupt"));
    QVERIFY(store.all().isEmpty());

    PaperSpec paper;
    paper.name = QStringLiteral("Új");
    paper.sheetWidthMm = 100.0;
    paper.sheetHeightMm = 150.0;
    const auto saved = store.save(paper);
    QVERIFY2(!saved.ok(), "saving over a damaged file would lose the old papers");
    QCOMPARE(saved.error().code, QStringLiteral("paper-corrupt"));

    const auto removed = store.remove(QStringLiteral("Regi"));
    QVERIFY2(!removed.ok(), "removing from a damaged file would rewrite it too");
    QCOMPARE(removed.error().code, QStringLiteral("paper-corrupt"));

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), content);
    const auto again = store.readAll();
    QVERIFY(!again.ok());
    QCOMPARE(again.error().code, QStringLiteral("paper-corrupt"));
}

void TestPaperCatalog::unparsablePaperFileKeepsItsReadablePaper()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("[customPapers\nsize=1\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n");
    }

    CustomPaperStore store(path);
    const auto read = store.readAll();
    QVERIFY(!read.ok());
    QCOMPARE(read.error().code, QStringLiteral("paper-corrupt"));

    {
        QSettings probe(path, QSettings::IniFormat);
        if (probe.value(QStringLiteral("customPapers/1/name")).toString() != QStringLiteral("Regi"))
            QSKIP("this QSettings does not retain a partial parse, so the repair path is "
                  "unreachable");
    }

    PaperSpec paper;
    paper.name = QStringLiteral("Új");
    paper.sheetWidthMm = 100.0;
    paper.sheetHeightMm = 150.0;
    const auto saved = store.save(paper);
    QVERIFY2(saved.ok(), "the readable paper lets the save repair the file");

    const QStringList names = paperNames(store.all());
    QVERIFY2(names.contains(QStringLiteral("Regi")), "the readable paper must survive");
    QVERIFY(names.contains(QStringLiteral("Új")));
}

void TestPaperCatalog::corruptPaperEntryIsNotDropped()
{
    const QList<QByteArray> damaged = {
        QByteArray("[customPapers]\nsize=2\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n"
                   "2\\widthMm=100\n2\\heightMm=150\n"),
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=0\n1\\heightMm=150\n"),
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=100\n"),
    };

    for (const QByteArray &content : damaged) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(content), qint64(content.size()));
        }

        CustomPaperStore store(path);
        const auto read = store.readAll();
        QVERIFY2(!read.ok(), "a half-written entry is damage, not an empty slot");
        QCOMPARE(read.error().code, QStringLiteral("paper-corrupt"));
        QVERIFY(store.all().isEmpty());

        PaperSpec paper;
        paper.name = QStringLiteral("Új");
        paper.sheetWidthMm = 100.0;
        paper.sheetHeightMm = 150.0;
        const auto saved = store.save(paper);
        QVERIFY2(!saved.ok(), "saving over an entry the app cannot read loses it");
        QCOMPARE(saved.error().code, QStringLiteral("paper-corrupt"));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), content);
    }
}

void TestPaperCatalog::truncatedArrayCountIsNotTrusted()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    const QByteArray content =
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n"
                   "2\\name=Masik\n2\\widthMm=100\n2\\heightMm=150\n");
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(content), qint64(content.size()));
    }

    CustomPaperStore store(path);
    const auto read = store.readAll();
    QVERIFY2(!read.ok(), "the hidden second paper must not look like a clean one-paper store");
    QCOMPARE(read.error().code, QStringLiteral("paper-corrupt"));
    QVERIFY(store.all().isEmpty());

    PaperSpec paper;
    paper.name = QStringLiteral("Új");
    paper.sheetWidthMm = 100.0;
    paper.sheetHeightMm = 150.0;
    const auto saved = store.save(paper);
    QVERIFY2(!saved.ok(), "saving would rewrite the file without the hidden paper");
    QCOMPARE(saved.error().code, QStringLiteral("paper-corrupt"));

    const auto removed = store.remove(QStringLiteral("Regi"));
    QVERIFY(!removed.ok());
    QCOMPARE(removed.error().code, QStringLiteral("paper-corrupt"));

    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), content);
}

void TestPaperCatalog::nonCanonicalArrayIndexIsRejected()
{
    const QList<QByteArray> damaged = {
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n"
                   "01\\name=Masik\n01\\widthMm=120\n01\\heightMm=180\n"),
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n"
                   "+1\\name=Masik\n+1\\widthMm=120\n+1\\heightMm=180\n"),
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n"
                   "1\\sub\\name=Masik\n"),
    };

    for (const QByteArray &content : damaged) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(content), qint64(content.size()));
        }

        CustomPaperStore store(path);
        const auto read = store.readAll();
        QVERIFY2(!read.ok(), content.constData());
        QCOMPARE(read.error().code, QStringLiteral("paper-corrupt"));
        QVERIFY(store.all().isEmpty());

        PaperSpec paper;
        paper.name = QStringLiteral("Új");
        paper.sheetWidthMm = 100.0;
        paper.sheetHeightMm = 150.0;
        const auto saved = store.save(paper);
        QVERIFY2(!saved.ok(), "saving would drop the entry QSettings cannot see");
        QCOMPARE(saved.error().code, QStringLiteral("paper-corrupt"));

        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), content);
    }
}

void TestPaperCatalog::nonFiniteOffsetsAreRejected()
{
    const QList<QByteArray> damaged = {
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n"
                   "1\\offsetXMm=nan\n"),
        QByteArray("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=100\n1\\heightMm=150\n"
                   "1\\offsetYMm=inf\n"),
    };

    for (const QByteArray &content : damaged) {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
        {
            QFile file(path);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write(content), qint64(content.size()));
        }

        CustomPaperStore store(path);
        const auto read = store.readAll();
        QVERIFY2(!read.ok(), content.constData());
        QCOMPARE(read.error().code, QStringLiteral("paper-corrupt"));

        PaperSpec paper;
        paper.name = QStringLiteral("Új");
        paper.sheetWidthMm = 100.0;
        paper.sheetHeightMm = 150.0;
        QVERIFY(!store.save(paper).ok());
    }

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    CustomPaperStore store(QDir(dir.path()).filePath(QStringLiteral("papers.ini")));
    PaperSpec paper;
    paper.name = QStringLiteral("Eltolt");
    paper.sheetWidthMm = 100.0;
    paper.sheetHeightMm = 150.0;
    paper.offsetXMm = std::numeric_limits<double>::quiet_NaN();
    const auto nanOffset = store.save(paper);
    QVERIFY2(!nanOffset.ok(), "a NaN offset must not reach the settings file");
    QCOMPARE(nanOffset.error().code, QStringLiteral("paper-size"));

    paper.offsetXMm = -1.5;
    paper.offsetYMm = std::numeric_limits<double>::infinity();
    QVERIFY(!store.save(paper).ok());

    paper.offsetYMm = 2.25;
    QVERIFY(store.save(paper).ok());
    QCOMPARE(store.all().size(), 1);
    QCOMPARE(store.all().first().offsetXMm, -1.5);
    QCOMPARE(store.all().first().offsetYMm, 2.25);
}

void TestPaperCatalog::nonFiniteSizesAreRejected()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    CustomPaperStore store(path);

    PaperSpec paper;
    paper.name = QStringLiteral("Végtelen");
    paper.sheetWidthMm = std::numeric_limits<double>::infinity();
    paper.sheetHeightMm = 150.0;
    const auto infiniteWidth = store.save(paper);
    QVERIFY2(!infiniteWidth.ok(), "+inf passes a bare > 0 test, so it needs its own refusal");
    QCOMPARE(infiniteWidth.error().code, QStringLiteral("paper-size"));

    paper.sheetWidthMm = 100.0;
    paper.sheetHeightMm = std::numeric_limits<double>::quiet_NaN();
    const auto nanHeight = store.save(paper);
    QVERIFY(!nanHeight.ok());
    QCOMPARE(nanHeight.error().code, QStringLiteral("paper-size"));

    paper.sheetHeightMm = 150.0;
    paper.driverPageWidthMm = std::numeric_limits<double>::infinity();
    paper.driverPageHeightMm = 152.0;
    const auto infiniteLogical = store.save(paper);
    QVERIFY(!infiniteLogical.ok());
    QCOMPARE(infiniteLogical.error().code, QStringLiteral("paper-size"));

    paper.driverPageWidthMm = 101.6;
    paper.driverPageHeightMm = -1.0;
    const auto negativeLogical = store.save(paper);
    QVERIFY(!negativeLogical.ok());
    QCOMPARE(negativeLogical.error().code, QStringLiteral("paper-size"));

    QVERIFY(store.all().isEmpty());

    const QString corruptPath = QDir(dir.path()).filePath(QStringLiteral("corrupt.ini"));
    QFile file(corruptPath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("[customPapers]\nsize=1\n1\\name=Regi\n1\\widthMm=inf\n1\\heightMm=150\n");
    file.close();

    CustomPaperStore corrupted(corruptPath);
    const auto read = corrupted.readAll();
    QVERIFY(!read.ok());
    QCOMPARE(read.error().code, QStringLiteral("paper-corrupt"));
}

void TestPaperCatalog::settingsFailureIsNotSticky()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    QVERIFY(QDir().mkpath(path));

    CustomPaperStore store(path);
    PaperSpec paper;
    paper.name = QStringLiteral("Redo");
    paper.sheetWidthMm = 120.0;
    paper.sheetHeightMm = 180.0;

    const auto blocked = store.save(paper);
    QVERIFY(!blocked.ok());
    QCOMPARE(blocked.error().code, QStringLiteral("paper-read"));

    QVERIFY(QDir(path).removeRecursively());
    const auto recovered = store.save(paper);
    QVERIFY2(recovered.ok(), "the store must recover once the file can be written");
    QCOMPARE(store.all().size(), 1);
    QCOMPARE(store.all().first().name, paper.name);
}

void TestPaperCatalog::aConcurrentWriterIsRefused()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("papers.ini"));
    CustomPaperStore store(path);

    PaperSpec paper;
    paper.name = QStringLiteral("Verseny");
    paper.sheetWidthMm = 100.0;
    paper.sheetHeightMm = 150.0;

    QLockFile lock(path + QStringLiteral(".papers.lock"));
    QVERIFY(lock.tryLock(1000));

    const auto blockedSave = store.save(paper);
    QVERIFY(!blockedSave.ok());
    QCOMPARE(blockedSave.error().code, QStringLiteral("paper-lock"));

    const auto blockedRemove = store.remove(paper.name);
    QVERIFY(!blockedRemove.ok());
    QCOMPARE(blockedRemove.error().code, QStringLiteral("paper-lock"));
    QVERIFY(store.all().isEmpty());

    lock.unlock();
    QVERIFY(store.save(paper).ok());
    QCOMPARE(store.all().size(), 1);
}

void TestPaperCatalog::paperSizeComparisonAllowsRounding()
{
    QVERIFY(sameMillimetres(101.6, 101.6041));
    QVERIFY(sameMillimetres(0.0, 0.0099));
    QVERIFY(!sameMillimetres(101.6, 101.62));
    QVERIFY(!sameMillimetres(0.0, 0.01));
    const double nan = std::numeric_limits<double>::quiet_NaN();
    const double inf = std::numeric_limits<double>::infinity();
    QVERIFY(!sameMillimetres(nan, nan));
    QVERIFY(!sameMillimetres(inf, inf));
}

void TestPaperCatalog::photoPaperChecksTheTypeAtBothSizes()
{
    PrintTicket ticket;
    ticket.driverIdentity = QStringLiteral("ipp");
    ticket.mediaTypeOption = QStringLiteral("photographic-glossy");
    ticket.geometry = PaperGeometry::forPaper(defaultPapers().at(4), false);
    for (const QSizeF size : {QSizeF(100, 150), QSizeF(152.4, 101.6)}) {
        QVERIFY(paperMismatchWarning(ticket, {{size, {}}}).isEmpty());
        QVERIFY(paperMismatchWarning(ticket, {{size, ticket.mediaTypeOption}}).isEmpty());
        const auto warning =
            paperMismatchWarning(ticket, {{size, QStringLiteral("photographic-matte")}});
        QVERIFY(warning.contains(QStringLiteral("Glossy")));
        QVERIFY(warning.contains(QStringLiteral("Matte")));
    }
}

void TestPaperCatalog::canonIppPaperLabels()
{
    PrintTicket ticket;
    ticket.driverIdentity = QStringLiteral("ipp");
    ticket.mediaTypeOption = QStringLiteral("com.canon-mtglossy");
    ticket.geometry = PaperGeometry::forPaper(defaultPapers().at(4), false);
    const QString plus = QStringLiteral("com.canon-mtgr");
    const auto warning = paperMismatchWarning(ticket, {{QSizeF(101.6, 152.4), plus}});
    QVERIFY(warning.contains(QStringLiteral("Glossy Photo Paper (GP-501)")));
    QVERIFY(warning.contains(QStringLiteral("Photo Paper Plus Glossy II (PP-201)")));
    QCOMPARE(printerMediaTypeLabel({plus, plus}),
             QStringLiteral("Photo Paper Plus Glossy II (PP-201)"));
    QCOMPARE(printerMediaTypeLabel({plus, QStringLiteral("Custom")}), QStringLiteral("Custom"));
}

void TestPaperCatalog::automaticAndLegacyMediaStillCheckTheSize()
{
    PrintTicket ticket;
    ticket.geometry = PaperGeometry::forPaper(defaultPapers().first(), false);
    const QList<LoadedPaper> matte{{QSizeF(210, 297), QStringLiteral("photographic-matte")}};
    const QList<LoadedPaper> smaller{{QSizeF(148, 210), QStringLiteral("photographic-matte")}};
    ticket.driverIdentity = QStringLiteral("ipp");
    ticket.mediaTypeOption = QStringLiteral("auto");
    QVERIFY(paperMismatchWarning(ticket, matte).isEmpty());
    QVERIFY(!paperMismatchWarning(ticket, smaller).isEmpty());

    ticket.mediaTypeOption = QStringLiteral("photographic-glossy");
    QVERIFY(paperMismatchWarning(ticket, {{QSizeF(210, 297), QStringLiteral("auto")}}).isEmpty());

    ticket.driverIdentity = QStringLiteral("brother-native");
    ticket.mediaTypeOption = QStringLiteral("Glossy");
    QVERIFY(paperMismatchWarning(ticket, matte).isEmpty());
    QVERIFY(!paperMismatchWarning(ticket, smaller).isEmpty());
}

QTEST_GUILESS_MAIN(TestPaperCatalog)
#include "tst_paper_catalog.moc"
