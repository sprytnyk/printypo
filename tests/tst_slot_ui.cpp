#include "CollageTemplates.h"
#include "Document.h"
#include "ImageSource.h"
#include "MainWindow.h"
#include "PageRenderer.h"
#include "PhotoItem.h"
#include "ProjectStore.h"
#include "SlotGeometry.h"
#include "SlotLayoutEngine.h"
#include "TextGeometry.h"
#include "Translation.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFontMetrics>
#include <QImage>
#include <QImageWriter>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QSettings>
#include <QSlider>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <memory>
#include <utility>

using namespace pp;

namespace {

constexpr int kZoomBurstMs = 200;
constexpr int kStyleBurstMs = 320;

PaperSpec a4Paper()
{
    PaperSpec paper;
    paper.name = QStringLiteral("A4");
    paper.sheetWidthMm = 210.0;
    paper.sheetHeightMm = 297.0;
    paper.type = PaperType::Plain;
    return paper;
}

PaperSpec tenByFifteenPaper()
{
    PaperSpec paper;
    paper.name = QStringLiteral("10 × 15 cm");
    paper.sheetWidthMm = 100.0;
    paper.sheetHeightMm = 150.0;
    paper.type = PaperType::Glossy;
    return paper;
}

PaperSpec tinyPaper()
{
    PaperSpec paper;
    paper.name = QStringLiteral("40 × 60 mm");
    paper.sheetWidthMm = 40.0;
    paper.sheetHeightMm = 60.0;
    paper.type = PaperType::Plain;
    paper.custom = true;
    return paper;
}

QString makePhoto(const QString &directory, const QString &name, const QColor &colour,
                  QSize size = QSize(600, 400))
{
    QImage image(size, QImage::Format_RGB32);
    image.setColorSpace(QColorSpace(QColorSpace::SRgb));
    image.fill(colour);
    const QString path = QDir(directory).filePath(name);
    QImageWriter writer(path, "png");
    if (!writer.write(image))
        return {};
    return path;
}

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

int countNearCellEdge(const QImage &image, const QRectF &cell, const QColor &colour, int tolerance)
{
    int count = 0;
    for (int y = int(cell.top()); y <= int(cell.top()) + 2; ++y) {
        for (int x = int(cell.left()) + 4; x <= int(cell.right()) - 4; ++x) {
            if (x < 0 || y < 0 || x >= image.width() || y >= image.height())
                continue;
            const QRgb pixel = image.pixel(x, y);
            if (std::abs(qRed(pixel) - colour.red()) <= tolerance &&
                std::abs(qGreen(pixel) - colour.green()) <= tolerance &&
                std::abs(qBlue(pixel) - colour.blue()) <= tolerance) {
                ++count;
            }
        }
    }
    return count;
}

QList<Slot> gridSlots(int count)
{
    QList<Slot> cells;
    const int columns = count <= 2 ? std::max(1, count) : 2;
    const int rows = (count + columns - 1) / columns;
    for (int i = 0; i < count; ++i) {
        const int row = i / columns;
        const int column = i % columns;
        Slot slot;
        slot.id = QStringLiteral("slot-test-%1").arg(i);
        slot.unitRect =
            QRectF(double(column) / columns, double(row) / rows, 1.0 / columns, 1.0 / rows);
        cells.append(slot);
    }
    return cells;
}

DocumentSnapshot documentWithLayout(const QStringList &photos, int slotCount,
                                    const PaperSpec &paper = a4Paper())
{
    DocumentSnapshot document;
    Page page;
    page.id = QStringLiteral("page-test");
    page.paper = paper;
    page.slotList = gridSlots(slotCount);
    page.layoutId = QStringLiteral("hand-made");
    document.pages.append(page);
    document.currentPage = 0;

    Page built = page;
    for (int i = 0; i < photos.size() && i < slotCount; ++i) {
        Frame frame;
        frame.id = QStringLiteral("frame-test-%1").arg(i);
        frame.sourcePath = photos.at(i);
        frame.sourceSha256 = fileSha256(photos.at(i));
        frame.fit = FitMode::Fill;
        frame.autoPlaced = false;
        const auto placed = SlotLayoutEngine::placePhoto(built, built.slotList.at(i).id, frame);
        if (!placed.ok())
            return {};
        built = placed.value();
    }
    document.pages[0] = built;
    return document;
}

DocumentSnapshot documentWithFreeFrames(const QStringList &photos)
{
    DocumentSnapshot document;
    Page page;
    page.id = QStringLiteral("page-free");
    page.paper = a4Paper();
    for (int i = 0; i < photos.size(); ++i) {
        Frame frame;
        frame.id = QStringLiteral("frame-free-%1").arg(i);
        frame.sourcePath = photos.at(i);
        frame.sourceSha256 = fileSha256(photos.at(i));
        frame.cx = 60.0 + 80.0 * i;
        frame.cy = 80.0 + 100.0 * i;
        frame.width = 70.0;
        frame.height = 50.0;
        frame.fit = FitMode::Fill;
        frame.cropCenter = QPointF(0.5, 0.5);
        frame.autoPlaced = false;
        page.frames.append(frame);
    }
    document.pages.append(page);
    document.currentPage = 0;
    return document;
}

DocumentSnapshot documentWithPortraitSlot(const QString &photo)
{
    DocumentSnapshot document;
    Page page;
    page.id = QStringLiteral("page-portrait");
    page.paper.name = QStringLiteral("90 × 133,5 mm");
    page.paper.sheetWidthMm = 90.0;
    page.paper.sheetHeightMm = 133.5;
    page.paper.type = PaperType::Glossy;
    page.paper.custom = true;
    page.slotList = {Slot{QStringLiteral("slot-portrait"), QRectF(0.0, 0.0, 1.0, 1.0)}};
    page.slotStyle.marginMm = 0.0;
    page.slotStyle.gutterMm = 0.0;
    page.layoutId = QStringLiteral("hand-made");

    Frame frame;
    frame.id = QStringLiteral("frame-portrait");
    frame.sourcePath = photo;
    frame.sourceSha256 = fileSha256(photo);
    frame.fit = FitMode::Fill;
    frame.autoPlaced = false;
    const auto placed = SlotLayoutEngine::placePhoto(page, page.slotList.at(0).id, frame);
    if (placed.ok())
        page = placed.value();
    document.pages.append(page);
    document.currentPage = 0;
    return document;
}

bool loadDocument(MainWindow &window, const QTemporaryDir &dir, const DocumentSnapshot &document,
                  const QString &name)
{
    const QString path = dir.filePath(name);
    ProjectStore store;
    if (!store.save(path, document, SaveMode::Normal).ok())
        return false;
    const auto loaded = store.load(path);
    if (!loaded)
        return false;
    qRegisterMetaType<pp::LoadedProject>("pp::LoadedProject");
    if (!QMetaObject::invokeMethod(&window, "applyLoadedProject", Qt::DirectConnection,
                                   Q_ARG(pp::LoadedProject, loaded.value()), Q_ARG(bool, false))) {
        return false;
    }
    return window.waitForPreview(15000);
}

QAction *undoAction(MainWindow &window)
{
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->text() == QStringLiteral("Undo") ||
            action->text().startsWith(QStringLiteral("Undo "))) {
            return action;
        }
    }
    return nullptr;
}

bool addPhoto(MainWindow &window, const QString &path)
{
    return !path.isEmpty() && QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                                        Q_ARG(QStringList, QStringList{path}));
}

void dropFiles(PageView &view, const QPointF &position, const QStringList &paths)
{
    QMimeData mime;
    QList<QUrl> urls;
    urls.reserve(paths.size());
    for (const QString &path : paths)
        urls.append(QUrl::fromLocalFile(path));
    mime.setUrls(urls);
    QDropEvent event(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    view.dropForTest(&event);
}

void dropFrame(PageView &view, const QPointF &position, const QString &frameId)
{
    QMimeData mime;
    mime.setData(QString::fromLatin1(kFrameMimeType), frameId.toUtf8());
    QDropEvent event(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    view.dropForTest(&event);
}

void dropSource(PageView &view, const QPointF &position, const PhotoSource &source)
{
    QMimeData mime;
    mime.setData(QString::fromLatin1(kSourceMimeType), encodePhotoSourcePayload(source));
    QDropEvent event(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    view.dropForTest(&event);
}

DocumentSnapshot documentWithUnused(const QStringList &used, const QStringList &unused,
                                    int slotCount)
{
    DocumentSnapshot document = documentWithLayout(used, slotCount);
    if (document.pages.isEmpty())
        return document;
    for (const QString &path : unused) {
        PhotoSource source;
        source.path = path;
        source.sha256 = fileSha256(path);
        document.pages[0].unusedPhotos.append(source);
    }
    return document;
}

PhotoListWidget *photoListOf(MainWindow &window) { return window.findChild<PhotoListWidget *>(); }

QListWidgetItem *libraryItemForPath(MainWindow &window, const QString &path)
{
    auto *list = photoListOf(window);
    if (!list)
        return nullptr;
    for (int i = 0; i < list->count(); ++i) {
        QListWidgetItem *item = list->item(i);
        if (item->data(UnusedPathRole).toString() == path)
            return item;
    }
    return nullptr;
}

void sendWheel(PageView &view, const QPointF &position, int angle,
               Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QWheelEvent event(position, QPointF(view.mapToGlobal(position.toPoint())), QPoint(),
                      QPoint(0, angle), Qt::NoButton, modifiers, Qt::NoScrollPhase, false);
    QApplication::sendEvent(&view, &event);
}

QPointF pageToWidget(const PageView &view, const QPointF &mm)
{
    const QRectF rect = view.pageRect();
    const QSizeF page = view.pageMm();
    if (page.isEmpty())
        return {};
    return QPointF(rect.left() + mm.x() / page.width() * rect.width(),
                   rect.top() + mm.y() / page.height() * rect.height());
}

QRgb rasterPixelAtMm(const QImage &image, const QSizeF &pageMm, const QPointF &mm)
{
    if (image.isNull() || pageMm.isEmpty())
        return qRgb(0, 0, 0);
    const int x = std::clamp(int(mm.x() / pageMm.width() * image.width()), 0, image.width() - 1);
    const int y = std::clamp(int(mm.y() / pageMm.height() * image.height()), 0, image.height() - 1);
    return image.pixel(x, y);
}

const Frame *frameInSlot(const Page &page, const QString &slotId)
{
    return SlotGeometry::frameInSlot(page, slotId);
}

QDoubleSpinBox *spinNamed(MainWindow &window, const char *name)
{
    return window.findChild<QDoubleSpinBox *>(QString::fromLatin1(name));
}

void commitSpin(QDoubleSpinBox *spin)
{
    if (!spin)
        return;
    QMetaObject::invokeMethod(spin, "editingFinished");
}

QTabWidget *inspectorTabs(MainWindow &window)
{
    return window.findChild<QTabWidget *>(QStringLiteral("inspectorTabs"));
}

bool insideTab(QWidget *tabPage, QWidget *widget)
{
    return tabPage && widget && tabPage != widget && tabPage->isAncestorOf(widget);
}

bool insideViewport(QScrollArea *scroll, QWidget *widget)
{
    if (!scroll || !widget || !scroll->widget() || !scroll->widget()->isAncestorOf(widget))
        return false;
    const QRect rect(widget->mapTo(scroll->viewport(), QPoint(0, 0)), widget->size());
    return scroll->viewport()->rect().contains(rect);
}

double linearChannel(int value)
{
    const double channel = value / 255.0;
    return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
}

double relativeLuminance(const QColor &colour)
{
    return 0.2126 * linearChannel(colour.red()) + 0.7152 * linearChannel(colour.green()) +
           0.0722 * linearChannel(colour.blue());
}

double contrastRatio(const QColor &a, const QColor &b)
{
    const double first = relativeLuminance(a);
    const double second = relativeLuminance(b);
    return (std::max(first, second) + 0.05) / (std::min(first, second) + 0.05);
}

QColor colourFromStyleSheet(const QString &sheet, const QString &pattern)
{
    const QRegularExpression expression(pattern);
    const QRegularExpressionMatch match = expression.match(sheet);
    if (!match.hasMatch())
        return QColor();
    return QColor(match.captured(1));
}

int countNearColour(const QImage &image, const QColor &colour, int tolerance)
{
    int count = 0;
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            const QColor pixel = image.pixelColor(x, y);
            if (std::abs(pixel.red() - colour.red()) <= tolerance &&
                std::abs(pixel.green() - colour.green()) <= tolerance &&
                std::abs(pixel.blue() - colour.blue()) <= tolerance) {
                ++count;
            }
        }
    }
    return count;
}

bool undoLabelIs(MainWindow &window, const QString &label)
{
    QAction *action = undoAction(window);
    return action && action->text() == QStringLiteral("Undo ") + label;
}

void answerNextQuestionWith(QMessageBox::StandardButton button)
{
    auto tries = std::make_shared<int>(0);
    auto *timer = new QTimer;
    timer->setInterval(10);
    QObject::connect(timer, &QTimer::timeout, timer, [timer, button, tries] {
        if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            if (QAbstractButton *target = box->button(button))
                target->click();
            timer->stop();
            timer->deleteLater();
            return;
        }
        if (++*tries > 1000) {
            timer->stop();
            timer->deleteLater();
        }
    });
    timer->start();
}

QComboBox *paperCombo(MainWindow &window)
{
    for (QComboBox *combo : window.findChildren<QComboBox *>()) {
        if (combo->count() > 0 && combo->itemText(0).startsWith(QStringLiteral("A4")))
            return combo;
    }
    return nullptr;
}

QColor meanColourMm(const QImage &image, const QSizeF &pageMm, const QPointF &centre, double sizeMm)
{
    if (image.isNull() || pageMm.isEmpty())
        return QColor();
    const double pxPerMmX = image.width() / pageMm.width();
    const double pxPerMmY = image.height() / pageMm.height();
    const QRect area(
        QPoint(int((centre.x() - sizeMm / 2.0) * pxPerMmX),
               int((centre.y() - sizeMm / 2.0) * pxPerMmY)),
        QSize(std::max(1, int(sizeMm * pxPerMmX)), std::max(1, int(sizeMm * pxPerMmY))));
    const QRect clamped = area.intersected(image.rect());
    if (clamped.isEmpty())
        return QColor();
    qint64 red = 0;
    qint64 green = 0;
    qint64 blue = 0;
    qint64 count = 0;
    for (int y = clamped.top(); y <= clamped.bottom(); ++y) {
        for (int x = clamped.left(); x <= clamped.right(); ++x) {
            const QRgb pixel = image.pixel(x, y);
            red += qRed(pixel);
            green += qGreen(pixel);
            blue += qBlue(pixel);
            ++count;
        }
    }
    return QColor(int(red / count), int(green / count), int(blue / count));
}

class FontScale
{
public:
    explicit FontScale(double factor) : m_saved(QApplication::font())
    {
        QFont scaled = m_saved;
        if (scaled.pointSizeF() > 0.0)
            scaled.setPointSizeF(m_saved.pointSizeF() * factor);
        else
            scaled.setPixelSize(int(std::lround(m_saved.pixelSize() * factor)));
        QApplication::setFont(scaled);
    }
    ~FontScale() { QApplication::setFont(m_saved); }

    FontScale(const FontScale &) = delete;
    FontScale &operator=(const FontScale &) = delete;

private:
    QFont m_saved;
};

QImage preparedPixels(const QString &path)
{
    ImageStore store;
    const auto source = store.load(path, ImportPolicy{});
    if (!source)
        return {};
    const auto pixels = store.linear(source.value(), ColorRecipe{}, 1600);
    return pixels ? pixels.value() : QImage();
}

}

class TestSlotUi : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void clickSelectsSlotAndEscapeClears();
    void selectionSurvivesDocumentChange();
    void placeholderStates();
    void placeholdersNeverPrint();
    void fileDropOnSlotIsOneUndo();
    void backgroundDropFillsFirstEmptySlot();
    void multiFileDropIsOneUndo();
    void libraryDragMovesSwapsAndDetaches();
    void cancellingPreviewKeepsSwappedPhotos();
    void rotationFollowsPhotoAfterPlacementAndSwap_data();
    void rotationFollowsPhotoAfterPlacementAndSwap();
    void dragMovesTheFrameInsideItsSlot();
    void cropModePansTheImageInsideTheFrame();
    void cropModeKeepsFreeFrameFixed();
    void cropControls_data();
    void cropControls();
    void cropModeOnASlottedPhotoKeepsTheFrame();
    void wheelOverASlotFrameZoomsThePage();
    void keyboardShortcutsZoomThePage();
    void typedViewZoomDoesNotAddPresets();
    void viewZoomKeepsPhotoWidthEditPending();
    void middlePanKeepsWidthPending();
    void printSettingsLeaveUntouchedSizeAlone();
    void angleKeepsExactDimensions();
    void importPreservesManualPhotoEdit_data();
    void importPreservesManualPhotoEdit();
    void importPreservesPreviouslySavedCrop();
    void importAfterCropKeepsBatchVisible();
    void largeImportKeepsPhotosInTheCurrentLibrary_data();
    void largeImportKeepsPhotosInTheCurrentLibrary();
    void fileDropUsesPendingWidth();
    void importLeavesRoomForExistingText();
    void nudgeAfterCropIsASeparateEdit();
    void saveIncludesPendingEdit_data();
    void saveIncludesPendingEdit();
    void pageShortcutCommitsTypedWidth_data();
    void pageShortcutCommitsTypedWidth();
    void pageNavigationKeepsSavedProjectClean();
    void undoCannotEditAnOffscreenPhoto_data();
    void undoCannotEditAnOffscreenPhoto();
    void pageUndoKeepsPrintSettings();
    void newPageInheritsBorderlessChoice();
    void widthHeightAndAngleSpinsEditASlottedFrame();
    void canvasHandlesResizeAndTurnASlottedFrame();
    void smallerPhotoShowsPaperInsideTheCell();
    void largerPhotoIsClippedToTheCell();
    void rotatedPhotoStaysInsideTheSlotOnCanvas();
    void frameGeometryAndAngleSurviveSaveAndLoad();
    void paperChangeKeepsTheCompositionInsideTheSection();
    void frameControlsFollowSelectionAndUndo();
    void dragFullyOutIsClamped();
    void arrowNudgeFullyOutIsClamped();
    void resetPutsTheFrameBackOnItsCell();
    void clippedFrameIsAnnouncedAndHinted();
    void libraryDragPayloadForUsedAndUnused();
    void unusedSourceDropsOnEmptyCell();
    void unusedSourceDropsOnFreePage();
    void unusedSourceReplacesOccupiedCell();
    void removingFromCanvasKeepsTheLibraryEntry();
    void dragBackRemovesTheLibraryEntry();
    void removeFromLibraryIsOneUndo();
    void deleteInLibraryRemovesTheFocusedTile();
    void canvasSelectAllDeletesPhotosAndText();
    void canvasSelectsAndDeletesCells();
    void canvasCopiesAndPastesPhoto_data();
    void canvasCopiesAndPastesPhoto();
    void canvasCopiesAndPastesText();
    void textPastesStayOnSmallPages();
    void canvasSelectionStaysOnItsPage();
    void librarySelectAllDeletesPhotos();
    void librarySelectAllAndDoubleClickPlacePhotos();
    void repeatedImportsKeepIndependentPhotos_data();
    void repeatedImportsKeepIndependentPhotos();
    void fullLibraryRefusesRemoval();
    void libraryShowsARealPhotoAfterLoad();
    void libraryFitsTwoColumns();
    void libraryListAndMenuFitALargeFont();
    void sectionOutlineIsVisibleWhenFilledAndDeselected();
    void imageRotationControlWritesAndPersists();
    void legacyPaperAdjustmentMatchesOutput();
    void clipAwareHitTest();
    void danglingSlotFrameIsHitAsFree();
    void addPhotoFillsFirstEmptySlot();
    void applyLayoutToAnEmptyPageThenFill();
    void topUpFillsTheDetachedPhoto();
    void surplusFilesStayInTheTemplateLibrary();
    void filledCellDropReplacesAndUndoes();
    void hoverOnFilledCellSaysReplace();
    void multiFileDropOnFreeCanvasIsOneUndo();
    void freeCanvasLibraryDropMovesThePhoto();
    void undoPromotesSelectedCell();
    void missingStateAfterPreviewFinished();
    void fitPageStaysHiddenOnALaidOutPageThatOverflows();
    void cropWheelAfterSelectionChangeIsSafe();
    void externalReplacementCancelsWheelBurst();
    void slottedFrameControlsAreEnabled();
    void templateApplyKeepsSlotsOnALaidOutPage();
    void deleteClearsSelectedSlot();
    void invalidDropChangesNothing();
    void layoutPanelSurvivesAnEmptySelection();
    void layoutNameIsTheEnglishCatalogueName();
    void marginAndGutterAreAutomaticOrZero();
    void styleValuesClampOnSmallPaper();
    void gapControlReplacesTheMatControls();
    void oneUndoPerStyleChange();
    void splitSelectedCellAndAddPastTwelve();
    void addCellRestoresVacantQuarter();
    void removeSlotLeavesTheGap();
    void dissolveKeepsThePhotographs();
    void gapPrintsAndTheCanvasAgrees();
    void styleWritesOnlyTheEditedField();
    void layoutStyleIsLiveAndOneUndo();
    void emptyCellSelectionShowsThePagePanel();
    void layoutPanelFollowsThePage();
    void templateApplyUndoRestoresThePanel();
    void removeTheLastCellDissolvesTheLayout();
    void panelFitsALargerSystemFont();
    void inspectorTabsFollowTheSelection();
    void inspectorTabsHoldTheRightControls();
    void photoFitAndFillUseTheSelectedCell();
    void inspectorTabsManualChoicePersists();
    void inspectorTabsKeyboardSwitching();
    void inspectorTabsSwitchWithoutDocumentChanges();
    void inspectorTabsFitAt1280By720();
    void helpTabFillsTheSelectedCell();
    void removeSectionFromHelyKeepsThePhoto();
    void tabBarStaysOutsideTheScrollAndPagesOpenAtTheTop();
    void disabledTabsStayLegible();
    void languageRebuildKeepsTheOpenTab();
    void tabBarShowsAFocusRing();
    void inspectorControlsExistOnce();

private:
    QTemporaryDir m_settingsDir;
};

void TestSlotUi::initTestCase()
{
    QVERIFY(m_settingsDir.isValid());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_settingsDir.path());
    QCoreApplication::setOrganizationName(QStringLiteral("PrintypoTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PrintypoSlotUiTest"));
    QSettings().clear();
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
    qputenv("PRINTYPO_NO_RECOVERY", "1");
    qputenv("PRINTYPO_NO_SETTINGS", "1");
    qputenv("PRINTYPO_NO_CUPS", "1");
}

void TestSlotUi::clickSelectsSlotAndEscapeClears()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("one.png"), QColor(180, 80, 60));
    QVERIFY(!photo.isEmpty());
    const DocumentSnapshot document = documentWithLayout({photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    const Page page = document.pages.first();
    const QString filledSlot = page.slotList.at(0).id;
    const QString emptySlot = page.slotList.at(1).id;
    const QString frameId = frameInSlot(page, filledSlot)->id;

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.setFrameImages({});
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier,
                      view.slotRect(emptySlot).center().toPoint());
    QCOMPARE(view.selectedSlot(), emptySlot);
    QVERIFY(view.selectedFrame().isEmpty());

    QTest::keyClick(&view, Qt::Key_Escape);
    QVERIFY(view.selectedSlot().isEmpty());
    QVERIFY(view.selectedFrame().isEmpty());

    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier,
                      view.slotRect(filledSlot).center().toPoint());
    QCOMPARE(view.selectedFrame(), frameId);
    QCOMPARE(view.selectedSlot(), filledSlot);

    const QPoint padding = (view.pageRect().topLeft() + QPointF(-12, 12)).toPoint();
    QVERIFY(!view.pageRect().contains(padding));
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, padding);
    QVERIFY(view.selectedSlot().isEmpty());
    QVERIFY(view.selectedFrame().isEmpty());
}

void TestSlotUi::selectionSurvivesDocumentChange()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("one.png"), QColor(60, 120, 180));
    DocumentSnapshot document = documentWithLayout({photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    const QString slotId = document.pages.first().slotList.at(1).id;

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.setSelectedSlot(slotId);
    QCOMPARE(view.selectedSlot(), slotId);

    DocumentSnapshot moved = document;
    moved.pages[0].slotStyle.gutterMm = 3.0;
    auto restyled = SlotLayoutEngine::repair(moved.pages.at(0));
    QVERIFY(restyled.ok());
    moved.pages[0] = restyled.value();
    view.setDocument(moved);
    QCOMPARE(view.selectedSlot(), slotId);

    auto removed = SlotLayoutEngine::removeSlot(moved.pages.at(0), slotId);
    QVERIFY(removed.ok());
    DocumentSnapshot withoutSlot = moved;
    withoutSlot.pages[0] = removed.value();
    view.setDocument(withoutSlot);
    QVERIFY(view.selectedSlot().isEmpty());
}

void TestSlotUi::placeholderStates()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("one.png"), QColor(90, 160, 90));
    const DocumentSnapshot document = documentWithLayout({photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    const Page page = document.pages.first();
    const QString filledSlot = page.slotList.at(0).id;
    const QString emptySlot = page.slotList.at(1).id;
    const QString frameId = frameInSlot(page, filledSlot)->id;

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.setFrameImages({});
    QCOMPARE(view.slotState(filledSlot), PageView::SlotState::Loading);
    QCOMPARE(view.slotState(emptySlot), PageView::SlotState::Empty);
    QCOMPARE(view.slotState(QStringLiteral("slot-that-does-not-exist")),
             PageView::SlotState::Empty);

    view.setUnavailableFrames({frameId});
    QCOMPARE(view.slotState(filledSlot), PageView::SlotState::Missing);

    QImage pixels(40, 30, QImage::Format_RGB32);
    pixels.fill(QColor(90, 160, 90));
    view.setFrameImages({{frameId, pixels}});
    QCOMPARE(view.slotState(filledSlot), PageView::SlotState::Filled);
}

void TestSlotUi::placeholdersNeverPrint()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("one.png"), QColor(200, 40, 40));
    const DocumentSnapshot document = documentWithLayout({photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    const Page page = document.pages.first();
    const QString emptySlot = page.slotList.at(1).id;

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.setFrameImages({});
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    QTest::qWait(100);

    const QImage composed = view.composedImage();
    QVERIFY(!composed.isNull());
    const Slot *empty = SlotGeometry::slotById(page, emptySlot);
    QVERIFY(empty);
    const QRgb centre =
        rasterPixelAtMm(composed, view.pageMm(), SlotGeometry::slotCellMm(page, *empty).center());
    QVERIFY2(qRed(centre) >= 250 && qGreen(centre) >= 250 && qBlue(centre) >= 250,
             qPrintable(QStringLiteral("empty cell printed %1,%2,%3")
                            .arg(qRed(centre))
                            .arg(qGreen(centre))
                            .arg(qBlue(centre))));

    const QRectF cell = view.slotRect(emptySlot);
    const QImage screen = view.grab().toImage();
    int marked = 0;
    const QRect sample = cell.toRect().intersected(screen.rect());
    for (int y = sample.top(); y <= sample.bottom(); ++y) {
        for (int x = sample.left(); x <= sample.right(); ++x) {
            const QRgb pixel = screen.pixel(x, y);
            if (std::min({qRed(pixel), qGreen(pixel), qBlue(pixel)}) < 235)
                ++marked;
        }
    }
    QVERIFY2(marked > 10, qPrintable(QStringLiteral("placeholder pixels %1").arg(marked)));
}

void TestSlotUi::fileDropOnSlotIsOneUndo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("drop.png"), QColor(70, 140, 200));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({}, 4), QStringLiteral("empty.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.document().pages.first().hasLayout());

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    const Slot target = page.slotList.at(1);
    const QPointF centre = view->slotRect(target.id).center();
    QVERIFY(!centre.isNull());
    QVERIFY2(view->slotAtWidget(centre) == target.id,
             qPrintable(QStringLiteral("slot under drop point: '%1' wanted '%2'")
                            .arg(view->slotAtWidget(centre), target.id)));
    QVERIFY2(
        view->slotState(target.id) == PageView::SlotState::Empty,
        qPrintable(QStringLiteral("state before drop %1").arg(int(view->slotState(target.id)))));

    dropFiles(*view, centre, {photo});
    QVERIFY(view->slotState(target.id) != PageView::SlotState::Empty);
    QTest::qWait(50);
    QVERIFY(view->slotState(target.id) != PageView::SlotState::Missing);
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot dropped = window.document();
    const Page after = dropped.pages.first();
    QCOMPARE(after.frames.size(), 1);
    const Frame *placed = frameInSlot(after, target.id);
    QVERIFY(placed);
    QCOMPARE(placed->sourcePath, photo);
    QCOMPARE(placed->slotId, target.id);
    const QRectF expected = SlotGeometry::slotCellMm(after, target);
    QVERIFY(std::abs(placed->cx - expected.center().x()) < 0.01);
    QVERIFY(std::abs(placed->cy - expected.center().y()) < 0.01);
    QVERIFY(std::abs(placed->width - expected.width()) < 0.01);
    QVERIFY(std::abs(placed->height - expected.height()) < 0.01);
    QVERIFY(!placed->autoPlaced);

    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 1);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY(undo->isEnabled());
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::backgroundDropFillsFirstEmptySlot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("bg.png"), QColor(120, 90, 180));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({}, 4), QStringLiteral("empty.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    const QPointF background = view->pageRect().topLeft() + QPointF(4.0, 4.0);
    QVERIFY(view->pageRect().contains(background));
    QVERIFY(view->slotAtWidget(background).isEmpty());

    dropFiles(*view, background, {photo});
    QVERIFY(window.waitForPreview(15000));

    const Page after = window.document().pages.first();
    QCOMPARE(after.frames.size(), 1);
    QVERIFY(frameInSlot(after, page.slotList.at(0).id));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::multiFileDropIsOneUndo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = {
        makePhoto(dir.path(), QStringLiteral("a.png"), QColor(200, 60, 60)),
        makePhoto(dir.path(), QStringLiteral("b.png"), QColor(60, 200, 60)),
        makePhoto(dir.path(), QStringLiteral("c.png"), QColor(60, 60, 200)),
    };
    for (const QString &photo : photos)
        QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({}, 4), QStringLiteral("empty.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    const QPointF centre = view->slotRect(page.slotList.at(0).id).center();

    dropFiles(*view, centre, photos);
    QVERIFY(window.waitForPreview(15000));

    const Page after = window.document().pages.first();
    QCOMPARE(after.frames.size(), 3);
    for (int i = 0; i < photos.size(); ++i) {
        const Frame *placed = frameInSlot(after, page.slotList.at(i).id);
        QVERIFY(placed);
        QCOMPARE(placed->sourcePath, photos.at(i));
    }

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::cancellingPreviewKeepsSwappedPhotos()
{
    QTemporaryDir dir;
    const QString red = makePhoto(dir.path(), QStringLiteral("red.png"), Qt::red);
    const QString blue = makePhoto(dir.path(), QStringLiteral("blue.png"), Qt::blue);
    MainWindow window;
    window.show();
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({red, blue}, 2), QStringLiteral("swap.ppj")));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    auto *cancel = window.findChild<QPushButton *>(QStringLiteral("busyCancelButton"));
    QVERIFY(view && cancel);
    const auto page = window.document().pages.first();
    const auto first = page.frames.first().id;
    const auto second = page.frames.last().id;
    const auto before = window.previewImagesForTest();
    QVERIFY(before.value(first) != before.value(second));
    dropFrame(*view, view->slotRect(page.slotList.last().id).center(), first);
    QCOMPARE(window.document().pages.first().frames.first().sourcePath, blue);
    cancel->click();
    QVERIFY(!window.previewPending());
    const auto after = window.previewImagesForTest();
    QCOMPARE(after.value(first), before.value(second));
    QCOMPARE(after.value(second), before.value(first));
}

