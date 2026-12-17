#include "CollageTemplates.h"
#include "Document.h"
#include "MainWindow.h"
#include "PaperCatalog.h"
#include "ProjectStore.h"
#include "SlotGeometry.h"
#include "SlotLayoutEngine.h"
#include "TemplateBrowserDialog.h"
#include "Translation.h"

#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QImageWriter>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPushButton>
#include <QSet>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <cmath>

using namespace pp;

Q_DECLARE_METATYPE(pp::LoadedProject)

namespace {

Frame frameWith(const QString &id, QPointF center, QSizeF size)
{
    Frame frame;
    frame.id = id;
    frame.sourcePath = QStringLiteral("/photos/%1.jpg").arg(id);
    frame.sourceSha256 = QByteArrayLiteral("sha-") + id.toUtf8();
    frame.cx = center.x();
    frame.cy = center.y();
    frame.width = size.width();
    frame.height = size.height();
    frame.angleDeg = 0.0;
    frame.imageRotationDeg = 90.0;
    frame.zoom = 1.4;
    frame.cropCenter = QPointF(0.3, 0.7);
    frame.fit = FitMode::Full;
    frame.autoPlaced = true;
    frame.autoTone = false;
    frame.tone.exposureEv = 0.1;
    frame.brightness = 0.05;
    frame.paperOverride = true;
    frame.paperEv = 0.12;
    frame.label = QStringLiteral("#1");
    return frame;
}

QList<Frame> framesFor(int count)
{
    QList<Frame> frames;
    for (int i = 0; i < count; ++i) {
        frames.append(frameWith(QStringLiteral("frame-%1").arg(i + 1),
                                {30.0 + 10.0 * i, 40.0 + 10.0 * i}, {80.0, 20.0}));
    }
    return frames;
}

PaperSpec paperNamed(const QString &name)
{
    for (const PaperSpec &paper : defaultPapers()) {
        if (paper.name == name)
            return paper;
    }
    return {};
}

PaperSpec tinyPaper()
{
    PaperSpec paper;
    paper.name = QStringLiteral("Kicsi");
    paper.sheetWidthMm = 60.0;
    paper.sheetHeightMm = 80.0;
    paper.custom = true;
    paper.type = PaperType::Glossy;
    return paper;
}

TemplateBrowserRequest requestWith(const PaperSpec &paper, const QList<Frame> &frames,
                                   const QList<QImage> &photos = {}, bool landscape = false)
{
    TemplateBrowserRequest request;
    request.paper = paper;
    request.landscape = landscape;
    request.frames = frames;
    request.photos = photos;
    return request;
}

QImage flatImage(const QColor &colour, int side = 90)
{
    QImage image(side, side, QImage::Format_RGB32);
    image.setColorSpace(QColorSpace(QColorSpace::SRgb));
    image.fill(colour);
    return image;
}

QString makePhoto(const QString &directory, const QString &name, const QColor &colour, QSize size)
{
    QImage image(size, QImage::Format_RGB32);
    image.setColorSpace(QColorSpace(QColorSpace::SRgb));
    image.fill(colour);
    const QString path = QDir(directory).filePath(name);
    QImageWriter writer(path, "png");
    writer.write(image);
    return path;
}

QStringList makePhotos(const QString &directory, int count)
{
    const QList<QColor> colours = {QColor(190, 70, 60), QColor(60, 150, 90), QColor(70, 90, 190),
                                   QColor(200, 170, 40), QColor(140, 60, 160)};
    QStringList paths;
    for (int i = 0; i < count; ++i) {
        paths.append(makePhoto(directory, QStringLiteral("photo-%1.png").arg(i + 1),
                               colours.at(i % colours.size()), QSize(600, 400)));
    }
    return paths;
}

bool addPhotos(MainWindow &window, const QStringList &paths)
{
    return QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                     Q_ARG(QStringList, paths));
}

QAction *undoAction(MainWindow &window)
{
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->text() == QStringLiteral("Undo") ||
            action->text().startsWith(QStringLiteral("Undo ")))
            return action;
    }
    return nullptr;
}

QString positionBase()
{
    return QStringLiteral("The new layout puts every photo in its own place.");
}

QString emptySlotsSentence(int count)
{
    return QCoreApplication::translate("Printypo", "%n empty cell remains.", nullptr, count);
}

QString freePhotosSentence(int count)
{
    return QCoreApplication::translate("Printypo", "%n photo stays free.", nullptr, count);
}

const Frame *frameInSlot(const Page &page, const QString &slotId)
{
    return SlotGeometry::frameInSlot(page, slotId);
}

TemplateBrowserDialog *openPicker(MainWindow &window)
{
    auto *button = window.findChild<QPushButton *>(QStringLiteral("templatesButton"));
    if (!button)
        return nullptr;
    button->click();
    return window.findChild<TemplateBrowserDialog *>();
}

}

class TestTemplateBrowser : public QObject
{
    Q_OBJECT

    QTemporaryDir m_settingsDir;

private slots:
    void initTestCase();

    void chipsCoverEveryCount();
    void everyCountShowsItsLayoutsAtThePageAspect_data();
    void everyCountShowsItsLayoutsAtThePageAspect();
    void opensWithNothingChosen();
    void browseWorksWithZeroOneAndThreePhotos();
    void noCountGateForAnyPhotoCount();
    void elevenFramesApplyAndNameTheOverflow();
    void appliesToAnEmptyPageWithNoPhotos();
    void currentLayoutIsMarkedAndNamed();
    void staleLayoutIdIsNotClaimed();
    void tinyPaperDisablesWithTheMessage();
    void templateNamesAndAccessibleNames();
    void positionNoticeNamesEveryReset();
    void previewDrawsThePhotosInFillOrder();
    void chosenLayoutCarriesACheck();
    void keyboardMovesBetweenChipsAndTiles();
    void pageChangeWhileOpenFollowsThePage();
    void chosenLayoutThatStopsFittingIsDropped();
    void activationWaitsForTheViewToFinish();
    void nudgingAPhotoDoesNotRebuildThePreviews();

    void applyingOneTemplateIsOneUndo();
    void applyingFromThePickerClosesIt();
    void emptyPageAppliesFromThePicker();
    void pickerMarksTheLayoutJustApplied();
    void secondClickReusesTheOpenPicker();
    void closedPickerCanReopenImmediately();
    void cancellingDiscardsPendingActivation();
    void selectionSurvivesApply();
    void applyingToASecondPageLeavesTheFirstAlone();
    void reapplyingTheSameLayoutChangesNothing();
    void applyingADifferentLayoutReplacesTheOldOne();
    void addingAnExtraPhotoToAFullTemplateKeepsItInTheLibrary();
    void openingAndCancellingChangesNothing();
    void languageRebuildClosesThePicker();
};