void TestSlotUi::rotationFollowsPhotoAfterPlacementAndSwap_data()
{
    QTest::addColumn<QString>("button");
    QTest::newRow("fill") << QStringLiteral("fillButton");
    QTest::newRow("fit") << QStringLiteral("fitButton");
}

void TestSlotUi::rotationFollowsPhotoAfterPlacementAndSwap()
{
    QFETCH(QString, button);
    QTemporaryDir dir;
    const QString red = makePhoto(dir.path(), QStringLiteral("red.png"), Qt::red);
    const QString blue = makePhoto(dir.path(), QStringLiteral("blue.png"), Qt::blue);
    MainWindow window;
    window.show();
    QVERIFY(loadDocument(window, dir, documentWithLayout({red, blue}, 2),
                         QStringLiteral("rotate.ppj")));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    auto *rotate = window.findChild<QPushButton *>(QStringLiteral("imageRotateRight"));
    auto *place = window.findChild<QPushButton *>(button);
    QVERIFY(view && rotate && place);
    const Page page = window.document().pages.first();
    const QString first = page.slotList.first().id;
    const QString second = page.slotList.last().id;
    QTest::mouseClick(view, Qt::LeftButton, {}, view->slotRect(first).center().toPoint());
    rotate->click();
    place->click();
    dropFrame(*view, view->slotRect(second).center(), frameInSlot(page, first)->id);
    const Page swapped = window.document().pages.first();
    const auto *left = frameInSlot(swapped, first);
    const auto *right = frameInSlot(swapped, second);
    QVERIFY(left && right);
    QCOMPARE(left->sourcePath, blue);
    QCOMPARE(right->sourcePath, red);
    QCOMPARE(left->angleDeg + left->imageRotationDeg, 0.0);
    QCOMPARE(right->angleDeg + right->imageRotationDeg, 90.0);
}

void TestSlotUi::libraryDragMovesSwapsAndDetaches()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("a.png"), QColor(210, 70, 70));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("b.png"), QColor(70, 70, 210));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photoA, photoB}, 4),
                         QStringLiteral("two.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    Page page = window.document().pages.first();
    const QString slot0 = page.slotList.at(0).id;
    const QString slot1 = page.slotList.at(1).id;
    const QString slot2 = page.slotList.at(2).id;
    const QString frameA = frameInSlot(page, slot0)->id;
    const QString frameB = frameInSlot(page, slot1)->id;
    const QString originalA = frameInSlot(page, slot0)->sourcePath;
    const QString originalB = frameInSlot(page, slot1)->sourcePath;

    const DocumentSnapshot beforeMove = window.document();
    dropFrame(*view, view->slotRect(slot2).center(), frameA);
    QTest::qWait(50);
    page = window.document().pages.first();
    QVERIFY(!frameInSlot(page, slot0));
    QVERIFY(frameInSlot(page, slot2));
    QCOMPARE(frameInSlot(page, slot2)->id, frameA);
    QCOMPARE(window.document().pages.first().frames.size(), 2);
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == beforeMove);

    const DocumentSnapshot beforeSwap = window.document();
    dropFrame(*view, view->slotRect(slot1).center(), frameA);
    QTest::qWait(50);
    page = window.document().pages.first();
    QCOMPARE(frameInSlot(page, slot0)->id, frameA);
    QCOMPARE(frameInSlot(page, slot1)->id, frameB);
    QCOMPARE(frameInSlot(page, slot0)->sourcePath, originalB);
    QCOMPARE(frameInSlot(page, slot1)->sourcePath, originalA);
    undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == beforeSwap);

    const DocumentSnapshot beforeDetach = window.document();
    const QPointF background = view->pageRect().topLeft() + QPointF(4.0, 4.0);
    QVERIFY(view->slotAtWidget(background).isEmpty());
    dropFrame(*view, background, frameA);
    QTest::qWait(50);
    page = window.document().pages.first();
    QVERIFY(!frameInSlot(page, slot0));
    bool free = false;
    for (const Frame &frame : page.frames) {
        if (frame.id == frameA && frame.slotId.isEmpty())
            free = true;
    }
    QVERIFY(free);
    undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == beforeDetach);
}

void TestSlotUi::dragMovesTheFrameInsideItsSlot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("pan.png"), QColor(120, 160, 90));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("pan.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QPointF centre = view->slotRect(slotId).center();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    const Frame before = *frameInSlot(window.document().pages.first(), slotId);
    const DocumentSnapshot beforeDrag = window.document();

    const QPointF start = view->slotRect(slotId).center();
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QTest::mouseMove(view, (start + QPointF(40.0, 25.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (start + QPointF(40.0, 25.0)).toPoint());
    QTest::qWait(50);

    const Frame after = *frameInSlot(window.document().pages.first(), slotId);
    QVERIFY2(after.cx > before.cx,
             qPrintable(QStringLiteral("cx %1 -> %2").arg(before.cx).arg(after.cx)));
    QVERIFY2(after.cy > before.cy,
             qPrintable(QStringLiteral("cy %1 -> %2").arg(before.cy).arg(after.cy)));
    QCOMPARE(after.width, before.width);
    QCOMPARE(after.height, before.height);
    QCOMPARE(after.angleDeg, before.angleDeg);
    QCOMPARE(after.cropCenter, before.cropCenter);
    const QRectF cellBefore = view->slotRect(slotId);
    QCOMPARE(view->slotAtWidget(cellBefore.center()), slotId);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == beforeDrag);
}

void TestSlotUi::cropModePansTheImageInsideTheFrame()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("crop-pan.png"), QColor(90, 140, 160));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("crop-pan.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QTest::mouseDClick(view, Qt::LeftButton, Qt::NoModifier,
                       view->slotRect(slotId).center().toPoint());
    QVERIFY(view->cropMode());

    const Frame before = *frameInSlot(window.document().pages.first(), slotId);
    const DocumentSnapshot beforePan = window.document();
    const QPointF start = view->slotRect(slotId).center();
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QTest::mouseMove(view, (start + QPointF(40.0, 20.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (start + QPointF(40.0, 20.0)).toPoint());
    QTest::qWait(50);

    const Frame after = *frameInSlot(window.document().pages.first(), slotId);
    QVERIFY(after.cropCenter != before.cropCenter);
    QCOMPARE(after.cx, before.cx);
    QCOMPARE(after.cy, before.cy);
    QCOMPARE(after.width, before.width);
    QCOMPARE(after.height, before.height);
    QCOMPARE(after.angleDeg, before.angleDeg);

    undoAction(window)->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == beforePan);
}

void TestSlotUi::cropModeKeepsFreeFrameFixed()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("crop-handles.png"), QColor(80, 150, 200));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithFreeFrames({photo}),
                         QStringLiteral("crop-handles.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Frame original = window.document().pages.first().frames.first();
    const QPointF centre = pageToWidget(*view, QPointF(original.cx, original.cy));
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    QCOMPARE(view->selectedFrame(), original.id);
    QTest::mouseDClick(view, Qt::LeftButton, Qt::NoModifier, centre.toPoint());
    QVERIFY2(view->cropMode(), "a double click did not enter crop mode");
    QCOMPARE(view->cropHint(), QStringLiteral("Drag to reposition. Scroll to zoom."));
    QVERIFY(!view->composedImage().isNull());
    QVERIFY(view->grab().save(evidenceDir() + QStringLiteral("/crop-free.png")));

    const QPoint corner =
        pageToWidget(*view, PhotoItem::cornerMm(original, 0)).toPoint() + QPoint(3, 3);
    QTest::mouseMove(view, corner);
    QCOMPARE(view->cursor().shape(), Qt::OpenHandCursor);
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, corner);
    const QPoint end = corner + QPoint(24, 12);
    QTest::mouseMove(view, end);
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, end);
    QVERIFY(view->cropMode());
    const Frame panned = window.document().pages.first().frames.first();
    QVERIFY(panned.cropCenter != original.cropCenter);
    Frame expected = original;
    expected.cropCenter = panned.cropCenter;
    QCOMPARE(panned, expected);

    const QPointF outside = pageToWidget(*view, QPointF(2.0, 2.0));
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, outside.toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, outside.toPoint());
    QTest::qWait(40);
    QVERIFY(!view->cropMode());
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, corner);
    QTest::mouseMove(view, corner - QPoint(28, 20));
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, corner - QPoint(28, 20));
    QVERIFY(window.document().pages.first().frames.first().width > original.width);
}

void TestSlotUi::cropControls_data()
{
    QTest::addColumn<bool>("inCell");
    QTest::newRow("free") << false;
    QTest::newRow("cell") << true;
}

void TestSlotUi::cropControls()
{
    QFETCH(bool, inCell);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("controls.png"), Qt::red);
    MainWindow window;
    window.show();
    auto document = inCell ? documentWithLayout({photo}, 4) : documentWithFreeFrames({photo});
    Frame &initial = document.pages.first().frames.first();
    initial.zoom = 1.5;
    initial.cropCenter = QPointF(0.6, 0.5);
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("controls.ppj")));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
    auto *zoom = window.findChild<QSlider *>(QStringLiteral("cropZoomSlider"));
    auto *rotate = window.findChild<QPushButton *>(QStringLiteral("imageRotateRight"));
    QVERIFY(view && crop && zoom && rotate);
    const DocumentSnapshot before = window.document();
    const Frame &frame = before.pages.first().frames.first();
    const QPoint centre = pageToWidget(*view, QPointF(frame.cx, frame.cy)).toPoint();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, centre);
    QVERIFY(!zoom->isVisible());
    crop->click();
    QVERIFY(view->cropMode());
    QVERIFY(zoom->isVisible());
    QVERIFY(rotate->isEnabled());
    for (const char *name : {"widthSpin", "heightSpin", "angleSpin", "fitButton", "fillButton",
                             "photoPageMargin", "replaceInSlotButton"}) {
        auto *control = window.findChild<QWidget *>(QString::fromLatin1(name));
        QVERIFY2(control && !control->isEnabled(), name);
    }
    QCOMPARE(window.document(), before);
    zoom->setSliderDown(true);
    zoom->setValue(20);
    zoom->setValue(150);
    zoom->setSliderDown(false);
    QCOMPARE(window.document(), before);

    sendWheel(*view, centre, 120);
    QVERIFY(zoom->value() > qRound(frame.zoom * 100));
    zoom->setSliderDown(true);
    zoom->setValue(190);
    zoom->setValue(200);
    zoom->setSliderDown(false);
    QCOMPARE(window.document().pages.first().frames.first().zoom, 2.0);
    QVERIFY(window.waitForPreview());
    QVERIFY(!view->composedImage().isNull());
    auto *percent = window.findChild<QLabel *>(QStringLiteral("cropZoomValue"));
    QVERIFY(percent);
    QCOMPARE(percent->text(), QStringLiteral("200%"));
    QVERIFY(
        window.grab().save(evidenceDir() + (inCell ? QStringLiteral("/crop-controls-cell.png")
                                                   : QStringLiteral("/crop-controls-free.png"))));
    rotate->click();
    const Frame rotated = window.document().pages.first().frames.first();
    QTest::keyClick(view, Qt::Key_Right);
    const Frame nudged = window.document().pages.first().frames.first();
    QVERIFY(nudged.cropCenter.y() > rotated.cropCenter.y());
    QCOMPARE(nudged.cropCenter.x(), rotated.cropCenter.x());
    crop->click();
    QVERIFY(!view->cropMode());
    QVERIFY(!zoom->isVisible());
    QVERIFY(spinNamed(window, "widthSpin")->isEnabled());
    DocumentSnapshot expected = before;
    Frame &edited = expected.pages.first().frames.first();
    edited.zoom = 2.0;
    edited.autoPlaced = false;
    edited.imageRotationDeg = 90.0;
    edited.cropCenter = nudged.cropCenter;
    QCOMPARE(window.document(), expected);
    auto *undo = window.undoStackForTest();
    undo->undo();
    QCOMPARE(window.document().pages.first().frames.first(), rotated);
    undo->undo();
    undo->undo();
    QVERIFY(window.document().pages.first().frames.first().zoom > frame.zoom);
    undo->undo();
    QCOMPARE(window.document(), before);
}

void TestSlotUi::cropModeOnASlottedPhotoKeepsTheFrame()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("crop-slot.png"), QColor(40, 120, 200));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("crop-slot.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const Slot &slot = page.slotList.at(0);
    const QString slotId = slot.id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QTest::mouseDClick(view, Qt::LeftButton, Qt::NoModifier,
                       view->slotRect(slotId).center().toPoint());
    QVERIFY2(view->cropMode(), "a double click did not enter crop mode");
    QCOMPARE(view->cropHint(), QStringLiteral("Drag to reposition. Scroll to zoom."));
    QVERIFY(!view->composedImage().isNull());
    QTest::qWait(30);
    QVERIFY(view->grab().save(evidenceDir() + QStringLiteral("/crop-slotted.png")));

    const DocumentSnapshot beforeCrop = window.document();
    const Frame before = *frameInSlot(page, slotId);
    const QRectF cellMm = SlotGeometry::slotCellMm(page, slot);
    QVERIFY2(
        before.width >= cellMm.width() - 0.5,
        qPrintable(QStringLiteral("frame %1 < cell %2").arg(before.width).arg(cellMm.width())));
    QVERIFY2(
        before.height >= cellMm.height() - 0.5,
        qPrintable(QStringLiteral("frame %1 < cell %2").arg(before.height).arg(cellMm.height())));

    const QPointF topLeft = pageToWidget(
        *view, QPointF(before.cx - before.width / 2.0, before.cy - before.height / 2.0));
    const QPointF insideCorner = topLeft + QPointF(4.0, 4.0);
    QTest::mouseMove(view, insideCorner.toPoint());
    QCOMPARE(view->cursor().shape(), Qt::OpenHandCursor);

    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, insideCorner.toPoint());
    QTest::mouseMove(view, (insideCorner + QPointF(45.0, 28.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (insideCorner + QPointF(45.0, 28.0)).toPoint());
    QTest::qWait(80);

    const Page after = window.document().pages.first();
    const Frame resized = *frameInSlot(after, slotId);
    QVERIFY2(view->cropMode(), "a corner drag left crop mode");
    QCOMPARE(resized.width, before.width);
    QCOMPARE(resized.height, before.height);
    QCOMPARE(resized.cx, before.cx);
    QCOMPARE(resized.cy, before.cy);
    QCOMPARE(resized.angleDeg, before.angleDeg);
    QVERIFY2(resized.width >= cellMm.width() - 0.5, "the frame shrank inside the cell");
    QVERIFY2(resized.height >= cellMm.height() - 0.5, "the frame shrank inside the cell");

    const QImage raster = view->composedImage();
    QVERIFY(!raster.isNull());
    const QSizeF pageMm = view->pageMm();
    const QColor centre = QColor(rasterPixelAtMm(raster, pageMm, cellMm.center()));
    QVERIFY2(centre.red() < 240 || centre.green() < 240 || centre.blue() < 240,
             qPrintable(QStringLiteral("the cell is blank: %1").arg(centre.name())));
    for (const QPointF &point : {QPointF(cellMm.left() + 2.0, cellMm.top() + 2.0),
                                 QPointF(cellMm.right() - 2.0, cellMm.top() + 2.0),
                                 QPointF(cellMm.left() + 2.0, cellMm.bottom() - 2.0),
                                 QPointF(cellMm.right() - 2.0, cellMm.bottom() - 2.0)}) {
        const QColor edge(rasterPixelAtMm(raster, pageMm, point));
        QVERIFY2(std::abs(edge.red() - centre.red()) <= 50 &&
                     std::abs(edge.green() - centre.green()) <= 50 &&
                     std::abs(edge.blue() - centre.blue()) <= 50,
                 qPrintable(QStringLiteral("white band at %1,%2: %3 vs %4")
                                .arg(point.x())
                                .arg(point.y())
                                .arg(edge.name(), centre.name())));
    }

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(60);
    QVERIFY(window.document() == beforeCrop);
}

void TestSlotUi::wheelOverASlotFrameZoomsThePage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("wheel.png"), QColor(90, 140, 90));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("wheel.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    const Frame before = *frameInSlot(window.document().pages.first(), slotId);
    const double pageZoom = view->viewZoom();
    QUndoStack *stack = window.undoStackForTest();
    QVERIFY(stack);
    const int edits = stack->count();

    for (int notch = 0; notch < 3; ++notch) {
        sendWheel(*view, view->slotRect(slotId).center(), 120);
        QTest::qWait(20);
    }
    QTest::qWait(kZoomBurstMs + 150);
    QVERIFY2(view->viewZoom() > pageZoom,
             qPrintable(QStringLiteral("page zoom %1 -> %2").arg(pageZoom).arg(view->viewZoom())));
    const Frame afterPageZoom = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(afterPageZoom.zoom, before.zoom);
    QCOMPARE(afterPageZoom.cx, before.cx);
    QCOMPARE(afterPageZoom.width, before.width);
    QCOMPARE(stack->count(), edits);

    QTest::mouseDClick(view, Qt::LeftButton, Qt::NoModifier,
                       view->slotRect(slotId).center().toPoint());
    QVERIFY(view->cropMode());
    const double imageZoom = frameInSlot(window.document().pages.first(), slotId)->zoom;
    const double cropPageZoom = view->viewZoom();
    for (int notch = 0; notch < 3; ++notch) {
        sendWheel(*view, view->slotRect(slotId).center(), 120);
        QTest::qWait(20);
    }
    QTest::qWait(kZoomBurstMs + 150);
    QVERIFY2(frameInSlot(window.document().pages.first(), slotId)->zoom > imageZoom,
             "crop mode must magnify the photograph");
    QCOMPARE(view->viewZoom(), cropPageZoom);

    const DocumentSnapshot cropped = window.document();
    const int cropEdits = stack->count();
    QTest::keyClick(view, Qt::Key_0, Qt::ControlModifier);
    QCOMPARE(view->viewZoom(), 1.0);
    QVERIFY(view->cropMode());
    QCOMPARE(window.document(), cropped);
    QCOMPARE(stack->count(), cropEdits);
}

void TestSlotUi::keyboardShortcutsZoomThePage()
{
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto *view = window.findChild<PageView *>();
    auto *list = photoListOf(window);
    auto *zoom = window.findChild<QComboBox *>(QStringLiteral("zoomCombo"));
    QVERIFY(view);
    QVERIFY(list);
    QVERIFY(zoom);

    const QRectF fitted = view->pageRect();
    sendWheel(*view, fitted.center(), 120);
    const QRectF oneNotch = view->pageRect();
    const QString oneNotchLabel = zoom->currentText();
    QVERIFY(oneNotch.width() > fitted.width());

    list->setFocus();
    QTest::keyClick(list, Qt::Key_0, Qt::ControlModifier);
    QCOMPARE(view->pageRect(), fitted);
    QCOMPARE(zoom->currentText(), QStringLiteral("100%"));
    QVERIFY(list->hasFocus());

    for (const auto shortcut :
         {Qt::CTRL | Qt::Key_Plus, Qt::CTRL | Qt::SHIFT | Qt::Key_Plus, Qt::CTRL | Qt::Key_Equal}) {
        QTest::keySequence(list, shortcut);
        QCOMPARE(view->pageRect(), oneNotch);
        QCOMPARE(zoom->currentText(), oneNotchLabel);
        QVERIFY(list->hasFocus());
        QTest::keyClick(list, Qt::Key_Minus, Qt::ControlModifier);
        QCOMPARE(view->pageRect(), fitted);
        QVERIFY(list->hasFocus());
    }

    QWindow *topLevel = window.windowHandle();
    QTest::keyClick(topLevel, Qt::Key_Equal, Qt::ControlModifier);
    QCOMPARE(view->pageRect(), oneNotch);
    QVERIFY(list->hasFocus());
    view->setFocus();
    const DocumentSnapshot before = window.document();
    const QPoint start = view->mapTo(&window, view->rect().center());
    const QPoint offset(43, 29);
    QTest::keyPress(topLevel, Qt::Key_Space);
    QTest::keyClick(topLevel, Qt::Key_Left);
    const QRectF keyboardPanned = oneNotch.translated(-32, 0);
    QCOMPARE(view->pageRect(), keyboardPanned);
    QTest::mousePress(topLevel, Qt::LeftButton, Qt::NoModifier, start);
    QTest::mouseMove(topLevel, start + offset);
    QTest::mouseRelease(topLevel, Qt::LeftButton, Qt::NoModifier, start + offset);
    QTest::keyRelease(topLevel, Qt::Key_Space);
    QCOMPARE(view->pageRect(), keyboardPanned.translated(offset));
    QCOMPARE(window.document(), before);
}

void TestSlotUi::typedViewZoomDoesNotAddPresets()
{
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto *view = window.findChild<PageView *>();
    auto *zoom = window.findChild<QComboBox *>(QStringLiteral("zoomCombo"));
    QVERIFY(view && zoom);
    const int presets = zoom->count();
    sendWheel(*view, view->pageRect().center(), 120);
    QVERIFY(zoom->lineEdit());
    QTest::mouseClick(window.windowHandle(), Qt::LeftButton, {},
                      zoom->lineEdit()->mapTo(&window, zoom->lineEdit()->rect().center()));
    QVERIFY(zoom->hasFocus());
    for (const auto &text : {QStringLiteral("150"), QStringLiteral("75%")}) {
        zoom->lineEdit()->selectAll();
        QTest::keyClicks(zoom, text);
        QTest::keyClick(zoom, Qt::Key_Return);
        QCOMPARE(view->viewZoom(), text == QStringLiteral("150") ? 1.5 : 0.75);
        QCOMPARE(zoom->count(), presets);
    }
}

void TestSlotUi::viewZoomKeepsPhotoWidthEditPending()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("zoom-width.png"), Qt::red);
    QVERIFY(!photo.isEmpty());
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photo})));
    auto *view = window.findChild<PageView *>();
    auto *width = spinNamed(window, "widthSpin");
    auto *zoom = window.findChild<QComboBox *>(QStringLiteral("zoomCombo"));
    QVERIFY(view && width && width->isVisible() && zoom);
    auto *undo = window.undoStackForTest();
    const int undoCount = undo->count();
    const int undoIndex = undo->index();
    const DocumentSnapshot before = window.document();
    const QRectF fitted = view->pageRect();

    width->setFocus();
    QVERIFY(width->hasFocus());
    width->selectAll();
    QTest::keyClicks(width, "5");
    QCOMPARE(width->value(), 5.0);
    QCOMPARE(window.document(), before);

    QWindow *topLevel = window.windowHandle();
    QTest::keyClick(topLevel, Qt::Key_Equal, Qt::ControlModifier);
    QVERIFY(view->pageRect().width() > fitted.width());
    QVERIFY(width->hasFocus());
    QCOMPARE(window.document(), before);
    QCOMPARE(undo->count(), undoCount);
    QCOMPARE(undo->index(), undoIndex);

    QTest::keyClick(topLevel, Qt::Key_0, Qt::ControlModifier);
    QCOMPARE(view->pageRect(), fitted);
    QVERIFY(width->hasFocus());
    QCOMPARE(width->value(), 5.0);
    QCOMPARE(window.document(), before);
    QCOMPARE(undo->count(), undoCount);
    QCOMPARE(undo->index(), undoIndex);

    zoom->showPopup();
    QTRY_VERIFY(zoom->view()->isVisible());
    QTest::keyClick(zoom->view(), Qt::Key_Down);
    QTest::keyClick(zoom->view(), Qt::Key_Return);
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QCOMPARE(view->viewZoom(), 2.0);
    QVERIFY(width->hasFocus());
    QCOMPARE(width->value(), 5.0);
    QCOMPARE(window.document(), before);
    QCOMPARE(undo->count(), undoCount);
    QCOMPARE(undo->index(), undoIndex);

    QTest::keyClick(topLevel, Qt::Key_Return);
    QCOMPARE(window.document().pages.first().frames.first().width, 50.0);
    QCOMPARE(undo->count(), undoCount + 1);
}

void TestSlotUi::middlePanKeepsWidthPending()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("pan.png"), Qt::red);
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(addPhoto(window, photo));
    auto *view = window.findChild<PageView *>();
    auto *width = spinNamed(window, "widthSpin");
    QVERIFY(view && width && width->isEnabled());
    view->setViewZoom(2);
    const DocumentSnapshot before = window.document();
    auto *undo = window.undoStackForTest();
    const int undoIndex = undo->index();

    width->setFocus();
    width->selectAll();
    QTest::keyClicks(width, "5");
    const QPoint start = view->pageRect().center().toPoint();
    const QPoint end = start + QPoint(20, 0);
    QTest::mousePress(view, Qt::MiddleButton, Qt::NoModifier, start);
    QTest::mouseMove(view, end);
    QTest::mouseRelease(view, Qt::MiddleButton, Qt::NoModifier, end);
    QCOMPARE(view->pageRect().center().toPoint(), end);
    QCOMPARE(undo->index(), undoIndex);
    QCOMPARE(window.document(), before);
    QVERIFY(width->hasFocus());
    QCOMPARE(width->value(), 5.0);
}

void TestSlotUi::printSettingsLeaveUntouchedSizeAlone()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("print.png"), Qt::red, QSize(401, 253));
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(addPhoto(window, photo));
    auto *width = spinNamed(window, "widthSpin");
    auto *settings = window.findChild<QPushButton *>(QStringLiteral("printSettingsButton"));
    QVERIFY(width && settings);
    const DocumentSnapshot before = window.document();
    const int undoIndex = window.undoStackForTest()->index();

    width->setFocus();
    QVERIFY(width->hasFocus());
    QTest::mouseClick(settings, Qt::LeftButton);
    QTRY_VERIFY(!width->hasFocus());
    QCOMPARE(window.undoStackForTest()->index(), undoIndex);
    QCOMPARE(window.document(), before);
}

void TestSlotUi::angleKeepsExactDimensions()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("angle.png"), Qt::red, QSize(401, 253));
    MainWindow window;
    QVERIFY(addPhoto(window, photo));
    auto *angle = spinNamed(window, "angleSpin");
    QVERIFY(angle);
    const Frame before = window.document().pages.first().frames.first();

    angle->setValue(17);
    commitSpin(angle);
    const Frame after = window.document().pages.first().frames.first();
    QCOMPARE(after.angleDeg, 17.0);
    QCOMPARE(after.width, before.width);
    QCOMPARE(after.height, before.height);
}

void TestSlotUi::importPreservesManualPhotoEdit_data()
{
    QTest::addColumn<QString>("edit");
    QTest::newRow("nudge") << QStringLiteral("nudge");
    QTest::newRow("rotate") << QStringLiteral("rotate");
    QTest::newRow("crop") << QStringLiteral("crop");
}

void TestSlotUi::importPreservesManualPhotoEdit()
{
    QFETCH(QString, edit);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("first.png"), Qt::red);
    const QString second =
        makePhoto(dir.path(), QStringLiteral("second.png"), Qt::blue, QSize(600, 450));
    MainWindow window;
    window.show();
    QVERIFY(addPhoto(window, photo));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const DocumentSnapshot initial = window.document();

    if (edit == QStringLiteral("nudge")) {
        QTest::keyClick(view, Qt::Key_Right);
    } else if (edit == QStringLiteral("rotate")) {
        QVERIFY(QMetaObject::invokeMethod(&window, "rotateImageBy", Q_ARG(double, 90.0)));
    } else {
        view->setCropMode(true);
        sendWheel(*view, view->pageRect().center(), 120);
        view->flushWheelBurst();
    }
    const DocumentSnapshot edited = window.document();
    QVERIFY(edited != initial);

    QVERIFY(addPhoto(window, second));
    const DocumentSnapshot after = window.document();
    const auto &frames = after.pages.first().frames;
    QCOMPARE(frames.size(), 2);
    QCOMPARE(frames.first(), edited.pages.first().frames.first());
    QCOMPARE(frames.last().width / frames.last().height, 4.0 / 3.0);

    constexpr double ppi = 101.6;
    ImageStore store;
    PageRenderer renderer(store);
    const auto beforeImport = renderer.renderPage(edited, 0, ppi);
    const auto afterImport = renderer.renderPage(after, 0, ppi);
    QVERIFY(beforeImport);
    QVERIFY(afterImport);
    const int originalPixels = countNearColour(beforeImport.value(), Qt::red, 5);
    QVERIFY(originalPixels > 0);
    QCOMPARE(countNearColour(afterImport.value(), Qt::red, 5), originalPixels);
    QVERIFY(countNearColour(afterImport.value(), Qt::blue, 5) > 0);

    auto *undo = window.undoStackForTest();
    undo->undo();
    QCOMPARE(window.document(), edited);
    undo->undo();
    QCOMPARE(window.document(), initial);
}

void TestSlotUi::importPreservesPreviouslySavedCrop()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("old.png"), Qt::red);
    const QString next = makePhoto(dir.path(), QStringLiteral("next.png"), Qt::blue);
    DocumentSnapshot document = documentWithFreeFrames({photo});
    Frame &frame = document.pages.first().frames.first();
    frame.autoPlaced = true;
    frame.zoom = 1.5;
    frame.imageRotationDeg = 90;
    MainWindow window;
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("old.ppj")));
    const Frame before = window.document().pages.first().frames.first();
    QVERIFY(addPhoto(window, next));
    QCOMPARE(window.document().pages.first().frames.size(), 2);
    QCOMPARE(window.document().pages.first().frames.first(), before);
}

void TestSlotUi::importAfterCropKeepsBatchVisible()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("first.png"), Qt::red);
    MainWindow window;
    DocumentSnapshot document = documentWithFreeFrames({photo});
    Frame &frame = document.pages.first().frames.first();
    frame.cx = 105;
    frame.cy = 148.5;
    frame.width = 147;
    frame.height = 98;
    frame.zoom = 1.5;
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("cropped.ppj")));
    const DocumentSnapshot before = window.document();

    QStringList paths;
    for (int i = 0; i < 5; ++i)
        paths.append(makePhoto(dir.path(), QStringLiteral("%1.png").arg(i), Qt::blue));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Q_ARG(QStringList, paths)));

    const DocumentSnapshot after = window.document();
    const Page &page = after.pages.first();
    QCOMPARE(page.frames.size(), paths.size() + 1);
    QCOMPARE(page.frames.first(), before.pages.first().frames.first());

    const QRectF sheet(QPointF(), sheetSizeMm(page));
    QList<QRectF> occupied;
    for (const Frame &placed : page.frames) {
        const QRectF bounds = PhotoItem::frameQuadMm(placed).boundingRect();
        QVERIFY(sheet.contains(bounds));
        for (const QRectF &other : std::as_const(occupied))
            QVERIFY(!bounds.intersects(other));
        occupied.append(bounds);
    }

    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);
}