void TestTemplateBrowser::initTestCase()
{
    QVERIFY(m_settingsDir.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("PrintypoTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PrintypoTest"));
    QSettings().clear();
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
}

void TestTemplateBrowser::chipsCoverEveryCount()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), {}));
    dialog.show();
    QTest::qWait(20);

    QCOMPARE(dialog.countChipCount(), 5);
    for (int i = 0; i < dialog.countChipCount(); ++i)
        QCOMPARE(dialog.countChipValue(i), i + 2);

    for (int count = 2; count <= 6; ++count) {
        dialog.selectCount(count);
        QCOMPARE(dialog.selectedCount(), count);
        QCOMPARE(dialog.templateTileCount(), count == 5 ? 1 : 2);
        const QStringList ids = dialog.templateIds();
        QCOMPARE(ids.size(), count == 5 ? 1 : 2);
        QSet<QString> unique;
        for (const QString &id : ids)
            unique.insert(id);
        QCOMPARE(unique.size(), ids.size());
        QVERIFY(dialog.countChipEnabled(count));
    }
}

void TestTemplateBrowser::everyCountShowsItsLayoutsAtThePageAspect_data()
{
    QTest::addColumn<QString>("paper");
    QTest::addColumn<bool>("landscape");
    QTest::newRow("A4 portrait") << QStringLiteral("A4") << false;
    QTest::newRow("10 × 15 landscape") << QStringLiteral("10 × 15 cm") << true;
    QTest::newRow("A6 portrait") << QStringLiteral("A6") << false;
    QTest::newRow("13 × 18 landscape") << QStringLiteral("13 × 18 cm") << true;
}

void TestTemplateBrowser::everyCountShowsItsLayoutsAtThePageAspect()
{
    QFETCH(QString, paper);
    QFETCH(bool, landscape);
    const PaperSpec spec = paperNamed(paper);

    TemplateBrowserDialog dialog(requestWith(spec, framesFor(3), {}, landscape));
    dialog.show();
    QTest::qWait(20);

    const double width = landscape ? spec.sheetHeightMm : spec.sheetWidthMm;
    const double height = landscape ? spec.sheetWidthMm : spec.sheetHeightMm;
    const double pageAspect = height / width;
    for (int count = 2; count <= 6; ++count) {
        dialog.selectCount(count);
        QCOMPARE(dialog.templateTileCount(), count == 5 ? 1 : 2);
        for (const QString &id : dialog.templateIds()) {
            const QImage tile = dialog.templateTileImage(id);
            QVERIFY2(!tile.isNull(), qPrintable(id));
            const double aspect = double(tile.height()) / double(tile.width());
            QVERIFY2(
                std::abs(aspect - pageAspect) < 0.03,
                qPrintable(
                    QStringLiteral("%1: aspect %2, page %3").arg(id).arg(aspect).arg(pageAspect)));
        }
    }
}

void TestTemplateBrowser::opensWithNothingChosen()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), framesFor(3)));
    dialog.show();
    QTest::qWait(20);

    QCOMPARE(dialog.selectedTemplateId(), QString());
    QVERIFY(!dialog.applyEnabled());
    QVERIFY(dialog.positionNoticeText().isEmpty());
    for (const QString &id : dialog.templateIds()) {
        QVERIFY2(!dialog.templateMarkedChosen(id), qPrintable(id));
        QVERIFY2(dialog.templateAccessibleDescription(id).isEmpty(), qPrintable(id));
    }
    QCOMPARE(dialog.selectedCount(), 3);
    QVERIFY(dialog.focusWidget());
    QVERIFY2(qobject_cast<QPushButton *>(dialog.focusWidget()) != nullptr,
             "the picker opens with the focus on a layout");

    dialog.selectTemplate(dialog.templateIds().at(1));
    QCOMPARE(dialog.selectedTemplateId(), dialog.templateIds().at(1));
    QVERIFY(dialog.applyEnabled());
    QVERIFY(dialog.templateMarkedChosen(dialog.templateIds().at(1)));
    QCOMPARE(dialog.templateAccessibleDescription(dialog.templateIds().at(1)),
             QStringLiteral("Selected"));

    dialog.reportApplyFailure(QStringLiteral("próba hiba"));
    QCOMPARE(dialog.applyErrorText(), QStringLiteral("próba hiba"));
}

void TestTemplateBrowser::browseWorksWithZeroOneAndThreePhotos()
{
    const PaperSpec paper = paperNamed(QStringLiteral("A4"));
    for (const int photos : {0, 1, 3}) {
        TemplateBrowserDialog dialog(requestWith(paper, framesFor(photos)));
        dialog.show();
        QTest::qWait(20);
        const QString where = QStringLiteral("%1 photos").arg(photos);
        const auto *grid = dialog.findChild<QListWidget *>(QStringLiteral("templateGrid"));
        QVERIFY(grid);

        for (int count = 2; count <= 6; ++count) {
            dialog.selectCount(count);
            QVERIFY2(dialog.templateTileCount() > 0, qPrintable(where));
            if (count == 3) {
                QCOMPARE(grid->count(), 2);
                QCOMPARE(grid->item(0)->text(), QStringLiteral("Three"));
                QCOMPARE(grid->item(1)->text(), QStringLiteral("Three"));
                QVERIFY(grid->item(0)->toolTip() != grid->item(1)->toolTip());
            }
            dialog.selectTemplate(dialog.templateIds().first());
            QVERIFY2(dialog.applyEnabled(), qPrintable(where));
            QVERIFY2(!dialog.positionNoticeText().isEmpty(), qPrintable(where));
        }
        QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("templateMismatch")));
        QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("templateDirection")));
        QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("templateCapacity")));
        QVERIFY(!dialog.findChild<QPushButton *>(QStringLiteral("templateAddPhotosButton")));
    }
}