void TestSlotUi::largeImportKeepsPhotosInTheCurrentLibrary_data()
{
    QTest::addColumn<bool>("fillPage");
    QTest::newRow("full page") << true;
    QTest::newRow("automatic grid") << false;
}

void TestSlotUi::largeImportKeepsPhotosInTheCurrentLibrary()
{
    QFETCH(bool, fillPage);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("first.png"), Qt::red, {120, 80});
    QVERIFY(!photo.isEmpty());
    DocumentSnapshot document = documentWithFreeFrames({});
    Page &page = document.pages.first();
    page.paper = tenByFifteenPaper();
    page.landscape = true;

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("full.ppj")));
    auto *add = window.findChild<QPushButton *>(QStringLiteral("addButton"));
    auto *list = photoListOf(window);
    QVERIFY(add && list);
    const auto choosePhotos = [&](const QStringList &files) {
        QTimer::singleShot(0, &window, [directory = dir.path(), files] {
            auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            QVERIFY(picker);
            QTimer::singleShot(1000, picker, &QFileDialog::reject);
            picker->setDirectory(directory);
            auto *name = picker->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
            QVERIFY(name);
            QStringList names;
            for (const QString &path : files)
                names.append(QLatin1Char('"') + QFileInfo(path).fileName() + QLatin1Char('"'));
            name->setText(names.join(QLatin1Char(' ')));
            QMetaObject::invokeMethod(picker, "accept", Qt::QueuedConnection);
        });
        QTest::mouseClick(add, Qt::LeftButton);
    };
    choosePhotos({photo});
    QCOMPARE(window.document().pages.first().frames.size(), 1);
    if (fillPage) {
        auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
        auto *margin = spinNamed(window, "photoPageMargin");
        QVERIFY(fill && margin);
        margin->setValue(0.0);
        fill->click();
    }
    const DocumentSnapshot before = window.document();
    QStringList paths;
    for (int i = 0; i < 22; ++i)
        paths.append(
            makePhoto(dir.path(), QStringLiteral("next-%1.png").arg(i), Qt::blue, {120, 80}));
    QVERIFY(!paths.contains(QString()));
    choosePhotos(paths);

    const DocumentSnapshot after = window.document();
    QCOMPARE(after.pages.size(), 1);
    QCOMPARE(after.currentPage, 0);
    const Page &imported = after.pages.first();
    QVERIFY(!imported.unusedPhotos.isEmpty());
    QCOMPARE(list->count(), paths.size() + 1);
    QSet<QString> importedPaths;
    for (const Frame &frame : imported.frames) {
        QVERIFY(frame.width > 0.0 && frame.height > 0.0);
        importedPaths.insert(frame.sourcePath);
    }
    for (const PhotoSource &source : imported.unusedPhotos) {
        QVERIFY(libraryItemForPath(window, source.path));
        importedPaths.insert(source.path);
    }
    paths.append(photo);
    QCOMPARE(importedPaths, QSet<QString>(paths.cbegin(), paths.cend()));
    if (fillPage)
        QCOMPARE(imported.frames, before.pages.first().frames);

    ImageStore images;
    PageRenderer renderer(images);
    const auto rendered = renderer.renderPage(after, after.currentPage, 101.6);
    QVERIFY(rendered);
    QVERIFY(countNearColour(rendered.value(), Qt::red, 5) > 0);
    if (!fillPage)
        QVERIFY(countNearColour(rendered.value(), Qt::blue, 5) > 0);

    const QString path = dir.filePath(QStringLiteral("imported.ppj"));
    ProjectStore store;
    QVERIFY(store.save(path, after, SaveMode::Normal));
    const auto reopened = store.load(path);
    QVERIFY(reopened);
    QCOMPARE(reopened->document, after);

    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);
    window.undoStackForTest()->redo();
    QCOMPARE(window.document(), after);
}

void TestSlotUi::fileDropUsesPendingWidth()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("first.png"), Qt::red);
    const QString next = makePhoto(dir.path(), QStringLiteral("next.png"), Qt::blue);
    QVERIFY(!next.isEmpty());
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(addPhoto(window, photo));
    auto *view = window.findChild<PageView *>();
    auto *width = spinNamed(window, "widthSpin");
    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    auto *margin = spinNamed(window, "photoPageMargin");
    QVERIFY(view && width && fill && margin);
    margin->setValue(0.0);
    fill->click();
    const DocumentSnapshot before = window.document();
    QCOMPARE(before.pages.first().frames.first().width, sheetSizeMm(before.pages.first()).width());

    width->setFocus();
    QVERIFY(width->hasFocus());
    width->selectAll();
    QTest::keyClicks(width, "5");
    QCOMPARE(window.document(), before);
    dropFiles(*view, view->pageRect().center(), {next});

    const DocumentSnapshot after = window.document();
    QCOMPARE(after.pages.first().frames.first().width, 50.0);
    QCOMPARE(after.pages.size(), 1);
    QCOMPARE(after.pages.first().frames.size(), 2);
    QCOMPARE(after.pages.first().frames.last().sourcePath, next);

    auto *undo = window.undoStackForTest();
    undo->undo();
    QCOMPARE(window.document().pages.first().frames.size(), 1);
    QCOMPARE(window.document().pages.first().frames.first().width, 50.0);
    undo->undo();
    QCOMPARE(window.document(), before);
}

void TestSlotUi::importLeavesRoomForExistingText()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("photo.png"), Qt::blue);
    DocumentSnapshot document = documentWithFreeFrames({});
    TextItem caption;
    caption.id = QStringLiteral("caption");
    caption.text = QStringLiteral("Caption");
    caption.cx = 105.0;
    caption.cy = 148.5;
    document.pages.first().texts.append(caption);

    MainWindow window;
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("caption.ppj")));
    const DocumentSnapshot before = window.document();
    QVERIFY(addPhoto(window, photo));

    const DocumentSnapshot after = window.document();
    QCOMPARE(after.pages.size(), 1);
    const Page &page = after.pages.first();
    QCOMPARE(page.texts, before.pages.first().texts);
    QCOMPARE(page.frames.size(), 1);
    const QRectF photoBounds = PhotoItem::frameQuadMm(page.frames.first()).boundingRect();
    const QRectF captionBounds = TextGeometry::textQuadMm(page.texts.first()).boundingRect();
    QVERIFY(!photoBounds.intersects(captionBounds));
}

void TestSlotUi::nudgeAfterCropIsASeparateEdit()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("crop.png"), Qt::red);
    MainWindow window;
    window.show();
    QVERIFY(addPhoto(window, photo));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const DocumentSnapshot before = window.document();
    const Frame &original = before.pages.first().frames.first();

    view->setCropMode(true);
    sendWheel(*view, view->pageRect().center(), 120);
    QTest::keyClick(view, Qt::Key_Right);
    view->flushWheelBurst();
    const Frame moved = window.document().pages.first().frames.first();
    QVERIFY(moved.zoom > original.zoom);
    QCOMPARE(moved.cx, original.cx);
    QCOMPARE(moved.cy, original.cy);
    QVERIFY(moved.cropCenter.x() < original.cropCenter.x());

    auto *undo = window.undoStackForTest();
    undo->undo();
    const Frame cropped = window.document().pages.first().frames.first();
    QCOMPARE(cropped.zoom, moved.zoom);
    QCOMPARE(cropped.cx, original.cx);
    QCOMPARE(cropped.cropCenter, original.cropCenter);
    undo->undo();
    QCOMPARE(window.document(), before);
}

void TestSlotUi::saveIncludesPendingEdit_data()
{
    QTest::addColumn<bool>("crop");
    QTest::newRow("width") << false;
    QTest::newRow("crop") << true;
}

void TestSlotUi::saveIncludesPendingEdit()
{
    QFETCH(bool, crop);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("photo.png"), Qt::red);
    const QString path = dir.filePath(QStringLiteral("pending.ppj"));
    MainWindow window;
    window.show();
    QVERIFY(addPhoto(window, photo));
    QVERIFY(window.waitForPreview());

    QTimer::singleShot(0, &window, [path] {
        auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        dialog->selectFile(path);
        QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
    });
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectAs"));
    QVERIFY(QFile::exists(path));

    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    if (crop) {
        auto *view = window.findChild<PageView *>();
        QVERIFY(view);
        view->setFocus();
        view->setCropMode(true);
        sendWheel(*view, view->pageRect().center(), 120);
    } else {
        auto *width = spinNamed(window, "widthSpin");
        QVERIFY(width);
        width->setFocus();
        width->selectAll();
        QTest::keyClicks(width, "5");
        QCOMPARE(width->value(), 5.0);
    }

    QTest::keyClick(window.windowHandle(), Qt::Key_S, Qt::ControlModifier);
    const auto saved = ProjectStore().load(path);
    QVERIFY(saved);
    const Frame &frame = saved.value().document.pages.first().frames.first();
    if (crop)
        QVERIFY(frame.zoom > 1.0);
    else
        QCOMPARE(frame.width, 50.0);
    QCOMPARE(window.document(), saved.value().document);
    QVERIFY(!window.windowTitle().endsWith('*'));
}

void TestSlotUi::pageShortcutCommitsTypedWidth_data()
{
    QTest::addColumn<bool>("duplicate");
    QTest::addColumn<bool>("cropPending");
    QTest::addColumn<bool>("clickCopyButton");
    QTest::newRow("new") << false << false << false;
    QTest::newRow("copy") << true << false << false;
    QTest::newRow("new with a crop") << false << true << false;
    QTest::newRow("copy with a crop") << true << true << false;
    QTest::newRow("click copy with a crop") << true << true << true;
}

void TestSlotUi::pageShortcutCommitsTypedWidth()
{
    QFETCH(bool, duplicate);
    QFETCH(bool, cropPending);
    QFETCH(bool, clickCopyButton);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("photo.png"), Qt::red);
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(addPhoto(window, photo));
    auto *width = spinNamed(window, "widthSpin");
    QVERIFY(width && width->isEnabled());
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview());
    const DocumentSnapshot before = window.document();
    width->setFocus();
    QVERIFY(width->hasFocus());
    width->selectAll();
    QTest::keyClicks(width, "5");
    QCOMPARE(window.document(), before);
    if (cropPending) {
        auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
        QVERIFY(crop);
        QTest::mouseClick(crop, Qt::LeftButton);
        QVERIFY(view->cropMode());
        QVERIFY(!width->isEnabled());
        QCOMPARE(window.document().pages.first().frames.first().width, 50.0);
        sendWheel(*view, view->pageRect().center(), 120);
    }

    if (clickCopyButton) {
        QPushButton *copy = nullptr;
        for (auto *button : window.findChildren<QPushButton *>()) {
            if (button->toolTip() == QStringLiteral("Copy the page")) {
                copy = button;
                break;
            }
        }
        QVERIFY(copy);
        QTest::mouseClick(copy, Qt::LeftButton);
    } else if (duplicate) {
        QTest::keyClick(window.windowHandle(), Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    } else {
        QTest::keyClick(window.windowHandle(), Qt::Key_N, Qt::ControlModifier);
    }

    const DocumentSnapshot after = window.document();
    QCOMPARE(after.pages.size(), 2);
    const Frame &edited = after.pages.first().frames.first();
    QCOMPARE(edited.width, 50.0);
    if (cropPending)
        QVERIFY(edited.zoom > before.pages.first().frames.first().zoom);
    if (duplicate) {
        const Frame &copy = after.pages.last().frames.first();
        QCOMPARE(copy.width, edited.width);
        QCOMPARE(copy.zoom, edited.zoom);
        QCOMPARE(copy.cropCenter, edited.cropCenter);
    }

    auto *undo = window.undoStackForTest();
    undo->undo();
    const DocumentSnapshot resized = window.document();
    QCOMPARE(resized.pages.size(), 1);
    QCOMPARE(resized.pages.first().frames.first(), edited);
    undo->undo();
    if (cropPending) {
        const DocumentSnapshot beforeCrop = window.document();
        QCOMPARE(beforeCrop.pages.first().frames.first().width, 50.0);
        QCOMPARE(beforeCrop.pages.first().frames.first().zoom,
                 before.pages.first().frames.first().zoom);
        undo->undo();
    }
    QCOMPARE(window.document(), before);
}

void TestSlotUi::pageNavigationKeepsSavedProjectClean()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    MainWindow window;
    DocumentSnapshot document = documentWithFreeFrames({});
    Page second = document.pages.first();
    second.id = QStringLiteral("second");
    document.pages.append(second);
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("pages.ppj")));
    QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 1)));
    QCOMPARE(window.document().currentPage, 1);
    QVERIFY(!window.windowTitle().endsWith('*'));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QVERIFY(window.windowTitle().endsWith('*'));
    QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 0)));
    QVERIFY(window.windowTitle().endsWith('*'));
}

void TestSlotUi::undoCannotEditAnOffscreenPhoto_data()
{
    QTest::addColumn<QString>("setting");
    QTest::newRow("project quality") << QStringLiteral("qualityCombo");
    QTest::newRow("page borderless") << QStringLiteral("borderlessCombo");
}

void TestSlotUi::undoCannotEditAnOffscreenPhoto()
{
    QFETCH(QString, setting);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("one.png"), Qt::red);
    MainWindow window;
    window.show();
    QVERIFY(addPhoto(window, photo));
    QVERIFY(QMetaObject::invokeMethod(&window, "duplicatePage"));
    QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 0)));
    auto *combo = window.findChild<QComboBox *>(setting);
    auto *view = window.findChild<PageView *>();
    auto *brightness = window.findChild<QSlider *>(QStringLiteral("brightnessSlider"));
    QVERIFY(combo && view && brightness);
    const DocumentSnapshot original = window.document();
    combo->setCurrentIndex(2);
    QVERIFY(window.document() != original);
    const DocumentSnapshot configured = window.document();
    QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 1)));
    QVERIFY(window.waitForPreview());
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, view->pageRect().center().toPoint());
    QVERIFY(brightness->isEnabled());

    window.undoStackForTest()->undo();
    const DocumentSnapshot restored = window.document();
    QCOMPARE(restored.pages, QList<Page>{configured.pages.first()});
    QCOMPARE(restored.draftQuality, configured.draftQuality);
    QVERIFY(view->selectedFrame().isEmpty());
    QVERIFY(!brightness->isEnabled());
    QTest::keyClick(brightness, Qt::Key_Right);
    QCOMPARE(window.document(), restored);
}

void TestSlotUi::pageUndoKeepsPrintSettings()
{
    MainWindow window;
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    auto *quality = window.findChild<QComboBox *>(QStringLiteral("qualityCombo"));
    auto *colour = window.findChild<QComboBox *>(QStringLiteral("colorCombo"));
    QVERIFY(quality && colour);
    quality->setCurrentIndex(2);
    colour->setCurrentIndex(1);
    QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 0)));

    auto *undo = window.undoStackForTest();
    undo->undo();
    QVERIFY(window.document().recipe.grayscale);
    QVERIFY(window.document().draftQuality);
    QCOMPARE(window.document().pages.size(), 1);
    QCOMPARE(window.document().currentPage, 0);
    undo->redo();
    QVERIFY(window.document().draftQuality);
    QVERIFY(window.document().recipe.grayscale);
    QCOMPARE(window.document().pages.size(), 2);
}

void TestSlotUi::newPageInheritsBorderlessChoice()
{
    MainWindow window;
    auto *combo = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(combo);
    combo->setCurrentIndex(combo->findData(int(BorderlessOverride::On)));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QCOMPARE(window.document().pages.last().borderlessOverride, BorderlessOverride::On);
    QVERIFY(window.borderlessConsistentForTest());
}

void TestSlotUi::widthHeightAndAngleSpinsEditASlottedFrame()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("spins.png"), QColor(200, 60, 60));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("spins-edit.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());

    auto *width = spinNamed(window, "widthSpin");
    auto *height = spinNamed(window, "heightSpin");
    auto *angle = spinNamed(window, "angleSpin");
    QVERIFY(width);
    QVERIFY(height);
    QVERIFY(angle);
    QVERIFY(width->isEnabled());
    QVERIFY(height->isEnabled());
    QVERIFY(angle->isEnabled());

    const Slot *slot = SlotGeometry::slotById(page, slotId);
    QVERIFY(slot);
    const QRectF cell = SlotGeometry::slotCellMm(page, *slot);
    const Frame before = *frameInSlot(window.document().pages.first(), slotId);
    const DocumentSnapshot beforeEdit = window.document();

    width->setValue(cell.width() / 20.0);
    commitSpin(width);
    QTest::qWait(50);
    Frame after = *frameInSlot(window.document().pages.first(), slotId);
    QVERIFY2(
        std::abs(after.width - cell.width() / 2.0) < 0.06,
        qPrintable(QStringLiteral("width %1 wanted %2").arg(after.width).arg(cell.width() / 2.0)));
    QCOMPARE(after.cx, before.cx);
    QCOMPARE(after.cy, before.cy);

    height->setValue(cell.height() / 20.0);
    commitSpin(height);
    QTest::qWait(50);
    after = *frameInSlot(window.document().pages.first(), slotId);
    QVERIFY2(std::abs(after.height - cell.height() / 2.0) < 0.06,
             qPrintable(QStringLiteral("height %1").arg(after.height)));

    angle->setValue(20.0);
    commitSpin(angle);
    QTest::qWait(50);
    after = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(after.angleDeg, 20.0);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    undo->trigger();
    QTest::qWait(50);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == beforeEdit);
}

void TestSlotUi::canvasHandlesResizeAndTurnASlottedFrame()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("handles.png"), QColor(60, 90, 200));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("handles.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    const Frame before = *frameInSlot(window.document().pages.first(), slotId);

    const QPointF corner(before.cx + before.width / 2.0, before.cy + before.height / 2.0);
    const QPointF cornerWidget = pageToWidget(*view, corner);
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, cornerWidget.toPoint());
    QTest::mouseMove(view, (cornerWidget + QPointF(40.0, 30.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (cornerWidget + QPointF(40.0, 30.0)).toPoint());
    QTest::qWait(50);

    Frame resized = *frameInSlot(window.document().pages.first(), slotId);
    QVERIFY2(resized.width > before.width,
             qPrintable(QStringLiteral("width %1 -> %2").arg(before.width).arg(resized.width)));
    QVERIFY2(resized.height > before.height,
             qPrintable(QStringLiteral("height %1 -> %2").arg(before.height).arg(resized.height)));
    QVERIFY(std::abs((resized.cx - resized.width / 2.0) - (before.cx - before.width / 2.0)) < 0.6);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    const Frame again = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(again.width, before.width);
    const QPointF centreWidget = pageToWidget(*view, QPointF(again.cx, again.cy));
    const QPointF topMid = pageToWidget(*view, QPointF(again.cx, again.cy - again.height / 2.0));
    QPointF direction = topMid - centreWidget;
    const double length = std::hypot(direction.x(), direction.y());
    QVERIFY(length > 1.0);
    direction /= length;
    const QPointF rotateHandle = topMid + direction * 30.0;
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, rotateHandle.toPoint());
    QTest::mouseMove(view, pageToWidget(*view, QPointF(again.cx + 40.0, again.cy)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        pageToWidget(*view, QPointF(again.cx + 40.0, again.cy)).toPoint());
    QTest::qWait(50);
    const Frame turned = *frameInSlot(window.document().pages.first(), slotId);
    QVERIFY2(std::abs(turned.angleDeg - 90.0) < 6.0,
             qPrintable(QStringLiteral("angle %1").arg(turned.angleDeg)));
    QCOMPARE(turned.width, again.width);
    QCOMPARE(turned.height, again.height);
}

void TestSlotUi::smallerPhotoShowsPaperInsideTheCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("small.png"), QColor(30, 120, 60));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("small.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    auto *width = spinNamed(window, "widthSpin");
    auto *height = spinNamed(window, "heightSpin");
    QVERIFY(width);
    QVERIFY(height);
    const Slot *slot = SlotGeometry::slotById(page, slotId);
    QVERIFY(slot);
    const QRectF cell = SlotGeometry::slotCellMm(page, *slot);
    width->setValue(cell.width() / 20.0);
    commitSpin(width);
    QTest::qWait(50);
    height->setValue(cell.height() / 20.0);
    commitSpin(height);
    QTest::qWait(150);

    const DocumentSnapshot document = window.document();
    ImageStore store;
    PageRenderer renderer(store);
    const auto rendered = renderer.renderPage(document, 0, 200.0);
    if (!rendered)
        QFAIL(qPrintable(rendered.error().message));
    const QImage printed = rendered.value();
    const QSizeF sheet = sheetSizeMm(document.pages.first());
    auto isPaper = [](const QColor &colour) {
        return colour.red() >= 245 && colour.green() >= 245 && colour.blue() >= 245;
    };
    auto isGreen = [](const QColor &colour) {
        return colour.green() > 70 && colour.red() < 120 && colour.blue() < 160 &&
               colour.green() > colour.red() + 30;
    };

    QVERIFY2(isGreen(meanColourMm(printed, sheet, cell.center(), 1.5)),
             "the smaller photograph did not print in the middle of its cell");
    QVERIFY2(
        isPaper(meanColourMm(printed, sheet, QPointF(cell.left() + 3.0, cell.top() + 3.0), 1.5)),
        "the cell corner must stay paper around a smaller photograph");
    QVERIFY2(isPaper(meanColourMm(printed, sheet, QPointF(cell.right() - 3.0, cell.bottom() - 3.0),
                                  1.5)),
             "the far cell corner must stay paper around a smaller photograph");

    const QImage canvas = view->composedImage();
    QVERIFY(!canvas.isNull());
    const QSizeF canvasMm = view->pageMm();
    QVERIFY(
        isPaper(meanColourMm(canvas, canvasMm, QPointF(cell.left() + 3.0, cell.top() + 3.0), 1.5)));
    QVERIFY(isGreen(meanColourMm(canvas, canvasMm, cell.center(), 1.5)));
}

void TestSlotUi::largerPhotoIsClippedToTheCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("big-a.png"), QColor(210, 40, 40));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photoA}, 4), QStringLiteral("big.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QString neighbourId = page.slotList.at(1).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    auto *width = spinNamed(window, "widthSpin");
    auto *height = spinNamed(window, "heightSpin");
    QVERIFY(width);
    QVERIFY(height);
    const Slot *slot = SlotGeometry::slotById(page, slotId);
    const Slot *neighbour = SlotGeometry::slotById(page, neighbourId);
    QVERIFY(slot);
    QVERIFY(neighbour);
    const QRectF cell = SlotGeometry::slotCellMm(page, *slot);
    const QRectF otherCell = SlotGeometry::slotCellMm(page, *neighbour);
    width->setValue(cell.width() / 10.0 * 1.4);
    commitSpin(width);
    QTest::qWait(50);
    height->setValue(cell.height() / 10.0 * 1.4);
    commitSpin(height);
    QTest::qWait(150);

    const DocumentSnapshot document = window.document();
    ImageStore store;
    PageRenderer renderer(store);
    const auto rendered = renderer.renderPage(document, 0, 200.0);
    if (!rendered)
        QFAIL(qPrintable(rendered.error().message));
    const QImage printed = rendered.value();
    const QSizeF sheet = sheetSizeMm(document.pages.first());
    auto isPaper = [](const QColor &colour) {
        return colour.red() >= 245 && colour.green() >= 245 && colour.blue() >= 245;
    };
    auto isRed = [](const QColor &colour) {
        return colour.red() > 150 && colour.green() < 120 && colour.blue() < 120;
    };

    QVERIFY(isRed(meanColourMm(printed, sheet, cell.center(), 1.0)));
    QVERIFY2(
        isRed(meanColourMm(printed, sheet, QPointF(cell.left() + 0.6, cell.center().y()), 0.6)),
        "the oversized photograph did not reach the cell edge");
    QVERIFY2(
        isPaper(meanColourMm(printed, sheet, QPointF(cell.right() + 1.5, cell.center().y()), 1.0)),
        "the photograph bled into the gap");
    QVERIFY2(isPaper(meanColourMm(printed, sheet, otherCell.center(), 1.5)),
             "the oversized photograph covered the neighbouring cell");

    const QImage canvas = view->composedImage();
    QVERIFY(!canvas.isNull());
    const QSizeF canvasMm = view->pageMm();
    QVERIFY(isPaper(
        meanColourMm(canvas, canvasMm, QPointF(cell.right() + 1.5, cell.center().y()), 1.0)));
    QVERIFY(isRed(meanColourMm(canvas, canvasMm, cell.center(), 1.0)));
}

void TestSlotUi::rotatedPhotoStaysInsideTheSlotOnCanvas()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("clip-a.png"), QColor(220, 30, 30));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("clip-b.png"), QColor(30, 30, 220));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photoA, photoB}, 2),
                         QStringLiteral("clip.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    auto *width = spinNamed(window, "widthSpin");
    auto *height = spinNamed(window, "heightSpin");
    auto *angle = spinNamed(window, "angleSpin");
    QVERIFY(width);
    QVERIFY(height);
    QVERIFY(angle);
    const Slot *slot = SlotGeometry::slotById(page, slotId);
    QVERIFY(slot);
    const QRectF cell = SlotGeometry::slotCellMm(page, *slot);
    width->setValue(cell.width() / 10.0 * 1.5);
    commitSpin(width);
    QTest::qWait(50);
    height->setValue(cell.height() / 10.0 * 1.5);
    commitSpin(height);
    QTest::qWait(50);
    angle->setValue(35.0);
    commitSpin(angle);
    QTest::qWait(600);

    const DocumentSnapshot document = window.document();
    const QImage canvas = view->composedImage();
    QVERIFY(!canvas.isNull());
    const QSizeF sheet = view->pageMm();
    auto sample = [&](const QPointF &mm) { return meanColourMm(canvas, sheet, mm, 1.0); };
    auto isPaper = [](const QColor &colour) {
        return colour.red() >= 245 && colour.green() >= 245 && colour.blue() >= 245;
    };
    auto isRed = [](const QColor &colour) {
        return colour.red() > 150 && colour.green() < 120 && colour.blue() < 120;
    };
    QVERIFY(isRed(sample(cell.center())));
    QVERIFY2(isPaper(sample(QPointF(sheet.width() / 2.0, cell.center().y()))),
             "the turned photograph bled into the gap");
    QVERIFY2(isPaper(sample(QPointF(cell.center().x(), cell.top() - 3.0))),
             "the turned photograph bled into the margin");
}

void TestSlotUi::frameGeometryAndAngleSurviveSaveAndLoad()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("persist.png"), QColor(150, 120, 40));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("persist.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QString frameId = frameInSlot(page, slotId)->id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());

    const QPointF start = view->slotRect(slotId).center();
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QTest::mouseMove(view, (start + QPointF(25.0, 15.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (start + QPointF(25.0, 15.0)).toPoint());
    QTest::qWait(50);
    auto *width = spinNamed(window, "widthSpin");
    auto *angle = spinNamed(window, "angleSpin");
    QVERIFY(width);
    QVERIFY(angle);
    const Slot *slot = SlotGeometry::slotById(page, slotId);
    QVERIFY(slot);
    const QRectF cell = SlotGeometry::slotCellMm(page, *slot);
    width->setValue(cell.width() / 10.0 * 0.75);
    commitSpin(width);
    QTest::qWait(50);
    angle->setValue(-18.0);
    commitSpin(angle);
    QTest::qWait(50);

    const Frame stored = *frameInSlot(window.document().pages.first(), slotId);
    QVERIFY(!SlotGeometry::slotGeometryMatches(window.document().pages.first(), stored));

    const QString path = dir.filePath(QStringLiteral("persisted.ppj"));
    ProjectStore store;
    QVERIFY(store.save(path, window.document(), SaveMode::Normal).ok());
    const auto loaded = store.load(path);
    if (!loaded)
        QFAIL(qPrintable(loaded.error().message));
    const Page restoredPage = loaded.value().document.pages.first();
    const Frame *restored = SlotGeometry::frameInSlot(restoredPage, slotId);
    QVERIFY(restored);
    QCOMPARE(restored->id, frameId);
    QCOMPARE(restored->slotId, slotId);
    QCOMPARE(restored->cx, stored.cx);
    QCOMPARE(restored->cy, stored.cy);
    QCOMPARE(restored->width, stored.width);
    QCOMPARE(restored->height, stored.height);
    QCOMPARE(restored->angleDeg, stored.angleDeg);
    QCOMPARE(restored->cropCenter, stored.cropCenter);
    QVERIFY(SlotGeometry::layoutConsistent(restoredPage));
}

void TestSlotUi::paperChangeKeepsTheCompositionInsideTheSection()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("remap.png"), QColor(120, 60, 180));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("remap.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    const QPointF start = view->slotRect(slotId).center();
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QTest::mouseMove(view, (start + QPointF(-30.0, 20.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (start + QPointF(-30.0, 20.0)).toPoint());
    QTest::qWait(50);
    auto *width = spinNamed(window, "widthSpin");
    auto *angle = spinNamed(window, "angleSpin");
    QVERIFY(width);
    QVERIFY(angle);
    const Slot *slot = SlotGeometry::slotById(page, slotId);
    QVERIFY(slot);
    const QRectF oldCell = SlotGeometry::slotCellMm(page, *slot);
    width->setValue(oldCell.width() / 10.0 * 0.6);
    commitSpin(width);
    QTest::qWait(50);
    angle->setValue(14.0);
    commitSpin(angle);
    QTest::qWait(50);

    const Page before = window.document().pages.first();
    const Frame beforeFrame = *frameInSlot(before, slotId);
    const double relX = (beforeFrame.cx - oldCell.center().x()) / oldCell.width();
    const double relY = (beforeFrame.cy - oldCell.center().y()) / oldCell.height();
    const QRectF unit = before.slotList.at(0).unitRect;

    QComboBox *paper = paperCombo(window);
    QVERIFY(paper);
    int tenByFifteen = -1;
    for (int i = 0; i < paper->count(); ++i) {
        if (paper->itemText(i).startsWith(QStringLiteral("10 × 15 cm")))
            tenByFifteen = i;
    }
    QVERIFY(tenByFifteen >= 0);
    paper->setCurrentIndex(tenByFifteen);
    QTest::qWait(150);

    const Page after = window.document().pages.first();
    QCOMPARE(after.paper.name, QStringLiteral("10 × 15 cm"));
    const Slot *newSlot = SlotGeometry::slotById(after, slotId);
    QVERIFY(newSlot);
    const QRectF newCell = SlotGeometry::slotCellMm(after, *newSlot);
    const Frame *afterFrame = frameInSlot(after, slotId);
    QVERIFY(afterFrame);
    QVERIFY2(std::abs((afterFrame->cx - newCell.center().x()) / newCell.width() - relX) < 1e-6,
             "the horizontal composition did not survive the paper change");
    QVERIFY2(std::abs((afterFrame->cy - newCell.center().y()) / newCell.height() - relY) < 1e-6,
             "the vertical composition did not survive the paper change");
    const double uniform =
        std::sqrt((newCell.width() / oldCell.width()) * (newCell.height() / oldCell.height()));
    QVERIFY2(std::abs(afterFrame->width - beforeFrame.width * uniform) < 1e-6,
             "the width did not take the uniform scale");
    QVERIFY2(std::abs(afterFrame->height - beforeFrame.height * uniform) < 1e-6,
             "the height did not take the uniform scale");
    QVERIFY2(std::abs(afterFrame->width / afterFrame->height -
                      beforeFrame.width / beforeFrame.height) < 1e-6,
             "the turned frame was sheared by the paper change");
    QCOMPARE(afterFrame->angleDeg, 14.0);
    QCOMPARE(after.slotList.at(0).unitRect, unit);

    undoAction(window)->trigger();
    QTest::qWait(100);
    const Page undone = window.document().pages.first();
    QCOMPARE(undone.paper, after.paper);
    QCOMPARE(frameInSlot(undone, slotId)->angleDeg, 0.0);
    window.undoStackForTest()->redo();
    QCOMPARE(window.document().pages.first(), after);
}

void TestSlotUi::frameControlsFollowSelectionAndUndo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("sync-a.png"), QColor(180, 60, 60));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("sync-b.png"), QColor(60, 60, 180));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photoA, photoB}, 4),
                         QStringLiteral("sync.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotA = page.slotList.at(0).id;
    const QString slotB = page.slotList.at(1).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotA).center().toPoint());

    auto *angle = spinNamed(window, "angleSpin");
    auto *width = spinNamed(window, "widthSpin");
    QVERIFY(angle);
    QVERIFY(width);
    angle->setValue(30.0);
    commitSpin(angle);
    QTest::qWait(50);
    width->setValue(2.0);
    commitSpin(width);
    QTest::qWait(50);

    QUndoStack *stack = window.undoStackForTest();
    QVERIFY(stack);
    const int edits = stack->count();
    const int position = stack->index();
    const Slot *slotBPtr = SlotGeometry::slotById(window.document().pages.first(), slotB);
    QVERIFY(slotBPtr);
    const QRectF cellB = SlotGeometry::slotCellMm(window.document().pages.first(), *slotBPtr);

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotB).center().toPoint());
    QCOMPARE(angle->value(), 0.0);
    QVERIFY(std::abs(width->value() - cellB.width() / 10.0) < 0.011);
    QCOMPARE(stack->count(), edits);
    QCOMPARE(stack->index(), position);

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotA).center().toPoint());
    QCOMPARE(angle->value(), 30.0);
    QCOMPARE(width->value(), 2.0);
    QCOMPARE(stack->count(), edits);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QCOMPARE(angle->value(), 30.0);
    QVERIFY(width->value() > 2.5);
    QCOMPARE(stack->count(), edits);
    undo->trigger();
    QTest::qWait(50);
    QCOMPARE(angle->value(), 0.0);
    QCOMPARE(stack->count(), edits);
}