void TestTemplateBrowser::noCountGateForAnyPhotoCount()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), framesFor(3)));
    dialog.show();
    QTest::qWait(20);

    for (int count = 2; count <= 6; ++count) {
        dialog.selectCount(count);
        dialog.selectTemplate(dialog.templateIds().first());
        QVERIFY2(dialog.applyEnabled(), qPrintable(QString::number(count)));
    }

    dialog.selectCount(2);
    dialog.selectTemplate(dialog.templateIds().first());
    QVERIFY2(dialog.positionNoticeText().contains(freePhotosSentence(1)),
             qPrintable(dialog.positionNoticeText()));

    dialog.selectCount(5);
    dialog.selectTemplate(dialog.templateIds().first());
    QVERIFY2(dialog.positionNoticeText().contains(emptySlotsSentence(2)),
             qPrintable(dialog.positionNoticeText()));
}

void TestTemplateBrowser::elevenFramesApplyAndNameTheOverflow()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), framesFor(11)));
    dialog.show();
    QTest::qWait(20);
    dialog.selectCount(6);
    QCOMPARE(dialog.templateTileCount(), 2);
    dialog.selectTemplate(dialog.templateIds().first());
    QVERIFY(dialog.applyEnabled());
    QVERIFY2(dialog.positionNoticeText().contains(freePhotosSentence(5)),
             qPrintable(dialog.positionNoticeText()));
    QVERIFY(!dialog.findChild<QLabel *>(QStringLiteral("templateCapacity")));
}

void TestTemplateBrowser::appliesToAnEmptyPageWithNoPhotos()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), {}));
    dialog.show();
    QTest::qWait(20);
    dialog.selectCount(4);
    QCOMPARE(dialog.templateTileCount(), 2);
    dialog.selectTemplate(QStringLiteral("n04-grid-2x2"));
    QVERIFY(dialog.applyEnabled());
    QVERIFY2(dialog.positionNoticeText().contains(emptySlotsSentence(4)),
             qPrintable(dialog.positionNoticeText()));

    const QImage tile = dialog.templateTileImage(QStringLiteral("n04-grid-2x2"));
    QVERIFY(!tile.isNull());
    bool placeholder = false;
    for (int y = int(tile.height() * 0.12); y < int(tile.height() * 0.22) && !placeholder; ++y) {
        for (int x = int(tile.width() * 0.12); x < int(tile.width() * 0.22); ++x) {
            if (qRed(tile.pixel(x, y)) < 250)
                placeholder = true;
        }
    }
    QVERIFY2(placeholder, "the empty cells are not drawn as placeholders");
}

void TestTemplateBrowser::currentLayoutIsMarkedAndNamed()
{
    const PaperSpec paper = paperNamed(QStringLiteral("A4"));
    const QString id = QStringLiteral("n04-grid-2x2");
    const CollageTemplate *layout = CollageTemplates::instance().find(id);
    QVERIFY(layout);

    Page page;
    page.paper = paper;
    page.frames = framesFor(3);
    const auto laidOut = SlotLayoutEngine::applyTemplate(page, *layout);
    QVERIFY(laidOut.ok());

    TemplateBrowserRequest request = requestWith(paper, laidOut.value().frames);
    request.slotList = laidOut.value().slotList;
    request.slotStyle = laidOut.value().slotStyle;
    request.layoutId = laidOut.value().layoutId;

    TemplateBrowserDialog dialog(request);
    dialog.show();
    QTest::qWait(20);

    QCOMPARE(dialog.selectedCount(), 4);
    QCOMPARE(dialog.selectedTemplateId(), id);
    QVERIFY(dialog.templateMarkedChosen(id));
    QVERIFY(dialog.templateIsCurrent(id));
    QVERIFY2(dialog.currentLayoutText().contains(layout->name),
             qPrintable(dialog.currentLayoutText()));
    QVERIFY(dialog.applyEnabled());
    QCOMPARE(dialog.positionNoticeText(), QStringLiteral("This layout is already on the page."));

    TemplateBrowserDialog plain(requestWith(paper, laidOut.value().frames));
    plain.show();
    QTest::qWait(20);
    plain.selectCount(4);
    plain.selectTemplate(id);
    const QImage markedCurrent = dialog.templateTileImage(id);
    const QImage plainTile = plain.templateTileImage(id);
    QVERIFY(!markedCurrent.isNull());
    QVERIFY(markedCurrent.size() == plainTile.size());
    QCOMPARE(markedCurrent.pixel(2, 2), plainTile.pixel(2, 2));
    QVERIFY(markedCurrent.pixel(9, markedCurrent.height() - 12) !=
            plainTile.pixel(9, plainTile.height() - 12));
}

void TestTemplateBrowser::staleLayoutIdIsNotClaimed()
{
    const PaperSpec paper = paperNamed(QStringLiteral("A4"));
    const QString id = QStringLiteral("n04-grid-2x2");
    const CollageTemplate *layout = CollageTemplates::instance().find(id);
    QVERIFY(layout);

    Page page;
    page.paper = paper;
    page.frames = framesFor(2);
    const auto laidOut = SlotLayoutEngine::applyTemplate(page, *layout);
    QVERIFY(laidOut.ok());

    const auto enlarged =
        SlotLayoutEngine::addSlot(laidOut.value(), laidOut.value().slotList.at(0).id);
    QVERIFY(enlarged.ok());
    QCOMPARE(enlarged.value().slotList.size(), 5);

    TemplateBrowserRequest request = requestWith(paper, enlarged.value().frames);
    request.slotList = enlarged.value().slotList;
    request.slotStyle = enlarged.value().slotStyle;
    request.layoutId = id;
    TemplateBrowserDialog dialog(request);
    dialog.show();
    QTest::qWait(20);

    QVERIFY(dialog.currentLayoutId().isEmpty());
    QVERIFY(!dialog.templateIsCurrent(id));
    QVERIFY(dialog.currentLayoutText().isEmpty());
    QCOMPARE(dialog.selectedCount(), 2);
    dialog.selectCount(4);
    dialog.selectTemplate(id);
    QVERIFY(!dialog.positionNoticeText().isEmpty());
    QVERIFY(dialog.positionNoticeText() != QStringLiteral("This layout is already on the page."));

    dialog.setPage(paper, false, laidOut.value().frames, {}, laidOut.value().slotList,
                   laidOut.value().slotStyle, id);
    QVERIFY(dialog.waitForPendingSync());
    QCOMPARE(dialog.currentLayoutId(), id);
    QVERIFY(dialog.templateIsCurrent(id));
    QVERIFY2(dialog.currentLayoutText().contains(layout->name),
             qPrintable(dialog.currentLayoutText()));
}