void TestSlotUi::dragFullyOutIsClamped()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("out.png"), QColor(200, 40, 40));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("out.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    const QPointF start = view->slotRect(slotId).center();
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QTest::mouseMove(view, (start + QPointF(420.0, 0.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (start + QPointF(420.0, 0.0)).toPoint());
    QTest::qWait(150);

    const Page after = window.document().pages.first();
    const Frame *frame = frameInSlot(after, slotId);
    QVERIFY(frame);
    QVERIFY2(!SlotGeometry::visibleRectMm(after, *frame).isEmpty(),
             "a drag left the photograph outside its cell");
    QVERIFY(SlotGeometry::frameIsClipped(after, *frame));

    ImageStore store;
    PageRenderer renderer(store);
    const auto rendered = renderer.renderPage(window.document(), 0, 200.0);
    if (!rendered)
        QFAIL(qPrintable(rendered.error().message));
    const QImage printed = rendered.value();
    const QSizeF sheet = sheetSizeMm(after);
    const Slot *slot = SlotGeometry::slotById(after, slotId);
    QVERIFY(slot);
    const QRectF visible = SlotGeometry::visibleRectMm(after, *frame);
    QVERIFY(!visible.isEmpty());
    const QColor centre = meanColourMm(printed, sheet, visible.center(), 1.0);
    QVERIFY2(centre.red() > 150 && centre.green() < 120 && centre.blue() < 120,
             qPrintable(QStringLiteral("the clamped photograph did not print: %1/%2/%3")
                            .arg(centre.red())
                            .arg(centre.green())
                            .arg(centre.blue())));

    QVERIFY(window.grab().save(evidenceDir() + QStringLiteral("/ui-section-out-of-window.png")));
    QVERIFY(
        view->grab().save(evidenceDir() + QStringLiteral("/ui-section-out-of-window-canvas.png")));
}

void TestSlotUi::arrowNudgeFullyOutIsClamped()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("nudge.png"), QColor(40, 160, 60));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("nudge.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    auto *width = spinNamed(window, "widthSpin");
    auto *height = spinNamed(window, "heightSpin");
    QVERIFY(width);
    QVERIFY(height);
    width->setValue(1.0);
    commitSpin(width);
    QTest::qWait(30);
    height->setValue(1.0);
    commitSpin(height);
    QTest::qWait(30);

    for (int step = 0; step < 80; ++step)
        QTest::keyClick(view, Qt::Key_Right);
    QTest::qWait(150);

    const Page after = window.document().pages.first();
    const Frame *frame = frameInSlot(after, slotId);
    QVERIFY(frame);
    QVERIFY2(!SlotGeometry::visibleRectMm(after, *frame).isEmpty(),
             "an arrow nudge left the photograph outside its cell");
    QVERIFY(!SlotGeometry::frameIsClipped(after, *frame));
}

void TestSlotUi::resetPutsTheFrameBackOnItsCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("reset-slot.png"), QColor(60, 60, 200));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("reset-slot.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    const QPointF start = view->slotRect(slotId).center();
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QTest::mouseMove(view, (start + QPointF(90.0, 40.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (start + QPointF(90.0, 40.0)).toPoint());
    QTest::qWait(80);
    QVERIFY(SlotGeometry::frameIsClipped(window.document().pages.first(),
                                         *frameInSlot(window.document().pages.first(), slotId)));

    auto *reset = window.findChild<QPushButton *>(QStringLiteral("replaceInSlotButton"));
    QVERIFY(reset);
    QVERIFY(reset->isVisible());
    reset->click();
    QTest::qWait(80);

    const Page after = window.document().pages.first();
    const Frame *frame = frameInSlot(after, slotId);
    QVERIFY(frame);
    QVERIFY(SlotGeometry::slotGeometryMatches(after, *frame));
    QVERIFY(!SlotGeometry::frameIsClipped(after, *frame));

    undoAction(window)->trigger();
    QTest::qWait(80);
    QVERIFY(SlotGeometry::frameIsClipped(window.document().pages.first(),
                                         *frameInSlot(window.document().pages.first(), slotId)));
}

void TestSlotUi::clippedFrameIsAnnouncedAndHinted()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("clipped.png"), QColor(40, 90, 200));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("clipped.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    const QPointF start = view->slotRect(slotId).center();
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start.toPoint());
    QTest::mouseMove(view, (start + QPointF(70.0, 0.0)).toPoint());
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier,
                        (start + QPointF(70.0, 0.0)).toPoint());
    QTest::qWait(120);

    const Page after = window.document().pages.first();
    QVERIFY(SlotGeometry::frameIsClipped(after, *frameInSlot(after, slotId)));
    auto *hint = window.findChild<QLabel *>(QStringLiteral("clippedHint"));
    QVERIFY(hint);
    QVERIFY2(hint->isVisible(), "the clipped hint is not shown");
    QCOMPARE(view->accessibleDescription(), QStringLiteral("Part of the photo is clipped."));

    const QImage canvas = view->grab().toImage();
    const QRect cell = view->slotRect(slotId).toRect().intersected(canvas.rect());
    int orange = 0;
    for (int y = cell.top(); y <= cell.bottom(); ++y) {
        for (int x = cell.left(); x <= cell.right(); ++x) {
            const QRgb pixel = canvas.pixel(x, y);
            if (qRed(pixel) > 150 && qGreen(pixel) < 130 && qBlue(pixel) < 100)
                ++orange;
        }
    }
    QVERIFY2(orange == 0, qPrintable(QStringLiteral("clipped badge pixels %1").arg(orange)));
    QVERIFY(view->grab().save(evidenceDir() + QStringLiteral("/slot-clean-canvas.png")));

    auto *tabs = inspectorTabs(window);
    QVERIFY(tabs);
    tabs->setCurrentIndex(1);
    QTest::qWait(30);
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("slotClipValue"))->text(),
             QStringLiteral("Part of the photo is outside the section."));
}

void TestSlotUi::libraryDragPayloadForUsedAndUnused()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString used =
        makePhoto(dir.path(), QStringLiteral("payload-used.png"), QColor(120, 60, 180));
    const QString spare =
        makePhoto(dir.path(), QStringLiteral("payload-spare.png"), QColor(60, 180, 120));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {spare}, 4),
                         QStringLiteral("payload.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *list = photoListOf(window);
    QVERIFY(list);
    QCOMPARE(list->count(), 2);

    QListWidgetItem *usedItem = list->item(0);
    QVERIFY(!usedItem->data(FrameIdRole).toString().isEmpty());
    const std::unique_ptr<QMimeData> usedData(list->dragDataForItem(usedItem));
    QVERIFY(usedData);
    QVERIFY(usedData->hasFormat(QString::fromLatin1(kFrameMimeType)));
    QCOMPARE(QString::fromUtf8(usedData->data(QString::fromLatin1(kFrameMimeType))),
             usedItem->data(FrameIdRole).toString());

    QListWidgetItem *unusedItem = libraryItemForPath(window, spare);
    QVERIFY2(unusedItem, "the removed photo is not in the library");
    QVERIFY(unusedItem->text().isEmpty());
    const QString accessible = unusedItem->data(Qt::AccessibleTextRole).toString();
    QVERIFY2(accessible.startsWith(QStringLiteral("Unused photo 1: ")), qPrintable(accessible));
    QVERIFY2(accessible.endsWith(QStringLiteral("payload-spare.png")), qPrintable(accessible));
    QVERIFY(!unusedItem->icon().isNull());
    const QImage unusedThumbnail = unusedItem->icon().pixmap(64, 64).toImage();
    QVERIFY(!unusedThumbnail.isNull());
    for (int y = 0; y < unusedThumbnail.height(); ++y) {
        for (int x = 0; x < unusedThumbnail.width(); ++x)
            QVERIFY(qAlpha(unusedThumbnail.pixel(x, y)) < 160);
    }
    const std::unique_ptr<QMimeData> sourceData(list->dragDataForItem(unusedItem));
    QVERIFY(sourceData);
    QVERIFY(sourceData->hasFormat(QString::fromLatin1(kSourceMimeType)));
    const std::optional<PhotoSource> decoded =
        decodePhotoSourcePayload(sourceData->data(QString::fromLatin1(kSourceMimeType)));
    if (!decoded)
        QFAIL("Expected the spare photo in the cache");
    QCOMPARE(decoded->path, spare);
    QCOMPARE(decoded->sha256, fileSha256(spare));

    bool started = false;
    bool startedHasSource = false;
    bool startedHasPixmap = false;
    QByteArray startedPayload;
    list->dragRunner = [&](QDrag *drag) {
        started = true;
        startedHasPixmap = !drag->pixmap().isNull();
        if (QMimeData *dragData = drag->mimeData()) {
            startedHasSource = dragData->hasFormat(QString::fromLatin1(kSourceMimeType));
            startedPayload = dragData->data(QString::fromLatin1(kSourceMimeType));
        }
    };
    const QPoint press = list->visualItemRect(unusedItem).center();
    QTest::mousePress(list->viewport(), Qt::LeftButton, Qt::NoModifier, press);
    const QPoint moved = press + QPoint(24, 24);
    QMouseEvent moveEvent(QEvent::MouseMove, moved, list->viewport()->mapToGlobal(moved),
                          Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(list->viewport(), &moveEvent);
    QVERIFY2(started, "a press and a move did not start a drag");
    QVERIFY2(startedHasSource, "the drag does not carry the unused source");
    QVERIFY2(startedHasPixmap, "the drag has no thumbnail");
    const std::optional<PhotoSource> startedSource = decodePhotoSourcePayload(startedPayload);
    if (!startedSource)
        QFAIL("Expected the spare photo after the drag began");
    QCOMPARE(startedSource->path, spare);
    list->dragRunner = nullptr;
}

void TestSlotUi::unusedSourceDropsOnEmptyCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString used =
        makePhoto(dir.path(), QStringLiteral("cell-used.png"), QColor(200, 80, 80));
    const QString spare =
        makePhoto(dir.path(), QStringLiteral("cell-spare.png"), QColor(80, 200, 80));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {spare}, 4),
                         QStringLiteral("empty-cell.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    const QString emptySlot = before.pages.first().slotList.at(1).id;
    PhotoSource source{spare, fileSha256(spare)};
    dropSource(*view, view->slotRect(emptySlot).center(), source);
    QTest::qWait(80);

    const Page after = window.document().pages.first();
    const Frame *placed = frameInSlot(after, emptySlot);
    QVERIFY2(placed, "the unused photo did not land in the empty cell");
    QCOMPARE(placed->sourcePath, spare);
    QCOMPARE(placed->slotId, emptySlot);
    QVERIFY2(after.unusedPhotos.isEmpty(), "the photo is both used and unused");

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::unusedSourceDropsOnFreePage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString spare =
        makePhoto(dir.path(), QStringLiteral("free-spare.png"), QColor(90, 90, 220));

    DocumentSnapshot document;
    Page page;
    page.id = QStringLiteral("page-free-library");
    page.paper = a4Paper();
    document.pages.append(page);
    document.currentPage = 0;
    PhotoSource source{spare, fileSha256(spare)};
    document.pages[0].unusedPhotos.append(source);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("free-library.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const QPointF target = view->pageRect().topLeft() + QPointF(-16.0, -16.0);
    const DocumentSnapshot before = window.document();
    dropSource(*view, target, source);
    QTest::qWait(80);

    const Page after = window.document().pages.first();
    QCOMPARE(after.frames.size(), 1);
    const Frame &placed = after.frames.first();
    QCOMPARE(placed.sourcePath, spare);
    QVERIFY(placed.slotId.isEmpty());
    QVERIFY2(after.unusedPhotos.isEmpty(), "the photo is both used and unused");
    QVERIFY2(std::abs(placed.width / placed.height - 1.5) < 0.01,
             qPrintable(QStringLiteral("aspect %1").arg(placed.width / placed.height)));
    const QSizeF sheet = sheetSizeMm(after);
    QVERIFY2(placed.cx - placed.width / 2.0 >= -1e-6 && placed.cy - placed.height / 2.0 >= -1e-6 &&
                 placed.cx + placed.width / 2.0 <= sheet.width() + 1e-6 &&
                 placed.cy + placed.height / 2.0 <= sheet.height() + 1e-6,
             qPrintable(QStringLiteral("frame %1,%2 %3x%4 is not on %5x%6")
                            .arg(placed.cx)
                            .arg(placed.cy)
                            .arg(placed.width)
                            .arg(placed.height)
                            .arg(sheet.width())
                            .arg(sheet.height())));
    QVERIFY(std::abs(placed.cx - placed.width / 2.0) < 1e-6);
    QVERIFY(std::abs(placed.cy - placed.height / 2.0) < 1e-6);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::unusedSourceReplacesOccupiedCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString used =
        makePhoto(dir.path(), QStringLiteral("replace-used.png"), QColor(210, 120, 40));
    const QString spare =
        makePhoto(dir.path(), QStringLiteral("replace-spare.png"), QColor(40, 120, 210));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {spare}, 4),
                         QStringLiteral("replace.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    const QString filledSlot = page.slotList.at(0).id;
    const QString replacedId = frameInSlot(page, filledSlot)->id;
    PhotoSource source{spare, fileSha256(spare)};
    dropSource(*view, view->slotRect(filledSlot).center(), source);
    QTest::qWait(80);

    const Page after = window.document().pages.first();
    const Frame *placed = frameInSlot(after, filledSlot);
    QVERIFY(placed);
    QCOMPARE(placed->sourcePath, spare);
    QVERIFY(placed->id != replacedId);
    QCOMPARE(after.unusedPhotos.size(), 1);
    QCOMPARE(after.unusedPhotos.first().path, used);
    QCOMPARE(after.unusedPhotos.first().sha256, fileSha256(used));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::removingFromCanvasKeepsTheLibraryEntry()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("removed.png"), QColor(70, 160, 160));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("removed.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    const QString slotId = before.pages.first().slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QTest::keyClick(view, Qt::Key_Delete);
    QTest::qWait(80);

    Page after = window.document().pages.first();
    QVERIFY(after.frames.isEmpty());
    QCOMPARE(after.unusedPhotos.size(), 1);
    QCOMPARE(after.unusedPhotos.first().path, photo);
    QCOMPARE(after.unusedPhotos.first().sha256, fileSha256(photo));

    auto *list = photoListOf(window);
    QVERIFY(list);
    QCOMPARE(list->count(), 1);
    const QListWidgetItem *item = libraryItemForPath(window, photo);
    QVERIFY(item);
    QVERIFY(item->text().isEmpty());
    const QString accessible = item->data(Qt::AccessibleTextRole).toString();
    QVERIFY2(accessible.startsWith(QStringLiteral("Unused photo 1: ")), qPrintable(accessible));
    QVERIFY2(accessible.endsWith(QStringLiteral("removed.png")), qPrintable(accessible));
    QVERIFY(!item->icon().isNull());
    QVERIFY(window.grab().save(evidenceDir() + QStringLiteral("/library-unused-item.png")));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(60);
    QVERIFY(window.document() == before);
    QVERIFY(!libraryItemForPath(window, photo));

    window.undoStackForTest()->redo();
    QTest::qWait(60);
    QVERIFY(libraryItemForPath(window, photo));
    QCOMPARE(window.document().pages.first().unusedPhotos.size(), 1);
}

void TestSlotUi::dragBackRemovesTheLibraryEntry()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString spare =
        makePhoto(dir.path(), QStringLiteral("drag-back.png"), QColor(160, 70, 160));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({}, {spare}, 4),
                         QStringLiteral("drag-back.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    QCOMPARE(before.pages.first().unusedPhotos.size(), 1);
    QVERIFY(libraryItemForPath(window, spare));
    const QString slotId = before.pages.first().slotList.at(2).id;
    PhotoSource source{spare, fileSha256(spare)};
    dropSource(*view, view->slotRect(slotId).center(), source);
    QTest::qWait(80);

    const Page after = window.document().pages.first();
    QVERIFY(frameInSlot(after, slotId));
    QCOMPARE(frameInSlot(after, slotId)->sourcePath, spare);
    QVERIFY(after.unusedPhotos.isEmpty());
    QVERIFY2(!libraryItemForPath(window, spare),
             "the entry stayed in the library after the photo went back");

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(60);
    QVERIFY(window.document() == before);
    QVERIFY(libraryItemForPath(window, spare));
}

void TestSlotUi::removeFromLibraryIsOneUndo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString used = makePhoto(dir.path(), QStringLiteral("lib-used.png"), QColor(40, 160, 90));
    const QString spare =
        makePhoto(dir.path(), QStringLiteral("lib-spare.png"), QColor(160, 40, 90));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {spare}, 4),
                         QStringLiteral("library.ppj")));
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    auto *list = photoListOf(window);
    QVERIFY(list);
    QCOMPARE(list->count(), 2);

    window.removeUnusedPhotoForTest(spare);
    QTest::qWait(60);
    QVERIFY(window.document().pages.first().unusedPhotos.isEmpty());
    QCOMPARE(list->count(), 1);
    QVERIFY(!libraryItemForPath(window, spare));
    QVERIFY(QFileInfo::exists(spare));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(60);
    QVERIFY(window.document() == before);
    QCOMPARE(list->count(), 2);

    window.undoStackForTest()->redo();
    QTest::qWait(60);
    QVERIFY(window.document().pages.first().unusedPhotos.isEmpty());
}

void TestSlotUi::deleteInLibraryRemovesTheFocusedTile()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString used =
        makePhoto(dir.path(), QStringLiteral("focus-used.png"), QColor(60, 140, 90));
    const QString spare =
        makePhoto(dir.path(), QStringLiteral("focus-spare.png"), QColor(140, 60, 90));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {spare}, 4),
                         QStringLiteral("focus.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *list = photoListOf(window);
    QVERIFY(list);
    QListWidgetItem *unusedItem = libraryItemForPath(window, spare);
    QVERIFY(unusedItem);
    const int beforeCount = list->count();
    list->setCurrentItem(unusedItem);
    list->setFocus();
    QVERIFY2(list->currentItem(), "the unused tile is not current");
    QCOMPARE(list->currentItem(), unusedItem);
    QVERIFY(!list->currentItem()->data(UnusedPathRole).toString().isEmpty());
    QTest::keyClick(list, Qt::Key_Delete);
    QTest::qWait(60);

    QVERIFY(window.document().pages.first().unusedPhotos.isEmpty());
    QCOMPARE(list->count(), beforeCount - 1);
    QVERIFY(!libraryItemForPath(window, spare));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(60);
    QCOMPARE(list->count(), beforeCount);
    QVERIFY(libraryItemForPath(window, spare));

    QListWidgetItem *usedItem = nullptr;
    for (int i = 0; i < list->count(); ++i) {
        if (!list->item(i)->data(FrameIdRole).toString().isEmpty()) {
            usedItem = list->item(i);
            break;
        }
    }
    QVERIFY(usedItem);
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                      list->visualItemRect(usedItem).center());
    QVERIFY(list->hasFocus());
    const DocumentSnapshot beforeUsedDelete = window.document();
    QTest::keyClick(list, Qt::Key_Delete);
    QTRY_COMPARE(list->count(), beforeCount - 1);
    QVERIFY(window.document().pages.first().frames.isEmpty());
    QCOMPARE(window.document().pages.first().unusedPhotos,
             beforeUsedDelete.pages.first().unusedPhotos);
    QVERIFY(QFile::exists(used));
    undo->trigger();
    QCOMPARE(window.document(), beforeUsedDelete);
}

void TestSlotUi::canvasSelectAllDeletesPhotosAndText()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString first = makePhoto(dir.path(), QStringLiteral("first.png"), Qt::red);
    const QString second = makePhoto(dir.path(), QStringLiteral("second.png"), Qt::green);
    const QString spare = makePhoto(dir.path(), QStringLiteral("spare.png"), Qt::blue);
    DocumentSnapshot project = documentWithFreeFrames({first, second});
    project.pages[0].unusedPhotos.append({spare, fileSha256(spare)});
    TextItem caption;
    caption.id = QStringLiteral("caption");
    caption.text = QStringLiteral("A caption");
    project.pages[0].texts.append(caption);
    project.pages.append(documentWithLayout({spare}, 1).pages.first());

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, project, QStringLiteral("canvas-select-all.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    view->setFocus();
    const DocumentSnapshot before = window.document();
    QCOMPARE(before.pages.first().texts.size(), 1);

    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_Escape);
    QTest::keyClick(view, Qt::Key_Delete);
    QCOMPARE(window.document(), before);

    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_Delete);
    const Page after = window.document().pages.first();
    QVERIFY(after.frames.isEmpty());
    QVERIFY(after.texts.isEmpty());
    QCOMPARE(after.slotList, before.pages.first().slotList);
    QCOMPARE(window.document().pages.at(1), before.pages.at(1));
    QCOMPARE(after.unusedPhotos.size(), 3);
    QVERIFY(libraryItemForPath(window, first));
    QVERIFY(libraryItemForPath(window, second));
    QVERIFY(libraryItemForPath(window, spare));
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);
}

void TestSlotUi::canvasSelectsAndDeletesCells()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("grid.png"), Qt::red);
    DocumentSnapshot project = documentWithLayout({photo}, 4);
    TextItem caption;
    caption.id = QStringLiteral("caption");
    caption.text = QStringLiteral("A caption");
    project.pages[0].texts.append(caption);
    project.pages.append(documentWithFreeFrames({photo}).pages.first());

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, project, QStringLiteral("cell-selection.ppj")));
    auto *view = window.findChild<PageView *>();
    auto *remove = window.findChild<QPushButton *>(QStringLiteral("slotRemoveButton"));
    QVERIFY(view);
    QVERIFY(remove);
    const DocumentSnapshot before = window.document();
    const Page &original = before.pages.first();
    const auto clickCell = [&](int index, Qt::KeyboardModifiers modifiers) {
        QTest::mouseClick(view, Qt::LeftButton, modifiers,
                          view->slotRect(original.slotList.at(index).id).center().toPoint());
    };

    clickCell(0, Qt::NoModifier);
    clickCell(1, Qt::ControlModifier);
    clickCell(2, Qt::ControlModifier);
    clickCell(1, Qt::ControlModifier);
    QVERIFY(remove->isVisible());
    QVERIFY(remove->isEnabled());
    QTest::mouseClick(remove, Qt::LeftButton);
    Page after = window.document().pages.first();
    QCOMPARE(after.slotList, (QList<Slot>{original.slotList.at(1), original.slotList.at(3)}));
    QCOMPARE(after.texts, original.texts);
    Frame detached = original.frames.first();
    detached.slotId.clear();
    detached.autoPlaced = false;
    QCOMPARE(after.frames, QList<Frame>{detached});
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);

    view->setFocus();
    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_Escape);
    QTest::keyClick(view, Qt::Key_Delete);
    QCOMPARE(window.document(), before);

    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_Delete);
    after = window.document().pages.first();
    QVERIFY(!after.hasLayout());
    QCOMPARE(after.frames, QList<Frame>{detached});
    QCOMPARE(after.texts, original.texts);
    QCOMPARE(window.document().pages.at(1), before.pages.at(1));
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);
}

void TestSlotUi::canvasCopiesAndPastesPhoto_data()
{
    QTest::addColumn<bool>("hasLayout");
    QTest::addColumn<bool>("replacePhoto");
    QTest::newRow("empty-cell") << true << false;
    QTest::newRow("filled-cell") << true << true;
    QTest::newRow("free-page") << false << false;
}

void TestSlotUi::canvasCopiesAndPastesPhoto()
{
    QFETCH(bool, hasLayout);
    QFETCH(bool, replacePhoto);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("copy.png"), Qt::red);
    QStringList photos{photo};
    if (replacePhoto)
        photos.append(makePhoto(dir.path(), QStringLiteral("replace.png"), Qt::green));
    DocumentSnapshot project =
        hasLayout ? documentWithLayout(photos, 2) : documentWithFreeFrames(photos);
    Page &page = project.pages.first();
    Frame &edited = page.frames.first();
    edited.autoPlaced = !hasLayout;
    edited.cx += 4.0;
    edited.cy -= 3.0;
    edited.angleDeg = 13.0;
    edited.imageRotationDeg = 20.0;
    edited.fit = FitMode::Full;
    edited.cropCenter = QPointF(0.4, 0.6);
    edited.zoom = 1.8;
    edited.brightness = 0.2;
    if (hasLayout)
        page.slotList.last().unitRect = QRectF(0.60, 0.0, 0.40, 1.0);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, project, QStringLiteral("clipboard.ppj")));
    auto *view = window.findChild<PageView *>();
    auto *list = photoListOf(window);
    QVERIFY(view);
    QVERIFY(list);
    const DocumentSnapshot before = window.document();
    const Page &original = before.pages.first();
    const Frame &source = original.frames.first();
    const int originalRows = list->count();
    QString targetSlotId;
    QApplication::clipboard()->clear();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      pageToWidget(*view, QPointF(source.cx, source.cy)).toPoint());
    QCOMPARE(view->selectedFrame(), source.id);
    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(window.document(), before);
    if (hasLayout) {
        targetSlotId = original.slotList.at(1).id;
        QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                          view->slotRect(targetSlotId).center().toPoint());
        QCOMPARE(view->selectedSlot(), targetSlotId);
    }
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);

    const DocumentSnapshot pasted = window.document();
    const Page &after = pasted.pages.first();
    QCOMPARE(after.frames.size(), 2);
    QCOMPARE(after.slotList, original.slotList);
    const Frame *unchanged = findFrame(pasted, source.id);
    QVERIFY(unchanged);
    QCOMPARE(*unchanged, source);
    const Frame *copy = findFrame(pasted, view->selectedFrame());
    QVERIFY(copy);
    QVERIFY(copy->id != source.id);
    Frame expected = source;
    expected.id = copy->id;
    expected.slotId = targetSlotId;
    if (hasLayout) {
        const QRectF sourceCell = SlotGeometry::slotCellMm(original, original.slotList.first());
        const QRectF targetCell = SlotGeometry::slotCellMm(original, original.slotList.last());
        const QPointF offset = QPointF(source.cx, source.cy) - sourceCell.center();
        const QPointF centre = targetCell.center() + offset;
        expected.cx = centre.x();
        expected.cy = centre.y();
    } else {
        expected.cx += 6.0;
        expected.cy += 6.0;
    }
    QCOMPARE(*copy, expected);
    QCOMPARE(list->count(), originalRows + 1);
    QVERIFY(list->currentItem());
    QCOMPARE(list->currentItem()->data(FrameIdRole).toString(), copy->id);
    if (!hasLayout) {
        QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
        const DocumentSnapshot twice = window.document();
        QCOMPARE(twice.pages.first().frames.size(), 3);
        const Frame &second = twice.pages.first().frames.last();
        QCOMPARE(view->selectedFrame(), second.id);
        QVERIFY(second.id != copy->id);
        QCOMPARE(second.cx, source.cx + 12.0);
        QCOMPARE(second.cy, source.cy + 12.0);
        window.undoStackForTest()->undo();
        QCOMPARE(window.document(), pasted);
    }
    if (replacePhoto)
        QCOMPARE(after.unusedPhotos.size(), 1);
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);
    QCOMPARE(list->count(), originalRows);
    QApplication::clipboard()->clear();
    if (!hasLayout) {
        const QPoint centre = pageToWidget(*view, QPointF(source.cx, source.cy)).toPoint();
        QTest::mouseDClick(view, Qt::LeftButton, Qt::ControlModifier, centre);
        QVERIFY(view->cropMode());
    }
}

void TestSlotUi::canvasCopiesAndPastesText()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("background.png"), Qt::red);
    DocumentSnapshot project = documentWithLayout({photo}, 2);
    TextItem caption;
    caption.id = QStringLiteral("caption");
    caption.text = QStringLiteral("Summer\n2026");
    caption.cx = 50.0;
    caption.cy = 80.0;
    caption.fontPt = 24.0;
    caption.bold = true;
    caption.color = qRgb(20, 40, 60);
    caption.angleDeg = 13.0;
    caption.outline = TextOutline::On;
    caption.align = TextAlign::Left;
    caption.opacity = 75;
    project.pages.first().texts.append(caption);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, project, QStringLiteral("text-clipboard.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const DocumentSnapshot before = window.document();
    QApplication::clipboard()->clear();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      pageToWidget(*view, QPointF(caption.cx, caption.cy)).toPoint());
    QCOMPARE(view->selectedText(), caption.id);
    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
    QCOMPARE(window.document(), before);

    DocumentSnapshot expected = before;
    for (int i = 1; i <= 3; ++i) {
        QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
        QCOMPARE(window.document().pages.first().texts.size(), i + 1);
        TextItem copy = caption;
        copy.id = view->selectedText();
        QVERIFY(!copy.id.isEmpty());
        for (const TextItem &previous : expected.pages.first().texts)
            QVERIFY(copy.id != previous.id);
        copy.cx += i * 6.0;
        copy.cy += i * 6.0;
        expected.pages.first().texts.append(copy);
        QCOMPARE(window.document(), expected);
    }
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.first().texts.size(), 3);
    window.undoStackForTest()->redo();
    QCOMPARE(window.document(), expected);

    QApplication::clipboard()->setText(QStringLiteral("plain text"));
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(window.document(), expected);
    QApplication::clipboard()->clear();
}

void TestSlotUi::textPastesStayOnSmallPages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DocumentSnapshot project = documentWithFreeFrames({});
    Page &page = project.pages.first();
    page.paper = tinyPaper();
    TextItem caption;
    caption.id = QStringLiteral("corner");
    caption.text = QStringLiteral("A");
    caption.cx = 38.0;
    caption.cy = 58.0;
    page.texts.append(caption);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, project, QStringLiteral("corner.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    view->setSelectedText(caption.id);
    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
    const QRectF paper(QPointF(), sheetSizeMm(page));
    QList<QPointF> centres{{caption.cx, caption.cy}};
    for (int i = 1; i < kMaxTextsPerPage; ++i) {
        QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
        const TextItem copy = window.document().pages.first().texts.last();
        const QPointF centre(copy.cx, copy.cy);
        QVERIFY(paper.contains(centre));
        QVERIFY(!centres.contains(centre));
        centres.append(centre);
    }
    const DocumentSnapshot full = window.document();
    QCOMPARE(full.pages.first().texts.size(), kMaxTextsPerPage);
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
    QCOMPARE(window.document(), full);
    QApplication::clipboard()->clear();
}

void TestSlotUi::canvasSelectionStaysOnItsPage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("source.png"), Qt::red);
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 2),
                         QStringLiteral("duplicate-selection.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const DocumentSnapshot before = window.document();
    const Page &original = before.pages.first();

    QApplication::clipboard()->clear();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(original.slotList.first().id).center().toPoint());
    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(view->selectedCells().size(), original.slotList.size());
    QVERIFY(QMetaObject::invokeMethod(&window, "duplicatePage", Qt::DirectConnection));
    const DocumentSnapshot duplicated = window.document();
    QCOMPARE(duplicated.currentPage, 1);
    QCOMPARE(duplicated.pages.at(1).slotList, original.slotList);

    view->setFocus();
    QTest::keyClick(view, Qt::Key_Delete);
    QCOMPARE(window.document(), duplicated);

    const QString target = original.slotList.at(1).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(target).center().toPoint());
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
    const DocumentSnapshot pasted = window.document();
    QCOMPARE(pasted.pages.first(), original);
    const Frame *copy = frameInSlot(pasted.pages.at(1), target);
    QVERIFY(copy);
    QCOMPARE(copy->sourceSha256, original.frames.first().sourceSha256);

    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), duplicated);
    window.undoStackForTest()->undo();
    QTest::keyClick(view, Qt::Key_Delete);
    QCOMPARE(window.document(), before);
    QApplication::clipboard()->clear();
}

void TestSlotUi::librarySelectAllDeletesPhotos()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString used = makePhoto(dir.path(), QStringLiteral("used.png"), Qt::red);
    const QString spare = makePhoto(dir.path(), QStringLiteral("spare.png"), Qt::blue);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {spare}, 2),
                         QStringLiteral("library-select-all.ppj")));
    auto *list = photoListOf(window);
    QVERIFY(list);
    list->setFocus();
    const DocumentSnapshot before = window.document();

    QTest::keyClick(list, Qt::Key_A, Qt::ControlModifier);
    QCOMPARE(list->selectedItems().size(), 2);
    QTest::keyClick(list, Qt::Key_Delete);
    QCOMPARE(list->count(), 0);
    const Page after = window.document().pages.first();
    QVERIFY(after.frames.isEmpty());
    QVERIFY(after.unusedPhotos.isEmpty());
    QVERIFY(QFile::exists(used));
    QVERIFY(QFile::exists(spare));
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);
}

void TestSlotUi::librarySelectAllAndDoubleClickPlacePhotos()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString used = makePhoto(dir.path(), QStringLiteral("used.png"), Qt::red);
    const QString first = makePhoto(dir.path(), QStringLiteral("first.png"), Qt::green);
    const QString second = makePhoto(dir.path(), QStringLiteral("second.png"), Qt::blue);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {first, second}, 2),
                         QStringLiteral("library-place.ppj")));
    auto *list = photoListOf(window);
    QVERIFY(list);
    list->setFocus();
    const DocumentSnapshot before = window.document();

    QTest::keyClick(list, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(list, Qt::Key_Return);
    const DocumentSnapshot placed = window.document();
    QCOMPARE(placed.pages.size(), 1);
    QCOMPARE(placed.pages.first().frames.size(), 2);
    QCOMPARE(placed.pages.first().frames.at(0), before.pages.first().frames.at(0));
    QCOMPARE(placed.pages.first().frames.at(1).sourcePath, first);
    QCOMPARE(placed.pages.first().unusedPhotos.size(), 1);
    QCOMPARE(placed.pages.first().unusedPhotos.first().path, second);
    QVERIFY(libraryItemForPath(window, second));
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);

    QTest::keyClick(list, Qt::Key_A, Qt::ControlModifier);
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(list->selectedItems().size(), 3);

    auto *item = libraryItemForPath(window, second);
    QVERIFY(item);
    const QPoint tile = list->visualItemRect(item).center();
    QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, tile);
    QTest::mouseDClick(list->viewport(), Qt::LeftButton, Qt::NoModifier, tile);
    const DocumentSnapshot clicked = window.document();
    QCOMPARE(clicked.pages.size(), 1);
    QCOMPARE(clicked.pages.first().frames.size(), 2);
    QCOMPARE(clicked.pages.first().frames.at(1).sourcePath, second);
    QVERIFY(libraryItemForPath(window, first));

    QTest::keyClick(list, Qt::Key_Enter, Qt::KeypadModifier);
    QCOMPARE(window.document(), clicked);
}

void TestSlotUi::repeatedImportsKeepIndependentPhotos_data()
{
    QTest::addColumn<bool>("withTemplate");
    QTest::newRow("free-page") << false;
    QTest::newRow("template") << true;
}

void TestSlotUi::repeatedImportsKeepIndependentPhotos()
{
    QFETCH(bool, withTemplate);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("photo.png"), QColor(128, 128, 128));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *list = photoListOf(window);
    QVERIFY(list);
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);

    QPointF target = view->rect().center();
    if (withTemplate) {
        bool applied = false;
        QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                          Q_RETURN_ARG(bool, applied),
                                          Q_ARG(QString, QStringLiteral("n04-grid-2x2"))));
        QVERIFY(applied);
        const Page page = window.document().pages.first();
        QCOMPARE(page.slotList.size(), 4);
        target = view->slotRect(page.slotList.first().id).center();
    }
    dropFiles(*view, target, {photo, photo});
    QCOMPARE(list->count(), 2);
    const DocumentSnapshot afterBatch = window.document();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    const Page imported = window.document().pages.first();
    QCOMPARE(imported.frames.size(), 3);
    QCOMPARE(list->count(), imported.frames.size());
    QSet<QString> frameIds;
    for (int i = 0; i < imported.frames.size(); ++i) {
        const Frame &frame = imported.frames.at(i);
        QCOMPARE(frame.sourcePath, photo);
        QVERIFY(!frame.id.isEmpty());
        QCOMPARE(list->item(i)->data(FrameIdRole).toString(), frame.id);
        if (withTemplate)
            QCOMPARE(frame.slotId, imported.slotList.at(i).id);
        frameIds.insert(frame.id);
    }
    QCOMPARE(frameIds.size(), imported.frames.size());
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), afterBatch);
    window.undoStackForTest()->redo();

    list->setCurrentRow(0);
    auto *brightness = window.findChild<QSlider *>(QStringLiteral("brightnessSlider"));
    QVERIFY(brightness);
    brightness->setValue(kBrightnessSliderNeutral + 25);
    const DocumentSnapshot edited = window.document();
    const QList<Frame> &editedFrames = edited.pages.first().frames;
    QCOMPARE(editedFrames.first().brightness, 0.25);
    QCOMPARE(editedFrames.at(1), imported.frames.at(1));
    QCOMPARE(editedFrames.at(2), imported.frames.at(2));

    QVERIFY(loadDocument(window, dir, edited, QStringLiteral("copies.ppj")));
    const DocumentSnapshot reopened = window.document();
    QCOMPARE(reopened.pages.first().frames, editedFrames);
    QCOMPARE(list->count(), editedFrames.size());

    ImageStore images;
    PageRenderer renderer(images);
    constexpr double pixelsPerMm = 2.0;
    RenderOptions options;
    options.verifySources = true;
    const auto rendered = renderer.renderPage(reopened, 0, pixelsPerMm * 25.4, {}, options);
    QVERIFY(rendered);
    QCOMPARE(renderer.verificationCount(), 1);
    const QImage &printedPage = rendered.value();
    const auto grayAtCenter = [&printedPage](const Frame &frame) {
        const QPoint center(qRound(frame.cx * pixelsPerMm), qRound(frame.cy * pixelsPerMm));
        return printedPage.pixelColor(center).red();
    };
    const int brightened = grayAtCenter(editedFrames.first());
    const int original = grayAtCenter(editedFrames.at(1));
    QVERIFY(brightened > original);
    QVERIFY(brightened < 255);
    QCOMPARE(grayAtCenter(editedFrames.at(2)), original);

    list->setCurrentRow(0);
    list->setFocus();
    QTest::keyClick(list, Qt::Key_Delete);
    QCOMPARE(window.document().pages.first().frames, editedFrames.mid(1));
    QCOMPARE(list->count(), 2);
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), reopened);
}

void TestSlotUi::fullLibraryRefusesRemoval()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("full-used.png"), QColor(120, 80, 40));
    const QString second = makePhoto(dir.path(), QStringLiteral("full-second.png"), Qt::green);
    DocumentSnapshot document = documentWithFreeFrames({photo, second});
    QVERIFY(!document.pages.isEmpty());
    for (int i = 0; i < kMaxUnusedPhotos; ++i) {
        PhotoSource source;
        source.path = dir.filePath(QStringLiteral("unused-%1.png").arg(i));
        source.sha256 = QByteArray::number(i);
        document.pages[0].unusedPhotos.append(source);
    }

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("full.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    QCOMPARE(page.unusedPhotos.size(), kMaxUnusedPhotos);
    const QListWidgetItem *missingItem =
        libraryItemForPath(window, dir.filePath(QStringLiteral("unused-0.png")));
    QVERIFY(missingItem);
    QVERIFY2(!missingItem->icon().isNull(), "the missing library row has no tile");
    QVERIFY2(missingItem->data(Qt::AccessibleTextRole)
                 .toString()
                 .contains(QStringLiteral("cannot find")),
             qPrintable(missingItem->data(Qt::AccessibleTextRole).toString()));
    const Frame &firstFrame = page.frames.first();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      pageToWidget(*view, QPointF(firstFrame.cx, firstFrame.cy)).toPoint());
    QTest::keyClick(view, Qt::Key_Delete);
    QTest::qWait(60);

    QCOMPARE(window.document().pages.first().frames, page.frames);
    QCOMPARE(window.document().pages.first().unusedPhotos.size(), kMaxUnusedPhotos);
    QVERIFY2(window.statusBar()->currentMessage().contains(QStringLiteral("library is full")),
             qPrintable(window.statusBar()->currentMessage()));

    window.removeUnusedPhotoForTest(dir.filePath(QStringLiteral("unused-0.png")));
    const DocumentSnapshot before = window.document();
    QCOMPARE(before.pages.first().unusedPhotos.size(), kMaxUnusedPhotos - 1);
    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_Delete);
    QCOMPARE(window.document(), before);
}

void TestSlotUi::libraryShowsARealPhotoAfterLoad()
{
    const QString sample =
        qEnvironmentVariable("PRINTYPO_TEST_PHOTO", QStringLiteral("/tmp/printypo-test-photo.jpg"));
    QVERIFY(QFileInfo::exists(sample));
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString copy = dir.filePath(QStringLiteral("library-sample.jpg"));
    QVERIFY(QFile::copy(sample, copy));

    DocumentSnapshot document = documentWithFreeFrames({sample});
    QVERIFY(!document.pages.isEmpty());
    document.pages[0].unusedPhotos.append(PhotoSource{copy, fileSha256(copy)});

    MainWindow window;
    window.resize(1280, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("real.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *list = photoListOf(window);
    QVERIFY(list);
    QCOMPARE(list->count(), 2);
    const QListWidgetItem *usedItem = list->item(0);
    QVERIFY(!usedItem->data(FrameIdRole).toString().isEmpty());
    QVERIFY2(!usedItem->icon().isNull(), "the used thumbnail is blank after opening a project");
    QVERIFY(libraryItemForPath(window, copy));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(!view->composedImage().isNull());
    QTest::qWait(30);
    QVERIFY(window.grab().save(evidenceDir() + QStringLiteral("/library-real-photo.png")));
}

void TestSlotUi::libraryFitsTwoColumns()
{
    PhotoListWidget list;
    constexpr int rowCount = 3;
    for (int index = 0; index < 2 * rowCount; ++index)
        list.addItem(new QListWidgetItem);

    list.resize(243, 450);
    list.show();
    QVERIFY(QTest::qWaitForWindowExposed(&list));

    const QSize gridSize = list.gridSize();
    const QSize iconSize = list.iconSize();
    const int frameHeight = list.height() - list.viewport()->height();
    const int fitHeight = rowCount * gridSize.height() + frameHeight;
    for (const int height : {fitHeight + 2, fitHeight - 2, fitHeight + 2}) {
        list.resize(list.width(), height);
        QTRY_COMPARE(list.verticalScrollBar()->isVisible(), height < fitHeight);
        QCOMPARE(list.gridSize(), gridSize);
        QCOMPARE(list.iconSize(), iconSize);
        QTRY_COMPARE(list.visualItemRect(list.item(0)).top(),
                     list.visualItemRect(list.item(1)).top());
        const QRect first = list.visualItemRect(list.item(0));
        const QRect second = list.visualItemRect(list.item(1));
        const QRect third = list.visualItemRect(list.item(2));
        QVERIFY(second.left() > first.right());
        QVERIFY(third.top() > first.bottom());
        QVERIFY(list.viewport()->rect().contains(second));
        if (list.verticalScrollBar()->isVisible())
            QVERIFY(list.viewport()->width() - 2 * list.gridSize().width() <= 3);
        QVERIFY(list.gridSize().width() - list.iconSize().width() <= 6);
    }
}

void TestSlotUi::libraryListAndMenuFitALargeFont()
{
    for (const double factor : {1.35, 1.6}) {
        FontScale scale(factor);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString used =
            makePhoto(dir.path(), QStringLiteral("big-used.png"), QColor(90, 120, 200));
        const QString spare =
            makePhoto(dir.path(), QStringLiteral("big-spare.png"), QColor(200, 120, 90));

        MainWindow window;
        window.resize(1280, 720);
        window.show();
        QTest::qWait(150);
        QVERIFY(loadDocument(window, dir, documentWithUnused({used}, {spare}, 4),
                             QStringLiteral("big.ppj")));
        QVERIFY(window.waitForPreview(15000));

        auto *list = photoListOf(window);
        QVERIFY(list);
        QVERIFY(list->isVisible());
        QVERIFY2(list->viewport()->width() >= list->gridSize().width(),
                 "a single library column does not fit");
        const QListWidgetItem *item = libraryItemForPath(window, spare);
        QVERIFY(item);
        const QRect itemRect = list->visualItemRect(item);
        QVERIFY(itemRect.width() >= list->iconSize().width());
        QVERIFY(itemRect.height() >= list->iconSize().height());
        QVERIFY(itemRect.width() <= list->viewport()->width());
        QVERIFY(list->viewport()->rect().contains(itemRect));

        QMenu *menu = window.photoListMenuForTest(spare);
        QVERIFY(menu);
        QCOMPARE(menu->actions().size(), 1);
        QCOMPARE(menu->actions().first()->text(), QStringLiteral("Remove from library"));
        const QSize hintSize = menu->sizeHint();
        QVERIFY2(hintSize.width() <= window.width(),
                 qPrintable(QStringLiteral("menu width %1").arg(hintSize.width())));
        QVERIFY2(hintSize.height() <= window.height(),
                 qPrintable(QStringLiteral("menu height %1").arg(hintSize.height())));
        delete menu;
    }
}

void TestSlotUi::sectionOutlineIsVisibleWhenFilledAndDeselected()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("outline.png"), QColor(200, 40, 40));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("outline.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      pageToWidget(*view, QPointF(2.0, 2.0)).toPoint());
    QVERIFY(view->selectedFrame().isEmpty());
    QTest::qWait(80);

    const QRectF cell = view->slotRect(slotId);
    const QImage deselected = view->grab().toImage();
    const QColor muted(0x8a, 0x8a, 0x92);
    const int mutedPixels = countNearCellEdge(deselected, cell, muted, 55);
    QVERIFY2(
        mutedPixels > 20,
        qPrintable(
            QStringLiteral("a filled deselected cell has no muted outline: %1").arg(mutedPixels)));

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, cell.center().toPoint());
    QCOMPARE(view->selectedFrame(), frameInSlot(page, slotId)->id);
    QTest::qWait(80);
    const QImage selected = view->grab().toImage();
    const QColor accent = view->palette().color(QPalette::Highlight);
    const int accentPixels = countNearCellEdge(selected, cell, accent, 70);
    QVERIFY2(
        accentPixels > 20,
        qPrintable(QStringLiteral("the selected cell has no accent ring: %1").arg(accentPixels)));
}

void TestSlotUi::legacyPaperAdjustmentMatchesOutput()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("gray.png"), QColor(128, 128, 128));
    QVERIFY(!photo.isEmpty());

    DocumentSnapshot document = documentWithFreeFrames({photo, photo});
    Page &page = document.pages.first();
    page.frames[1].paperOverride = true;
    page.frames[1].paperEv = kTrialPaperEv;

    MainWindow window;
    window.show();
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("legacy-paper.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const QImage preview = view->composedImage();
    QVERIFY(!preview.isNull());

    ImageStore store;
    const auto rendered = PageRenderer(store).renderPage(window.document(), 0, 100.0);
    QVERIFY(rendered.ok());
    const QSizeF paper = sheetSizeMm(page);
    const auto greyAtPhoto = [paper](const QImage &image, const Frame &frame) {
        const int x = qRound(frame.cx * image.width() / paper.width());
        const int y = qRound(frame.cy * image.height() / paper.height());
        return qGreen(image.pixel(x, y));
    };

    const int normalOutput = greyAtPhoto(rendered.value(), page.frames[0]);
    const int adjustedOutput = greyAtPhoto(rendered.value(), page.frames[1]);
    QVERIFY(adjustedOutput > normalOutput + 2);
    QCOMPARE(greyAtPhoto(preview, page.frames[0]), normalOutput);
    QCOMPARE(greyAtPhoto(preview, page.frames[1]), adjustedOutput);
}

void TestSlotUi::imageRotationControlWritesAndPersists()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("image-rot.png"), QColor(30, 120, 200));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("image-rot.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QString frameId = frameInSlot(page, slotId)->id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());

    auto *slider = window.findChild<QSlider *>(QStringLiteral("imageRotationSlider"));
    auto *value = window.findChild<QLabel *>(QStringLiteral("imageRotationValue"));
    auto *brightness = window.findChild<QSlider *>(QStringLiteral("brightnessSlider"));
    auto *brightnessValue = window.findChild<QLabel *>(QStringLiteral("brightnessValue"));
    auto *right = window.findChild<QPushButton *>(QStringLiteral("imageRotateRight"));
    auto *left = window.findChild<QPushButton *>(QStringLiteral("imageRotateLeft"));
    auto *reset = window.findChild<QPushButton *>(QStringLiteral("imageRotationReset"));
    QVERIFY(slider);
    QVERIFY(value);
    QVERIFY(brightness && brightnessValue);
    QVERIFY(right);
    QVERIFY(left);
    QVERIFY(reset);
    QVERIFY(slider->isVisible());
    QCOMPARE(slider->minimum(), -180);
    QCOMPARE(slider->maximum(), 180);
    QCOMPARE(slider->value(), 0);
    QCOMPARE(brightness->x(), slider->x());
    QCOMPARE(brightness->width(), slider->width());
    QCOMPARE(brightness->value(), (brightness->minimum() + brightness->maximum()) / 2);
    QCOMPARE(brightnessValue->text(), QStringLiteral("0"));

    const DocumentSnapshot before = window.document();
    slider->setSliderDown(true);
    slider->setSliderPosition(45);
    QCOMPARE(value->text(), QStringLiteral("45°"));
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->imageRotationDeg, 0.0);
    slider->setSliderDown(false);
    QTest::qWait(60);
    Frame after = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(after.imageRotationDeg, 45.0);
    QCOMPARE(value->text(), QStringLiteral("45°"));
    QCOMPARE(after.angleDeg, 0.0);

    right->click();
    QTest::qWait(60);
    after = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(after.imageRotationDeg, 135.0);
    left->click();
    QTest::qWait(60);
    after = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(after.imageRotationDeg, 45.0);

    brightness->setSliderDown(true);
    brightness->setSliderPosition(kBrightnessSliderNeutral - 12);
    QCOMPARE(brightnessValue->text(), QStringLiteral("-12"));
    brightness->setSliderPosition(kBrightnessSliderNeutral + 25);
    QCOMPARE(brightnessValue->text(), QStringLiteral("+25"));
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->brightness, 0.0);
    brightness->setSliderDown(false);
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->brightness, 0.25);

    reset->click();
    QTest::qWait(60);
    after = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(after.imageRotationDeg, 0.0);
    QCOMPARE(after.zoom, 1.0);
    QCOMPARE(after.cropCenter, QPointF(0.5, 0.5));
    QCOMPARE(after.brightness, 0.0);
    QCOMPARE(brightness->value(), kBrightnessSliderNeutral);
    QCOMPARE(brightnessValue->text(), QStringLiteral("0"));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->imageRotationDeg, 45.0);
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->brightness, 0.25);
    QCOMPARE(brightnessValue->text(), QStringLiteral("+25"));
    undo->trigger();
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->brightness, 0.0);
    undo->trigger();
    QTest::qWait(50);
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->imageRotationDeg, 135.0);
    undo->trigger();
    QTest::qWait(50);
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->imageRotationDeg, 45.0);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);

    slider->setValue(-30);
    QTest::qWait(60);
    const Frame stored = *frameInSlot(window.document().pages.first(), slotId);
    QCOMPARE(stored.imageRotationDeg, -30.0);
    const QString path = dir.filePath(QStringLiteral("image-rot-saved.ppj"));
    ProjectStore store;
    QVERIFY(store.save(path, window.document(), SaveMode::Normal).ok());
    const auto loaded = store.load(path);
    if (!loaded)
        QFAIL(qPrintable(loaded.error().message));
    const Frame *restored = findFrame(loaded.value().document, frameId);
    QVERIFY(restored);
    QCOMPARE(restored->imageRotationDeg, -30.0);

    auto *width = spinNamed(window, "widthSpin");
    auto *height = spinNamed(window, "heightSpin");
    QVERIFY(width);
    QVERIFY(height);
    const Slot *slot = SlotGeometry::slotById(window.document().pages.first(), slotId);
    QVERIFY(slot);
    const QRectF cell = SlotGeometry::slotCellMm(window.document().pages.first(), *slot);
    width->setValue(cell.width() / 10.0 * 1.4);
    commitSpin(width);
    QTest::qWait(40);
    height->setValue(cell.height() / 10.0 * 1.4);
    commitSpin(height);
    QTest::qWait(40);
    slider->setValue(45);
    QTest::qWait(120);
    ImageStore store2;
    PageRenderer renderer(store2);
    const auto rendered = renderer.renderPage(window.document(), 0, 200.0);
    if (!rendered)
        QFAIL(qPrintable(rendered.error().message));
    const QImage printed = rendered.value();
    const QSizeF sheet = sheetSizeMm(window.document().pages.first());
    const QColor gap =
        meanColourMm(printed, sheet, QPointF(cell.right() + 1.5, cell.center().y()), 1.0);
    QVERIFY2(gap.red() >= 245 && gap.green() >= 245 && gap.blue() >= 245,
             "the turned picture bled into the gap");
}

void TestSlotUi::clipAwareHitTest()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("hit.png"), QColor(120, 60, 180));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("hit.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QString frameId = frameInSlot(page, slotId)->id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QCOMPARE(view->selectedFrame(), frameId);

    auto *width = spinNamed(window, "widthSpin");
    auto *height = spinNamed(window, "heightSpin");
    QVERIFY(width);
    QVERIFY(height);
    const Slot *slot = SlotGeometry::slotById(page, slotId);
    QVERIFY(slot);
    const QRectF cell = SlotGeometry::slotCellMm(page, *slot);
    width->setValue(cell.width() / 10.0 * 1.5);
    commitSpin(width);
    QTest::qWait(40);
    height->setValue(cell.height() / 10.0 * 1.5);
    commitSpin(height);
    QTest::qWait(80);

    const QPointF outside = pageToWidget(*view, QPointF(cell.right() + 3.0, cell.center().y()));
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, outside.toPoint());
    QVERIFY2(view->selectedFrame().isEmpty(),
             "a click on the clipped-away part selected the photograph");

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      pageToWidget(*view, cell.center()).toPoint());
    QCOMPARE(view->selectedFrame(), frameId);
}

void TestSlotUi::danglingSlotFrameIsHitAsFree()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("dangling.png"), QColor(90, 160, 90));

    DocumentSnapshot document;
    Page page;
    page.id = QStringLiteral("page-dangling");
    page.paper = a4Paper();
    Slot slot;
    slot.id = QStringLiteral("slot-a");
    slot.unitRect = QRectF(0.0, 0.0, 0.5, 1.0);
    page.slotList.append(slot);
    Frame frame;
    frame.id = QStringLiteral("frame-dangling");
    frame.sourcePath = photo;
    frame.sourceSha256 = fileSha256(photo);
    frame.slotId = QStringLiteral("slot-missing");
    frame.cx = 150.0;
    frame.cy = 100.0;
    frame.width = 40.0;
    frame.height = 30.0;
    frame.fit = FitMode::Fill;
    frame.autoPlaced = false;
    page.frames.append(frame);
    document.pages.append(page);

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier,
                      pageToWidget(view, QPointF(150.0, 100.0)).toPoint());
    QCOMPARE(view.selectedFrame(), QStringLiteral("frame-dangling"));
}

void TestSlotUi::addPhotoFillsFirstEmptySlot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("add.png"), QColor(150, 120, 60));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({}, 4), QStringLiteral("empty.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QVERIFY(window.waitForPreview(15000));

    const Page after = window.document().pages.first();
    QCOMPARE(after.frames.size(), 1);
    QVERIFY(frameInSlot(after, page.slotList.at(0).id));
    QVERIFY(!frameInSlot(after, page.slotList.at(1).id));

    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 1);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::applyLayoutToAnEmptyPageThenFill()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("later.png"), QColor(90, 110, 190));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(window.document().pages.first().frames.isEmpty());

    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n04-grid-2x2"))));
    QVERIFY(applied);

    Page page = window.document().pages.first();
    QCOMPARE(page.layoutId, QStringLiteral("n04-grid-2x2"));
    QCOMPARE(page.slotList.size(), 4);
    QCOMPARE(page.frames.size(), 0);
    QVERIFY(SlotGeometry::layoutConsistent(page));

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    QVERIFY(panel);
    QVERIFY2(panel->isVisible(), "the layout panel did not appear with the layout");
    for (const Slot &slot : page.slotList) {
        QCOMPARE(view->slotState(slot.id), PageView::SlotState::Empty);
        QVERIFY(!view->slotRect(slot.id).isEmpty());
    }

    dropFiles(*view, view->slotRect(page.slotList.at(2).id).center(), {photo});
    QVERIFY(window.waitForPreview(15000));

    page = window.document().pages.first();
    QCOMPARE(page.frames.size(), 1);
    const Frame *placed = frameInSlot(page, page.slotList.at(2).id);
    QVERIFY(placed);
    QCOMPARE(placed->sourcePath, photo);
    QCOMPARE(view->slotState(page.slotList.at(0).id), PageView::SlotState::Empty);
    QCOMPARE(view->slotState(page.slotList.at(2).id), PageView::SlotState::Filled);
}

void TestSlotUi::topUpFillsTheDetachedPhoto()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("ta.png"), QColor(190, 70, 70));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("tb.png"), QColor(70, 70, 190));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n04-grid-2x2"))));
    QVERIFY(applied);
    const QStringList both = {photoA, photoB};
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, both)));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    Page page = window.document().pages.first();
    const QString filledSlot = page.slotList.at(0).id;
    const QString emptiedSlot = page.slotList.at(1).id;
    const QString frameB = frameInSlot(page, emptiedSlot)->id;

    const QPointF background = view->pageRect().topLeft() + QPointF(4.0, 4.0);
    QVERIFY(view->slotAtWidget(background).isEmpty());
    dropFrame(*view, background, frameB);
    QTest::qWait(50);
    page = window.document().pages.first();
    QVERIFY(!frameInSlot(page, emptiedSlot));
    QVERIFY(frameInSlot(page, filledSlot));
    bool free = false;
    for (const Frame &frame : page.frames) {
        if (frame.id == frameB && frame.slotId.isEmpty())
            free = true;
    }
    QVERIFY(free);
    const DocumentSnapshot detached = window.document();

    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n04-grid-2x2"))));
    QVERIFY(applied);
    page = window.document().pages.first();
    QCOMPARE(page.layoutId, QStringLiteral("n04-grid-2x2"));
    QCOMPARE(page.frames.size(), 2);
    QVERIFY(frameInSlot(page, filledSlot));
    const Frame *topped = frameInSlot(page, emptiedSlot);
    QVERIFY(topped);
    QCOMPARE(topped->id, frameB);
    QVERIFY(SlotGeometry::layoutConsistent(page));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == detached);
}