void TestTemplateBrowser::tinyPaperDisablesWithTheMessage()
{
    PaperSpec paper = tinyPaper();
    paper.sheetHeightMm = 60.0;

    TemplateBrowserDialog twoOnTiny(requestWith(paper, framesFor(2)));
    twoOnTiny.show();
    QTest::qWait(20);
    twoOnTiny.selectCount(2);
    QCOMPARE(twoOnTiny.templateTileCount(), 2);
    for (const QString &id : twoOnTiny.templateIds())
        QVERIFY2(twoOnTiny.templateMapped(id), qPrintable(id));
    QVERIFY(twoOnTiny.paperMessageText().isEmpty());
    twoOnTiny.selectTemplate(twoOnTiny.templateIds().first());
    QVERIFY(twoOnTiny.applyEnabled());

    TemplateBrowserDialog sixOnTiny(requestWith(paper, framesFor(6)));
    sixOnTiny.show();
    QTest::qWait(20);
    sixOnTiny.selectCount(6);
    QCOMPARE(sixOnTiny.templateTileCount(), 2);
    for (const QString &id : sixOnTiny.templateIds())
        QVERIFY2(!sixOnTiny.templateMapped(id), qPrintable(id));
    QVERIFY(!sixOnTiny.applyEnabled());
    QVERIFY2(sixOnTiny.paperMessageText().contains(QStringLiteral("too small")),
             qPrintable(sixOnTiny.paperMessageText()));
    QVERIFY2(sixOnTiny.paperMessageText().contains(QStringLiteral("Kicsi")),
             qPrintable(sixOnTiny.paperMessageText()));

    sixOnTiny.selectTemplate(sixOnTiny.templateIds().first());
    QVERIFY(!sixOnTiny.applyEnabled());
    QVERIFY(!sixOnTiny.paperMessageText().isEmpty());

    for (int count = 2; count <= 6; ++count) {
        sixOnTiny.selectCount(count);
        QCOMPARE(sixOnTiny.templateTileCount(), count == 5 ? 1 : 2);
        QVERIFY(!sixOnTiny.applyEnabled());
    }
}

void TestTemplateBrowser::templateNamesAndAccessibleNames()
{
    const auto &catalogue = CollageTemplates::instance();
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), framesFor(6)));
    dialog.show();
    QTest::qWait(20);

    QVERIFY2(dialog.gridAccessibleName().contains(QStringLiteral("A4")),
             qPrintable(dialog.gridAccessibleName()));
    QVERIFY2(dialog.gridAccessibleName().contains(QStringLiteral("Templates for this page")),
             qPrintable(dialog.gridAccessibleName()));

    for (int count = 2; count <= 6; ++count) {
        dialog.selectCount(count);
        for (const QString &id : dialog.templateIds()) {
            const CollageTemplate *t = catalogue.find(id);
            QVERIFY(t);
            QCOMPARE(dialog.templateLabel(id), t->name);
            QVERIFY(!t->name.isEmpty());
            const QString accessible = dialog.templateAccessibleName(id);
            QVERIFY2(accessible.contains(QString::number(count)), qPrintable(accessible));
            QVERIFY2(accessible.contains(t->name), qPrintable(accessible));
        }
    }
}

void TestTemplateBrowser::positionNoticeNamesEveryReset()
{
    const PaperSpec paper = paperNamed(QStringLiteral("A4"));
    const auto &catalogue = CollageTemplates::instance();
    const CollageTemplate *t = catalogue.find(QStringLiteral("n03-equal-cols"));
    QVERIFY(t);
    const auto mapped = catalogue.slotsMm(*t, paper, false);
    QVERIFY(mapped.ok());

    TemplateBrowserDialog reset(requestWith(paper, framesFor(3)));
    reset.show();
    QTest::qWait(20);
    reset.selectCount(3);
    reset.selectTemplate(QStringLiteral("n03-equal-cols"));
    QCOMPARE(
        reset.positionNoticeText(),
        QStringLiteral(
            "The new layout puts every photo in its own place, and the crops are adjusted to it."));
    QVERIFY(reset.applyEnabled());

    QList<Frame> matching;
    int index = 0;
    for (const QRectF &slot : mapped.value()) {
        matching.append(
            frameWith(QStringLiteral("exact-%1").arg(++index), slot.center(), slot.size()));
    }
    TemplateBrowserDialog exact(requestWith(paper, matching));
    exact.show();
    QTest::qWait(20);
    exact.selectCount(3);
    exact.selectTemplate(QStringLiteral("n03-equal-cols"));
    QCOMPARE(exact.positionNoticeText(), positionBase());

    QList<Frame> rotated = matching;
    for (Frame &frame : rotated)
        frame.angleDeg = 12.0;
    TemplateBrowserDialog rotation(requestWith(paper, rotated));
    rotation.show();
    QTest::qWait(20);
    rotation.selectCount(3);
    rotation.selectTemplate(QStringLiteral("n03-equal-cols"));
    QCOMPARE(
        rotation.positionNoticeText(),
        QStringLiteral(
            "The new layout puts every photo in its own place, and the rotation is set to zero."));

    QList<Frame> both = framesFor(3);
    for (Frame &frame : both)
        frame.angleDeg = 12.0;
    TemplateBrowserDialog everything(requestWith(paper, both));
    everything.show();
    QTest::qWait(20);
    everything.selectCount(3);
    everything.selectTemplate(QStringLiteral("n03-equal-cols"));
    QCOMPARE(everything.positionNoticeText(),
             QStringLiteral("The new layout puts every photo in its own place, and both the crops "
                            "and the rotation are adjusted to it."));
}

void TestTemplateBrowser::previewDrawsThePhotosInFillOrder()
{
    QList<QImage> photos = {flatImage(QColor(200, 40, 40)), flatImage(QColor(40, 60, 200))};
    TemplateBrowserDialog dialog(
        requestWith(paperNamed(QStringLiteral("10 × 15 cm")), framesFor(2), photos));
    dialog.show();
    QTest::qWait(20);
    dialog.selectCount(2);
    dialog.selectTemplate(QStringLiteral("n02-equal-stack"));

    const QImage tile = dialog.templateTileImage(QStringLiteral("n02-equal-stack"));
    QVERIFY(!tile.isNull());
    const QRgb top = tile.pixel(tile.width() / 2, int(tile.height() * 0.25));
    const QRgb bottom = tile.pixel(tile.width() / 2, int(tile.height() * 0.75));
    QVERIFY2(qRed(top) > qBlue(top), "the first photo is not in the first slot");
    QVERIFY2(qBlue(bottom) > qRed(bottom), "the second photo is not in the second slot");
}