void TestSlotUi::surplusFilesStayInTheTemplateLibrary()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString firstPhoto = makePhoto(dir.path(), QStringLiteral("s1.png"), QColor(200, 60, 60));
    const QString secondPhoto =
        makePhoto(dir.path(), QStringLiteral("s2.png"), QColor(60, 200, 60));
    const QString thirdPhoto = makePhoto(dir.path(), QStringLiteral("s3.png"), QColor(60, 60, 200));
    QVERIFY(!firstPhoto.isEmpty());
    QVERIFY(!secondPhoto.isEmpty());
    QVERIFY(!thirdPhoto.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({}, 2), QStringLiteral("two.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    QCOMPARE(page.slotList.size(), 2);

    dropFiles(*view, view->slotRect(page.slotList.at(0).id).center(),
              {firstPhoto, secondPhoto, thirdPhoto});
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot after = window.document();
    QCOMPARE(after.pages.size(), 1);
    const Page &imported = after.pages.first();
    QCOMPARE(imported.frames.size(), 2);
    for (const Frame &frame : imported.frames)
        QVERIFY(!frame.slotId.isEmpty());
    QCOMPARE(imported.slotList, page.slotList);
    QCOMPARE(imported.layoutId, page.layoutId);
    QCOMPARE(imported.unusedPhotos.size(), 1);
    QCOMPARE(imported.unusedPhotos.first().path, thirdPhoto);
    QVERIFY(SlotGeometry::layoutConsistent(imported));
    QVERIFY(libraryItemForPath(window, thirdPhoto));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::filledCellDropReplacesAndUndoes()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString oldPhoto = makePhoto(dir.path(), QStringLiteral("old.png"), QColor(190, 60, 60));
    const QString newPhoto = makePhoto(dir.path(), QStringLiteral("new.png"), QColor(60, 60, 190));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({oldPhoto}, 4), QStringLiteral("filled.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    const QString slotId = page.slotList.at(0).id;
    const Frame *oldFrame = frameInSlot(page, slotId);
    QVERIFY(oldFrame);
    const QString oldId = oldFrame->id;

    dropFiles(*view, view->slotRect(slotId).center(), {newPhoto});
    QVERIFY(window.waitForPreview(15000));

    const Page after = window.document().pages.first();
    QCOMPARE(after.frames.size(), 1);
    const Frame *placed = frameInSlot(after, slotId);
    QVERIFY(placed);
    QCOMPARE(placed->sourcePath, newPhoto);
    QVERIFY(placed->id != oldId);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QVERIFY(window.waitForPreview(15000));
    QVERIFY(window.document() == before);
    QCOMPARE(frameInSlot(window.document().pages.first(), slotId)->sourcePath, oldPhoto);
    auto *list = photoListOf(window);
    QVERIFY(list);
    QCOMPARE(list->selectedItems().size(), 1);
    QCOMPARE(list->selectedItems().first()->data(FrameIdRole).toString(), oldId);
}

void TestSlotUi::hoverOnFilledCellSaysReplace()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("cue.png"), QColor(120, 120, 60));
    const DocumentSnapshot document = documentWithLayout({photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    const Page page = document.pages.first();
    const QString filledSlot = page.slotList.at(0).id;
    const QString emptySlot = page.slotList.at(1).id;
    const QString frameId = frameInSlot(page, filledSlot)->id;

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));

    QMimeData mime;
    mime.setData(QString::fromLatin1(kFrameMimeType), frameId.toUtf8());
    const QPoint filledCentre = view.slotRect(filledSlot).center().toPoint();
    const QPoint emptyCentre = view.slotRect(emptySlot).center().toPoint();

    QDragEnterEvent enter(filledCentre, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    view.dragEnterForTest(&enter);
    QDragMoveEvent overFilled(filledCentre, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    view.dragMoveForTest(&overFilled);
    QCOMPARE(view.dropCue(), QStringLiteral("Replace"));
    QCOMPARE(view.accessibleDescription(), QStringLiteral("Replace"));

    const QImage hovering = view.grab().toImage();
    const QRect cell = view.slotRect(filledSlot).toRect().intersected(hovering.rect());
    int cuePixels = 0;
    for (int y = cell.top(); y <= cell.bottom(); ++y) {
        for (int x = cell.left(); x <= cell.right(); ++x) {
            const QRgb pixel = hovering.pixel(x, y);
            if (qRed(pixel) > 150 && qGreen(pixel) < 130 && qBlue(pixel) < 100)
                ++cuePixels;
        }
    }
    QVERIFY2(cuePixels > 20, qPrintable(QStringLiteral("replace cue pixels %1").arg(cuePixels)));

    QDragMoveEvent overEmpty(emptyCentre, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    view.dragMoveForTest(&overEmpty);
    QVERIFY(view.dropCue().isEmpty());
    QVERIFY(view.accessibleDescription().isEmpty());

    QDragEnterEvent enterAgain(filledCentre, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    view.dragEnterForTest(&enterAgain);
    QDragMoveEvent overFilledAgain(filledCentre, Qt::CopyAction, &mime, Qt::LeftButton,
                                   Qt::NoModifier);
    view.dragMoveForTest(&overFilledAgain);
    QCOMPARE(view.dropCue(), QStringLiteral("Replace"));
    QDragLeaveEvent leave;
    view.dragLeaveForTest(&leave);
    QVERIFY(view.dropCue().isEmpty());
    QVERIFY(view.accessibleDescription().isEmpty());

    const QPoint rulerPoint(filledCentre.x(), 3);
    QString droppedSlot;
    view.onFrameDroppedAt = [&](const QString &, const QString &slot, const QPointF &) {
        droppedSlot = slot;
    };
    QDragEnterEvent enterRuler(rulerPoint, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &enterRuler);
    QVERIFY(enterRuler.isAccepted());
    QDragMoveEvent moveToFilledCell(filledCentre, Qt::CopyAction, &mime, Qt::LeftButton,
                                    Qt::NoModifier);
    QApplication::sendEvent(&view, &moveToFilledCell);
    QVERIFY(moveToFilledCell.isAccepted());
    QCOMPARE(view.dropCue(), QStringLiteral("Replace"));
    QDragMoveEvent moveToRuler(rulerPoint, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &moveToRuler);
    QVERIFY(!moveToRuler.isAccepted());
    QVERIFY(view.dropCue().isEmpty());
    QDropEvent dropOnRuler(rulerPoint, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &dropOnRuler);
    QVERIFY(!dropOnRuler.isAccepted());
    QVERIFY(droppedSlot.isEmpty());

    QDragEnterEvent reenter(rulerPoint, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &reenter);
    QDragMoveEvent moveToSlot(emptyCentre, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &moveToSlot);
    QDropEvent dropOnSlot(emptyCentre, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&view, &dropOnSlot);
    QVERIFY(dropOnSlot.isAccepted());
    QCOMPARE(droppedSlot, emptySlot);
}

void TestSlotUi::multiFileDropOnFreeCanvasIsOneUndo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = {
        makePhoto(dir.path(), QStringLiteral("f1.png"), QColor(180, 70, 70)),
        makePhoto(dir.path(), QStringLiteral("f2.png"), QColor(70, 180, 70)),
        makePhoto(dir.path(), QStringLiteral("f3.png"), QColor(70, 70, 180)),
    };

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    const DocumentSnapshot before = window.document();
    QVERIFY(!before.pages.first().hasLayout());

    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(window.document().pages.first().frames.size(), 3);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::freeCanvasLibraryDropMovesThePhoto()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("move.png"), QColor(90, 160, 90));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const DocumentSnapshot before = window.document();
    QVERIFY(!before.pages.first().hasLayout());
    const Frame oldFrame = before.pages.first().frames.first();

    const QPointF target = view->pageRect().center() + QPointF(-30.0, 25.0);
    dropFrame(*view, target, oldFrame.id);
    QTest::qWait(50);

    const Frame moved = window.document().pages.first().frames.first();
    QVERIFY(moved.cx != oldFrame.cx || moved.cy != oldFrame.cy);
    QCOMPARE(moved.id, oldFrame.id);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::undoPromotesSelectedCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("undo.png"), QColor(150, 90, 150));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("undo.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QString frameId = frameInSlot(page, slotId)->id;

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QCOMPARE(view->selectedFrame(), frameId);
    QTest::keyClick(view, Qt::Key_Delete);
    QTest::qWait(50);
    QVERIFY(view->selectedFrame().isEmpty());
    QCOMPARE(view->selectedSlot(), slotId);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QCOMPARE(view->selectedFrame(), frameId);
    QCOMPARE(view->selectedSlot(), slotId);
}

void TestSlotUi::missingStateAfterPreviewFinished()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString textPath = dir.filePath(QStringLiteral("not-a-photo.txt"));
    {
        QFile file(textPath);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("this is not an image");
    }

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({textPath}, 4),
                         QStringLiteral("missing.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const Page page = window.document().pages.first();
    QCOMPARE(view->slotState(page.slotList.at(0).id), PageView::SlotState::Missing);
    QCOMPARE(view->slotState(page.slotList.at(1).id), PageView::SlotState::Empty);
}

void TestSlotUi::fitPageStaysHiddenOnALaidOutPageThatOverflows()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("fit.png"), QColor(120, 140, 90));

    DocumentSnapshot overflowing = documentWithLayout({}, 4);
    QVERIFY(!overflowing.pages.isEmpty());
    Frame outside;
    outside.id = QStringLiteral("frame-outside");
    outside.sourcePath = photo;
    outside.sourceSha256 = fileSha256(photo);
    outside.cx = -40.0;
    outside.cy = -40.0;
    outside.width = 60.0;
    outside.height = 60.0;
    outside.autoPlaced = false;
    overflowing.pages[0].frames.append(outside);
    DocumentSnapshot freePage = overflowing;
    freePage.pages[0].slotList.clear();
    freePage.pages[0].slotStyle = SlotStyle{};
    freePage.pages[0].layoutId.clear();

    QTemporaryDir secondDir;
    QVERIFY(secondDir.isValid());

    {
        MainWindow window;
        window.resize(1280, 800);
        window.show();
        QTest::qWait(100);
        QVERIFY(loadDocument(window, dir, overflowing, QStringLiteral("fit-layout.ppj")));
        auto *fit = window.findChild<QPushButton *>(QStringLiteral("fitPageButton"));
        QVERIFY(fit);
        QVERIFY2(!fit->isVisible(), "Fit page is offered on a laid-out page");
        QVERIFY(!fit->isEnabled());
        const DocumentSnapshot before = window.document();
        QVERIFY(QMetaObject::invokeMethod(&window, "fitPage", Qt::DirectConnection));
        QTest::qWait(50);
        QVERIFY(window.document() == before);
    }
    {
        MainWindow window;
        window.resize(1280, 800);
        window.show();
        QTest::qWait(100);
        QVERIFY(loadDocument(window, secondDir, freePage, QStringLiteral("fit-free.ppj")));
        auto *fit = window.findChild<QPushButton *>(QStringLiteral("fitPageButton"));
        QVERIFY(fit);
        QVERIFY2(fit->isVisible(),
                 qPrintable(
                     QStringLiteral("Fit page must be offered on a free canvas: frames %1 slots %2")
                         .arg(window.document().pages.first().frames.size())
                         .arg(window.document().pages.first().slotList.size())));
        QVERIFY(fit->isEnabled());
        auto *view = window.findChild<PageView *>();
        QVERIFY(view);
        view->setSelectedFrame(outside.id);
        view->setCropMode(true);
        QVERIFY(view->cropMode());
        QVERIFY(!fit->isEnabled());
        view->setCropMode(false);
        QVERIFY(fit->isEnabled());
    }
}

void TestSlotUi::cropWheelAfterSelectionChangeIsSafe()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("ca.png"), QColor(190, 70, 70));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("cb.png"), QColor(70, 70, 190));
    const DocumentSnapshot document = documentWithFreeFrames({photoA, photoB});
    QVERIFY(document.pages.first().frames.size() == 2);
    const QString idA = document.pages.first().frames.at(0).id;
    const QString idB = document.pages.first().frames.at(1).id;

    QImage pixels(600, 400, QImage::Format_RGB32);
    pixels.fill(QColor(140, 140, 140));

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.setFrameImages({{idA, pixels}, {idB, pixels}});
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setSelectedFrame(idA);
    view.setCropMode(true);

    DocumentSnapshot live = document;
    int commits = 0;
    QStringList order;
    view.onFrameCommitted = [&view, &live, &commits, &order](const Frame &frame) {
        ++commits;
        order.append(frame.id);
        for (Frame &stored : live.pages[0].frames) {
            if (stored.id == frame.id)
                stored = frame;
        }
        view.setDocument(live);
    };

    const QPointF centreA = pageToWidget(
        view, QPointF(document.pages[0].frames.at(0).cx, document.pages[0].frames.at(0).cy));
    sendWheel(view, centreA, 120);
    QTest::qWait(30);
    QCOMPARE(commits, 0);

    view.setSelectedFrame(idB);
    const QPointF centreB = pageToWidget(
        view, QPointF(document.pages[0].frames.at(1).cx, document.pages[0].frames.at(1).cy));
    sendWheel(view, centreB, 120);
    QVERIFY(commits >= 1);
    QCOMPARE(order.first(), idA);

    QTest::qWait(kZoomBurstMs + 150);
    QCOMPARE(commits, 2);
    QCOMPARE(order.at(1), idB);
    for (const Frame &frame : live.pages[0].frames) {
        if (frame.id == idA || frame.id == idB)
            QVERIFY2(frame.zoom > 1.0, qPrintable(frame.id));
    }
}

void TestSlotUi::externalReplacementCancelsWheelBurst()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("ext.png"), QColor(90, 120, 190));
    const DocumentSnapshot document = documentWithLayout({photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    const Page page = document.pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QString frameId = frameInSlot(page, slotId)->id;

    QImage pixels(600, 400, QImage::Format_RGB32);
    pixels.fill(QColor(140, 140, 140));

    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.setFrameImages({{frameId, pixels}});
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    view.setSelectedFrame(frameId);
    view.setCropMode(true);
    int commits = 0;
    view.onFrameCommitted = [&commits](const Frame &) { ++commits; };

    sendWheel(view, view.slotRect(slotId).center(), 120);
    QTest::qWait(30);

    DocumentSnapshot replaced = document;
    replaced.pages[0].frames[0].cx += 5.0;
    view.setDocument(replaced);
    QTest::qWait(kZoomBurstMs + 150);
    QCOMPARE(commits, 0);
}

void TestSlotUi::slottedFrameControlsAreEnabled()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("spins.png"), QColor(80, 80, 160));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("spins.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QCOMPARE(view->selectedFrame(), frameInSlot(page, slotId)->id);

    auto *width = window.findChild<QDoubleSpinBox *>(QStringLiteral("widthSpin"));
    auto *height = window.findChild<QDoubleSpinBox *>(QStringLiteral("heightSpin"));
    auto *angle = window.findChild<QDoubleSpinBox *>(QStringLiteral("angleSpin"));
    QVERIFY(width);
    QVERIFY(height);
    QVERIFY(angle);
    QVERIFY(width->isEnabled());
    QVERIFY(height->isEnabled());
    QVERIFY(angle->isEnabled());

    const DocumentSnapshot before = window.document();
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    const QString undoText = undo->text();
    QVERIFY(QMetaObject::invokeMethod(&window, "fitPage", Qt::DirectConnection));
    QTest::qWait(50);
    QVERIFY(window.document() == before);
    QCOMPARE(undo->text(), undoText);

    MainWindow freeWindow;
    freeWindow.resize(1280, 800);
    freeWindow.show();
    QTest::qWait(80);
    QVERIFY(QMetaObject::invokeMethod(&freeWindow, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QTest::qWait(100);
    auto *freeWidth = freeWindow.findChild<QDoubleSpinBox *>(QStringLiteral("widthSpin"));
    QVERIFY(freeWidth);
    QVERIFY(freeWidth->isEnabled());
}

void TestSlotUi::templateApplyKeepsSlotsOnALaidOutPage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("ta.png"), QColor(190, 90, 60));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("tb.png"), QColor(60, 90, 190));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photoA, photoB}, 4),
                         QStringLiteral("template.ppj")));
    const DocumentSnapshot before = window.document();
    QVERIFY(before.pages.first().hasLayout());

    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n02-equal-side"))));
    QVERIFY(applied);

    const Page after = window.document().pages.first();
    QVERIFY(after.hasLayout());
    QCOMPARE(after.layoutId, QStringLiteral("n02-equal-side"));
    QCOMPARE(after.slotList.size(), 2);
    QCOMPARE(after.frames.size(), 2);
    for (const Frame &frame : after.frames)
        QVERIFY(!frame.slotId.isEmpty());
    QVERIFY(SlotGeometry::layoutConsistent(after));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::deleteClearsSelectedSlot()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("delete.png"), QColor(160, 60, 120));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("del.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QVERIFY(window.waitForPreview(15000));

    const Page page = window.document().pages.first();
    const QString filledSlot = page.slotList.at(0).id;
    const QString emptySlot = page.slotList.at(1).id;
    const DocumentSnapshot before = window.document();

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(filledSlot).center().toPoint());
    QTest::keyClick(view, Qt::Key_Delete);
    QTest::qWait(50);
    Page after = window.document().pages.first();
    QVERIFY(!frameInSlot(after, filledSlot));
    QVERIFY(SlotGeometry::slotById(after, filledSlot));

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(emptySlot).center().toPoint());
    QCOMPARE(view->selectedSlot(), emptySlot);
    undo = undoAction(window);
    QVERIFY(undo);
    const QString undoText = undo->text();
    const bool undoEnabled = undo->isEnabled();
    QTest::keyClick(view, Qt::Key_Delete);
    QTest::qWait(50);
    QVERIFY(window.document() == before);
    QCOMPARE(undo->text(), undoText);
    QCOMPARE(undo->isEnabled(), undoEnabled);
}

void TestSlotUi::invalidDropChangesNothing()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString notAPhoto = dir.filePath(QStringLiteral("notes.txt"));
    {
        QFile file(notAPhoto);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a photograph");
    }

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({}, 4), QStringLiteral("empty.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);

    const DocumentSnapshot before = window.document();
    const QString slotId = before.pages.first().slotList.at(0).id;
    dropFiles(*view, view->slotRect(slotId).center(), {notAPhoto});
    QTest::qWait(100);
    QVERIFY(window.document() == before);

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QCOMPARE(view->selectedSlot(), slotId);
    QTest::keyClick(view, Qt::Key_Escape);
    QVERIFY(view->selectedSlot().isEmpty());
    QVERIFY(window.document() == before);
}

void TestSlotUi::layoutPanelSurvivesAnEmptySelection()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("panel.png"), QColor(120, 90, 60));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("panel.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    auto *photoPanel = window.findChild<QWidget *>(QStringLiteral("photoPanel"));
    auto *tabs = inspectorTabs(window);
    QVERIFY(panel);
    QVERIFY(photoPanel);
    QVERIFY(tabs);
    QCOMPARE(tabs->currentIndex(), 2);
    QVERIFY2(panel->isVisible(), "the layout panel hid with no photograph selected");
    QVERIFY2(!photoPanel->isVisible(), "the photo inspector showed with nothing selected");
    QVERIFY(!tabs->isTabEnabled(0));
    QVERIFY(!tabs->isTabEnabled(1));
    QVERIFY(tabs->isTabEnabled(2));

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const Page page = window.document().pages.first();
    const QString slotId = page.slotList.at(0).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QCOMPARE(view->selectedFrame(), frameInSlot(page, slotId)->id);
    QCOMPARE(tabs->currentIndex(), 0);
    QVERIFY(!panel->isVisible());
    QVERIFY(tabs->isTabEnabled(2));
    QVERIFY(photoPanel->isVisible());

    QTest::keyClick(view, Qt::Key_Escape);
    QVERIFY(view->selectedFrame().isEmpty());
    QCOMPARE(tabs->currentIndex(), 2);
    QVERIFY(panel->isVisible());
    QVERIFY(!photoPanel->isVisible());

    QTemporaryDir freeDir;
    QVERIFY(freeDir.isValid());
    MainWindow freeWindow;
    freeWindow.resize(1280, 800);
    freeWindow.show();
    QTest::qWait(100);
    QVERIFY(loadDocument(freeWindow, freeDir, documentWithFreeFrames({photo}),
                         QStringLiteral("free.ppj")));
    auto *freePanel = freeWindow.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    QVERIFY(freePanel);
    QVERIFY2(!freePanel->isVisible(), "a free canvas showed a layout panel");
}

void TestSlotUi::layoutNameIsTheEnglishCatalogueName()
{
    const CollageTemplates &catalogue = CollageTemplates::instance();
    QVERIFY(!catalogue.catalogue().isEmpty());
    const CollageTemplate &chosen = catalogue.catalogue().first();
    QVERIFY(!chosen.name.isEmpty());

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    DocumentSnapshot document = documentWithLayout({}, 4);
    QVERIFY(!document.pages.isEmpty());
    document.pages[0].layoutId = chosen.id;

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("name.ppj")));

    auto *name = window.findChild<QLabel *>(QStringLiteral("layoutNameLabel"));
    auto *count = window.findChild<QLabel *>(QStringLiteral("layoutCountLabel"));
    QVERIFY(name);
    QVERIFY(count);
    QCOMPARE(name->text(), QStringLiteral("Layout: ") + chosen.name);
    QCOMPARE(count->text(), QStringLiteral("4 cells"));

    QTemporaryDir handmadeDir;
    QVERIFY(handmadeDir.isValid());
    DocumentSnapshot handmade = documentWithLayout({}, 3);
    handmade.pages[0].layoutId.clear();
    MainWindow handmadeWindow;
    handmadeWindow.resize(1280, 800);
    handmadeWindow.show();
    QTest::qWait(100);
    QVERIFY(loadDocument(handmadeWindow, handmadeDir, handmade, QStringLiteral("handmade.ppj")));
    auto *handmadeName = handmadeWindow.findChild<QLabel *>(QStringLiteral("layoutNameLabel"));
    auto *handmadeCount = handmadeWindow.findChild<QLabel *>(QStringLiteral("layoutCountLabel"));
    QVERIFY(handmadeName);
    QVERIFY(handmadeCount);
    QCOMPARE(handmadeName->text(), QStringLiteral("Layout: Custom layout"));
    QCOMPARE(handmadeCount->text(), QStringLiteral("3 cells"));
}

void TestSlotUi::marginAndGutterAreAutomaticOrZero()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("margin.png"), QColor(60, 120, 90));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("margin.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *marginSpin = spinNamed(window, "marginSpin");
    auto *marginAuto = window.findChild<QCheckBox *>(QStringLiteral("marginAutoCheck"));
    auto *gutterSpin = spinNamed(window, "gutterSpin");
    auto *gutterAuto = window.findChild<QCheckBox *>(QStringLiteral("gutterAutoCheck"));
    QVERIFY(marginSpin);
    QVERIFY(marginAuto);
    QVERIFY(gutterSpin);
    QVERIFY(gutterAuto);

    QVERIFY(marginAuto->isChecked());
    QVERIFY(gutterAuto->isChecked());
    QVERIFY(!marginSpin->isEnabled());
    QVERIFY(!gutterSpin->isEnabled());
    QCOMPARE(marginSpin->value(), 10.0);
    Page page = window.document().pages.first();
    QVERIFY(!page.slotStyle.marginMm.has_value());
    QVERIFY(!page.slotStyle.gutterMm.has_value());
    const QRectF automaticCell = SlotGeometry::slotCellMm(page, page.slotList.at(0));
    QCOMPARE(automaticCell.left(), 10.0);

    marginAuto->setChecked(false);
    QTest::qWait(50);
    QVERIFY(marginSpin->isEnabled());
    page = window.document().pages.first();
    QCOMPARE(page.slotStyle.marginMm, std::optional<double>(10.0));
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY2(undoLabelIs(window, QStringLiteral("Set margin")), qPrintable(undo->text()));

    marginSpin->setValue(0.0);
    commitSpin(marginSpin);
    QTest::qWait(50);
    page = window.document().pages.first();
    QCOMPARE(page.slotStyle.marginMm, std::optional<double>(0.0));
    QCOMPARE(SlotGeometry::slotCellMm(page, page.slotList.at(0)).left(), 0.0);

    marginAuto->setChecked(true);
    QTest::qWait(50);
    page = window.document().pages.first();
    QVERIFY(!page.slotStyle.marginMm.has_value());
    QCOMPARE(SlotGeometry::slotCellMm(page, page.slotList.at(0)).left(), 10.0);
    undo->trigger();
    QTest::qWait(50);
    page = window.document().pages.first();
    QCOMPARE(page.slotStyle.marginMm, std::optional<double>(0.0));

    gutterAuto->setChecked(false);
    QTest::qWait(50);
    page = window.document().pages.first();
    QVERIFY(page.slotStyle.gutterMm.has_value());
    gutterSpin->setValue(2.5);
    commitSpin(gutterSpin);
    QTest::qWait(50);
    page = window.document().pages.first();
    QCOMPARE(page.slotStyle.gutterMm, std::optional<double>(2.5));
    QVERIFY(SlotGeometry::layoutConsistent(page));
}

void TestSlotUi::styleValuesClampOnSmallPaper()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("clamp.png"), QColor(160, 100, 40));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4, tenByFifteenPaper()),
                         QStringLiteral("clamp.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *marginSpin = spinNamed(window, "marginSpin");
    auto *gutterSpin = spinNamed(window, "gutterSpin");
    auto *marginAuto = window.findChild<QCheckBox *>(QStringLiteral("marginAutoCheck"));
    auto *gutterAuto = window.findChild<QCheckBox *>(QStringLiteral("gutterAutoCheck"));
    QVERIFY(marginSpin);
    QVERIFY(gutterSpin);
    QVERIFY(marginAuto);
    QVERIFY(gutterAuto);

    Page page = window.document().pages.first();
    QCOMPARE(marginSpin->maximum(), 48.0);
    QCOMPARE(gutterSpin->maximum(), 48.0);

    marginAuto->setChecked(false);
    QTest::qWait(30);
    marginSpin->setValue(50.0);
    commitSpin(marginSpin);
    QTest::qWait(30);
    page = window.document().pages.first();
    QCOMPARE(page.slotStyle.marginMm, std::optional<double>(48.0));
    QCOMPARE(marginSpin->value(), 48.0);
    marginAuto->setChecked(true);
    QTest::qWait(30);

    gutterAuto->setChecked(false);
    QTest::qWait(30);
    gutterSpin->setValue(50.0);
    commitSpin(gutterSpin);
    QTest::qWait(30);
    page = window.document().pages.first();
    QCOMPARE(page.slotStyle.gutterMm, std::optional<double>(48.0));
    QCOMPARE(gutterSpin->value(), 48.0);

    QVERIFY(SlotGeometry::layoutConsistent(page));
    for (const Slot &slot : page.slotList) {
        const QRectF slotCell = SlotGeometry::slotCellMm(page, slot);
        const QRectF photoRect = SlotGeometry::slotCellMm(page, slot);
        QVERIFY(slotCell.width() >= 1.0);
        QVERIFY(slotCell.height() >= 1.0);
        QCOMPARE(photoRect, slotCell);
    }
}

void TestSlotUi::gapControlReplacesTheMatControls()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("gap.png"), QColor(40, 90, 150));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("gap.ppj")));

    auto *gutterSpin = spinNamed(window, "gutterSpin");
    auto *gutterAuto = window.findChild<QCheckBox *>(QStringLiteral("gutterAutoCheck"));
    auto *marginSpin = spinNamed(window, "marginSpin");
    auto *marginAuto = window.findChild<QCheckBox *>(QStringLiteral("marginAutoCheck"));
    auto *hint = window.findChild<QLabel *>(QStringLiteral("gutterHint"));
    auto *marginTitle = window.findChild<QLabel *>(QStringLiteral("marginTitle"));
    auto *gutterTitle = window.findChild<QLabel *>(QStringLiteral("gutterTitle"));
    QVERIFY(gutterSpin);
    QVERIFY(gutterAuto);
    QVERIFY(marginSpin);
    QVERIFY(marginAuto);
    QVERIFY(hint);
    QVERIFY(marginTitle);
    QVERIFY(gutterTitle);

    QCOMPARE(marginTitle->text(), QStringLiteral("Outer margin"));
    QCOMPARE(gutterTitle->text(), QStringLiteral("Gap between photos"));
    QCOMPARE(marginAuto->text(), QStringLiteral("Automatic"));
    QCOMPARE(gutterAuto->text(), QStringLiteral("Automatic"));
    QCOMPARE(marginSpin->accessibleName(), QStringLiteral("Outer margin"));
    QCOMPARE(gutterSpin->accessibleName(), QStringLiteral("Gap between photos"));
    QCOMPARE(marginSpin->suffix(), QStringLiteral(" mm"));
    QCOMPARE(gutterSpin->suffix(), QStringLiteral(" mm"));
    QCOMPARE(gutterSpin->minimum(), 0.0);
    QCOMPARE(gutterSpin->maximum(), SlotGeometry::kMaxGutterMm);

    QVERIFY2(hint->text().contains(QStringLiteral("matches the outer margin")),
             qPrintable(hint->text()));
    QVERIFY2(hint->text().contains(QStringLiteral("0 mm")), qPrintable(hint->text()));
    QVERIFY(hint->property("secondary").toBool());
    QVERIFY2(hint->styleSheet().isEmpty(), "the hint kept a hardcoded colour");
    QVERIFY2(!window.findChild<QDoubleSpinBox *>(QStringLiteral("borderSpin")),
             "the mat width control survived");
    QVERIFY2(!window.findChild<QPushButton *>(QStringLiteral("borderColourButton")),
             "the mat colour control survived");

    QVERIFY(window.findChild<QPushButton *>(QStringLiteral("addSlotButton")));
    QVERIFY(window.findChild<QPushButton *>(QStringLiteral("dissolveLayoutButton")));
    QVERIFY(window.findChild<QPushButton *>(QStringLiteral("slotRemoveButton")));
    QVERIFY2(!window.findChild<QPushButton *>(QStringLiteral("removeSlotButton")),
             "the duplicate remove action came back");
    QVERIFY2(!window.findChild<QPushButton *>(QStringLiteral("layoutTemplatesButton")),
             "the layout duplicated the always-visible Sablonok entry");
    QVERIFY2(!window.findChild<QPushButton *>(QStringLiteral("pageTemplatesButton")),
             "the summary duplicated the always-visible Sablonok entry");

    QVERIFY(gutterAuto->isChecked());
    gutterAuto->setChecked(false);
    QTest::qWait(50);
    gutterSpin->setValue(0.0);
    commitSpin(gutterSpin);
    QTest::qWait(50);
    Page page = window.document().pages.first();
    QCOMPARE(page.slotStyle.gutterMm, std::optional<double>(0.0));
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY2(undoLabelIs(window, QStringLiteral("Set gap")), qPrintable(undo->text()));

    gutterAuto->setChecked(true);
    QTest::qWait(50);
    page = window.document().pages.first();
    QVERIFY(!page.slotStyle.gutterMm.has_value());
}

void TestSlotUi::oneUndoPerStyleChange()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("undo.png"), QColor(90, 60, 140));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("style-undo.ppj")));

    auto *gutterSpin = spinNamed(window, "gutterSpin");
    auto *gutterAuto = window.findChild<QCheckBox *>(QStringLiteral("gutterAutoCheck"));
    QVERIFY(gutterSpin);
    QVERIFY(gutterAuto);
    gutterAuto->setChecked(false);
    QTest::qWait(50);
    QAction *undo = undoAction(window);
    QVERIFY(undo);

    gutterSpin->setValue(3.0);
    commitSpin(gutterSpin);
    QTest::qWait(50);
    const DocumentSnapshot afterThree = window.document();
    QCOMPARE(afterThree.pages.first().slotStyle.gutterMm.value_or(-1.0), 3.0);
    QVERIFY2(undoLabelIs(window, QStringLiteral("Set gap")), qPrintable(undo->text()));

    gutterSpin->setValue(6.0);
    commitSpin(gutterSpin);
    QTest::qWait(50);
    QCOMPARE(window.document().pages.first().slotStyle.gutterMm.value_or(-1.0), 6.0);

    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == afterThree);

    const QString text = undo->text();
    commitSpin(gutterSpin);
    QTest::qWait(30);
    QVERIFY(window.document() == afterThree);
    QCOMPARE(undo->text(), text);
}

void TestSlotUi::splitSelectedCellAndAddPastTwelve()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("add-a.png"), QColor(200, 80, 80));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("add-b.png"), QColor(80, 80, 200));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto document = documentWithLayout({photoA, photoB}, 2);
    document.pages.first().landscape = true;
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("add.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    auto *addButton = window.findChild<QPushButton *>(QStringLiteral("addSlotButton"));
    auto *removeButton = window.findChild<QPushButton *>(QStringLiteral("slotRemoveButton"));
    QVERIFY(view);
    QVERIFY(addButton);
    QVERIFY(removeButton);
    QVERIFY(addButton->isEnabled());
    QVERIFY2(!removeButton->isEnabled(), "removing a cell needs a selected cell");

    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    QCOMPARE(page.slotList.size(), 2);
    const QString splitId = page.slotList.at(1).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(splitId).center().toPoint());
    QCOMPARE(view->selectedSlot(), splitId);
    QVERIFY(removeButton->isEnabled());

    auto *split = window.findChild<QPushButton *>(QStringLiteral("splitSlotButton"));
    QVERIFY(split && split->isEnabled());
    inspectorTabs(window)->setCurrentIndex(1);
    split->click();
    QTest::qWait(50);
    const Page added = window.document().pages.first();
    QCOMPARE(added.slotList.size(), 3);
    QVERIFY(SlotGeometry::layoutConsistent(added));
    QCOMPARE(added.slotList.at(1).id, splitId);
    QCOMPARE(added.slotList.at(0), page.slotList.at(0));
    QVERIFY(added.slotList.at(2).id != splitId);
    QVERIFY(added.slotList.at(2).id != page.slotList.at(0).id);
    const QSizeF sheet = sheetSizeMm(added);
    const double margin = SlotGeometry::effectiveMarginMm(added.slotStyle, sheet);
    const double gutter = SlotGeometry::effectiveGutterMm(added.slotStyle, sheet);
    for (const Slot &slot : added.slotList) {
        const QRectF splitCell =
            SlotGeometry::cellFromUnitRect(slot.unitRect, sheet, margin, gutter);
        QVERIFY(splitCell.width() >= 15.0 - 1e-6);
        QVERIFY(splitCell.height() >= 15.0 - 1e-6);
    }
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY2(undoLabelIs(window, QStringLiteral("Split cell")), qPrintable(undo->text()));
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);

    QTemporaryDir tinyDir;
    QVERIFY(tinyDir.isValid());
    MainWindow tinyWindow;
    tinyWindow.resize(1280, 800);
    tinyWindow.show();
    QTest::qWait(100);
    QVERIFY(loadDocument(tinyWindow, tinyDir, documentWithLayout({}, 4, tinyPaper()),
                         QStringLiteral("tiny.ppj")));
    const DocumentSnapshot tinyBefore = tinyWindow.document();
    QVERIFY(QMetaObject::invokeMethod(&tinyWindow, "addSlotToPage", Qt::DirectConnection));
    QTest::qWait(30);
    QVERIFY2(tinyWindow.document() == tinyBefore, "a 15 mm floor was crossed");
    QVERIFY2(tinyWindow.statusBar()->currentMessage().contains(QStringLiteral("too small")),
             qPrintable(tinyWindow.statusBar()->currentMessage()));

    inspectorTabs(window)->setCurrentIndex(2);
    for (int count = 3; count <= 16; ++count) {
        QVERIFY(addButton->isEnabled());
        addButton->click();
        QCOMPARE(window.document().pages.first().slotList.size(), count);
    }
    const Page grid = window.document().pages.first();
    for (const Slot &cell : grid.slotList)
        QCOMPARE(cell.unitRect.size(), QSizeF(0.25, 0.25));
    ProjectStore store;
    const QString path = dir.filePath(QStringLiteral("sixteen.ppj"));
    QVERIFY(store.save(path, window.document(), SaveMode::Normal).ok());
    const auto reopened = store.load(path);
    QVERIFY(reopened.ok());
    QCOMPARE(reopened->document.pages.first().slotList, grid.slotList);
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(grid.slotList.last().id).center().toPoint());
    inspectorTabs(window)->setCurrentIndex(1);
    QVERIFY(split->isEnabled());
    split->click();
    QCOMPARE(window.document().pages.first().slotList.size(), 17);
    undo->trigger();
    QCOMPARE(window.document().pages.first(), grid);
}

void TestSlotUi::addCellRestoresVacantQuarter()
{
    QTemporaryDir dir;
    MainWindow window;
    window.show();
    QVERIFY(loadDocument(window, dir, documentWithLayout({}, 4), QStringLiteral("gap.ppj")));
    auto *view = window.findChild<PageView *>();
    auto *remove = window.findChild<QPushButton *>(QStringLiteral("slotRemoveButton"));
    auto *add = window.findChild<QPushButton *>(QStringLiteral("addSlotButton"));
    auto *tabs = inspectorTabs(window);
    QVERIFY(view && remove && add && tabs);
    const Page before = window.document().pages.first();
    const Slot removed = before.slotList.first();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(removed.id).center().toPoint());
    remove->click();
    const Page gap = window.document().pages.first();
    QCOMPARE(gap.slotList.size(), 3);
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(gap.slotList.last().id).center().toPoint());
    tabs->setCurrentIndex(2);
    add->click();
    const Page restored = window.document().pages.first();
    QCOMPARE(restored.slotList.size(), 4);
    QCOMPARE(restored.slotList.first().unitRect, removed.unitRect);
    QCOMPARE(restored.slotList.mid(1), gap.slotList);
    QCOMPARE(SlotGeometry::firstEmptySlot(restored)->id, restored.slotList.first().id);
    undoAction(window)->trigger();
    QCOMPARE(window.document().pages.first(), gap);
}

void TestSlotUi::removeSlotLeavesTheGap()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("remove.png"), QColor(70, 160, 120));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("remove.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    const QString removedId = page.slotList.at(0).id;
    const Frame *occupant = frameInSlot(page, removedId);
    QVERIFY(occupant);
    const QString occupantId = occupant->id;
    const Frame occupantBefore = *occupant;
    QHash<QString, QRectF> cellsBefore;
    const QList<QRectF> mapped = SlotGeometry::cellsMm(page);
    for (int i = 0; i < page.slotList.size(); ++i)
        cellsBefore.insert(page.slotList.at(i).id, mapped.at(i));

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(removedId).center().toPoint());
    QCOMPARE(view->selectedSlot(), removedId);
    QVERIFY(QMetaObject::invokeMethod(&window, "removeSlotFromPage", Qt::DirectConnection));
    QTest::qWait(50);

    const Page after = window.document().pages.first();
    QCOMPARE(after.slotList.size(), 3);
    QVERIFY(!SlotGeometry::slotById(after, removedId));
    QCOMPARE(after.frames.size(), 1);
    const DocumentSnapshot afterDocument = window.document();
    const Frame *kept = findFrame(afterDocument, occupantId);
    QVERIFY2(kept, "removing a cell deleted its photograph");
    QVERIFY(kept->slotId.isEmpty());
    QCOMPARE(kept->cx, occupantBefore.cx);
    QCOMPARE(kept->cy, occupantBefore.cy);
    QCOMPARE(kept->width, occupantBefore.width);
    QCOMPARE(kept->height, occupantBefore.height);
    QVERIFY(!kept->autoPlaced);
    QCOMPARE(
        window.statusBar()->currentMessage(),
        QStringLiteral(
            "The photo stays on the page as a free photo. The other cells stay where they are."));
    const QList<QRectF> cellsAfter = SlotGeometry::cellsMm(after);
    QCOMPARE(cellsAfter.size(), 3);
    for (int i = 0; i < after.slotList.size(); ++i) {
        const auto was = cellsBefore.constFind(after.slotList.at(i).id);
        QVERIFY(was != cellsBefore.constEnd());
        QCOMPARE(cellsAfter.at(i).left(), was->left());
        QCOMPARE(cellsAfter.at(i).top(), was->top());
        QCOMPARE(cellsAfter.at(i).width(), was->width());
        QCOMPARE(cellsAfter.at(i).height(), was->height());
    }
    QVERIFY(SlotGeometry::layoutConsistent(after));
    QCOMPARE(window.document().pages.first().frames.size(), 1);

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY2(undoLabelIs(window, QStringLiteral("Delete cell")), qPrintable(undo->text()));
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);

    const QString emptyId = before.pages.first().slotList.at(1).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(emptyId).center().toPoint());
    QCOMPARE(view->selectedSlot(), emptyId);
    QVERIFY(QMetaObject::invokeMethod(&window, "removeSlotFromPage", Qt::DirectConnection));
    QTest::qWait(50);
    QCOMPARE(window.statusBar()->currentMessage(),
             QStringLiteral("The other cells stay where they are."));
    QCOMPARE(window.document().pages.first().slotList.size(), 3);
}

void TestSlotUi::removeTheLastCellDissolvesTheLayout()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("last.png"), QColor(150, 90, 40));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 1), QStringLiteral("last-cell.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    QVERIFY(view);
    QVERIFY(panel);
    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    QCOMPARE(page.slotList.size(), 1);
    const QString onlyId = page.slotList.at(0).id;
    const Frame *occupant = frameInSlot(page, onlyId);
    QVERIFY(occupant);
    const QString occupantId = occupant->id;

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(onlyId).center().toPoint());
    QVERIFY(QMetaObject::invokeMethod(&window, "removeSlotFromPage", Qt::DirectConnection));
    QTest::qWait(50);

    const Page after = window.document().pages.first();
    QVERIFY(!after.hasLayout());
    QVERIFY(after.layoutId.isEmpty());
    QVERIFY(after.slotStyle == SlotStyle{});
    QCOMPARE(window.statusBar()->currentMessage(),
             QStringLiteral("The layout is gone and the photo stays on the page."));
    QVERIFY2(!window.statusBar()->currentMessage().contains(QStringLiteral("other sections")),
             "the dissolve claimed a remaining gap");
    QCOMPARE(after.frames.size(), 1);
    const DocumentSnapshot afterDocument = window.document();
    const Frame *kept = findFrame(afterDocument, occupantId);
    QVERIFY(kept);
    QVERIFY(kept->slotId.isEmpty());
    QVERIFY(!panel->isVisible());

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);
    auto *tabs = inspectorTabs(window);
    QVERIFY(tabs);
    QCOMPARE(tabs->currentIndex(), 0);
    QVERIFY(tabs->isTabEnabled(2));
    tabs->setCurrentIndex(2);
    QTest::qWait(30);
    QVERIFY(panel->isVisible());
}

void TestSlotUi::dissolveKeepsThePhotographs()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA = makePhoto(dir.path(), QStringLiteral("dis-a.png"), QColor(180, 120, 60));
    const QString photoB = makePhoto(dir.path(), QStringLiteral("dis-b.png"), QColor(60, 120, 180));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photoA, photoB}, 4),
                         QStringLiteral("dissolve.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    QVERIFY(panel);
    QVERIFY(panel->isVisible());
    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    QCOMPARE(page.frames.size(), 2);

    answerNextQuestionWith(QMessageBox::No);
    QVERIFY(QMetaObject::invokeMethod(&window, "dissolvePageLayout", Qt::DirectConnection));
    QTest::qWait(30);
    QVERIFY(window.document() == before);

    answerNextQuestionWith(QMessageBox::Yes);
    QVERIFY(QMetaObject::invokeMethod(&window, "dissolvePageLayout", Qt::DirectConnection));
    QTest::qWait(50);

    const Page dissolved = window.document().pages.first();
    QVERIFY(!dissolved.hasLayout());
    QVERIFY(dissolved.slotList.isEmpty());
    QVERIFY(dissolved.layoutId.isEmpty());
    QCOMPARE(dissolved.frames.size(), page.frames.size());
    for (int i = 0; i < dissolved.frames.size(); ++i) {
        const Frame &was = page.frames.at(i);
        const Frame &now = dissolved.frames.at(i);
        QCOMPARE(now.id, was.id);
        QVERIFY(now.slotId.isEmpty());
        QCOMPARE(now.cx, was.cx);
        QCOMPARE(now.cy, was.cy);
        QCOMPARE(now.width, was.width);
        QCOMPARE(now.height, was.height);
        QCOMPARE(now.angleDeg, 0.0);
    }
    QVERIFY(!panel->isVisible());

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY2(undoLabelIs(window, QStringLiteral("Dissolve layout")), qPrintable(undo->text()));
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);
    QVERIFY(panel->isVisible());
}

void TestSlotUi::gapPrintsAndTheCanvasAgrees()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("gap.png"), QColor(128, 128, 128));

    DocumentSnapshot document = documentWithLayout({photo, photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    const Frame *firstFrame =
        frameInSlot(document.pages.first(), document.pages.first().slotList.at(0).id);
    const Frame *secondFrame =
        frameInSlot(document.pages.first(), document.pages.first().slotList.at(1).id);
    QVERIFY(firstFrame);
    QVERIFY(secondFrame);
    const QString frameId = firstFrame->id;
    const QString secondFrameId = secondFrame->id;

    SlotStyle style;
    style.marginMm = 10.0;
    style.gutterMm = 3.0;
    auto styled = SlotLayoutEngine::setStyle(document.pages.first(), style);
    QVERIFY(styled);
    document.pages[0] = styled.value();
    const Page page = document.pages.first();
    const QList<QRectF> cells = SlotGeometry::cellsMm(page);
    QCOMPARE(cells.size(), 4);
    const QRectF filledCell = cells.at(0);
    const QRectF emptyCell = cells.at(2);
    QVERIFY(std::abs(cells.at(1).left() - cells.at(0).right() - 3.0) <= 1e-9);
    QVERIFY(std::abs(cells.at(2).top() - cells.at(0).bottom() - 3.0) <= 1e-9);
    QCOMPARE(SlotGeometry::slotCellMm(page, page.slotList.at(0)), filledCell);

    struct Probe {
        QPointF centre;
        double sizeMm;
        const char *name;
    };
    const QList<Probe> probes = {
        {QPointF(filledCell.left() + 1.2, filledCell.center().y()), 0.8,
         "photograph beside its left edge"},
        {QPointF(filledCell.right() - 1.2, filledCell.center().y()), 0.8,
         "photograph beside its right edge"},
        {QPointF(filledCell.right() + 1.5, filledCell.center().y()), 0.8,
         "paper in the horizontal gap"},
        {QPointF(filledCell.center().x(), filledCell.bottom() + 1.5), 0.8,
         "paper in the vertical gap"},
        {emptyCell.center(), 1.0, "paper inside the empty cell"},
        {QPointF(emptyCell.left() + 1.2, emptyCell.center().y()), 0.8,
         "paper at the empty cell edge"},
    };

    ImageStore store;
    PageRenderer renderer(store);
    const double ppi = 300.0;
    const auto rendered = renderer.renderPage(document, 0, ppi);
    if (!rendered)
        QFAIL(qPrintable(rendered.error().message));
    const QImage printed = rendered.value();
    QVERIFY(!printed.isNull());
    const QSizeF sheet = sheetSizeMm(page);
    const double pxPerMm = ppi / 25.4;

    const auto printedAt = [&](const QPointF &mm, double sizeMm) {
        return meanColourMm(printed, sheet, mm, sizeMm);
    };
    const auto isPaper = [](const QColor &colour) {
        return colour.red() >= 245 && colour.green() >= 245 && colour.blue() >= 245;
    };
    const auto isWhite = [](QRgb pixel) {
        return qRed(pixel) > 248 && qGreen(pixel) > 248 && qBlue(pixel) > 248;
    };
    const auto isGreyPhoto = [](const QColor &colour) {
        return colour.red() >= 95 && colour.red() <= 165;
    };
    QVERIFY2(isGreyPhoto(printedAt(probes.at(0).centre, 0.8)),
             "the photograph did not reach its left edge");
    QVERIFY2(isGreyPhoto(printedAt(probes.at(1).centre, 0.8)),
             "the photograph did not reach its right edge");
    QVERIFY2(isPaper(printedAt(probes.at(2).centre, 0.8)),
             "the 3 mm horizontal gap did not print as paper");
    QVERIFY2(isPaper(printedAt(probes.at(3).centre, 0.8)),
             "the 3 mm vertical gap did not print as paper");
    QVERIFY2(isPaper(printedAt(probes.at(4).centre, 1.0)),
             "an empty cell printed something other than paper");
    QVERIFY2(isPaper(printedAt(probes.at(5).centre, 0.8)),
             "an empty cell printed a mat at its edge");

    const int y = qRound(filledCell.center().y() * pxPerMm);
    const int from = qRound(filledCell.left() * pxPerMm);
    const int to = qRound(cells.at(1).right() * pxPerMm);
    const int middle = qRound((filledCell.right() + cells.at(1).left()) / 2.0 * pxPerMm);
    int lastPhoto = from;
    int firstPhoto = to;
    for (int x = from; x <= middle; ++x) {
        if (!isWhite(printed.pixel(x, y)))
            lastPhoto = x;
    }
    for (int x = middle; x <= to; ++x) {
        if (!isWhite(printed.pixel(x, y))) {
            firstPhoto = x;
            break;
        }
    }
    const double measuredGapMm = (firstPhoto - lastPhoto - 1) / pxPerMm;
    QVERIFY2(std::abs(measuredGapMm - 3.0) <= 0.3,
             qPrintable(QStringLiteral("a 3 mm gap measured %1 mm").arg(measuredGapMm)));

    const QImage pixels = preparedPixels(photo);
    QVERIFY(!pixels.isNull());
    PageView view;
    view.resize(900, 700);
    view.setDocument(document);
    view.setFrameImages({{frameId, pixels}, {secondFrameId, pixels}});
    view.show();
    QVERIFY(QTest::qWaitForWindowExposed(&view));
    const QImage canvas = view.composedImage();
    QVERIFY(!canvas.isNull());
    for (const Probe &probe : probes) {
        const QColor onScreen = meanColourMm(canvas, view.pageMm(), probe.centre, probe.sizeMm);
        const QColor ink = printedAt(probe.centre, probe.sizeMm);
        const int distance = std::max({std::abs(onScreen.red() - ink.red()),
                                       std::abs(onScreen.green() - ink.green()),
                                       std::abs(onScreen.blue() - ink.blue())});
        QVERIFY2(distance <= 1,
                 qPrintable(QStringLiteral("%1: screen %2/%3/%4 and print %5/%6/%7 differ by %8")
                                .arg(QString::fromLatin1(probe.name))
                                .arg(onScreen.red())
                                .arg(onScreen.green())
                                .arg(onScreen.blue())
                                .arg(ink.red())
                                .arg(ink.green())
                                .arg(ink.blue())
                                .arg(distance)));
    }
}

void TestSlotUi::styleWritesOnlyTheEditedField()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("stored.png"), QColor(90, 140, 100));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("stored.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *gutterSpin = spinNamed(window, "gutterSpin");
    auto *gutterAuto = window.findChild<QCheckBox *>(QStringLiteral("gutterAutoCheck"));
    QVERIFY(gutterSpin);
    QVERIFY(gutterAuto);
    gutterAuto->setChecked(false);
    QTest::qWait(50);

    gutterSpin->setValue(50.0);
    commitSpin(gutterSpin);
    QTest::qWait(50);
    QCOMPARE(window.document().pages.first().slotStyle.gutterMm.value_or(-1.0), 50.0);

    QComboBox *paper = paperCombo(window);
    QVERIFY(paper);
    int tenByFifteen = -1;
    for (int i = 0; i < paper->count(); ++i) {
        if (paper->itemText(i).startsWith(QStringLiteral("10 × 15 cm")))
            tenByFifteen = i;
    }
    QVERIFY(tenByFifteen >= 0);
    paper->setCurrentIndex(tenByFifteen);
    QTest::qWait(100);

    Page page = window.document().pages.first();
    QCOMPARE(page.paper.name, QStringLiteral("10 × 15 cm"));
    QCOMPARE(page.slotStyle.gutterMm.value_or(-1.0), 50.0);
    QVERIFY2(gutterSpin->maximum() < 50.0, "the displayed gap was not clamped");
    QCOMPARE(gutterSpin->value(), gutterSpin->maximum());

    auto *margin = spinNamed(window, "marginSpin");
    auto *automaticMargin = window.findChild<QCheckBox *>(QStringLiteral("marginAutoCheck"));
    QVERIFY(margin && automaticMargin);
    automaticMargin->setChecked(false);
    margin->setValue(5.0);
    commitSpin(margin);
    QTest::qWait(50);
    page = window.document().pages.first();
    QCOMPARE(page.slotStyle.gutterMm.value_or(-1.0), 50.0);
    QCOMPARE(page.slotStyle.marginMm.value_or(-1.0), 5.0);

    const DocumentSnapshot beforeLeave = window.document();
    QAction *undo = undoAction(window);
    QVERIFY(undo);
    const QString label = undo->text();
    commitSpin(gutterSpin);
    QTest::qWait(60);
    QVERIFY2(window.document() == beforeLeave, "an untouched spin republished its display");
    QCOMPARE(undo->text(), label);
    QCOMPARE(window.document().pages.first().slotStyle.gutterMm.value_or(-1.0), 50.0);
}

void TestSlotUi::layoutStyleIsLiveAndOneUndo()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("live.png"), QColor(120, 80, 160));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("live.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *gutterSpin = spinNamed(window, "gutterSpin");
    auto *gutterAuto = window.findChild<QCheckBox *>(QStringLiteral("gutterAutoCheck"));
    QVERIFY(gutterSpin);
    QVERIFY(gutterAuto);
    gutterAuto->setChecked(false);
    QTest::qWait(50);
    const DocumentSnapshot before = window.document();
    QAction *undo = undoAction(window);
    QVERIFY(undo);

    gutterSpin->setValue(1.0);
    gutterSpin->setValue(2.0);
    gutterSpin->setValue(3.0);
    QCOMPARE(window.document().pages.first().slotStyle.gutterMm.value_or(-1.0), 10.0);
    QTRY_COMPARE(window.document().pages.first().slotStyle.gutterMm.value_or(-1.0), 3.0);

    QVERIFY(undo->isEnabled());
    QVERIFY2(undoLabelIs(window, QStringLiteral("Set gap")), qPrintable(undo->text()));
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);

    const DocumentSnapshot afterUndo = window.document();
    commitSpin(gutterSpin);
    QTest::qWait(60);
    QVERIFY(window.document() == afterUndo);

    const DocumentSnapshot beforeDuplicate = window.document();
    QAction *undoActionPtr = undoAction(window);
    QVERIFY(undoActionPtr);
    const QString labelBeforeDuplicate = undoActionPtr->text();
    gutterSpin->setValue(4.0);
    gutterSpin->setValue(10.0);
    QTest::qWait(kStyleBurstMs);
    QVERIFY2(window.document() == beforeDuplicate,
             "a burst that ended where it started made an edit");
    QCOMPARE(undoActionPtr->text(), labelBeforeDuplicate);

    gutterSpin->setValue(5.0);
    QComboBox *paper = paperCombo(window);
    QVERIFY(paper);
    int tenByFifteen = -1;
    for (int i = 0; i < paper->count(); ++i) {
        if (paper->itemText(i).startsWith(QStringLiteral("10 × 15 cm")))
            tenByFifteen = i;
    }
    QVERIFY(tenByFifteen >= 0);
    paper->setCurrentIndex(tenByFifteen);
    QTest::qWait(80);
    const Page afterPaper = window.document().pages.first();
    QCOMPARE(afterPaper.paper.name, QStringLiteral("10 × 15 cm"));
    QCOMPARE(afterPaper.slotStyle.gutterMm.value_or(-1.0), 5.0);
}

void TestSlotUi::emptyCellSelectionShowsThePagePanel()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("cell.png"), QColor(60, 140, 180));

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("empty-cell.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    auto *photoPanel = window.findChild<QWidget *>(QStringLiteral("photoPanel"));
    auto *contextRemove = window.findChild<QPushButton *>(QStringLiteral("slotRemoveButton"));
    auto *tabs = inspectorTabs(window);
    QVERIFY(view);
    QVERIFY(panel);
    QVERIFY(photoPanel);
    QVERIFY(contextRemove);
    QVERIFY(tabs);

    const Page page = window.document().pages.first();
    const QString emptyId = page.slotList.at(1).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(emptyId).center().toPoint());
    QCOMPARE(view->selectedSlot(), emptyId);
    QVERIFY(view->selectedFrame().isEmpty());
    QCOMPARE(tabs->currentIndex(), 1);
    QVERIFY(tabs->isTabEnabled(1));
    QVERIFY(!tabs->isTabEnabled(0));
    QVERIFY(!photoPanel->isVisible());
    QVERIFY(!panel->isVisible());
    QVERIFY(contextRemove->isEnabled());
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("slotPositionValue"))->text(),
             QStringLiteral("2 / 4"));
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("slotStateValue"))->text(),
             QStringLiteral("Empty"));
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("slotClipValue"))->text(),
             QStringLiteral("There is no photo in the section."));
    QVERIFY(!window.findChild<QLabel *>(QStringLiteral("slotSizeValue"))->text().isEmpty());
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("layoutCountLabel"))->text(),
             QStringLiteral("4 cells"));
}

void TestSlotUi::layoutPanelFollowsThePage()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("pages.png"), QColor(180, 130, 60));

    DocumentSnapshot document = documentWithLayout({photo}, 4);
    QVERIFY(!document.pages.isEmpty());
    Page free;
    free.id = QStringLiteral("page-free-second");
    free.paper = a4Paper();
    document.pages.append(free);
    QCOMPARE(document.pages.size(), 2);

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("two-pages.ppj")));
    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    QVERIFY(panel);
    QVERIFY2(panel->isVisible(), "the layout panel was missing on the laid-out page");

    QVERIFY(
        QMetaObject::invokeMethod(&window, "pageSelected", Qt::DirectConnection, Q_ARG(int, 1)));
    QTest::qWait(50);
    QVERIFY(!window.document().pages.at(1).hasLayout());
    QVERIFY2(!panel->isVisible(), "the layout panel followed the wrong page");

    auto *gutterSpin = spinNamed(window, "gutterSpin");
    auto *gutterAuto = window.findChild<QCheckBox *>(QStringLiteral("gutterAutoCheck"));
    QVERIFY(gutterSpin);
    QVERIFY(gutterAuto);
    QVERIFY(
        QMetaObject::invokeMethod(&window, "pageSelected", Qt::DirectConnection, Q_ARG(int, 0)));
    QTest::qWait(50);
    gutterAuto->setChecked(false);
    QTest::qWait(50);
    gutterSpin->setValue(6.0);
    QVERIFY(
        QMetaObject::invokeMethod(&window, "pageSelected", Qt::DirectConnection, Q_ARG(int, 1)));
    QTest::qWait(80);
    QCOMPARE(window.document().pages.at(0).slotStyle.gutterMm.value_or(-1.0), 6.0);
    QVERIFY(!window.document().pages.at(1).slotStyle.gutterMm.has_value());

    QVERIFY(
        QMetaObject::invokeMethod(&window, "pageSelected", Qt::DirectConnection, Q_ARG(int, 0)));
    QTest::qWait(50);
    QVERIFY2(panel->isVisible(), "the layout panel did not come back with its page");
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("layoutCountLabel"))->text(),
             QStringLiteral("4 cells"));
}

void TestSlotUi::templateApplyUndoRestoresThePanel()
{
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(100);
    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    QVERIFY(panel);
    QVERIFY2(!panel->isVisible(), "a free canvas showed the layout panel");
    const DocumentSnapshot before = window.document();

    bool applied = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Qt::DirectConnection,
                                      Q_RETURN_ARG(bool, applied),
                                      Q_ARG(QString, QStringLiteral("n04-grid-2x2"))));
    QVERIFY(applied);
    QVERIFY(window.document().pages.first().hasLayout());
    QVERIFY(panel->isVisible());

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    QVERIFY2(undoLabelIs(window, QStringLiteral("Apply template")), qPrintable(undo->text()));
    undo->trigger();
    QTest::qWait(50);
    QVERIFY(window.document() == before);
    QVERIFY2(!panel->isVisible(), "the layout panel outlived the layout");
}

void TestSlotUi::panelFitsALargerSystemFont()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("font.png"), QColor(70, 120, 150));

    FontScale scale(1.35);
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("font.ppj")));

    auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("pageScroll"));
    auto *panel = window.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    QVERIFY(scroll);
    QVERIFY(scroll->widget());
    QVERIFY(panel);
    QVERIFY2(panel->isVisible(), "the layout panel hid at a larger font");
    QVERIFY2(scroll->viewport()->width() >= scroll->widget()->minimumSizeHint().width(),
             qPrintable(QStringLiteral("the side column needs %1 px and got %2")
                            .arg(scroll->widget()->minimumSizeHint().width())
                            .arg(scroll->viewport()->width())));
    QVERIFY(scroll->widget()->layout()->contentsMargins().right() >= 12);

    for (const char *name : {"addSlotButton", "dissolveLayoutButton"}) {
        auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
        QVERIFY2(button, name);
        QVERIFY2(button->width() >= button->minimumSizeHint().width(),
                 qPrintable(QStringLiteral("%1 is %2 px wide and needs %3")
                                .arg(QString::fromLatin1(name))
                                .arg(button->width())
                                .arg(button->minimumSizeHint().width())));
        const int right = button->mapTo(scroll->viewport(), QPoint(button->width(), 0)).x();
        QVERIFY2(
            right <= scroll->viewport()->width() - 12,
            qPrintable(QStringLiteral("%1 reaches the scrollbar").arg(QString::fromLatin1(name))));
    }
}