void TestTemplateBrowser::chosenLayoutCarriesACheck()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), framesFor(3)));
    dialog.show();
    QTest::qWait(20);
    dialog.selectCount(3);

    const QStringList ids = dialog.templateIds();
    QVERIFY(ids.size() >= 2);
    dialog.selectTemplate(ids.at(1));
    QCOMPARE(dialog.selectedTemplateId(), ids.at(1));
    QVERIFY(dialog.templateMarkedChosen(ids.at(1)));
    QVERIFY(!dialog.templateMarkedChosen(ids.at(0)));

    dialog.selectTemplate(ids.at(0));
    const QImage first = dialog.templateTileImage(ids.at(0));
    dialog.selectTemplate(ids.at(1));
    const QImage second = dialog.templateTileImage(ids.at(0));
    QVERIFY(first != second);

    dialog.selectTemplate(ids.at(1));
    const QImage markedImage = dialog.templateTileImage(ids.at(1));
    dialog.selectTemplate(ids.at(0));
    const QImage plainImage = dialog.templateTileImage(ids.at(1));
    QCOMPARE(markedImage.size(), plainImage.size());
    QCOMPARE(markedImage.pixel(2, 2), plainImage.pixel(2, 2));
    QVERIFY(markedImage.pixel(markedImage.width() - 12, markedImage.height() - 12) !=
            plainImage.pixel(plainImage.width() - 12, plainImage.height() - 12));
}

void TestTemplateBrowser::keyboardMovesBetweenChipsAndTiles()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), framesFor(3)));
    dialog.show();
    QTest::qWait(20);
    dialog.selectCount(3);

    auto chipFor = [&dialog](int count) -> QPushButton * {
        for (QPushButton *chip :
             dialog.findChildren<QPushButton *>(QStringLiteral("templateCountChip"))) {
            if (chip->text() == QString::number(count))
                return chip;
        }
        return nullptr;
    };
    auto step = [&](Qt::Key key, int expected) {
        auto *chip = chipFor(dialog.selectedCount());
        QVERIFY(chip);
        chip->setFocus();
        QTest::keyPress(chip, key);
        QCOMPARE(dialog.focusWidget(), chipFor(expected));
        QTest::keyRelease(dialog.focusWidget(), key);
        QCOMPARE(dialog.selectedCount(), expected);
    };
    step(Qt::Key_Right, 4);
    step(Qt::Key_Left, 3);
    dialog.selectCount(6);
    step(Qt::Key_Right, 6);
    dialog.selectCount(2);
    step(Qt::Key_Left, 2);

    auto *grid = dialog.findChild<QListWidget *>(QStringLiteral("templateGrid"));
    QVERIFY(grid);
    QCOMPARE(grid->count(), 2);
    grid->setFocus();
    QTest::qWait(20);
    const int before = grid->currentRow();
    QTest::keyPress(grid, Qt::Key_Right);
    const int expected = before < 0 ? 0 : before + 1;
    QCOMPARE(grid->currentRow(), expected);
    QTest::keyRelease(grid, Qt::Key_Right);
    QCOMPARE(dialog.selectedTemplateId(), dialog.templateIds().at(expected));
}

void TestTemplateBrowser::pageChangeWhileOpenFollowsThePage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 4);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos.mid(0, 3)));
    QVERIFY(window.waitForPreview(15000));

    TemplateBrowserDialog *picker = openPicker(window);
    QVERIFY(picker);
    QCOMPARE(picker->selectedCount(), 3);
    QVERIFY(picker->selectedTemplateId().isEmpty());

    QVERIFY(addPhotos(window, QStringList{photos.at(3)}));
    QVERIFY(picker->waitForPendingSync());
    QCOMPARE(picker->selectedCount(), 4);
    QCOMPARE(picker->templateTileCount(), 2);

    QVERIFY(addPhotos(window, QStringList{photos.first()}));
    QVERIFY(picker->waitForPendingSync());
    QCOMPARE(picker->selectedCount(), 5);
    picker->selectCount(3);
    picker->selectTemplate(picker->templateIds().first());
    QVERIFY(picker->applyEnabled());
    QVERIFY2(picker->positionNoticeText().contains(freePhotosSentence(2)),
             qPrintable(picker->positionNoticeText()));
    picker->reject();
}

void TestTemplateBrowser::chosenLayoutThatStopsFittingIsDropped()
{
    const PaperSpec a4 = paperNamed(QStringLiteral("A4"));
    const PaperSpec tiny = tinyPaper();

    TemplateBrowserDialog dialog(requestWith(a4, framesFor(3)));
    dialog.show();
    QTest::qWait(20);
    dialog.selectCount(3);
    dialog.selectTemplate(QStringLiteral("n03-equal-cols"));
    QVERIFY(dialog.applyEnabled());

    dialog.setPage(tiny, false, framesFor(3));
    QVERIFY(dialog.waitForPendingSync());
    QVERIFY(!dialog.templateMapped(QStringLiteral("n03-equal-cols")));
    QCOMPARE(dialog.selectedTemplateId(), QString());
    QVERIFY(!dialog.applyEnabled());
    QVERIFY2(dialog.paperMessageText().contains(QStringLiteral("too small")),
             qPrintable(dialog.paperMessageText()));

    dialog.setPage(a4, false, framesFor(3));
    QVERIFY(dialog.waitForPendingSync());
    dialog.selectTemplate(QStringLiteral("n03-equal-rows"));
    QVERIFY(dialog.applyEnabled());
    dialog.setPage(tiny, false, framesFor(3));
    QVERIFY(dialog.waitForPendingSync());
    QVERIFY(dialog.templateMapped(QStringLiteral("n03-equal-rows")));
    QCOMPARE(dialog.selectedTemplateId(), QStringLiteral("n03-equal-rows"));
    QVERIFY(dialog.applyEnabled());
}

void TestTemplateBrowser::activationWaitsForTheViewToFinish()
{
    TemplateBrowserDialog dialog(requestWith(paperNamed(QStringLiteral("A4")), framesFor(3)));
    dialog.show();
    QTest::qWait(20);
    dialog.selectCount(3);

    auto *grid = dialog.findChild<QListWidget *>(QStringLiteral("templateGrid"));
    QVERIFY(grid);
    grid->setCurrentRow(0);
    QVERIFY(dialog.applyEnabled());

    QSignalSpy chosen(&dialog, &TemplateBrowserDialog::templateChosen);
    QTest::keyPress(grid, Qt::Key_Return);
    QCOMPARE(chosen.count(), 0);
    QTest::keyRelease(grid, Qt::Key_Return);
    QCOMPARE(chosen.count(), 0);
    QTRY_COMPARE(chosen.count(), 1);
    QCOMPARE(chosen.first().first().toString(), dialog.templateIds().at(0));
    QCOMPARE(grid->count(), 2);
}