void TestSlotUi::inspectorTabsFollowTheSelection()
{
    MainWindow emptyWindow;
    emptyWindow.resize(1280, 800);
    emptyWindow.show();
    QTest::qWait(80);
    auto *emptyTabs = inspectorTabs(emptyWindow);
    QVERIFY(emptyTabs);
    QCOMPARE(emptyTabs->count(), 3);
    QCOMPARE(emptyTabs->currentIndex(), 2);
    QVERIFY(!emptyTabs->isTabEnabled(0));
    QVERIFY(!emptyTabs->isTabEnabled(1));
    QVERIFY2(!emptyWindow.findChild<QWidget *>(QStringLiteral("pageSummaryPanel"))->isVisible(),
             "a brand-new document explained a layout it never had");

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = makePhoto(dir.path(), QStringLiteral("tabs.png"), QColor(90, 140, 200));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo, photo}, 4),
                         QStringLiteral("tabs.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    QVERIFY(tabs);
    QCOMPARE(tabs->count(), 3);
    QCOMPARE(tabs->tabText(0), QStringLiteral("Photo"));
    QCOMPARE(tabs->tabText(1), QStringLiteral("Placement"));
    QCOMPARE(tabs->tabText(2), QStringLiteral("Page"));
    QCOMPARE(tabs->accessibleName(), QStringLiteral("Settings"));
    QCOMPARE(tabs->widget(0)->accessibleName(), QStringLiteral("Photo"));
    QCOMPARE(tabs->widget(1)->accessibleName(), QStringLiteral("Placement"));
    QCOMPARE(tabs->widget(2)->accessibleName(), QStringLiteral("Page"));
    QCOMPARE(tabs->currentIndex(), 2);
    QVERIFY(!tabs->isTabEnabled(0));
    QVERIFY(!tabs->isTabEnabled(1));
    auto *align = window.findChild<QPushButton *>(QStringLiteral("alignPhotosButton"));
    QVERIFY(align);
    QVERIFY2(!align->isVisible(), "the dead arrange entry is still in the layout panel");

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const Page page = window.document().pages.first();
    const QString filledSlot = page.slotList.at(0).id;
    const QString emptySlot = page.slotList.at(2).id;

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(filledSlot).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);
    QVERIFY(tabs->isTabEnabled(0));
    QVERIFY(tabs->isTabEnabled(1));

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(emptySlot).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 1);
    QVERIFY(!tabs->isTabEnabled(0));
    QVERIFY(tabs->isTabEnabled(1));

    QTest::keyClick(view, Qt::Key_Escape);
    QCOMPARE(tabs->currentIndex(), 2);
    QVERIFY(!tabs->isTabEnabled(0));
    QVERIFY(!tabs->isTabEnabled(1));

    QTemporaryDir freeDir;
    QVERIFY(freeDir.isValid());
    MainWindow freeWindow;
    freeWindow.resize(1280, 800);
    freeWindow.show();
    QTest::qWait(80);
    QVERIFY(loadDocument(freeWindow, freeDir, documentWithFreeFrames({photo, photo}),
                         QStringLiteral("tabs-free.ppj")));
    QVERIFY(freeWindow.waitForPreview(15000));
    auto *freeTabs = inspectorTabs(freeWindow);
    QVERIFY(freeTabs);
    QCOMPARE(freeTabs->currentIndex(), 2);
    QVERIFY(!freeTabs->isTabEnabled(0));
    QVERIFY(!freeTabs->isTabEnabled(1));
    auto *layoutPanel = freeWindow.findChild<QWidget *>(QStringLiteral("layoutPanel"));
    auto *summary = freeWindow.findChild<QWidget *>(QStringLiteral("pageSummaryPanel"));
    auto *hint = freeWindow.findChild<QLabel *>(QStringLiteral("pageLayoutHint"));
    QVERIFY(layoutPanel);
    QVERIFY(summary);
    QVERIFY(hint);
    QVERIFY(!layoutPanel->isVisible());
    QVERIFY(summary->isVisible());
    QVERIFY(hint->isVisible());
    QVERIFY2(!freeWindow.findChild<QPushButton *>(QStringLiteral("pageTemplatesButton")),
             "the summary repeated the always-visible Sablonok entry");
    auto *freeAlign = freeWindow.findChild<QPushButton *>(QStringLiteral("alignPhotosButton"));
    QVERIFY(freeAlign);
    QVERIFY2(freeAlign->isVisible(), "the arrange entry hid on a free page with photos");

    QVERIFY(QMetaObject::invokeMethod(&freeWindow, "selectFrame", Qt::DirectConnection,
                                      Q_ARG(QString, QStringLiteral("frame-free-0")),
                                      Q_ARG(bool, false)));
    QTest::qWait(30);
    QCOMPARE(freeTabs->currentIndex(), 0);
    QVERIFY(freeTabs->isTabEnabled(0));
    auto *centre = freeWindow.findChild<QPushButton *>(QStringLiteral("centreOnPageButton"));
    QVERIFY(centre && centre->isHidden());
}

void TestSlotUi::inspectorTabsHoldTheRightControls()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("tabs-controls.png"), QColor(70, 150, 110));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("tabs-controls.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    QWidget *photoTab = tabs->widget(0);
    QWidget *slotTab = tabs->widget(1);
    QWidget *pageTab = tabs->widget(2);
    QVERIFY(photoTab);
    QVERIFY(slotTab);
    QVERIFY(pageTab);

    const Page page = window.document().pages.first();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(0).id).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);

    for (const char *name :
         {"fitButton", "fillButton", "cropButton", "deleteButton", "forwardButton",
          "backwardButton", "autoToneSwitch", "brightnessSlider", "brightnessValue",
          "originalButton", "imageRotationSlider", "imageRotateLeft", "imageRotateRight",
          "imageRotationReset", "widthSpin", "heightSpin", "angleSpin", "replaceInSlotButton",
          "batchCopiesButton"}) {
        auto *widget = window.findChild<QWidget *>(QString::fromLatin1(name));
        QVERIFY2(widget, name);
        QVERIFY2(
            insideTab(photoTab, widget),
            qPrintable(QStringLiteral("%1 is not in the Fotó tab").arg(QString::fromLatin1(name))));
        QVERIFY2(!insideTab(pageTab, widget),
                 qPrintable(
                     QStringLiteral("%1 leaked into the Lap tab").arg(QString::fromLatin1(name))));
        QVERIFY2(!insideTab(slotTab, widget),
                 qPrintable(
                     QStringLiteral("%1 leaked into the Hely tab").arg(QString::fromLatin1(name))));
    }
    for (const char *name : {"layoutNameLabel", "layoutCountLabel", "marginSpin", "gutterSpin",
                             "addSlotButton", "dissolveLayoutButton", "alignPhotosButton",
                             "cutGuidesCombo", "slotRemoveButton", "slotAddPhotosButton"}) {
        auto *widget = window.findChild<QWidget *>(QString::fromLatin1(name));
        QVERIFY2(widget, name);
        QVERIFY2(
            !insideTab(photoTab, widget),
            qPrintable(QStringLiteral("%1 is in the Fotó tab").arg(QString::fromLatin1(name))));
    }

    for (const char *name :
         {"layoutNameLabel", "layoutCountLabel", "marginSpin", "gutterSpin", "addSlotButton",
          "dissolveLayoutButton", "alignPhotosButton", "cutGuidesCombo"}) {
        auto *widget = window.findChild<QWidget *>(QString::fromLatin1(name));
        QVERIFY2(
            insideTab(pageTab, widget),
            qPrintable(QStringLiteral("%1 is not in the Lap tab").arg(QString::fromLatin1(name))));
    }
    for (const char *name :
         {"slotExplanation", "slotAddPhotosButton", "slotRemoveButton", "slotSizeValue",
          "slotPositionValue", "slotStateValue", "slotClipValue"}) {
        auto *widget = window.findChild<QWidget *>(QString::fromLatin1(name));
        QVERIFY2(
            insideTab(slotTab, widget),
            qPrintable(QStringLiteral("%1 is not in the Hely tab").arg(QString::fromLatin1(name))));
    }
    QVERIFY2(!window.findChild<QWidget *>(QStringLiteral("slotDropHint")),
             "the non-drop-target panel still told the user to drop a photo");

    QVERIFY(photoTab->isVisible());
    QVERIFY(!slotTab->isVisible());
    QVERIFY(!pageTab->isVisible());
    QVERIFY(!window.findChild<QWidget *>(QStringLiteral("layoutPanel"))->isVisible());
    QVERIFY(!window.findChild<QWidget *>(QStringLiteral("pageToolsPanel"))->isVisible());

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(1).id).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 1);
    QVERIFY(slotTab->isVisible());
    QVERIFY(!photoTab->isVisible());
    QVERIFY(window.findChild<QPushButton *>(QStringLiteral("slotRemoveButton"))->isEnabled());
    QVERIFY(!window.findChild<QSlider *>(QStringLiteral("brightnessSlider"))->isVisible());
}

void TestSlotUi::photoFitAndFillUseTheSelectedCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("cell-fit.png"), QColor(65, 90, 140));
    DocumentSnapshot document = documentWithLayout({photo}, 4);
    Frame &frame = document.pages.first().frames.first();
    const QString slotId = frame.slotId;
    frame.cx += 4.0;
    frame.width *= 0.75;

    MainWindow window;
    window.show();
    QVERIFY(loadDocument(window, dir, document, QStringLiteral("cell-fit.ppj")));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    auto *fit = window.findChild<QPushButton *>(QStringLiteral("fitButton"));
    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
    auto *margin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
    QVERIFY(fit && fit->isVisible() && fill && fill->isVisible());
    auto *centre = window.findChild<QPushButton *>(QStringLiteral("centreOnPageButton"));
    QVERIFY(centre && centre->isHidden());
    QCOMPARE(fit->text(), QStringLiteral("Fit in cell"));
    QCOMPARE(fill->text(), QStringLiteral("Fill cell"));
    QVERIFY(margin && !margin->isVisible());
    QVERIFY(crop && crop->isVisible());
    QTest::mouseClick(crop, Qt::LeftButton);
    QVERIFY(view->cropMode());
    QTest::keyClick(view, Qt::Key_Escape);
    QVERIFY(!view->cropMode());

    const Page before = window.document().pages.first();
    const QRectF cell = SlotGeometry::slotCellMm(before, *SlotGeometry::slotById(before, slotId));
    fit->click();
    Frame fitted = window.document().pages.first().frames.first();
    QCOMPARE(fitted.slotId, slotId);
    QCOMPARE(fitted.fit, FitMode::Full);
    QCOMPARE(QPointF(fitted.cx, fitted.cy), cell.center());
    QVERIFY(fitted.width <= cell.width() + 1e-6);
    QVERIFY(fitted.height <= cell.height() + 1e-6);

    fill->click();
    const Frame filled = window.document().pages.first().frames.first();
    QCOMPARE(filled.slotId, slotId);
    QCOMPARE(filled.fit, FitMode::Fill);
    QCOMPARE(QSizeF(filled.width, filled.height), cell.size());
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.first().frames.first(), fitted);
}

void TestSlotUi::inspectorTabsManualChoicePersists()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photoA =
        makePhoto(dir.path(), QStringLiteral("manual-a.png"), QColor(180, 90, 70));
    const QString photoB =
        makePhoto(dir.path(), QStringLiteral("manual-b.png"), QColor(70, 90, 180));
    QVERIFY(!photoA.isEmpty());
    QVERIFY(!photoB.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(loadDocument(window, dir, documentWithLayout({photoA, photoB}, 4),
                         QStringLiteral("tabs-manual.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    const Page page = window.document().pages.first();
    const QString slotA = page.slotList.at(0).id;
    const QString slotB = page.slotList.at(1).id;
    const QString frameA = frameInSlot(page, slotA)->id;

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotA).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);

    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier,
                      tabs->tabBar()->tabRect(2).center());
    QCOMPARE(tabs->currentIndex(), 2);

    QVERIFY(QMetaObject::invokeMethod(&window, "selectFrame", Qt::DirectConnection,
                                      Q_ARG(QString, frameA), Q_ARG(bool, false)));
    QTest::qWait(20);
    QCOMPARE(tabs->currentIndex(), 2);

    QVERIFY(QMetaObject::invokeMethod(&window, "rotateImageBy", Qt::DirectConnection,
                                      Q_ARG(double, 90.0)));
    QTest::qWait(30);
    QCOMPARE(tabs->currentIndex(), 2);

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotA).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 2);

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotB).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);
    QCOMPARE(view->selectedFrame(), frameInSlot(page, slotB)->id);

    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier,
                      tabs->tabBar()->tabRect(2).center());
    QCOMPARE(tabs->currentIndex(), 2);
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(2).id).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 1);
}

void TestSlotUi::inspectorTabsKeyboardSwitching()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("tabs-keys.png"), QColor(140, 110, 60));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("tabs-keys.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    QVERIFY2(tabs->focusPolicy() != Qt::NoFocus, "the tab widget is not in the tab order");
    QVERIFY2(tabs->tabBar()->focusPolicy() != Qt::NoFocus,
             "the tab bar cannot take keyboard focus");

    const Page page = window.document().pages.first();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(0).id).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);

    QTest::keyClick(tabs, Qt::Key_Tab, Qt::ControlModifier);
    QCOMPARE(tabs->currentIndex(), 1);
    QTest::keyClick(tabs, Qt::Key_Tab, Qt::ControlModifier);
    QCOMPARE(tabs->currentIndex(), 2);
    QTest::keyClick(tabs, Qt::Key_Backtab, Qt::ControlModifier);
    QCOMPARE(tabs->currentIndex(), 1);
    QTest::keyClick(tabs, Qt::Key_Backtab, Qt::ControlModifier);
    QCOMPARE(tabs->currentIndex(), 0);

    tabs->tabBar()->setFocus();
    QTest::keyClick(tabs->tabBar(), Qt::Key_Right);
    QCOMPARE(tabs->currentIndex(), 1);
    QTest::keyClick(tabs->tabBar(), Qt::Key_Right);
    QCOMPARE(tabs->currentIndex(), 2);
    QTest::keyClick(tabs->tabBar(), Qt::Key_Left);
    QCOMPARE(tabs->currentIndex(), 1);
    QTest::keyClick(tabs->tabBar(), Qt::Key_Left);
    QCOMPARE(tabs->currentIndex(), 0);
    QVERIFY(tabs->currentWidget() == tabs->widget(0));
    QVERIFY(tabs->widget(0)->isVisible());

    bool reachedPage = false;
    QWidget *walker = tabs->tabBar();
    for (int step = 0; step < 200; ++step) {
        walker = walker->nextInFocusChain();
        if (!walker || walker == tabs->tabBar())
            break;
        if ((walker->focusPolicy() & Qt::TabFocus) && tabs->currentWidget()->isAncestorOf(walker)) {
            reachedPage = true;
            break;
        }
        if (walker != tabs && !tabs->isAncestorOf(walker))
            break;
    }
    QVERIFY2(reachedPage, "Tab from the tab strip never reaches the open page");
}

void TestSlotUi::inspectorTabsSwitchWithoutDocumentChanges()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("tabs-doc.png"), QColor(60, 120, 160));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("tabs-doc.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    const Page page = window.document().pages.first();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(0).id).center().toPoint());
    QVERIFY(window.waitForPreview(15000));

    const DocumentSnapshot before = window.document();
    const int undoIndex = window.undoStackForTest()->index();
    const int undoCount = window.undoStackForTest()->count();

    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier,
                      tabs->tabBar()->tabRect(2).center());
    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier,
                      tabs->tabBar()->tabRect(0).center());
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(1).id).center().toPoint());
    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier,
                      tabs->tabBar()->tabRect(2).center());
    QTest::qWait(30);

    QVERIFY(window.document() == before);
    QCOMPARE(window.undoStackForTest()->index(), undoIndex);
    QCOMPARE(window.undoStackForTest()->count(), undoCount);
}

void TestSlotUi::inspectorTabsFitAt1280By720()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("tabs-small.png"), QColor(100, 80, 170));
    QVERIFY(!photo.isEmpty());

    FontScale scale(1.35);
    MainWindow window;
    window.resize(1280, 720);
    window.show();
    QTest::qWait(120);
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("tabs-small.ppj")));
    QVERIFY(window.waitForPreview(15000));
    QTest::qWait(120);

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    QVERIFY2(view->width() >= 320,
             qPrintable(QStringLiteral("the canvas is only %1 px wide").arg(view->width())));

    for (QWidget *walker = tabs->tabBar(); walker; walker = walker->parentWidget()) {
        QVERIFY2(!qobject_cast<QScrollArea *>(walker),
                 "the tab bar is inside a scroll area and would scroll away");
    }
    const auto scrollFor = [&](int index) -> QScrollArea * {
        return qobject_cast<QScrollArea *>(tabs->widget(index));
    };
    QVERIFY(scrollFor(0));
    QVERIFY(scrollFor(1));
    QVERIFY(scrollFor(2));

    const auto checkTab = [&](int index) {
        QVERIFY(tabs->isTabEnabled(index));
        tabs->setCurrentIndex(index);
        QTest::qWait(40);
        QCOMPARE(tabs->currentIndex(), index);
        const QFontMetrics metrics(tabs->tabBar()->font());
        for (int i = 0; i < tabs->count(); ++i) {
            const QString text = tabs->tabText(i);
            QVERIFY2(tabs->tabBar()->tabRect(i).width() >= metrics.horizontalAdvance(text),
                     qPrintable(QStringLiteral("tab %1 (%2) is %3 px wide and needs %4")
                                    .arg(i)
                                    .arg(text)
                                    .arg(tabs->tabBar()->tabRect(i).width())
                                    .arg(metrics.horizontalAdvance(text))));
        }
        QScrollArea *scroll = scrollFor(index);
        QVERIFY(scroll);
        QVERIFY2(scroll->viewport()->width() >= scroll->widget()->minimumSizeHint().width(),
                 qPrintable(QStringLiteral("the side column needs %1 px and got %2")
                                .arg(scroll->widget()->minimumSizeHint().width())
                                .arg(scroll->viewport()->width())));
        QCOMPARE(scroll->verticalScrollBar()->value(), 0);
        QWidget *page = scroll->widget();
        for (QPushButton *button : page->findChildren<QPushButton *>()) {
            if (!button->isVisible())
                continue;
            QVERIFY2(button->width() >= button->minimumSizeHint().width(),
                     qPrintable(QStringLiteral("%1 is %2 px wide and needs %3")
                                    .arg(button->objectName())
                                    .arg(button->width())
                                    .arg(button->minimumSizeHint().width())));
        }
    };

    checkTab(2);
    QScrollArea *lapScroll = scrollFor(2);
    lapScroll->verticalScrollBar()->setValue(lapScroll->verticalScrollBar()->maximum());
    QTest::qWait(40);
    auto *guides = window.findChild<QComboBox *>(QStringLiteral("cutGuidesCombo"));
    QVERIFY(guides);
    QVERIFY2(insideViewport(lapScroll, guides), "the end of the Lap page is not reachable");

    const Page page = window.document().pages.first();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(0).id).center().toPoint());
    checkTab(0);
    QScrollArea *photoScroll = scrollFor(0);
    for (const char *name : {"widthSpin", "heightSpin", "angleSpin", "batchCopiesButton"}) {
        auto *widget = window.findChild<QWidget *>(QString::fromLatin1(name));
        QVERIFY2(widget, name);
        photoScroll->ensureWidgetVisible(widget, 0, 16);
        QTest::qWait(30);
        QVERIFY2(insideViewport(photoScroll, widget),
                 qPrintable(QStringLiteral("%1 is not reachable in the Fotó page")
                                .arg(QString::fromLatin1(name))));
        QVERIFY2(widget->width() >= widget->minimumSizeHint().width(),
                 qPrintable(QStringLiteral("%1 is %2 px wide and needs %3")
                                .arg(QString::fromLatin1(name))
                                .arg(widget->width())
                                .arg(widget->minimumSizeHint().width())));
    }

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(page.slotList.at(1).id).center().toPoint());
    checkTab(1);
}

void TestSlotUi::helpTabFillsTheSelectedCell()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("fill-target.png"), QColor(200, 120, 60));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({}, 4), QStringLiteral("fill-target.ppj")));
    QTest::qWait(80);

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    const Page page = window.document().pages.first();
    const QString target = page.slotList.at(2).id;
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(target).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 1);
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("slotPositionValue"))->text(),
             QStringLiteral("3 / 4"));

    QVERIFY(QMetaObject::invokeMethod(&window, "addFilesToSelectedSlot", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QVERIFY(window.waitForPreview(15000));
    QTest::qWait(50);

    const Page after = window.document().pages.first();
    const Frame *placed = frameInSlot(after, target);
    QVERIFY2(placed, "the selected cell stayed empty");
    QCOMPARE(placed->sourcePath, photo);
    QVERIFY2(!frameInSlot(after, page.slotList.at(0).id),
             "the file landed in the first empty cell instead of the selected one");
    QCOMPARE(tabs->currentIndex(), 0);

    QTest::keyClick(view, Qt::Key_Escape);
    QVERIFY(view->selectedSlot().isEmpty());
    const DocumentSnapshot before = window.document();
    QVERIFY(QMetaObject::invokeMethod(&window, "addFilesToSelectedSlot", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QTest::qWait(30);
    QVERIFY(window.document() == before);
}

void TestSlotUi::removeSectionFromHelyKeepsThePhoto()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("remove-from-hely.png"), QColor(90, 170, 120));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("remove-from-hely.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    const DocumentSnapshot before = window.document();
    const Page page = before.pages.first();
    const QString slotId = page.slotList.at(0).id;
    const QString frameId = frameInSlot(page, slotId)->id;

    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier,
                      view->slotRect(slotId).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);
    QVERIFY(tabs->isTabEnabled(1));
    tabs->setCurrentIndex(1);
    QTest::qWait(30);
    QCOMPARE(window.findChild<QLabel *>(QStringLiteral("slotStateValue"))->text(),
             QStringLiteral("Occupied"));

    auto *removeButton = window.findChild<QPushButton *>(QStringLiteral("slotRemoveButton"));
    QVERIFY(removeButton);
    QVERIFY(removeButton->isEnabled());
    QTest::mouseClick(removeButton, Qt::LeftButton, Qt::NoModifier, removeButton->rect().center());
    QTest::qWait(60);

    const Page removed = window.document().pages.first();
    QCOMPARE(removed.slotList.size(), 3);
    const Frame *kept = findFrame(window.document(), frameId);
    QVERIFY2(kept, "removing a full section deleted its photograph");
    QVERIFY(kept->slotId.isEmpty());

    QAction *undo = undoAction(window);
    QVERIFY(undo);
    undo->trigger();
    QTRY_VERIFY(window.document() == before);
}

void TestSlotUi::tabBarStaysOutsideTheScrollAndPagesOpenAtTheTop()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("scroll-tabs.png"), QColor(120, 90, 190));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 420);
    window.show();
    QTest::qWait(80);
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("scroll-tabs.ppj")));
    QVERIFY(window.waitForPreview(15000));
    QTest::qWait(80);

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    auto *photoScroll = tabs->widget(0) ? qobject_cast<QScrollArea *>(tabs->widget(0)) : nullptr;
    auto *lapScroll = tabs->widget(2) ? qobject_cast<QScrollArea *>(tabs->widget(2)) : nullptr;
    QVERIFY(photoScroll);
    QVERIFY(lapScroll);

    for (QWidget *walker = tabs->tabBar(); walker; walker = walker->parentWidget())
        QVERIFY(!qobject_cast<QScrollArea *>(walker));

    const QPoint stripBefore = tabs->tabBar()->mapTo(&window, QPoint(0, 0));
    lapScroll->verticalScrollBar()->setValue(lapScroll->verticalScrollBar()->maximum());
    QTest::qWait(40);
    QVERIFY2(lapScroll->verticalScrollBar()->value() > 0, "the Lap page does not scroll");
    QCOMPARE(tabs->tabBar()->mapTo(&window, QPoint(0, 0)), stripBefore);
    QVERIFY2(tabs->tabBar()->isVisible(), "the tab strip scrolled out of view");

    QTest::mouseClick(
        view, Qt::LeftButton, Qt::NoModifier,
        view->slotRect(window.document().pages.first().slotList.at(0).id).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);
    photoScroll->verticalScrollBar()->setValue(photoScroll->verticalScrollBar()->maximum());
    QVERIFY(photoScroll->verticalScrollBar()->value() > 0);
    tabs->setCurrentIndex(2);
    QTest::qWait(30);
    tabs->setCurrentIndex(0);
    QTest::qWait(30);
    QCOMPARE(photoScroll->verticalScrollBar()->value(), 0);
    QCOMPARE(lapScroll->verticalScrollBar()->value(), 0);
}

void TestSlotUi::disabledTabsStayLegible()
{
    const auto checkTheme = [](const QString &theme) {
        if (theme.isEmpty())
            qunsetenv("PRINTYPO_THEME");
        else
            qputenv("PRINTYPO_THEME", theme.toUtf8());
        MainWindow window;
        window.resize(1280, 800);
        window.show();
        QTest::qWait(60);
        const QColor panel = colourFromStyleSheet(
            window.styleSheet(),
            QStringLiteral("QWidget#inspector\\s*\\{\\s*background:\\s*(#[0-9a-fA-F]+);"));
        const QColor disabled = colourFromStyleSheet(
            window.styleSheet(),
            QStringLiteral("QTabBar::tab:disabled\\s*\\{\\s*color:\\s*(#[0-9a-fA-F]+);"));
        qunsetenv("PRINTYPO_THEME");
        QVERIFY2(panel.isValid(), "the inspector background is not in the theme");
        QVERIFY2(disabled.isValid(), "the disabled tab colour is not in the theme");
        const double ratio = contrastRatio(panel, disabled);
        QVERIFY2(ratio >= 3.0,
                 qPrintable(QStringLiteral("%1 theme: disabled tabs are %2:1 on the panel")
                                .arg(theme.isEmpty() ? QStringLiteral("light") : theme)
                                .arg(ratio, 0, 'f', 2)));
    };
    checkTheme(QString());
    checkTheme(QStringLiteral("dark"));
}

void TestSlotUi::languageRebuildKeepsTheOpenTab()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("lang-tab.png"), QColor(160, 120, 60));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(80);
    QVERIFY(
        loadDocument(window, dir, documentWithLayout({photo}, 4), QStringLiteral("lang-tab.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    auto *view = window.findChild<PageView *>();
    QVERIFY(tabs);
    QVERIFY(view);
    QTest::mouseClick(
        view, Qt::LeftButton, Qt::NoModifier,
        view->slotRect(window.document().pages.first().slotList.at(0).id).center().toPoint());
    QCOMPARE(tabs->currentIndex(), 0);

    QTest::mouseClick(tabs->tabBar(), Qt::LeftButton, Qt::NoModifier,
                      tabs->tabBar()->tabRect(2).center());
    QCOMPARE(tabs->currentIndex(), 2);

    const auto triggerLanguage = [&window](const QString &name) {
        auto *menu = window.findChild<QMenu *>(QStringLiteral("languageMenu"));
        if (!menu)
            return false;
        for (QAction *action : menu->actions()) {
            if (action->text() != name)
                continue;
            QPointer<PageView> previous = window.findChild<PageView *>();
            action->trigger();
            return QTest::qWaitFor(
                [&] {
                    auto *current = window.findChild<PageView *>();
                    return !previous && current && current->isVisible() &&
                           current->isActiveWindow();
                },
                3000);
        }
        return false;
    };

    QTest::keyClick(view, Qt::Key_Plus, Qt::ControlModifier);
    const double zoomBeforeRebuild = view->viewZoom();
    QVERIFY(zoomBeforeRebuild > 1.0);
    QVERIFY(triggerLanguage(QStringLiteral("Deutsch")));
    view = window.findChild<PageView *>();
    QVERIFY(view);
    QCOMPARE(view->viewZoom(), zoomBeforeRebuild);
    QTest::keyClick(view, Qt::Key_0, Qt::ControlModifier);
    QCOMPARE(view->viewZoom(), 1.0);
    auto *rebuilt = inspectorTabs(window);
    QVERIFY(rebuilt);
    QCOMPARE(rebuilt->count(), 3);
    QCOMPARE(rebuilt->currentIndex(), 2);
    QVERIFY2(rebuilt->tabText(0) != QStringLiteral("Photo"),
             "the rebuilt window kept the old language");

    QVERIFY(triggerLanguage(QStringLiteral("Magyar")));
    auto *restored = inspectorTabs(window);
    QVERIFY(restored);
    QCOMPARE(restored->currentIndex(), 2);
    QCOMPARE(restored->tabText(0), QStringLiteral("Fotó"));
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));

    auto *refresh = window.findChild<QPushButton *>(QStringLiteral("recheckPrinterButton"));
    QVERIFY(refresh);
    refresh->setEnabled(true);
    QSignalSpy clicks(refresh, &QPushButton::clicked);
    QTest::keyClick(&window, Qt::Key_R, Qt::ControlModifier);
    QCOMPARE(clicks.size(), 1);
}

void TestSlotUi::tabBarShowsAFocusRing()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo =
        makePhoto(dir.path(), QStringLiteral("focus-ring.png"), QColor(70, 130, 210));
    QVERIFY(!photo.isEmpty());

    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(loadDocument(window, dir, documentWithLayout({photo}, 4),
                         QStringLiteral("focus-ring.ppj")));
    QVERIFY(window.waitForPreview(15000));

    auto *tabs = inspectorTabs(window);
    QVERIFY(tabs);
    QTabBar *bar = tabs->tabBar();
    QVERIFY(bar);
    const QColor accent = bar->palette().color(QPalette::Highlight);

    window.activateWindow();
    window.setFocus();
    bar->clearFocus();
    QTest::qWait(40);
    const QImage without = bar->grab().toImage();
    bar->setFocus();
    QTest::qWait(40);
    QVERIFY2(bar->hasFocus(), "the tab bar could not take keyboard focus");
    const QImage focused = bar->grab().toImage();

    const int plain = countNearColour(without, accent, 70);
    const int ringed = countNearColour(focused, accent, 70);
    QVERIFY2(ringed > plain + 20,
             qPrintable(QStringLiteral("no focus ring appeared (%1 accent pixels focused, "
                                       "%2 without focus)")
                            .arg(ringed)
                            .arg(plain)));
}

void TestSlotUi::inspectorControlsExistOnce()
{
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QTest::qWait(60);

    for (const char *name :
         {"inspectorTabs", "photoScroll", "slotScroll", "pageScroll", "fitButton", "cropButton",
          "widthSpin", "heightSpin", "angleSpin", "batchCopiesButton", "addSlotButton",
          "dissolveLayoutButton", "slotAddPhotosButton", "slotRemoveButton", "slotSizeValue",
          "slotPositionValue", "slotStateValue", "slotClipValue"}) {
        const QList<QWidget *> found = window.findChildren<QWidget *>(QString::fromLatin1(name));
        QVERIFY2(found.size() == 1, qPrintable(QStringLiteral("%1 exists %2 times")
                                                   .arg(QString::fromLatin1(name))
                                                   .arg(found.size())));
    }
    QVERIFY2(window.findChildren<QWidget *>(QStringLiteral("removeSlotButton")).isEmpty(),
             "the duplicate remove button is still in the tree");
    QVERIFY2(window.findChildren<QWidget *>(QStringLiteral("slotDropHint")).isEmpty(),
             "the drop hint is still in a panel that is not a drop target");
}

QTEST_MAIN(TestSlotUi)
#include "tst_slot_ui.moc"