void TestTemplateBrowser::nudgingAPhotoDoesNotRebuildThePreviews()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 4);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos.mid(0, 3)));
    QVERIFY(window.waitForPreview(15000));

    TemplateBrowserDialog *picker = openPicker(window);
    QVERIFY(picker);
    const int rebuilds = picker->tileRebuildCount();
    const QString tileId = picker->templateIds().first();
    picker->selectTemplate(tileId);

    const QString frameId = window.document().pages.first().frames.first().id;
    QVERIFY(QMetaObject::invokeMethod(&window, "selectFrame", Qt::DirectConnection,
                                      Q_ARG(QString, frameId), Q_ARG(bool, true)));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const double startX = window.document().pages.first().frames.first().cx;
    QTest::keyPress(view, Qt::Key_Right);
    QCOMPARE(window.document().pages.first().frames.first().cx, startX + 1.0);
    QTest::keyRelease(view, Qt::Key_Right);
    QVERIFY(picker->waitForPendingSync());
    QCOMPARE(picker->tileRebuildCount(), rebuilds);
    QCOMPARE(picker->selectedTemplateId(), tileId);

    QVERIFY(addPhotos(window, QStringList{photos.at(3)}));
    QVERIFY(picker->waitForPendingSync());
    QCOMPARE(picker->tileRebuildCount(), rebuilds + 1);
    picker->reject();
}

void TestTemplateBrowser::applyingOneTemplateIsOneUndo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));

    DocumentSnapshot saved = window.document();
    QCOMPARE(saved.pages.size(), 1);
    const QString path = dir.filePath(QStringLiteral("three.ppj"));
    ProjectStore store;
    QVERIFY(store.save(path, saved, SaveMode::Normal).ok());
    const auto loaded = store.load(path);
    QVERIFY(loaded);
    qRegisterMetaType<pp::LoadedProject>("pp::LoadedProject");
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject", Qt::DirectConnection,
                                      Q_ARG(pp::LoadedProject, loaded.value()),
                                      Q_ARG(bool, false)));
    QVERIFY(window.waitForPreview(15000));
    QVERIFY(!window.windowTitle().endsWith(QStringLiteral("*")));

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    QCOMPARE(page.frames.size(), 3);
    QVERIFY(!page.hasLayout());

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(!view->composedImage().isNull());
    const quint64 compositions = view->compositionCount();

    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n03-equal-cols"))));
    QVERIFY(applied);

    const Page after = window.document().pages.first();
    QCOMPARE(after.layoutId, QStringLiteral("n03-equal-cols"));
    QCOMPARE(after.slotList.size(), 3);
    QCOMPARE(after.frames.size(), 3);
    QVERIFY(SlotGeometry::layoutConsistent(after));
    for (int i = 0; i < after.frames.size(); ++i) {
        const Frame &frame = after.frames.at(i);
        const Frame &original = page.frames.at(i);
        QCOMPARE(frame.id, original.id);
        QCOMPARE(frame.sourcePath, original.sourcePath);
        QCOMPARE(frame.sourceSha256, original.sourceSha256);
        QCOMPARE(frame.imageRotationDeg, original.imageRotationDeg);
        QCOMPARE(frame.label, original.label);
        QCOMPARE(frame.fit, FitMode::Fill);
        QCOMPARE(frame.angleDeg, 0.0);
        QVERIFY(!frame.autoPlaced);
        QCOMPARE(frame.slotId, after.slotList.at(i).id);
        const QRectF photo = SlotGeometry::slotCellMm(after, after.slotList.at(i));
        QVERIFY(std::abs(frame.cx - photo.center().x()) < 0.01);
        QVERIFY(std::abs(frame.cy - photo.center().y()) < 0.01);
        QVERIFY(std::abs(frame.width - photo.width()) < 0.01);
        QVERIFY(std::abs(frame.height - photo.height()) < 0.01);
    }

    QVERIFY(window.windowTitle().endsWith(QStringLiteral("*")));
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY2(undo->text().contains(QStringLiteral("Apply template")), qPrintable(undo->text()));
    QVERIFY2(!undo->text().contains(QStringLiteral("Layout")), qPrintable(undo->text()));

    QVERIFY(window.waitForPreview(15000));
    undo->trigger();
    QVERIFY(window.document() == before);

    QVERIFY(window.waitForPreview(15000));
    QTRY_VERIFY_WITH_TIMEOUT(view->compositionCount() > compositions, 5000);
    QTest::qWait(300);
    const quint64 rebuilds = view->compositionCount() - compositions;
    QVERIFY2(rebuilds <= 2, qPrintable(QStringLiteral("%1 page rebuilds").arg(rebuilds)));
}

void TestTemplateBrowser::applyingFromThePickerClosesIt()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));

    TemplateBrowserDialog *picker = openPicker(window);
    QVERIFY(picker);
    picker->selectTemplate(QStringLiteral("n03-equal-rows"));
    QVERIFY(picker->applyEnabled());
    picker->findChild<QPushButton *>(QStringLiteral("templateApplyButton"))->click();

    QTRY_VERIFY(!window.findChild<TemplateBrowserDialog *>());
    const Page page = window.document().pages.first();
    QCOMPARE(page.layoutId, QStringLiteral("n03-equal-rows"));
    QCOMPARE(page.slotList.size(), 3);
    QCOMPARE(page.frames.size(), 3);
    QVERIFY(SlotGeometry::layoutConsistent(page));
    for (const Frame &frame : page.frames) {
        QVERIFY(!frame.autoPlaced);
        QVERIFY(!frame.slotId.isEmpty());
    }
}

void TestTemplateBrowser::emptyPageAppliesFromThePicker()
{
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QCOMPARE(window.document().pages.first().frames.size(), 0);

    TemplateBrowserDialog *picker = openPicker(window);
    QVERIFY(picker);
    QCOMPARE(picker->selectedTemplateId(), QString());
    QVERIFY(!picker->applyEnabled());
    picker->selectCount(4);
    picker->selectTemplate(QStringLiteral("n04-grid-2x2"));
    QVERIFY(picker->applyEnabled());
    QVERIFY2(picker->positionNoticeText().contains(emptySlotsSentence(4)),
             qPrintable(picker->positionNoticeText()));
    picker->findChild<QPushButton *>(QStringLiteral("templateApplyButton"))->click();
    QTRY_VERIFY(!window.findChild<TemplateBrowserDialog *>());
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    QCOMPARE(page.layoutId, QStringLiteral("n04-grid-2x2"));
    QCOMPARE(page.slotList.size(), 4);
    QCOMPARE(page.frames.size(), 0);
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    for (const Slot &slot : page.slotList)
        QCOMPARE(view->slotState(slot.id), PageView::SlotState::Empty);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(!window.document().pages.first().hasLayout());
    QCOMPARE(window.document().pages.first().frames.size(), 0);
}

void TestTemplateBrowser::pickerMarksTheLayoutJustApplied()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));

    const QString id = QStringLiteral("n03-equal-cols");
    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied), Q_ARG(QString, id)));
    QVERIFY(applied);

    TemplateBrowserDialog *picker = openPicker(window);
    QVERIFY(picker);
    QCOMPARE(picker->currentLayoutId(), id);
    QCOMPARE(picker->selectedCount(), 3);
    QCOMPARE(picker->selectedTemplateId(), id);
    QVERIFY(picker->templateIsCurrent(id));
    QVERIFY(picker->templateMarkedChosen(id));
    QVERIFY2(picker->currentLayoutText().contains(picker->templateLabel(id)),
             qPrintable(picker->currentLayoutText()));
    QVERIFY(picker->applyEnabled());
    QCOMPARE(picker->positionNoticeText(), QStringLiteral("This layout is already on the page."));

    const DocumentSnapshot laidOut = window.document();
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    const QString undoText = undo->text();
    const bool undoEnabled = undo->isEnabled();
    picker->findChild<QPushButton *>(QStringLiteral("templateApplyButton"))->click();
    QTRY_VERIFY(!window.findChild<TemplateBrowserDialog *>());
    QVERIFY(window.document() == laidOut);
    QCOMPARE(undo->text(), undoText);
    QCOMPARE(undo->isEnabled(), undoEnabled);
}

void TestTemplateBrowser::secondClickReusesTheOpenPicker()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));

    TemplateBrowserDialog *first = openPicker(window);
    QVERIFY(first);
    TemplateBrowserDialog *second = openPicker(window);
    QCOMPARE(second, first);
    QCOMPARE(window.findChildren<TemplateBrowserDialog *>().size(), 1);

    QVERIFY(QMetaObject::invokeMethod(&window, "openTemplateBrowser", Qt::DirectConnection));
    QCOMPARE(window.findChildren<TemplateBrowserDialog *>().size(), 1);
    first->reject();
    QTest::qWait(80);
    QVERIFY(!window.findChild<TemplateBrowserDialog *>());
}

void TestTemplateBrowser::closedPickerCanReopenImmediately()
{
    MainWindow window;
    window.show();
    auto *picker = openPicker(window);
    QVERIFY(picker);
    picker->reject();
    QVERIFY(QMetaObject::invokeMethod(&window, "openTemplateBrowser"));
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    auto *reopened = window.findChild<TemplateBrowserDialog *>();
    QVERIFY(reopened && reopened->isVisible());
}

void TestTemplateBrowser::cancellingDiscardsPendingActivation()
{
    MainWindow window;
    window.show();
    const auto before = window.document();
    auto *picker = openPicker(window);
    QVERIFY(picker);
    auto *grid = picker->findChild<QListWidget *>(QStringLiteral("templateGrid"));
    QVERIFY(grid);
    grid->setCurrentRow(0);
    QVERIFY(picker->applyEnabled());
    QTest::keyPress(grid, Qt::Key_Return);
    QTest::keyRelease(grid, Qt::Key_Return);
    picker->reject();
    QCoreApplication::sendPostedEvents(picker, QEvent::MetaCall);
    QVERIFY(window.document() == before);
}

void TestTemplateBrowser::selectionSurvivesApply()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));

    const QString selected = window.document().pages.first().frames.at(1).id;
    QVERIFY(QMetaObject::invokeMethod(&window, "selectFrame", Qt::DirectConnection,
                                      Q_ARG(QString, selected), Q_ARG(bool, true)));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QCOMPARE(view->selectedFrame(), selected);

    TemplateBrowserDialog *picker = openPicker(window);
    QVERIFY(picker);
    picker->selectTemplate(QStringLiteral("n03-equal-cols"));
    picker->findChild<QPushButton *>(QStringLiteral("templateApplyButton"))->click();
    QTRY_VERIFY(!window.findChild<TemplateBrowserDialog *>());
    QVERIFY(window.waitForPreview(15000));

    QVERIFY(findFrame(window.document(), selected));
    QCOMPARE(view->selectedFrame(), selected);
}

void TestTemplateBrowser::applyingToASecondPageLeavesTheFirstAlone()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 900);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));
    const QList<Frame> firstPage = window.document().pages.first().frames;

    QVERIFY(QMetaObject::invokeMethod(&window, "addPage", Qt::DirectConnection));
    QTest::qWait(120);
    QCOMPARE(window.document().pages.size(), 2);
    QCOMPARE(window.document().currentPage, 1);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(window.document().pages.at(1).frames.size(), 3);
    const Page secondPage = window.document().pages.at(1);

    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n03-equal-cols"))));
    QVERIFY(applied);

    const DocumentSnapshot document = window.document();
    QCOMPARE(document.pages.first().frames, firstPage);
    QVERIFY(!document.pages.first().hasLayout());
    const Page laidOut = document.pages.at(1);
    QCOMPARE(laidOut.layoutId, QStringLiteral("n03-equal-cols"));
    QCOMPARE(laidOut.slotList.size(), 3);
    QCOMPARE(laidOut.frames.size(), 3);
    QVERIFY(SlotGeometry::layoutConsistent(laidOut));
    for (int i = 0; i < secondPage.frames.size(); ++i) {
        const Frame &frame = laidOut.frames.at(i);
        QCOMPARE(frame.id, secondPage.frames.at(i).id);
        QVERIFY(!frame.autoPlaced);
        QCOMPARE(frame.fit, FitMode::Fill);
        QVERIFY(!frame.slotId.isEmpty());
    }

    undoAction(window)->trigger();
    QCOMPARE(window.document().pages.first().frames, firstPage);
    QCOMPARE(window.document().pages.at(1), secondPage);
}

void TestTemplateBrowser::reapplyingTheSameLayoutChangesNothing()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));

    const QString templateId = QStringLiteral("n03-equal-rows");
    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied), Q_ARG(QString, templateId)));
    QVERIFY(applied);

    const QString path = dir.filePath(QStringLiteral("laid-out.ppj"));
    ProjectStore store;
    QVERIFY(store.save(path, window.document(), SaveMode::Normal).ok());
    const auto loaded = store.load(path);
    QVERIFY(loaded);
    qRegisterMetaType<pp::LoadedProject>("pp::LoadedProject");
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject", Qt::DirectConnection,
                                      Q_ARG(pp::LoadedProject, loaded.value()),
                                      Q_ARG(bool, false)));
    QVERIFY(!window.windowTitle().endsWith(QStringLiteral("*")));
    const DocumentSnapshot laidOutDocument = window.document();
    const Page reloaded = laidOutDocument.pages.first();
    QCOMPARE(reloaded.layoutId, templateId);
    QCOMPARE(reloaded.slotList.size(), 3);
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY(!undo->isEnabled());

    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied), Q_ARG(QString, templateId)));
    QVERIFY(applied);
    QVERIFY(window.document() == laidOutDocument);
    QVERIFY(!undo->isEnabled());
    QVERIFY(!window.windowTitle().endsWith(QStringLiteral("*")));
}

void TestTemplateBrowser::applyingADifferentLayoutReplacesTheOldOne()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));

    bool applied = true;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n03-equal-cols"))));
    QVERIFY(applied);
    const DocumentSnapshot withThree = window.document();
    QCOMPARE(withThree.pages.first().slotList.size(), 3);

    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n02-equal-stack"))));
    QVERIFY(applied);

    const Page after = window.document().pages.first();
    QCOMPARE(after.layoutId, QStringLiteral("n02-equal-stack"));
    QCOMPARE(after.slotList.size(), 2);
    QCOMPARE(after.frames.size(), 3);
    QVERIFY(SlotGeometry::layoutConsistent(after));
    int slotted = 0;
    int free = 0;
    for (const Frame &frame : after.frames) {
        if (frame.slotId.isEmpty())
            ++free;
        else
            ++slotted;
    }
    QCOMPARE(slotted, 2);
    QCOMPARE(free, 1);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QVERIFY(window.document() == withThree);
}

void TestTemplateBrowser::addingAnExtraPhotoToAFullTemplateKeepsItInTheLibrary()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 4);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(addPhotos(window, photos.mid(0, 3)));
    QVERIFY(window.waitForPreview(15000));

    const QString templateId = QStringLiteral("n03-equal-rows");
    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied), Q_ARG(QString, templateId)));
    QVERIFY(applied);

    const Page before = window.document().pages.first();
    QCOMPARE(before.frames.size(), 3);
    for (const Frame &frame : before.frames) {
        QVERIFY(!frame.autoPlaced);
        QVERIFY(!frame.slotId.isEmpty());
    }

    const QString &extra = photos.at(3);
    QVERIFY(addPhotos(window, {extra}));
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot document = window.document();
    QCOMPARE(document.pages.size(), 1);
    const Page &page = document.pages.first();
    QCOMPARE(page.layoutId, templateId);
    QCOMPARE(page.slotList, before.slotList);
    QCOMPARE(page.frames, before.frames);
    QCOMPARE(page.unusedPhotos.size(), 1);
    QCOMPARE(page.unusedPhotos.first().path, extra);
}

void TestTemplateBrowser::openingAndCancellingChangesNothing()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(addPhotos(window, photos));
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    const QString title = window.windowTitle();

    TemplateBrowserDialog *dialog = openPicker(window);
    QVERIFY(dialog);
    QVERIFY(dialog->isVisible());
    QCOMPARE(dialog->windowTitle(), QStringLiteral("Templates for this page"));
    QCOMPARE(dialog->selectedCount(), 3);
    QCOMPARE(dialog->selectedTemplateId(), QString());
    QVERIFY(!dialog->applyEnabled());
    QCOMPARE(window.document(), before);
    QCOMPARE(window.windowTitle(), title);

    dialog->reject();
    QTest::qWait(80);
    QCOMPARE(window.document(), before);
    QCOMPARE(window.windowTitle(), title);

    auto *library = window.findChild<QWidget *>(QStringLiteral("library"));
    QVERIFY(library);
    auto *add = library->findChild<QPushButton *>(QStringLiteral("addButton"));
    auto *templates = library->findChild<QPushButton *>(QStringLiteral("templatesButton"));
    QVERIFY(add && templates && templates->isVisible());
    QVERIFY(add->geometry().bottom() < templates->y());
    QVERIFY(!window.findChild<QAction *>(QStringLiteral("templatesAction")));
}

void TestTemplateBrowser::languageRebuildClosesThePicker()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path(), 3);

    MainWindow window;
    window.show();
    QTest::qWait(80);
    QVERIFY(addPhotos(window, photos));

    TemplateBrowserDialog *picker = openPicker(window);
    QVERIFY(picker);
    QCOMPARE(picker->windowTitle(), QStringLiteral("Templates for this page"));

    QMenu *languageMenu = window.findChild<QMenu *>(QStringLiteral("languageMenu"));
    QVERIFY(languageMenu);
    QAction *germanAction = nullptr;
    for (QAction *action : languageMenu->actions()) {
        if (action->text() == QStringLiteral("Deutsch"))
            germanAction = action;
    }
    QVERIFY(germanAction);
    germanAction->trigger();
    QTRY_VERIFY(i18n::activeLanguage() == QStringLiteral("de"));
    QTRY_VERIFY(!window.findChild<TemplateBrowserDialog *>());
    QCOMPARE(window.document().pages.first().frames.size(), 3);

    TemplateBrowserDialog *german = openPicker(window);
    QVERIFY(german);
    QCOMPARE(german->windowTitle(), QStringLiteral("Vorlagen für diese Seite"));
    QCOMPARE(german->findChild<QPushButton *>(QStringLiteral("templateCancelButton"))->text(),
             QStringLiteral("Abbrechen"));
    german->reject();

    QAction *hungarianAction = nullptr;
    for (QAction *action : window.findChild<QMenu *>(QStringLiteral("languageMenu"))->actions()) {
        if (action->text() == QStringLiteral("Magyar"))
            hungarianAction = action;
    }
    QVERIFY(hungarianAction);
    hungarianAction->trigger();
    QTRY_COMPARE(i18n::activeLanguage(), QStringLiteral("hu"));
    QTest::qWait(80);
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
}

QTEST_MAIN(TestTemplateBrowser)
#include "tst_template_browser.moc"
