#include "Document.h"
#include "FakeCupsBackend.h"
#include "ImageSource.h"
#include "LayoutEngine.h"
#include "MainWindow.h"
#include "PhotoItem.h"
#include "PrintTicket.h"
#include "ProjectStore.h"
#include "Translation.h"

#include <QAbstractButton>
#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QImageWriter>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPointer>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QStyleOptionButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QWheelEvent>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>

using namespace pp;

namespace {

QImage colourImage(const QColor &colour, int width, int height)
{
    QImage image(width, height, QImage::Format_RGB32);
    image.setColorSpace(QColorSpace(QColorSpace::SRgb));
    image.fill(colour);
    return image;
}

QStringList makePhotos(const QString &directory)
{
    const QList<QPair<QColor, QSize>> specs = {
        {QColor(190, 70, 60), QSize(600, 400)},
        {QColor(60, 150, 90), QSize(400, 600)},
        {QColor(70, 90, 190), QSize(500, 500)},
    };
    QStringList paths;
    for (int i = 0; i < specs.size(); ++i) {
        const QString path = QDir(directory).filePath(QStringLiteral("photo-%1.png").arg(i + 1));
        QImageWriter writer(path, "png");
        if (!writer.write(colourImage(specs.at(i).first, specs.at(i).second.width(),
                                      specs.at(i).second.height())))
            return {};
        paths.append(path);
    }
    return paths;
}

void openOnPhotoPaper(MainWindow &window, const QString &photo)
{
    window.show();
    for (auto *combo : window.findChildren<QComboBox *>()) {
        const int paper = combo->findData(QStringLiteral("10 × 15 cm"));
        if (paper >= 0)
            combo->setCurrentIndex(paper);
    }
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QVERIFY(window.waitForPreview(10000));
}

void selectNormalQuality(MainWindow &window)
{
    auto *quality = window.findChild<QComboBox *>(QStringLiteral("qualityCombo"));
    QVERIFY(quality);
    quality->setCurrentText(QStringLiteral("Normal"));
    QVERIFY(!window.document().fineQuality);
}

bool saveWithAnswer(MainWindow &window, const QTemporaryDir &directory, const QString &typedName,
                    bool portable, QMessageBox::StandardButton answer,
                    QStringList *labels = nullptr)
{
    const QString fileName = typedName.endsWith(".ppj") ? typedName : typedName + ".ppj";
    QTimer dialogTimer;
    QTimer deadline;
    bool enteredFileName = false;
    bool sawExpectedPrompt = false;
    QObject::connect(&dialogTimer, &QTimer::timeout, &window, [&] {
        auto *modal = QApplication::activeModalWidget();
        if (auto *prompt = qobject_cast<QMessageBox *>(modal)) {
            auto *no = prompt->button(QMessageBox::No);
            auto *yes = prompt->button(QMessageBox::Yes);
            if (labels && yes && no)
                *labels = {yes->text().remove('&'), no->text().remove('&')};
            sawExpectedPrompt =
                no && prompt->defaultButton() == no && prompt->text().contains(fileName);
            if (auto *button = prompt->button(answer))
                button->click();
            else
                prompt->reject();
            return;
        }

        auto *dialog = qobject_cast<QFileDialog *>(modal);
        if (!dialog || enteredFileName)
            return;
        enteredFileName = true;
        dialog->setDirectory(directory.path());
        auto *nameField = dialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"));
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        auto *saveButton = buttons ? buttons->button(QDialogButtonBox::Save) : nullptr;
        if (!nameField || !saveButton) {
            dialog->reject();
            return;
        }
        nameField->setText(typedName);
        QMetaObject::invokeMethod(saveButton, "click", Qt::QueuedConnection);
    });
    QObject::connect(&deadline, &QTimer::timeout, &window, [] {
        if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
            dialog->reject();
    });
    dialogTimer.start(10);
    deadline.start(5000);
    QMetaObject::invokeMethod(&window, portable ? "savePortableCopy" : "saveProjectAs",
                              Qt::DirectConnection);
    return sawExpectedPrompt;
}

void withPrinterPresets(MainWindow &window,
                        const std::function<void(QDialog &, QListWidget &)> &use)
{
    auto *menu = window.findChild<QMenu *>(QStringLiteral("fileMenu"));
    QVERIFY(menu);
    QAction *presets = nullptr;
    for (auto *action : menu->actions())
        if (action->text() == QStringLiteral("Printer presets"))
            presets = action;
    QVERIFY(presets);
    bool opened = false;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        const auto close = qScopeGuard([dialog] {
            if (dialog->isVisible())
                dialog->reject();
        });
        auto *list = dialog->findChild<QListWidget *>();
        QVERIFY(list);
        opened = true;
        use(*dialog, *list);
    });
    presets->trigger();
    QVERIFY(opened);
}

QAbstractButton *presetButton(QDialog &dialog, const QString &text)
{
    for (auto *button : dialog.findChild<QDialogButtonBox *>()->buttons())
        if (button->text() == text)
            return button;
    return nullptr;
}

void enterPresetName(QAbstractButton *button, const QString &expected, const QString &name,
                     QMessageBox::StandardButton replace = QMessageBox::NoButton)
{
    QVERIFY(button && button->isEnabled());
    QObject interaction;
    QString initial;
    bool asked = false;
    QTimer::singleShot(0, &interaction, [&] {
        auto *input = qobject_cast<QInputDialog *>(QApplication::activeModalWidget());
        QVERIFY(input);
        initial = input->textValue();
        input->setTextValue(name);
        input->accept();
        QTimer::singleShot(0, &interaction, [&] {
            auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
            QVERIFY(box);
            asked = true;
            const auto close = qScopeGuard([box] {
                if (box->isVisible())
                    box->reject();
            });
            QVERIFY(box->text().contains(name));
            QCOMPARE(box->defaultButton(), box->button(QMessageBox::No));
            QVERIFY(box->button(replace));
            box->button(replace)->click();
        });
    });
    button->click();
    QCOMPARE(initial, expected);
    QCOMPARE(asked, replace != QMessageBox::NoButton);
}

bool overlaps(const Frame &a, const Frame &b)
{
    const QRectF ra(a.cx - a.width / 2.0, a.cy - a.height / 2.0, a.width, a.height);
    const QRectF rb(b.cx - b.width / 2.0, b.cy - b.height / 2.0, b.width, b.height);
    return ra.intersects(rb);
}

}

class TestDailyFlow : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void threePhotosOnA4WithoutHelp();
    void photoPaperSizesAreSelectable();
    void paperChoicesFollowSelectedPrinter();
    void switchingToPlainPaperTurnsBorderlessOff();
    void addPhotosFocusesCanvas_data();
    void addPhotosFocusesCanvas();
    void helpListsKeyboardShortcuts();
    void autoExposureIsCalculatedOnDemand_data();
    void autoExposureIsCalculatedOnDemand();
    void automaticOrientationUsesTheFirstPhoto();
    void batchKeepsManualOrientation_data();
    void batchKeepsManualOrientation();
    void automaticOrientationOnWidePaper();
    void keyboardNudgeAndUndoWork();
    void automaticPresetKeepsMixedPages();
    void presetNameReflectsPrintSettings();
    void replacingPresetNeedsConfirmation();
    void renameAndApplyPreset_data();
    void renameAndApplyPreset();
    void oversizedCaptionShowsWarning();
    void pasteUsesAutomaticOrientationOnBlankPage();
    void pasteOnBlankPageKeepsPosition();
    void offlinePhotoReturnsToLibrary_data();
    void offlinePhotoReturnsToLibrary();
    void replacingPortableCopyPreservesUndo_data();
    void replacingPortableCopyPreservesUndo();
    void saveAsKeepsItsOwnBundledPhotos();
    void saveAsKeepsRemovedPhotoForUndo();
    void replacingPortableCopyKeepsRecoveredPhotos();
    void pasteKeepsPhotoOnNarrowerPage();
    void immediateUndoRevertsWheelCrop();
    void undoDeleteRestoresPendingCrop();
    void mixedOrientationsCanPrintAndExport();
    void clippingWarningUsesTheClippedPageOrientation();
    void inconsistentPrintSettingsBlockPrinting();
    void editingPhotoPreservesPrintSettings();
    void projectRoundTripKeepsTheComposition();
    void noTechnicalVocabularyOnTheDailySurface();
    void smallWindowKeepsPrintVisible();
    void greyscalePreviewUsesNeutralColours();
    void pageCountAppearsOnThePrintButton();
    void pageStripStaysInPlaceWhenPageCountChanges_data();
    void pageStripStaysInPlaceWhenPageCountChanges();
    void newPageKeepsPhotosOnTheirOwnPages();
    void keyboardShortcutsCreateCopyAndDeletePages();
    void keyboardShortcutsNavigatePages();
    void pageStripScrollsHorizontally();
    void selectionReadsStayValidAcrossSelections();
    void cachedSourceStaysValidAfterLaterLoads();
    void digestIgnoresSignedZero();
    void digestIsPinnedToAKnownRecipe();
    void brightnessSliderAndPipelineRangeAgree();
    void infiniteBrightnessSaturatesAtTheBounds();
    void craftedToneStaysInsideTheSaneRange();
    void craftedRecipeStrengthIsClamped();
    void olderQtFollowsApplicationPalette();
    void placePhotoOnPage_data();
    void placePhotoOnPage();
    void cropWithoutResizingKeepsGridScale();
    void photoLayerControlsFollowTheSelection();
    void fillWarningMatchesTheInset_data();
    void fillWarningMatchesTheInset();
    void overflowFitMatchesSidebarAfterPaperChange_data();
    void overflowFitMatchesSidebarAfterPaperChange();
    void fillMatchingPaperKeepsTheWholePhotoVisible();
    void typedDimensionsKeepThePhotoFillingItsFrame_data();
    void typedDimensionsKeepThePhotoFillingItsFrame();
    void buttonLabelsAndMenuIconsAreVisible_data();
    void buttonLabelsAndMenuIconsAreVisible();
    void menuHoverFollowsTheActiveRow();
    void primaryButtonReturnsToItsOriginalAppearance();
    void toolbarNoticesKeepCanvasSize();
    void printSettingsApplyWhenClosed();
    void relinkRepairsDuplicatesTogether();
    void unusedThumbnailsFinishLoading();
    void projectNamesAndReopenedThumbnail();
    void saveAsConfirmsReplacementAfterAddingExtension_data();
    void saveAsConfirmsReplacementAfterAddingExtension();
    void ukrainianReplacementButtons();
    void savingCannotReplaceAnotherOpenProject_data();
    void savingCannotReplaceAnotherOpenProject();
    void separateLaunchCannotReplaceOpenProject();
    void ctrlPTriggersPrint();
    void pdfUsesProjectDimensionsWithPhotoPrinter();
    void exportPdfFromPrintBarWithoutPrinter();
    void keyboardOpensFileMenuAndExportsPdf();
    void saveConfirmationFitsItsButtons();
};

void TestDailyFlow::initTestCase() { QVERIFY(i18n::installLanguage(QStringLiteral("en"))); }

void TestDailyFlow::threePhotosOnA4WithoutHelp()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);

    MainWindow window;
    window.resize(1280, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview());

    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 3);

    const DocumentSnapshot document = window.document();
    QCOMPARE(document.pages.size(), 1);
    const Page &page = document.pages.first();
    QCOMPARE(page.frames.size(), 3);
    const QSizeF pageSize = sheetSizeMm(page);
    for (const Frame &frame : page.frames) {
        QVERIFY(!frame.autoTone);
        QCOMPARE(effectiveTone(frame), PhotoTone{});
        QVERIFY(frame.cx - frame.width / 2.0 >= 0.0);
        QVERIFY(frame.cy - frame.height / 2.0 >= 0.0);
        QVERIFY(frame.cx + frame.width / 2.0 <= pageSize.width());
        QVERIFY(frame.cy + frame.height / 2.0 <= pageSize.height());
    }
    for (int a = 0; a < page.frames.size(); ++a) {
        for (int b = a + 1; b < page.frames.size(); ++b)
            QVERIFY(!overlaps(page.frames.at(a), page.frames.at(b)));
    }

    QPushButton *printButton = nullptr;
    for (QPushButton *button : window.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("Print"))
            printButton = button;
    }
    QVERIFY(printButton);
    QVERIFY(printButton->isVisible());
}

void TestDailyFlow::photoPaperSizesAreSelectable()
{
    MainWindow window;
    window.show();
    QComboBox *paperCombo = nullptr;
    for (QComboBox *combo : window.findChildren<QComboBox *>()) {
        if (combo->count() > 0 && combo->itemText(0).startsWith(QStringLiteral("A4")))
            paperCombo = combo;
    }
    QVERIFY(paperCombo);
    const int inchPaper = paperCombo->findText(QStringLiteral("4 × 6 in"));
    const int metricPaper = paperCombo->findText(QStringLiteral("10 × 15 cm"));
    QVERIFY2(inchPaper >= 0, "4 × 6 in is missing from the main paper menu");
    QVERIFY2(metricPaper >= 0, "10 × 15 cm is missing from the main paper menu");

    paperCombo->setCurrentIndex(inchPaper);
    QCOMPARE(sheetSizeMm(window.document().pages.first()), QSizeF(101.6, 152.4));
    paperCombo->setCurrentIndex(metricPaper);
    QCOMPARE(sheetSizeMm(window.document().pages.first()), QSizeF(100.0, 150.0));
}

void TestDailyFlow::paperChoicesFollowSelectedPrinter()
{
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    window.show();
    auto *printers = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
    QVERIFY(printers);
    QComboBox *papers = nullptr;
    for (auto *combo : window.findChildren<QComboBox *>()) {
        if (combo->findData(QStringLiteral("A6")) >= 0)
            papers = combo;
    }
    QVERIFY(papers);
    papers->setCurrentIndex(papers->findData(QStringLiteral("A6")));
    const DocumentSnapshot a6Project = window.document();

    PrinterCapabilities a6Printer;
    a6Printer.queueName = QStringLiteral("A6 queue");
    a6Printer.pageSizes.append({QStringLiteral("A6"), QStringLiteral("A6"), 105.0, 148.0});
    PrinterCapabilities photoPrinter;
    photoPrinter.queueName = QStringLiteral("Photo queue");
    photoPrinter.pageSizes.append({QStringLiteral("4x6"), QStringLiteral("4x6"), 101.6, 152.4});
    photoPrinter.pageSizes.append(
        {QStringLiteral("4x6.Borderless"), QStringLiteral("4x6 borderless"), 101.6, 152.4, true});
    photoPrinter.pageSizes.append(
        {QStringLiteral("Letter"), QStringLiteral("Letter"), 215.9, 279.4});
    const QList<PrinterCapabilities> discovered{a6Printer, photoPrinter};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters", Qt::DirectConnection,
                                      Q_ARG(QList<pp::PrinterCapabilities>, discovered)));

    printers->setCurrentIndex(printers->findData(photoPrinter.queueName));
    QCOMPARE(window.document(), a6Project);
    QCOMPARE(papers->currentData().toString(), QStringLiteral("A6"));
    QCOMPARE(papers->findData(QStringLiteral("A4")), -1);
    QVERIFY(papers->findText(QStringLiteral("10 × 15 cm")) >= 0);
    QVERIFY(papers->findText(QStringLiteral("4 × 6 in")) >= 0);
    QVERIFY(papers->findText(QStringLiteral("Letter (21,59 × 27,94 cm)")) >= 0);
    QVERIFY(papers->toolTip().contains(QStringLiteral("We cannot print on this paper.")));

    QTemporaryDir photos;
    QVERIFY(photos.isValid());
    const auto paths = makePhotos(photos.path());
    QVERIFY(!paths.isEmpty());
    bool batchChecked = false;
    QTimer::singleShot(0, &window, [&] {
        auto *batch = window.findChild<QDialog *>(QStringLiteral("batchPhotosDialog"));
        if (!batch)
            return;
        batch->reject();
        auto *batchPapers = batch->findChild<QComboBox *>(QStringLiteral("batchPhotosPaper"));
        QVERIFY(batchPapers);
        QCOMPARE(batchPapers->findData(QStringLiteral("A6")), -1);
        QVERIFY(batchPapers->findText(QStringLiteral("4 × 6 in")) >= 0);
        batchChecked = true;
    });
    QVERIFY(QMetaObject::invokeMethod(&window, "createPhotoBatch", Qt::DirectConnection,
                                      Q_ARG(QStringList, paths)));
    QVERIFY(batchChecked);
    QCOMPARE(window.document(), a6Project);

    const auto checkPaper = [&](const QString &label, const QSizeF &sheet) {
        papers->setCurrentIndex(papers->findText(label));
        const Page page = window.document().pages.first();
        QCOMPARE(sheetSizeMm(page), sheet);

        PrintSelection selection;
        selection.paper = page.paper;
        selection.landscape = page.landscape;
        const auto ticket = PrinterAdapter::resolve(photoPrinter, selection);
        QVERIFY(ticket.ok());
        QCOMPARE(ticket->geometry.sheetSizeMm(), sheet);
        QCOMPARE(ticket->geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));
        QCOMPARE(ticket->driverPageSizeOption, QStringLiteral("4x6"));
    };
    checkPaper(QStringLiteral("10 × 15 cm"), QSizeF(100.0, 150.0));
    checkPaper(QStringLiteral("4 × 6 in"), QSizeF(101.6, 152.4));
    QCOMPARE(papers->findData(QStringLiteral("A6")), -1);
    QVERIFY(!papers->toolTip().contains(QStringLiteral("We cannot print on this paper.")));
}

void TestDailyFlow::switchingToPlainPaperTurnsBorderlessOff()
{
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    window.show();
    PrinterCapabilities printer;
    printer.queueName = QStringLiteral("Photo queue");
    printer.mediaTypes.append({QStringLiteral("Glossy"), QStringLiteral("Glossy"), true});
    printer.mediaTypes.append({QStringLiteral("Stationery"), QStringLiteral("Plain paper"), false});
    printer.pageSizes.append({QStringLiteral("A4"), QStringLiteral("A4"), 210.0, 297.0});
    printer.pageSizes.append({QStringLiteral("4x6"), QStringLiteral("4x6"), 101.6, 152.4});
    PageSizeCapability borderlessPage{QStringLiteral("4x6.Borderless"),
                                      QStringLiteral("4x6 borderless"), 101.6, 152.4, true};
    borderlessPage.borderlessMediaTypes = {QStringLiteral("Glossy")};
    printer.pageSizes.append(borderlessPage);
    const QList<PrinterCapabilities> discovered{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters", Qt::DirectConnection,
                                      Q_ARG(QList<pp::PrinterCapabilities>, discovered)));
    QComboBox *papers = nullptr;
    for (auto *combo : window.findChildren<QComboBox *>()) {
        if (combo->findData(QStringLiteral("A4")) >= 0)
            papers = combo;
    }
    QVERIFY(papers);
    auto *media = window.findChild<QComboBox *>(QStringLiteral("mediaType"));
    auto *borderless = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(media && borderless);
    const int on = borderless->findData(int(BorderlessOverride::On));
    const int off = borderless->findData(int(BorderlessOverride::Off));
    const int automatic = media->findData(QString());
    const int glossy = media->findData(QStringLiteral("Glossy"));
    const int plain = media->findData(QStringLiteral("Stationery"));
    QVERIFY(on >= 0 && off >= 0 && automatic >= 0 && glossy >= 0 && plain >= 0);
    papers->setCurrentIndex(papers->findText(QStringLiteral("4 × 6 in")));
    media->setCurrentIndex(glossy);
    borderless->setCurrentIndex(on);
    QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::On);

    media->setCurrentIndex(plain);
    QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::Off);
    QCOMPARE(borderless->currentIndex(), off);
    QCOMPARE(sheetSizeMm(window.document().pages.first()), QSizeF(101.6, 152.4));

    media->setCurrentIndex(automatic);
    borderless->setCurrentIndex(on);
    papers->setCurrentIndex(papers->findData(QStringLiteral("A4")));
    QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::Off);
    QCOMPARE(borderless->currentIndex(), off);
    window.undoStackForTest()->undo();
    QCOMPARE(sheetSizeMm(window.document().pages.first()), QSizeF(210.0, 297.0));
    QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::Off);
}

void TestDailyFlow::addPhotosFocusesCanvas_data()
{
    QTest::addColumn<bool>("hasLayout");
    QTest::newRow("free-page") << false;
    QTest::newRow("template-page") << true;
}

void TestDailyFlow::addPhotosFocusesCanvas()
{
    QFETCH(bool, hasLayout);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    if (hasLayout) {
        bool applied = false;
        QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate", Q_RETURN_ARG(bool, applied),
                                          Q_ARG(QString, QStringLiteral("n04-grid-2x2"))));
        QVERIFY(applied);
    }

    auto *add = window.findChild<QPushButton *>(QStringLiteral("addButton"));
    auto *canvas = window.findChild<PageView *>();
    QVERIFY(add && canvas);
    for (const QString &photo : photos.first(2)) {
        QTimer::singleShot(0, &window, [photo] {
            if (auto *picker = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                picker->selectFile(photo);
                QMetaObject::invokeMethod(picker, "accept", Qt::QueuedConnection);
            }
        });
        QTest::mouseClick(add, Qt::LeftButton);
    }
    QCOMPARE(window.document().pages.first().frames.size(), 2);
    QVERIFY(!canvas->selectedFrame().isEmpty());

    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QTRY_VERIFY(QApplication::focusWidget());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_A, Qt::ControlModifier);
    if (hasLayout)
        QCOMPARE(canvas->selectedCells().size(), 4);
    else
        QVERIFY(canvas->allSelected());
    QVERIFY(canvas->hasFocus());
}

void TestDailyFlow::helpListsKeyboardShortcuts()
{
    MainWindow window;
    window.show();
    auto *help = window.findChild<QMenu *>(QStringLiteral("helpMenu"));
    auto *action = window.findChild<QAction *>(QStringLiteral("keyboardShortcutsAction"));
    QVERIFY(help && action && help->actions().contains(action));
    bool checked = false;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        QVERIFY(dialog);
        const auto close = qScopeGuard([dialog] { dialog->reject(); });
        QCOMPARE(dialog->objectName(), QStringLiteral("keyboardShortcutsDialog"));
        auto *tree = dialog->findChild<QTreeWidget *>(QStringLiteral("keyboardShortcutsList"));
        QVERIFY(tree);
        const auto batch = tree->findItems(QStringLiteral("Add as batch"), Qt::MatchExactly);
        QCOMPARE(batch.size(), 1);
        QCOMPARE(batch.first()->text(1),
                 QKeySequence(Qt::CTRL | Qt::Key_B).toString(QKeySequence::NativeText));
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        auto *closeButton = buttons->button(QDialogButtonBox::Close);
        QVERIFY(closeButton);
        QCOMPARE(dialog->focusWidget(), closeButton);
        QCOMPARE(tree->focusPolicy(), Qt::NoFocus);
        QTest::mouseClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                          tree->visualItemRect(tree->topLevelItem(1)).center());
        QVERIFY(tree->selectedItems().isEmpty());
        QCOMPARE(dialog->focusWidget(), closeButton);
        const QRect listBounds(tree->mapTo(dialog, QPoint()), tree->size());
        QVERIFY(dialog->rect().adjusted(16, 16, -16, -16).contains(listBounds));
        const auto *library = window.findChild<PhotoListWidget *>();
        QVERIFY(library);
        QScrollBar *scrollBar = tree->verticalScrollBar();
        QVERIFY(scrollBar->isVisible());
        QCOMPARE(scrollBar->width(), library->verticalScrollBar()->sizeHint().width());
        const QRect scrollBounds(scrollBar->mapTo(tree, QPoint()), scrollBar->size());
        QVERIFY(tree->rect().adjusted(0, 0, -4, 0).contains(scrollBounds));
        QWidget *viewport = tree->viewport();
        const QPoint scrollPoint = viewport->rect().center();
        QWheelEvent wheel(scrollPoint, viewport->mapToGlobal(scrollPoint), {}, QPoint(0, -120),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(viewport, &wheel);
        QVERIFY(scrollBar->value() > 0);
        scrollBar->setValue(0);
        QTest::keyClick(closeButton, Qt::Key_Tab);
        QCOMPARE(dialog->focusWidget(), scrollBar);
        QTest::keyClick(dialog->focusWidget(), Qt::Key_PageDown);
        QVERIFY(scrollBar->value() > 0);
        scrollBar->setValue(0);
        closeButton->setFocus();

        for (const QAction *menuAction : window.menuBar()->actions()) {
            if (!menuAction->menu())
                continue;
            for (const QAction *item : menuAction->menu()->actions()) {
                if (!item->isVisible() || item->shortcut().isEmpty())
                    continue;
                QString label = item->text();
                label.remove(QLatin1Char('&'));
                const auto rows = tree->findItems(label, Qt::MatchExactly);
                QVERIFY2(!rows.isEmpty(), qPrintable(label));
                QStringList keys;
                for (const auto &shortcut : item->shortcuts())
                    keys.append(shortcut.toString(QKeySequence::NativeText));
                QCOMPARE(rows.first()->text(1), keys.join(QStringLiteral(", ")));
                QCOMPARE(rows.first()->icon(0).cacheKey(), item->icon().cacheKey());
            }
        }
        for (const QShortcut *shortcut : window.findChildren<QShortcut *>()) {
            const QString label = shortcut->whatsThis();
            QVERIFY(!label.isEmpty());
            const auto rows = tree->findItems(label, Qt::MatchExactly);
            QVERIFY2(!rows.isEmpty(), qPrintable(label));
            for (const QKeySequence &key : shortcut->keys()) {
                const QString nativeKey = key.toString(QKeySequence::NativeText);
                const bool shown = std::any_of(rows.cbegin(), rows.cend(), [&](auto *row) {
                    return row->text(1).split(QStringLiteral(", ")).contains(nativeKey);
                });
                QVERIFY2(shown, qPrintable(label + QLatin1Char(' ') + nativeKey));
            }
        }
        const auto pan = tree->findItems(QStringLiteral("Move the zoomed page"), Qt::MatchExactly);
        QCOMPARE(pan.size(), 1);
        QCOMPARE(pan.first()->text(1), QStringLiteral("Space + arrow keys, Space + drag"));
        const auto move = tree->findItems(QStringLiteral("Move photo or text"), Qt::MatchExactly);
        QCOMPARE(move.size(), 1);
        const auto fineMove =
            tree->findItems(QStringLiteral("Move photo or text by 0.1 mm"), Qt::MatchExactly);
        QCOMPARE(fineMove.size(), 1);
        const auto keys = move.first()->text(1).split(QStringLiteral(", "));
        const auto fineKeys = fineMove.first()->text(1).split(QStringLiteral(", "));
        for (const auto key : {Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down}) {
            QVERIFY(keys.contains(QKeySequence(key).toString(QKeySequence::NativeText)));
            const QKeySequence shifted(Qt::SHIFT | key);
            QVERIFY(fineKeys.contains(shifted.toString(QKeySequence::NativeText)));
        }
        QCOMPARE(tree->findItems(QStringLiteral("Select all"), Qt::MatchExactly).size(), 2);
#ifdef PRINTYPO_EVIDENCE_DIR
        const QDir evidence(QStringLiteral(PRINTYPO_EVIDENCE_DIR));
        QVERIFY(QDir().mkpath(evidence.path()));
        QVERIFY(dialog->grab().save(evidence.filePath(QStringLiteral("keyboard-shortcuts.png"))));
#endif
        checked = true;
    });
    action->trigger();
    QVERIFY(checked);
}

void TestDailyFlow::autoExposureIsCalculatedOnDemand_data()
{
    QTest::addColumn<QColor>("colour");
    QTest::addColumn<int>("brightnessDirection");
    QTest::addColumn<QString>("expectedStatus");
    QTest::newRow("dark") << QColor(65, 65, 65) << 1 << QStringLiteral("Exposure adjusted");
    QTest::newRow("bright") << QColor(205, 205, 205) << -1 << QStringLiteral("Exposure adjusted");
    QTest::newRow("neutral") << QColor(150, 150, 150) << 0 << QStringLiteral("No change");
    QTest::newRow("highlights") << QColor(253, 253, 253) << -1
                                << QStringLiteral("Highlights softened");
}

void TestDailyFlow::autoExposureIsCalculatedOnDemand()
{
    QFETCH(QColor, colour);
    QFETCH(int, brightnessDirection);
    QFETCH(QString, expectedStatus);
    const bool shouldAdjust = brightnessDirection != 0;
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("photo.png"));
    QVERIFY(colourImage(colour, 600, 400).save(path));

    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{path})));
    const Frame imported = window.document().pages.first().frames.first();
    QVERIFY(!imported.autoTone);
    QCOMPARE(imported.tone, PhotoTone{});

    auto *toggle = window.findChild<QAbstractButton *>(QStringLiteral("autoToneSwitch"));
    auto *original = window.findChild<QPushButton *>(QStringLiteral("originalButton"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("autoExposureStatus"));
    auto *view = window.findChild<PageView *>();
    QVERIFY(toggle);
    QVERIFY(original);
    QVERIFY(status);
    QVERIFY(view);
    QCOMPARE(toggle->accessibleName(), QStringLiteral("Auto exposure"));
    QVERIFY(!original->isVisible());
    QVERIFY(window.waitForPreview());
    const QImage before = view->composedImage();
    QVERIFY(!before.isNull());

    toggle->click();
    const Frame adjusted = window.document().pages.first().frames.first();
    QVERIFY(adjusted.autoTone);
    QCOMPARE(adjusted.tone != PhotoTone{}, shouldAdjust);
    QCOMPARE(original->isVisible(), shouldAdjust);
    QCOMPARE(status->text(), expectedStatus);
    QVERIFY(window.waitForPreview());
    const QImage after = view->composedImage();
    QVERIFY(!after.isNull());
    QCOMPARE(after != before, shouldAdjust);
    const int brightnessChange =
        qRed(after.pixel(after.rect().center())) - qRed(before.pixel(before.rect().center()));
    QCOMPARE(std::clamp(brightnessChange, -1, 1), brightnessDirection);

    if (shouldAdjust) {
        QTest::mousePress(original, Qt::LeftButton);
        QTRY_VERIFY(!window.originalPreviewPending());
        QCOMPARE(view->composedImage(), before);
        QTest::mouseRelease(original, Qt::LeftButton);
        QCOMPARE(view->composedImage(), after);
    }

    toggle->click();
    const Frame disabled = window.document().pages.first().frames.first();
    QVERIFY(!disabled.autoTone);
    QCOMPARE(effectiveTone(disabled), PhotoTone{});
    QVERIFY(!original->isVisible());
}

void TestDailyFlow::automaticOrientationUsesTheFirstPhoto()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);

    MainWindow window;
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    QVERIFY(orientation);
    QCOMPARE(orientation->currentText(), QStringLiteral("Automatic"));
    const auto addPhoto = [&window](const QString &path) {
        return QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                         Q_ARG(QStringList, QStringList{path}));
    };
    QVERIFY(addPhoto(photos.at(0)));
    QCOMPARE(window.document().pages.first().frames.size(), 1);
    QVERIFY(window.document().pages.first().landscape);
    QVERIFY(addPhoto(photos.at(1)));
    QCOMPARE(window.document().pages.first().frames.size(), 2);
    QVERIFY(window.document().pages.first().landscape);

    window.undoStackForTest()->undo();
    window.undoStackForTest()->undo();
    QVERIFY(window.document().pages.first().frames.isEmpty());
    QVERIFY(!window.document().pages.first().landscape);
    QVERIFY(addPhoto(photos.at(1)));
    QVERIFY(!window.document().pages.first().landscape);
    orientation->setCurrentText(QStringLiteral("Landscape"));
    QVERIFY(window.document().pages.first().landscape);
    window.undoStackForTest()->undo();
    QCOMPARE(orientation->currentText(), QStringLiteral("Landscape"));
    QVERIFY(window.document().pages.first().frames.isEmpty());
    window.undoStackForTest()->redo();
    QCOMPARE(orientation->currentText(), QStringLiteral("Landscape"));
    QCOMPARE(window.document().pages.first().frames.size(), 1);
}

void TestDailyFlow::batchKeepsManualOrientation_data()
{
    QTest::addColumn<QString>("choice");
    QTest::addColumn<bool>("landscape");
    QTest::newRow("wide photo on portrait paper") << QStringLiteral("Portrait") << false;
    QTest::newRow("tall photo on landscape paper") << QStringLiteral("Landscape") << true;
}

void TestDailyFlow::batchKeepsManualOrientation()
{
    QFETCH(QString, choice);
    QFETCH(bool, landscape);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList paths{dir.filePath(QStringLiteral("1.png")),
                            dir.filePath(QStringLiteral("2.png"))};
    const QSize first = landscape ? QSize(200, 300) : QSize(300, 200);
    QVERIFY(colourImage(Qt::red, first.width(), first.height()).save(paths.first()));
    QVERIFY(colourImage(Qt::blue, first.height(), first.width()).save(paths.last()));

    MainWindow window;
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    QVERIFY(orientation);
    orientation->setCurrentText(choice);
    const QString path = dir.filePath(QStringLiteral("before.ppj"));
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, path)));
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = window.findChild<QDialog *>(QStringLiteral("batchPhotosDialog"));
        QVERIFY(dialog);
        auto cancel = qScopeGuard([&] { dialog->reject(); });
        auto *create = dialog->findChild<QPushButton *>(QStringLiteral("batchPhotosCreate"));
        QVERIFY(create);
        QTRY_VERIFY(create->isEnabled());
        cancel.dismiss();
        create->click();
    });
    QVERIFY(QMetaObject::invokeMethod(&window, "createPhotoBatch", Q_ARG(QStringList, paths)));
    QCOMPARE(orientation->currentText(), choice);
    const auto batch = window.document();
    QCOMPARE(batch.pages.size(), 2);
    for (const Page &page : batch.pages) {
        QCOMPARE(page.landscape, landscape);
        QCOMPARE(page.frames.size(), 1);
    }
    QCOMPARE(batch.pages.first().frames.first().angleDeg, 90.0);
    QCOMPARE(batch.pages.last().frames.first().angleDeg, 0.0);
}

void TestDailyFlow::automaticOrientationOnWidePaper()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    LoadedProject project;
    project.document = window.document();
    auto &paper = project.document.pages.first().paper;
    paper = PaperSpec{QStringLiteral("Wide"), 150, 100};
    paper.custom = true;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    QVERIFY(orientation);
    orientation->setCurrentText(QStringLiteral("Automatic"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QCOMPARE(sheetSizeMm(window.document().pages.first()), QSizeF(150, 100));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.at(1)})));
    QCOMPARE(sheetSizeMm(window.document().pages.last()), QSizeF(100, 150));
}

void TestDailyFlow::automaticPresetKeepsMixedPages()
{
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    window.show();
    PrinterCapabilities printer;
    printer.queueName = QStringLiteral("Office");
    printer.pageSizes.append({QStringLiteral("A4"), QStringLiteral("A4"), 210, 297});
    const QList<PrinterCapabilities> printers{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    LoadedProject project;
    project.document = window.document();
    Page second = project.document.pages.first();
    second.id = makeId(QStringLiteral("page"));
    second.landscape = true;
    project.document.pages.append(second);
    project.document.currentPage = 1;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    QVERIFY(orientation);
    orientation->setCurrentText(QStringLiteral("Automatic"));
    withPrinterPresets(window, [](QDialog &dialog, QListWidget &) {
        enterPresetName(presetButton(dialog, "Save current settings…"), "A4-Auto-Auto-Auto-B-C",
                        "Mixed");
        auto *apply = presetButton(dialog, "Apply");
        QVERIFY(apply && apply->isEnabled());
        apply->click();
        QCOMPARE(dialog.result(), QDialog::Accepted);
    });
    QCOMPARE(orientation->currentText(), QStringLiteral("Automatic"));
    QVERIFY(!window.document().pages.first().landscape);
    QVERIFY(window.document().pages.last().landscape);
}

void TestDailyFlow::presetNameReflectsPrintSettings()
{
    PrinterPreset preset;
    preset.paper.name = "A4";
    preset.options.mediaType = "stationery";
    preset.fineQuality = false;
    preset.draftQuality = true;
    preset.grayscale = true;
    preset.borderless = BorderlessOverride::Off;
    QCOMPARE(preset.suggestedName("Plain paper"), "A4-P-Plain-B-D-G");

    preset.paper.name = sizeLabelCm(101.6, 152.4);
    preset.paper.sheetWidthMm = 101.6;
    preset.paper.sheetHeightMm = 152.4;
    preset.options.mediaType = "com.canon-mtgr";
    preset.draftQuality = false;
    preset.borderless = BorderlessOverride::On;
    QCOMPARE(preset.suggestedName("Photo Paper Plus Glossy II (PP-201)"), "4x6in-P-PP201-BL-N-G");
}

void TestDailyFlow::replacingPresetNeedsConfirmation()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString file = directory.filePath("presets.ini");
    const QString key = "printer/presets";
    const QVariantMap original{{"queue", "Studio"}, {"copies", 3}, {"quality", 2}, {"grey", true}};
    const QVariantMap existing{{"First", original}, {"Second", QVariantMap{{"copies", 1}}}};
    QSettings settings(file, QSettings::IniFormat);
    settings.setValue(key, existing);
    settings.sync();
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>(), createProjectRepository(),
                      PrinterPresetRepository(file));
    window.show();
    const auto before = window.document();
    withPrinterPresets(window, [&](QDialog &dialog, QListWidget &list) {
        QCOMPARE(list.count(), 2);
        list.setCurrentRow(0);
        auto *rename = presetButton(dialog, "Rename…");
        QVERIFY(rename && rename->isEnabled());
        enterPresetName(rename, "First", "Second", QMessageBox::No);
        QCOMPARE(settings.value(key).toMap(), existing);
        enterPresetName(rename, "First", "Second", QMessageBox::Yes);
        QCOMPARE(list.count(), 1);
        QCOMPARE(list.currentItem()->text(), "Second");
        QCOMPARE(settings.value(key).toMap(), QVariantMap({{"Second", original}}));
        auto *remove = presetButton(dialog, "Delete");
        QVERIFY(remove && remove->isEnabled());
        remove->click();
        QVERIFY(!rename->isEnabled());
        QVERIFY(settings.value(key).toMap().isEmpty());
    });
    QCOMPARE(window.document(), before);
}

void TestDailyFlow::renameAndApplyPreset_data()
{
    QTest::addColumn<int>("key");
    QTest::newRow("return") << int(Qt::Key_Return);
    QTest::newRow("enter") << int(Qt::Key_Enter);
    QTest::newRow("double-click") << 0;
}

void TestDailyFlow::renameAndApplyPreset()
{
    QFETCH(int, key);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString file = directory.filePath("presets.ini");
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>(), createProjectRepository(),
                      PrinterPresetRepository(file));
    window.show();
    PrinterCapabilities printer;
    printer.queueName = "Studio";
    printer.pageSizes = {{"A4", {}, 210, 297}, {"4x6", {}, 101.6, 152.4}};
    printer.mediaTypes = {{"Com.canonMtglossy", {}, true}};
    const QList<PrinterCapabilities> printers{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    auto *paper = window.findChild<QComboBox *>("paperSize");
    auto *orientation = window.findChild<QComboBox *>("pageOrientation");
    auto *media = window.findChild<QComboBox *>("mediaType");
    auto *borderless = window.findChild<QComboBox *>("borderlessCombo");
    auto *copies = window.findChild<QSpinBox *>("printCopies");
    QVERIFY(paper && orientation && media && borderless && copies);
    paper->setCurrentIndex(paper->findData(QStringLiteral("10 × 15 cm")));
    orientation->setCurrentText("Landscape");
    media->setCurrentIndex(1);
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::Off)));
    copies->setValue(3);
    const auto saved = window.document();
    withPrinterPresets(window, [](QDialog &dialog, QListWidget &list) {
        enterPresetName(presetButton(dialog, "Save current settings…"), "10x15-L-GP501-B-B-C",
                        "Original");
        QCOMPARE(list.count(), 1);
    });
    orientation->setCurrentText("Portrait");
    copies->setValue(1);
    const auto beforeRename = window.document();
    withPrinterPresets(window, [&](QDialog &dialog, QListWidget &list) {
        QCOMPARE(list.count(), 1);
        list.setCurrentRow(0);
        enterPresetName(presetButton(dialog, "Rename…"), "Original", "  Studio  ");
        QCOMPARE(list.count(), 1);
        QVERIFY(list.currentItem());
        QCOMPARE(list.currentItem()->text(), "Studio");
        QCOMPARE(window.document(), beforeRename);
    });
    withPrinterPresets(window, [&](QDialog &dialog, QListWidget &list) {
        QCOMPARE(list.count(), 1);
        QCOMPARE(list.item(0)->text(), "Studio");
        const auto point = list.visualItemRect(list.item(0)).center();
        QTest::mouseClick(list.viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(window.document(), beforeRename);
        if (key)
            QTest::keyClick(&list, Qt::Key(key));
        else
            QTest::mouseDClick(list.viewport(), Qt::LeftButton, Qt::NoModifier, point);
        QCOMPARE(dialog.result(), QDialog::Accepted);
    });
    QCOMPARE(copies->value(), 3);
    QCOMPARE(window.document(), saved);
}

void TestDailyFlow::oversizedCaptionShowsWarning()
{
    MainWindow window;
    window.show();
    LoadedProject project;
    project.document = window.document();
    TextItem caption;
    caption.id = makeId(QStringLiteral("caption"));
    caption.text = QString(80, QLatin1Char('W'));
    caption.fontPt = 24;
    caption.cx = 105;
    caption.cy = 150;
    project.document.pages.first().texts.append(caption);
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    auto *warning = window.findChild<QLabel *>(QStringLiteral("textOverflowLabel"));
    QVERIFY(warning && warning->isVisible());
    QVERIFY(!window.findChild<QPushButton *>(QStringLiteral("fitPageButton"))->isVisible());
}

void TestDailyFlow::pasteUsesAutomaticOrientationOnBlankPage()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    window.show();
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    auto *view = window.findChild<PageView *>();
    QVERIFY(orientation && view);
    orientation->setCurrentText(QStringLiteral("Automatic"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(window.waitForPreview());
    const auto original = window.document().pages.first().frames.first();
    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.at(1)})));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QVERIFY(!window.document().pages.last().landscape);
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
    const auto pasted = window.document().pages.last();
    QCOMPARE(pasted.frames.size(), 1);
    QVERIFY(pasted.landscape);
    QCOMPARE(pasted.frames.first().cx, original.cx);
    QCOMPARE(pasted.frames.first().cy, original.cy);
    window.undoStackForTest()->undo();
    QVERIFY(!window.document().pages.last().landscape);
    QVERIFY(window.document().pages.last().frames.isEmpty());
}

void TestDailyFlow::pasteOnBlankPageKeepsPosition()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    window.show();
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    window.findChild<QComboBox *>(QStringLiteral("pageOrientation"))->setCurrentIndex(0);
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(window.waitForPreview());
    window.findChild<QPushButton *>(QStringLiteral("fillButton"))->click();
    const auto original = window.document().pages.first().frames.first();
    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
    const auto pasted = window.document().pages.last();
    QCOMPARE(pasted.frames.size(), 1);
    QCOMPARE(pasted.frames.first().cx, original.cx);
    QCOMPARE(pasted.frames.first().cy, original.cy);
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
    const auto copies = window.document().pages.last().frames;
    QCOMPARE(copies.size(), 2);
    QVERIFY(copies.last().cx != original.cx);
}

void TestDailyFlow::offlinePhotoReturnsToLibrary_data()
{
    QTest::addColumn<bool>("reconnectFirst");
    QTest::newRow("card still offline") << false;
    QTest::newRow("card reconnected before removal") << true;
}

void TestDailyFlow::offlinePhotoReturnsToLibrary()
{
    QFETCH(bool, reconnectFirst);
    QTemporaryDir card;
    QTemporaryDir dir;
    const auto photos = makePhotos(card.path());
    QCOMPARE(photos.size(), 3);
    const QString &photo = photos.first();
    const QByteArray hash = fileSha256(photo);
    const QString path = dir.filePath(QStringLiteral("offline.ppj"));
    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photo})));
    QVERIFY(window.waitForPreview());
    ProjectStore store;
    QVERIFY(store.save(path, window.document(), SaveMode::Normal));
    const QString away = photo + QStringLiteral(".away");
    QVERIFY(QFile::rename(photo, away));
    const auto loaded = store.load(path);
    QVERIFY(loaded);
    QCOMPARE(loaded->issues.size(), 1);
    QTimer::singleShot(0, &window, [] {
        if (auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            prompt->reject();
    });
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, loaded.value())));
    if (reconnectFirst)
        QVERIFY(QFile::rename(away, photo));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    view->setFocus();
    QTest::keyClick(view, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_Delete);
    const auto page = window.document().pages.first();
    QVERIFY(page.frames.isEmpty());
    QCOMPARE(page.unusedPhotos.size(), 1);
    QVERIFY(store.save(path, window.document(), SaveMode::Normal));
    if (!reconnectFirst)
        QVERIFY(QFile::rename(away, photo));
    const auto reopened = store.load(path);
    QVERIFY(reopened);
    const auto &library = reopened->document.pages.first().unusedPhotos;
    QCOMPARE(library.size(), 1);
    QCOMPARE(library.first().path, photo);
    QCOMPARE(library.first().sha256, hash);
}

void TestDailyFlow::replacingPortableCopyPreservesUndo_data()
{
    QTest::addColumn<bool>("linkedParent");
    QTest::newRow("direct") << false;
#ifdef Q_OS_UNIX
    QTest::newRow("symlinked parent") << true;
#endif
}

void TestDailyFlow::replacingPortableCopyPreservesUndo()
{
    QFETCH(bool, linkedParent);
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    const QString path = dir.filePath(QStringLiteral("trip.ppj"));
    ProjectStore store;
    MainWindow original;
    original.addDroppedFiles({photos.first()});
    QVERIFY(store.save(path, original.document(), SaveMode::Portable));

    QTemporaryDir links;
    QString openPath = path;
    if (linkedParent) {
        const QString link = links.filePath(QStringLiteral("photos"));
        QVERIFY(QFile::link(dir.path(), link));
        openPath = QDir(link).filePath(QStringLiteral("trip.ppj"));
    }
    MainWindow window;
    window.show();
    window.openProject(openPath);
    QCOMPARE(window.document().pages.first().frames.size(), 1);
    QVERIFY(window.waitForPreview());
    auto *list = window.findChild<PhotoListWidget *>();
    QVERIFY(list);
    list->setFocus();
    QTest::keyClick(list, Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(list, Qt::Key_Delete);
    QVERIFY(window.document().pages.first().frames.isEmpty());
    QVERIFY(saveWithAnswer(window, dir, QStringLiteral("trip"), true, QMessageBox::Yes));
    const auto replaced = store.load(path);
    QVERIFY(replaced && replaced->document.pages.first().frames.isEmpty());
    window.undoStackForTest()->undo();
    const auto frames = window.document().pages.first().frames;
    QCOMPARE(frames.size(), 1);
    QCOMPARE(fileSha256(frames.first().sourcePath), fileSha256(photos.first()));

    QVERIFY(saveWithAnswer(window, dir, QStringLiteral("trip"), true, QMessageBox::Yes));
    const auto restored = store.load(path);
    QVERIFY(restored && restored->issues.isEmpty());
    const auto &savedFrames = restored->document.pages.first().frames;
    QCOMPARE(savedFrames.size(), 1);
    QCOMPARE(QFileInfo(savedFrames.first().sourcePath), QFileInfo(frames.first().sourcePath));
}

void TestDailyFlow::saveAsKeepsItsOwnBundledPhotos()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    const QString share = dir.filePath(QStringLiteral("share.ppj"));
    const QString layout = dir.filePath(QStringLiteral("layout.ppj"));
    ProjectStore store;
    MainWindow original;
    original.addDroppedFiles({photos.first()});
    auto source = original.document();
    source.printOptions =
        ProjectPrintOptions{QStringLiteral("Studio"), QStringLiteral("glossy"), 3, false};
    source.pages.first().unusedPhotos.append({photos[1], fileSha256(photos[1])});
    QVERIFY(store.save(share, source, SaveMode::Portable));

    MainWindow window;
    window.show();
    window.openProject(share);
    QVERIFY(QMetaObject::invokeMethod(&window, "duplicatePage"));
    QCOMPARE(window.document().printOptions, source.printOptions);
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, layout)));
    MainWindow replacement;
    replacement.addDroppedFiles({photos.last()});
    QVERIFY(store.save(share, replacement.document(), SaveMode::Portable));

    const auto reopened = store.load(layout);
    QVERIFY(reopened && reopened->issues.isEmpty());
    const QDir bundle(layout + QStringLiteral(".files"));
    const QString photo = bundle.filePath(QStringLiteral("photo-1.png"));
    QCOMPARE(fileSha256(photo), fileSha256(photos.first()));
    QCOMPARE(reopened->document.pages.size(), 2);
    for (const Page &page : reopened->document.pages)
        QCOMPARE(page.frames.first().sourcePath, photo);
    const auto unused = reopened->document.pages.first().unusedPhotos;
    QCOMPARE(unused.size(), 1);
    QCOMPARE(unused.first().path, bundle.filePath(QStringLiteral("photo-2.png")));
    QCOMPARE(fileSha256(unused.first().path), fileSha256(photos[1]));
    QCOMPARE(window.document().pages.first().frames.first().sourcePath, photo);
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.size(), 1);
    QCOMPARE(window.document().pages.first().frames.first().sourcePath, photo);
    window.undoStackForTest()->redo();
    QCOMPARE(window.document().pages.size(), 2);
    QCOMPARE(window.document().printOptions, source.printOptions);
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProject"));
    ImageStore images;
    PageRenderer renderer(images);
    const auto saved = store.load(layout);
    QVERIFY(saved && saved->issues.isEmpty());
    QCOMPARE(saved->document.printOptions, source.printOptions);
    QCOMPARE(bundle.entryList(QDir::Files).size(), 2);
    QVERIFY(renderer.writePdf(saved->document, dir.filePath(QStringLiteral("layout.pdf"))));
}

void TestDailyFlow::saveAsKeepsRemovedPhotoForUndo()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    const QString share = dir.filePath(QStringLiteral("share.ppj"));
    const QString layout = dir.filePath(QStringLiteral("layout.ppj"));
    ProjectStore store;
    MainWindow original;
    original.addDroppedFiles({photos.first()});
    QVERIFY(store.save(share, original.document(), SaveMode::Portable));

    MainWindow window;
    window.show();
    window.openProject(share);
    QVERIFY(window.waitForPreview());
    auto *list = window.findChild<PhotoListWidget *>();
    QVERIFY(list);
    list->setFocus();
    list->selectAll();
    QTest::keyClick(list, Qt::Key_Delete);
    QVERIFY(window.document().pages.first().frames.isEmpty());
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, layout)));
    MainWindow replacement;
    replacement.show();
    replacement.addDroppedFiles({photos.last()});
    QVERIFY(saveWithAnswer(replacement, dir, QStringLiteral("share"), true, QMessageBox::Yes));
    const auto replaced = store.load(share);
    QVERIFY(replaced && replaced->issues.isEmpty());
    QCOMPARE(replaced->document.pages.first().frames.size(), 1);
    QCOMPARE(replaced->document.pages.first().frames.first().sourceSha256,
             fileSha256(photos.last()));

    window.undoStackForTest()->undo();
    const auto frames = window.document().pages.first().frames;
    QCOMPARE(frames.size(), 1);
    QCOMPARE(fileSha256(frames.first().sourcePath), fileSha256(photos.first()));
    ImageStore images;
    PageRenderer renderer(images);
    QVERIFY(renderer.writePdf(window.document(), dir.filePath(QStringLiteral("undo.pdf"))));
}

void TestDailyFlow::replacingPortableCopyKeepsRecoveredPhotos()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    const QString share = dir.filePath(QStringLiteral("share.ppj"));
    ProjectStore store;
    MainWindow original;
    original.addDroppedFiles({photos.first()});
    auto source = original.document();
    source.pages.first().unusedPhotos.append({photos[1], fileSha256(photos[1])});
    QVERIFY(store.save(share, source, SaveMode::Portable));
    const auto bundle = store.load(share);
    QVERIFY(bundle);
    RecoveryStore recovery(dir.filePath(QStringLiteral("recovery")));
    QVERIFY(recovery.checkpoint(bundle->document));
    const auto checkpoint = recovery.loadLatest();
    QVERIFY(checkpoint);
    MainWindow recovered;
    recovered.show();
    QVERIFY(QMetaObject::invokeMethod(&recovered, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, checkpoint.value()),
                                      Q_ARG(bool, true)));
    QVERIFY(recovered.waitForPreview());
    QVERIFY(!recovered.undoStackForTest()->canUndo());

    MainWindow replacement;
    replacement.show();
    replacement.addDroppedFiles({photos.last()});
    QVERIFY(saveWithAnswer(replacement, dir, QStringLiteral("share"), true, QMessageBox::Yes));
    const auto replaced = store.load(share);
    QVERIFY(replaced && replaced->issues.isEmpty());
    QCOMPARE(replaced->document.pages.first().frames.first().sourceSha256,
             fileSha256(photos.last()));

    ImageStore images;
    RenderOptions options;
    options.verifySources = true;
    const auto pdf = PageRenderer(images).writePdf(recovered.document(),
                                                   dir.filePath("rescued.pdf"), {}, options);
    if (!pdf)
        QFAIL(qPrintable(pdf.error().message));
    const QString path = dir.filePath(QStringLiteral("rescued.ppj"));
    QVERIFY(QMetaObject::invokeMethod(&recovered, "saveProjectTo", Q_ARG(QString, path)));
    const auto saved = store.load(path);
    QVERIFY(saved && saved->issues.isEmpty());
    const Page &page = saved->document.pages.first();
    QCOMPARE(fileSha256(page.frames.first().sourcePath), fileSha256(photos.first()));
    QCOMPARE(page.unusedPhotos.size(), 1);
    QCOMPARE(fileSha256(page.unusedPhotos.first().path), fileSha256(photos[1]));
}

void TestDailyFlow::pasteKeepsPhotoOnNarrowerPage()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    window.show();
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    auto *view = window.findChild<PageView *>();
    QVERIFY(orientation && view);
    orientation->setCurrentText(QStringLiteral("Landscape"));
    orientation->setCurrentText(QStringLiteral("Automatic"));
    QVERIFY(QMetaObject::invokeMethod(&window, "applyTemplate",
                                      Q_ARG(QString, QStringLiteral("n04-strip-4"))));
    const QStringList four(4, photos.at(1));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Q_ARG(QStringList, four)));
    QVERIFY(window.waitForPreview());
    const auto last = window.document().pages.first().frames.last();
    QVERIFY(last.cx > 210);
    QVERIFY(QMetaObject::invokeMethod(&window, "selectFrame", Q_ARG(QString, last.id),
                                      Q_ARG(bool, false)));
    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier);
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QTest::keyClick(view, Qt::Key_V, Qt::ControlModifier);
    const auto page = window.document().pages.last();
    QVERIFY(!page.landscape);
    QCOMPARE(page.frames.size(), 1);
    const auto &copy = page.frames.first();
    QCOMPARE(copy.width, last.width);
    QVERIFY(copy.cx + copy.width / 2 <= sheetSizeMm(page).width());
}

void TestDailyFlow::immediateUndoRevertsWheelCrop()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QVERIFY(!photos.isEmpty());
    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
    QVERIFY(view && crop);
    crop->click();
    const auto before = window.document();

    const QPointF centre = view->pageRect().center();
    QWheelEvent wheel(centre, view->mapToGlobal(centre), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view, &wheel);

    QTest::keyClick(view, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(window.document(), before);
    QTest::keyClick(view, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    const double zoom = window.document().pages.first().frames.first().zoom;
    QVERIFY(zoom > 1.0);

    auto *brightness = window.findChild<QSlider *>(QStringLiteral("brightnessSlider"));
    QVERIFY(brightness);
    auto *color = window.findChild<QComboBox *>(QStringLiteral("colorCombo"));
    QVERIFY(color);
    color->setCurrentIndex(1);
    QApplication::sendEvent(view, &wheel);
    brightness->setValue(brightness->value() + 1);
    const auto edited = window.document().pages.first().frames.first();
    QVERIFY(edited.brightness > 0);
    QVERIFY(edited.zoom > zoom);
    QApplication::sendEvent(view, &wheel);
    view->flushWheelBurst();
    QVERIFY(window.document().pages.first().frames.first().zoom > edited.zoom);
}

void TestDailyFlow::undoDeleteRestoresPendingCrop()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QVERIFY(!photos.isEmpty());
    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
    QVERIFY(view && crop);
    crop->click();
    const auto before = window.document();
    const QPointF centre = view->pageRect().center();
    QWheelEvent wheel(centre, view->mapToGlobal(centre), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view, &wheel);
    QTest::keyClick(view, Qt::Key_Delete);
    QVERIFY(window.document().pages.first().frames.isEmpty());
    QTest::keyClick(view, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(window.document().pages.first().frames.size(), 1);
    QVERIFY(window.document().pages.first().frames.first().zoom > 1.0);
    QTest::keyClick(view, Qt::Key_Z, Qt::ControlModifier);
    QCOMPARE(window.document(), before);
}

void TestDailyFlow::inconsistentPrintSettingsBlockPrinting()
{
    MainWindow window;
    LoadedProject project;
    project.document = window.document();
    auto &pages = project.document.pages;
    pages.first().borderlessOverride = BorderlessOverride::Off;
    Page second = pages.first();
    second.id = makeId(QStringLiteral("page"));
    second.paper.name = QStringLiteral("A5");
    second.paper.sheetWidthMm = 148;
    second.paper.sheetHeightMm = 210;
    pages.append(second);
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
    QCOMPARE(window.statusBar()->currentMessage(),
             QStringLiteral("Choose the same paper size for all pages."));

    pages.last().paper = pages.first().paper;
    pages.last().borderlessOverride = BorderlessOverride::On;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
    QCOMPARE(window.statusBar()->currentMessage(),
             QStringLiteral("The pages differ in borderless printing. Make them the same."));
}

void TestDailyFlow::editingPhotoPreservesPrintSettings()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QVERIFY(!photos.isEmpty());
    MainWindow window;
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    LoadedProject project;
    project.document = window.document();
    project.document.printOptions =
        ProjectPrintOptions{QStringLiteral("Studio"), QStringLiteral("glossy"), 3, false};
    project.document.draftQuality = true;
    project.document.fineQuality = false;
    project.document.recipe.grayscale = true;
    project.document.pages.first().borderlessOverride = BorderlessOverride::Off;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    const auto before = window.document();
    const auto &frame = before.pages.first().frames.first();
    QVERIFY(QMetaObject::invokeMethod(&window, "selectFrame", Q_ARG(QString, frame.id),
                                      Q_ARG(bool, false)));
    QVERIFY(QMetaObject::invokeMethod(&window, "rotateImageBy", Q_ARG(double, 90.0)));
    const auto edited = window.document();
    QVERIFY(edited.pages.first().frames.first().imageRotationDeg != frame.imageRotationDeg);
    auto expected = before;
    expected.pages.first().frames = edited.pages.first().frames;
    QCOMPARE(edited, expected);
    window.undoStackForTest()->undo();
    QCOMPARE(window.document(), before);
    window.undoStackForTest()->redo();
    QCOMPARE(window.document(), edited);
    const QString path = dir.filePath(QStringLiteral("edited.ppj"));
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, path)));
    const auto saved = ProjectStore().load(path);
    QVERIFY(saved);
    QCOMPARE(saved->document.printOptions, project.document.printOptions);
}

void TestDailyFlow::mixedOrientationsCanPrintAndExport()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    selectNormalQuality(window);
    window.show();
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    QVERIFY(orientation);
    orientation->setCurrentText(QStringLiteral("Automatic"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.at(1)})));
    const auto before = window.document();
    QVERIFY(before.pages.first().landscape);
    QVERIFY(!before.pages.last().landscape);

    QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
    QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Choose a printer."));

    const QString path = dir.filePath(QStringLiteral("mixed.pdf"));
    QTimer::singleShot(0, &window, [path] {
        if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
            dialog->selectFile(path);
            QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
        }
    });
    QVERIFY(QMetaObject::invokeMethod(&window, "savePdfAll"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path), 30000);

    QProcess info;
    info.start(QStringLiteral("pdfinfo"), {QStringLiteral("-f"), QStringLiteral("1"),
                                           QStringLiteral("-l"), QStringLiteral("2"), path});
    QVERIFY(info.waitForFinished());
    const QString output = QString::fromLatin1(info.readAllStandardOutput());
    const QRegularExpression pageSize(QStringLiteral(R"(Page\s+\d+ size:\s+([\d.]+) x ([\d.]+))"));
    auto matches = pageSize.globalMatch(output);
    QList<QSizeF> sizes;
    while (matches.hasNext()) {
        const auto match = matches.next();
        sizes.append(QSizeF(match.captured(1).toDouble(), match.captured(2).toDouble()));
    }
    QVERIFY2(sizes.size() == 2, qPrintable(output));
    QVERIFY(sizes.first().width() > sizes.first().height());
    QVERIFY(sizes.last().width() < sizes.last().height());
    QCOMPARE(window.document(), before);
}

void TestDailyFlow::clippingWarningUsesTheClippedPageOrientation()
{
    auto backend = std::make_shared<FakeCupsBackend>();
    MainWindow window(nullptr, backend);
    PrinterCapabilities printer;
    printer.queueName = QStringLiteral("Studio");
    printer.pageSizes = {
        {QStringLiteral("4x6"), {}, 101.6, 152.4, false, QRectF(3.4, 5, 94.8, 142.4), true, true}};
    const QList<PrinterCapabilities> printers{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    auto *paper = window.findChild<QComboBox *>(QStringLiteral("paperSize"));
    QVERIFY(paper);
    paper->setCurrentText(QStringLiteral("10 × 15 cm"));
    LoadedProject project;
    project.document = window.document();
    Page second = project.document.pages.first();
    second.id = makeId(QStringLiteral("page"));
    second.landscape = true;
    Frame frame;
    frame.id = makeId(QStringLiteral("frame"));
    frame.cx = 75;
    frame.cy = 95;
    frame.width = 100;
    frame.height = 10;
    second.frames.append(frame);
    project.document.pages.append(second);
    project.document.currentPage = 1;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    auto *hint = window.findChild<QLabel *>(QStringLiteral("paperHint"));
    QVERIFY(hint);
    const QString margins = hint->text().section(QLatin1Char('\n'), -1);
    QVERIFY(margins.contains(QStringLiteral("Printer margins in mm")));
    QString warning;
    const auto checkWarning = [&] {
        warning.clear();
        QTimer::singleShot(0, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warning = box->text();
                box->done(QMessageBox::No);
            }
        });
        QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
        QCOMPARE(backend->submits, 0);
    };
    checkWarning();
    QVERIFY2(warning.contains(margins), qPrintable(warning));
    QVERIFY(!warning.contains(QStringLiteral("Portrait")));

    frame.id = makeId(QStringLiteral("frame"));
    frame.cx = 50;
    project.document.pages.first().frames.append(frame);
    project.document.currentPage = 0;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, project)));
    checkWarning();
    QVERIFY(warning.contains(QStringLiteral("Portrait")));
    QVERIFY(warning.contains(QStringLiteral("Landscape")));
    QVERIFY(warning.contains(margins));
    QVERIFY(warning.contains(hint->text().section(QLatin1Char('\n'), -1)));
}

void TestDailyFlow::keyboardNudgeAndUndoWork()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    MainWindow window;
    window.resize(1280, 720);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview());

    const DocumentSnapshot before = window.document();
    const QString frameId = before.pages.first().frames.first().id;
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    view->setSelectedFrame(frameId);
    view->setFocus();
    QTest::keyClick(view, Qt::Key_Right);
    QTest::qWait(50);
    const double movedCx = window.document().pages.first().frames.first().cx;
    QVERIFY(movedCx > before.pages.first().frames.first().cx);

    auto *quality = window.findChild<QComboBox *>(QStringLiteral("qualityCombo"));
    auto *borderless = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(quality && borderless);
    quality->setCurrentIndex(quality->findText(QStringLiteral("Draft")));
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::Off)));

    QTest::keyClick(view, Qt::Key_Z, Qt::ControlModifier);
    QTRY_COMPARE(window.document().pages.first().frames.first().cx,
                 before.pages.first().frames.first().cx);
    QVERIFY(window.document().draftQuality);
    QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::Off);

    QTest::keyClick(view, Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    QTRY_COMPARE(window.document().pages.first().frames.first().cx, movedCx);
    QVERIFY(window.document().draftQuality);
    QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::Off);
}

void TestDailyFlow::projectRoundTripKeepsTheComposition()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview());

    const DocumentSnapshot original = window.document();
    const QString path = dir.filePath(QStringLiteral("daily.ppj"));
    ProjectStore store;
    QVERIFY(store.save(path, original, SaveMode::Normal).ok());
    const auto loaded = store.load(path);
    if (!loaded)
        QFAIL(qPrintable(loaded.error().message));
    QCOMPARE(loaded.value().document.pages.size(), original.pages.size());
    QCOMPARE(loaded.value().document.pages.first().frames.size(),
             original.pages.first().frames.size());
    QVERIFY(loaded.value().issues.isEmpty());
}

void TestDailyFlow::noTechnicalVocabularyOnTheDailySurface()
{
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const QStringList forbidden = {QStringLiteral("ICC"),    QStringLiteral("sRGB"),
                                   QStringLiteral("P3"),     QStringLiteral("DPI"),
                                   QStringLiteral("PPI"),    QStringLiteral("CUPS"),
                                   QStringLiteral("driver"), QStringLiteral("profil"),
                                   QStringLiteral("render"), QStringLiteral("PPD")};
    for (QWidget *widget : window.findChildren<QWidget *>()) {
        QString text = widget->property("text").toString() +
                       widget->property("windowTitle").toString() + widget->toolTip();
        if (auto *combo = qobject_cast<QComboBox *>(widget)) {
            for (int i = 0; i < combo->count(); ++i)
                text += combo->itemText(i);
        }
        for (const QString &word : forbidden) {
            const QRegularExpression expression(
                QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(word)),
                QRegularExpression::CaseInsensitiveOption);
            QVERIFY2(!text.contains(expression),
                     qPrintable(QStringLiteral("technical word '%1' on the daily surface: %2")
                                    .arg(word, text)));
        }
    }
}

void TestDailyFlow::smallWindowKeepsPrintVisible()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    MainWindow window;
    window.resize(640, 360);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview());

    QPushButton *printButton = nullptr;
    QPushButton *addButton = nullptr;
    for (QPushButton *button : window.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("Print"))
            printButton = button;
        if (button->objectName() == QStringLiteral("addButton"))
            addButton = button;
    }
    QVERIFY(printButton);
    QVERIFY(addButton);
    QVERIFY(printButton->isVisible());
    QVERIFY(addButton->isVisible());
    QVERIFY2(printButton->mapTo(&window, QPoint(0, 0)).y() < window.height(),
             "the print button must stay inside a 640 x 360 window");
    QVERIFY(!window.statusBar()->isVisible());
    QVERIFY2(
        window.minimumSizeHint().height() <= 360,
        qPrintable(QStringLiteral("minimum height %1").arg(window.minimumSizeHint().height())));
}

void TestDailyFlow::greyscalePreviewUsesNeutralColours()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview(15000));

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);

    QComboBox *colorCombo = nullptr;
    for (QComboBox *combo : window.findChildren<QComboBox *>()) {
        for (int i = 0; i < combo->count(); ++i) {
            if (combo->itemText(i) == QStringLiteral("Greyscale"))
                colorCombo = combo;
        }
    }
    QVERIFY(colorCombo);
    colorCombo->setCurrentIndex(1);
    QTest::qWait(150);
    const QImage composed = view->composedImage();
    QVERIFY(!composed.isNull());
    const QRgb centre = composed.pixel(composed.width() / 2, composed.height() / 2);
    QCOMPARE(qRed(centre), qGreen(centre));
    QCOMPARE(qGreen(centre), qBlue(centre));
}

void TestDailyFlow::pageCountAppearsOnThePrintButton()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview());

    QPushButton *addPage = nullptr;
    for (QPushButton *button : window.findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("New page"))
            addPage = button;
    }
    QVERIFY(addPage);
    addPage->click();
    QTest::qWait(200);

    QPushButton *print = nullptr;
    for (QPushButton *button : window.findChildren<QPushButton *>()) {
        if (button->text().contains(QStringLiteral("pages")))
            print = button;
    }
    QVERIFY(print);
    QCOMPARE(print->text(), QStringLiteral("Print 2 pages"));
}

void TestDailyFlow::pageStripStaysInPlaceWhenPageCountChanges_data()
{
    QTest::addColumn<QSize>("windowSize");
    QTest::newRow("regular") << QSize(900, 650);
    QTest::newRow("compact") << QSize(640, 360);
}

void TestDailyFlow::pageStripStaysInPlaceWhenPageCountChanges()
{
    QFETCH(QSize, windowSize);
    MainWindow window;
    window.resize(windowSize);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *panel = window.findChild<QWidget *>(QStringLiteral("pagesPanel"));
    QVERIFY(panel);
    auto *pages = panel->findChild<QListWidget *>(QStringLiteral("pageList"));
    QVERIFY(pages);

    const auto buttons = panel->findChildren<QPushButton *>();
    const auto findButton = [&buttons](const QString &text) -> QPushButton * {
        for (auto *button : buttons) {
            if (button->text() == text)
                return button;
        }
        return nullptr;
    };
    auto *add = findButton(QStringLiteral("New page"));
    auto *copy = findButton(QStringLiteral("Copy"));
    auto *remove = findButton(QStringLiteral("Delete"));
    auto *left = findButton(QStringLiteral("‹"));
    auto *right = findButton(QStringLiteral("›"));
    QVERIFY(add);
    QVERIFY(copy);
    QVERIFY(remove);
    QVERIFY(left);
    QVERIFY(right);
    QVERIFY(add->geometry().right() < copy->x());

    const auto multiPageButtons = {remove, left, right};
    const QPoint addPosition = add->mapTo(&window, QPoint());
    QVERIFY(pages->isVisible());
    QCOMPARE(pages->count(), 1);
    QCOMPARE(pages->currentRow(), 0);
    for (auto *button : multiPageButtons)
        QVERIFY(!button->isVisible());

    add->click();
    QApplication::processEvents();
    QCOMPARE(pages->count(), 2);
    QCOMPARE(pages->currentRow(), 1);
    QCOMPARE(add->mapTo(&window, QPoint()), addPosition);
    for (auto *button : multiPageButtons)
        QVERIFY(button->isVisible());
    QVERIFY(copy->geometry().right() < remove->x());
    QVERIFY(remove->geometry().right() < left->x());
    QVERIFY(left->geometry().right() < right->x());
    QVERIFY(remove->isEnabled());
    QVERIFY(left->isEnabled());
    QVERIFY(!right->isEnabled());

    pages->setCurrentRow(0);
    QVERIFY(!left->isEnabled());
    QVERIFY(right->isEnabled());
    pages->setCurrentRow(1);

    QCOMPARE(pages->contextMenuPolicy(), Qt::ActionsContextMenu);
    const auto moveActions = pages->actions();
    QCOMPARE(moveActions.size(), 2);
    QVERIFY(moveActions.at(0)->isEnabled());
    QVERIFY(!moveActions.at(1)->isEnabled());
    const QList<Page> pageOrder = window.document().pages;
    moveActions.at(0)->trigger();
    QCOMPARE(window.document().pages.first(), pageOrder.last());
    QCOMPARE(pages->currentRow(), 0);
    QVERIFY(!moveActions.at(0)->isEnabled());
    QVERIFY(moveActions.at(1)->isEnabled());
    moveActions.at(1)->trigger();
    QCOMPARE(window.document().pages, pageOrder);
    QCOMPARE(pages->currentRow(), 1);

    remove->click();
    QApplication::processEvents();
    QCOMPARE(pages->count(), 1);
    QCOMPARE(pages->currentRow(), 0);
    QCOMPARE(pages->currentItem()->text(), QStringLiteral("1"));
    QVERIFY(pages->isVisible());
    QCOMPARE(add->mapTo(&window, QPoint()), addPosition);
    for (auto *button : multiPageButtons)
        QVERIFY(!button->isVisible());
}

void TestDailyFlow::newPageKeepsPhotosOnTheirOwnPages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *view = window.findChild<PageView *>();
    auto *pageList = window.findChild<QListWidget *>(QStringLiteral("pageList"));
    QVERIFY(view);
    QVERIFY(pageList);
    const auto centreColour = [view] {
        const QImage raster = view->composedImage();
        return raster.isNull() ? QColor() : raster.pixelColor(raster.rect().center());
    };
    const auto canvasColour = [view] {
        const QRectF page = view->pageRect();
        const QPointF point(page.center().x(), page.top() + page.height() * 0.3);
        const QPixmap canvas = view->grab();
        return canvas.toImage().pixelColor((point * canvas.devicePixelRatio()).toPoint());
    };

    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos.mid(0, 1))));
    QVERIFY(window.waitForPreview(15000));
    const Page first = window.document().pages.first();
    const QColor firstColour = centreColour();
    QVERIFY(firstColour.isValid());
    QVERIFY(firstColour.red() > firstColour.blue());

    view->setComposeDelayForTest(100);
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage", Qt::DirectConnection));
    QCOMPARE(window.document().currentPage, 1);
    QCOMPARE(pageList->currentRow(), 1);
    QCOMPARE(window.document().pages.first(), first);
    QVERIFY(window.document().pages.at(1).frames.isEmpty());
    QCOMPARE(canvasColour(), QColor(Qt::white));
    QCOMPARE(centreColour(), QColor(Qt::white));

    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos.mid(2, 1))));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(window.document().pages.first(), first);
    const Page second = window.document().pages.at(1);
    QCOMPARE(second.frames.size(), 1);
    QCOMPARE(second.frames.first().sourcePath, photos.at(2));
    const QColor secondColour = centreColour();
    QVERIFY(secondColour.isValid());
    QVERIFY(secondColour.blue() > secondColour.red());

    QTest::mouseClick(pageList->viewport(), Qt::LeftButton, Qt::NoModifier,
                      pageList->visualItemRect(pageList->item(0)).center());
    QCOMPARE(window.document().currentPage, 0);
    QCOMPARE(pageList->currentRow(), 0);
    QCOMPARE(canvasColour(), QColor(Qt::white));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(centreColour(), firstColour);

    QTest::mouseClick(pageList->viewport(), Qt::LeftButton, Qt::NoModifier,
                      pageList->visualItemRect(pageList->item(1)).center());
    QCOMPARE(window.document().currentPage, 1);
    QCOMPARE(pageList->currentRow(), 1);
    QCOMPARE(canvasColour(), QColor(Qt::white));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(centreColour(), secondColour);

    auto *pagesPanel = window.findChild<QWidget *>(QStringLiteral("pagesPanel"));
    QVERIFY(pagesPanel);
    QPushButton *previous = nullptr;
    QPushButton *next = nullptr;
    for (auto *button : pagesPanel->findChildren<QPushButton *>()) {
        if (button->text() == QStringLiteral("‹"))
            previous = button;
        if (button->text() == QStringLiteral("›"))
            next = button;
    }
    QVERIFY(previous);
    QVERIFY(next);
    const QList<Page> pageOrder = window.document().pages;

    QTest::mouseClick(previous, Qt::LeftButton);
    QCOMPARE(window.document().currentPage, 0);
    QCOMPARE(window.document().pages, pageOrder);
    QCOMPARE(pageList->currentRow(), 0);
    QCOMPARE(canvasColour(), QColor(Qt::white));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(centreColour(), firstColour);

    QTest::mouseClick(next, Qt::LeftButton);
    QCOMPARE(window.document().currentPage, 1);
    QCOMPARE(window.document().pages, pageOrder);
    QCOMPARE(pageList->currentRow(), 1);
    QCOMPARE(canvasColour(), QColor(Qt::white));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(centreColour(), secondColour);

    QVERIFY(QMetaObject::invokeMethod(&window, "removePage", Qt::DirectConnection));
    QCOMPARE(window.document().pages.size(), 1);
    QCOMPARE(window.document().pages.first(), first);
    QCOMPARE(canvasColour(), QColor(Qt::white));
    QVERIFY(window.waitForPreview(15000));
    QCOMPARE(centreColour(), firstColour);
}

void TestDailyFlow::keyboardShortcutsCreateCopyAndDeletePages()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString photo = dir.filePath(QStringLiteral("photo.png"));
    QVERIFY(colourImage(QColor(190, 70, 60), 600, 400).save(photo));

    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto *view = window.findChild<PageView *>();
    auto *pageList = window.findChild<QListWidget *>(QStringLiteral("pageList"));
    QVERIFY(view);
    QVERIFY(pageList);

    view->setFocus();
    QTest::keyClick(view, Qt::Key_N, Qt::ControlModifier);
    QCOMPARE(window.document().pages.size(), 2);
    QCOMPARE(window.document().currentPage, 1);
    QVERIFY(window.document().pages.at(1).frames.isEmpty());

    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QVERIFY(window.waitForPreview(15000));
    const Page beforeCrop = window.document().pages.at(1);
    QCOMPARE(beforeCrop.frames.size(), 1);

    const QPoint centre = view->pageRect().center().toPoint();
    QTest::mouseDClick(view, Qt::LeftButton, Qt::NoModifier, centre);
    QVERIFY(view->cropMode());
    QWheelEvent wheel(centre, view->mapToGlobal(centre), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view, &wheel);
    QCOMPARE(window.document().pages.at(1), beforeCrop);

    QTest::keyClick(view, Qt::Key_C, Qt::ControlModifier | Qt::ShiftModifier);
    QCOMPARE(window.document().pages.size(), 3);
    QCOMPARE(window.document().currentPage, 2);
    const Page original = window.document().pages.at(1);
    const Page copy = window.document().pages.at(2);
    QVERIFY(original.frames.first().zoom > beforeCrop.frames.first().zoom);
    QVERIFY(copy.id != original.id);
    QCOMPARE(copy.frames.size(), 1);
    QCOMPARE(copy.frames.first().sourcePath, original.frames.first().sourcePath);
    QCOMPARE(copy.frames.first().zoom, original.frames.first().zoom);

    pageList->setFocus();
    QTest::keyPress(window.windowHandle(), Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(window.document().pages.size(), 2);
    QCOMPARE(window.document().currentPage, 1);
    QCOMPARE(window.document().pages.at(1), original);
    QTest::simulateEvent(window.windowHandle(), true, Qt::Key_D, Qt::ControlModifier,
                         QStringLiteral("d"), true, 1);
    QTest::keyRelease(window.windowHandle(), Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(window.document().pages.size(), 2);

    QTest::keyClick(pageList, Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(window.document().pages.size(), 1);
    const DocumentSnapshot singlePage = window.document();
    QTest::keyClick(pageList, Qt::Key_D, Qt::ControlModifier);
    QCOMPARE(window.document(), singlePage);
}

void TestDailyFlow::keyboardShortcutsNavigatePages()
{
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    auto *view = window.findChild<PageView *>();
    auto *pageList = window.findChild<QListWidget *>(QStringLiteral("pageList"));
    QVERIFY(view);
    QVERIFY(pageList);

    view->setFocus();
    QTest::keyClick(view, Qt::Key_N, Qt::ControlModifier);
    QTest::keyClick(view, Qt::Key_N, Qt::ControlModifier);
    const DocumentSnapshot before = window.document();
    QCOMPARE(before.pages.size(), 3);
    QCOMPARE(before.currentPage, 2);

    QTest::keyClick(view, Qt::Key_Right, Qt::ControlModifier);
    QCOMPARE(pageList->currentRow(), 2);
    QTest::keyClick(view, Qt::Key_Left, Qt::ControlModifier);
    QCOMPARE(pageList->currentRow(), 1);
    QTest::keyClick(view, Qt::Key_Left, Qt::ControlModifier);
    QCOMPARE(pageList->currentRow(), 0);
    QTest::keyClick(view, Qt::Key_Left, Qt::ControlModifier);
    QCOMPARE(pageList->currentRow(), 0);
    QTest::keyClick(view, Qt::Key_Right, Qt::ControlModifier);
    QCOMPARE(pageList->currentRow(), 1);
    QTest::keyClick(view, Qt::Key_Right, Qt::ControlModifier);
    QCOMPARE(window.document(), before);
    QCOMPARE(pageList->currentRow(), 2);
    QVERIFY(view->hasFocus());
}

void TestDailyFlow::pageStripScrollsHorizontally()
{
    MainWindow window;
    window.resize(900, 650);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *pages = window.findChild<QListWidget *>(QStringLiteral("pageList"));
    QVERIFY(pages);
    for (int i = 0; i < 25; ++i)
        QVERIFY(QMetaObject::invokeMethod(&window, "addPage", Qt::DirectConnection));

    QTRY_VERIFY(pages->horizontalScrollBar()->isVisible());
    QVERIFY(!pages->verticalScrollBar()->isVisible());
    QCOMPARE(pages->currentRow(), pages->count() - 1);
    const QRect viewport = pages->viewport()->rect();
    const QRect selected = pages->visualItemRect(pages->currentItem());
    QVERIFY(viewport.adjusted(-1, 0, 1, 0).contains(selected));

    pages->horizontalScrollBar()->setValue(0);
    QTest::mouseClick(pages->viewport(), Qt::LeftButton, Qt::NoModifier,
                      pages->visualItemRect(pages->item(0)).center());
    QCOMPARE(window.document().currentPage, 0);
}

void TestDailyFlow::selectionReadsStayValidAcrossSelections()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, photos)));
    QVERIFY(window.waitForPreview());

    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 3);

    QList<QDoubleSpinBox *> sizeSpins;
    for (QDoubleSpinBox *spin : window.findChildren<QDoubleSpinBox *>()) {
        if (spin->suffix() == QStringLiteral(" cm"))
            sizeSpins.append(spin);
    }
    QCOMPARE(sizeSpins.size(), 2);

    for (int round = 0; round < 2; ++round) {
        for (int row = 0; row < list->count(); ++row) {
            list->setCurrentRow(row);
            QTest::qWait(30);
            const DocumentSnapshot snapshot = window.document();
            const QString frameId = list->item(row)->data(Qt::UserRole).toString();
            const Frame *frame = findFrame(snapshot, frameId);
            QVERIFY(frame);
            QVERIFY(std::abs(sizeSpins.at(0)->value() - frame->width / 10.0) < 0.01);
            QVERIFY(std::abs(sizeSpins.at(1)->value() - frame->height / 10.0) < 0.01);
        }
    }
}

void TestDailyFlow::cachedSourceStaysValidAfterLaterLoads()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QStringList photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);

    ImageStore store;
    const auto loaded = store.load(photos.at(0), ImportPolicy{});
    QVERIFY(loaded);
    const QSize expectedSize = loaded.value().size();

    const std::optional<SourceImage> first = store.cached(photos.at(0));
    if (!first)
        QFAIL("Expected the imported photo in the cache");
    QCOMPARE(first->path, loaded.value().path);
    QCOMPARE(first->sha256, loaded.value().sha256);

    QVERIFY(store.load(photos.at(1), ImportPolicy{}));
    QVERIFY(store.load(photos.at(2), ImportPolicy{}));
    QCOMPARE(first->sha256, loaded.value().sha256);
    QCOMPARE(first->size(), expectedSize);

    store.clear();
    QVERIFY(!store.cached(photos.at(0)));
    QCOMPARE(first->sha256, loaded.value().sha256);
    QCOMPARE(first->size(), expectedSize);
}

void TestDailyFlow::digestIgnoresSignedZero()
{
    ColorRecipe positive;
    ColorRecipe negative;
    negative.tone.exposureEv = -0.0;
    QCOMPARE(negative.digest(), positive.digest());

    ColorRecipe tinyNegative;
    tinyNegative.tone.exposureEv = -1e-9;
    QCOMPARE(tinyNegative.digest(), positive.digest());

    ColorRecipe different;
    different.tone.exposureEv = -0.001;
    QVERIFY(different.digest() != positive.digest());
}

void TestDailyFlow::digestIsPinnedToAKnownRecipe()
{
    ColorRecipe recipe;
    recipe.autoEnhance = true;
    recipe.tone = PhotoTone{0.125, 0.25, -0.375};
    recipe.paperStrength = 0.5;
    recipe.grayscale = true;
    QCOMPARE(recipe.digest().toHex(),
             QByteArray("05938672d916cbc0da16139a1b77bffb939fef87670c7250266c8209e5972b5c"));
}

void TestDailyFlow::craftedRecipeStrengthIsClamped()
{
    ColorRecipe recipe;
    recipe.paperStrength = 20.0;
    recipe.tone.exposureEv = 99.0;
    recipe.tone.shadowLift = 9.0;
    const ColorRecipe safe = sanitiseRecipe(recipe);
    QCOMPARE(safe.paperStrength, kMaxPaperEv);
    QVERIFY(safe.tone.exposureEv <= 1.0);
    QVERIFY(safe.tone.shadowLift <= 0.5);

    recipe.paperStrength = -20.0;
    QCOMPARE(sanitiseRecipe(recipe).paperStrength, -kMaxPaperEv);

    recipe.paperStrength = std::numeric_limits<double>::quiet_NaN();
    QCOMPARE(sanitiseRecipe(recipe).paperStrength, 0.0);
}

void TestDailyFlow::brightnessSliderAndPipelineRangeAgree()
{
    QCOMPARE(sliderToBrightnessEv(kBrightnessSliderMin), kMinBrightnessEv);
    QCOMPARE(sliderToBrightnessEv(kBrightnessSliderMax), kMaxBrightnessEv);
    QCOMPARE(sliderToBrightnessEv(kBrightnessSliderNeutral), 0.0);

    for (int slider = kBrightnessSliderMin; slider <= kBrightnessSliderMax; ++slider)
        QCOMPARE(brightnessEvToSlider(sliderToBrightnessEv(slider)), slider);

    QCOMPARE(brightnessEvToSlider(kMaxBrightnessEv + 5.0), kBrightnessSliderMax);
    QCOMPARE(brightnessEvToSlider(kMinBrightnessEv - 5.0), kBrightnessSliderMin);
}

void TestDailyFlow::infiniteBrightnessSaturatesAtTheBounds()
{
    QCOMPARE(clampBrightnessEv(std::numeric_limits<double>::infinity()), kMaxBrightnessEv);
    QCOMPARE(clampBrightnessEv(-std::numeric_limits<double>::infinity()), kMinBrightnessEv);
    QCOMPARE(brightnessEvToSlider(std::numeric_limits<double>::infinity()), kBrightnessSliderMax);
    QCOMPARE(brightnessEvToSlider(-std::numeric_limits<double>::infinity()), kBrightnessSliderMin);

    QCOMPARE(clampBrightnessEv(std::numeric_limits<double>::quiet_NaN()), 0.0);

    Frame frame;
    frame.brightness = std::numeric_limits<double>::infinity();
    QCOMPARE(effectiveTone(frame).exposureEv, kMaxBrightnessEv);
}

void TestDailyFlow::craftedToneStaysInsideTheSaneRange()
{
    Frame crafted;
    crafted.autoTone = true;
    crafted.tone.exposureEv = 1.0e9;
    crafted.tone.shadowLift = 4.0;
    crafted.tone.highlightCompress = 3.0;
    const PhotoTone sane = effectiveTone(crafted);
    QCOMPARE(sane.exposureEv, kMaxToneExposureEv);
    QCOMPARE(sane.shadowLift, kMaxToneShadowLift);
    QCOMPARE(sane.highlightCompress, kMaxToneHighlightCompress);

    crafted.tone.exposureEv = -1.0e9;
    QCOMPARE(effectiveTone(crafted).exposureEv, kMinToneExposureEv);

    Frame poisoned;
    poisoned.autoTone = true;
    poisoned.tone =
        PhotoTone{std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity(),
                  std::numeric_limits<double>::quiet_NaN()};
    QCOMPARE(effectiveTone(poisoned), PhotoTone{});

    Frame combined;
    combined.autoTone = true;
    combined.tone.exposureEv = kMaxToneExposureEv;
    combined.brightness = kMaxBrightnessEv;
    QCOMPARE(effectiveTone(combined).exposureEv, kMaxToneExposureEv);

    Frame valid;
    valid.autoTone = true;
    valid.tone = PhotoTone{0.21, 0.09, 0.03};
    valid.brightness = 0.2;
    const PhotoTone untouched = effectiveTone(valid);
    QCOMPARE(untouched.exposureEv, 0.41);
    QCOMPARE(untouched.shadowLift, 0.09);
    QCOMPARE(untouched.highlightCompress, 0.03);
}

void TestDailyFlow::olderQtFollowsApplicationPalette()
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    QSKIP("Qt 6.5 and newer use the platform color scheme signal.");
#else
    const QByteArray originalOverride = qgetenv("PRINTYPO_THEME");
    const QPalette originalPalette = QApplication::palette();
    const auto restore = qScopeGuard([&] {
        if (originalOverride.isNull())
            qunsetenv("PRINTYPO_THEME");
        else
            qputenv("PRINTYPO_THEME", originalOverride);
        QApplication::setPalette(originalPalette);
    });
    qunsetenv("PRINTYPO_THEME");
    QPalette light = originalPalette;
    light.setColor(QPalette::Window, Qt::white);
    QApplication::setPalette(light);
    MainWindow window;
    window.show();
    const QString lightStyle = window.styleSheet();

    QPalette dark = light;
    dark.setColor(QPalette::Window, Qt::black);
    QApplication::setPalette(dark);
    QTRY_VERIFY(window.styleSheet() != lightStyle);
    QApplication::setPalette(light);
    QTRY_COMPARE(window.styleSheet(), lightStyle);
#endif
}

void TestDailyFlow::placePhotoOnPage_data()
{
    QTest::addColumn<bool>("fill");
    QTest::addColumn<double>("margin");
    QTest::addColumn<double>("rotation");
    QTest::newRow("fit-full-page") << false << 0.0 << 37.0;
    QTest::newRow("fit-with-margin") << false << 5.0 << 37.0;
    QTest::newRow("fill-with-margin") << true << 5.0 << 37.0;
    QTest::newRow("fill-sideways-with-margin") << true << 5.0 << 126.0;
}

void TestDailyFlow::placePhotoOnPage()
{
    QFETCH(bool, fill);
    QFETCH(double, margin);
    QFETCH(double, rotation);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QStringList photos = makePhotos(directory.path());
    QVERIFY(!photos.isEmpty());
    const QStringList one{photos.first()};
    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, one)));
    QVERIFY(window.waitForPreview(10000));

    auto *angle = window.findChild<QDoubleSpinBox *>(QStringLiteral("angleSpin"));
    QVERIFY(angle);
    angle->setValue(rotation);
    QVERIFY(QMetaObject::invokeMethod(angle, "editingFinished", Qt::DirectConnection));
    const Frame before = window.document().pages.first().frames.first();
    QCOMPARE(before.angleDeg, rotation);
    auto *marginSpin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
    QVERIFY(marginSpin && marginSpin->isEnabled());
    const QString buttonName = fill ? QStringLiteral("fillButton") : QStringLiteral("fitButton");
    auto *button = window.findChild<QPushButton *>(buttonName);
    QVERIFY(button && button->isVisible() && button->isEnabled());
    button->click();
    const Frame withoutMargin = window.document().pages.first().frames.first();
    marginSpin->setValue(margin);

    const Page page = window.document().pages.first();
    const Frame fitted = page.frames.first();
    const QSize pixels(600, 400);
    const QRectF sourceRect{QPointF(), QSizeF(pixels)};
    const QRectF inset =
        QRectF(QPointF(), sheetSizeMm(page)).adjusted(margin, margin, -margin, -margin);
    QCOMPARE(normalizedImageRotationDeg(fitted.angleDeg + fitted.imageRotationDeg), rotation);
    QCOMPARE(fitted.fit, fill ? FitMode::Fill : FitMode::Full);
    if (fill) {
        QTransform frameToPage;
        frameToPage.translate(fitted.cx, fitted.cy);
        frameToPage.rotate(fitted.angleDeg);
        const QRectF frameRect(-fitted.width / 2.0, -fitted.height / 2.0, fitted.width,
                               fitted.height);
        QCOMPARE(frameToPage.mapRect(frameRect), inset);
        const QTransform toImage = LayoutEngine::pageToImage(fitted, pixels);
        const QRectF crop = toImage.mapRect(inset);
        QVERIFY(sourceRect.adjusted(-0.001, -0.001, 0.001, 0.001).contains(crop));
        QVERIFY(std::abs(crop.width() - pixels.width()) < 0.001 ||
                std::abs(crop.height() - pixels.height()) < 0.001);

        ImageStore store;
        const auto rendered = PageRenderer(store).renderPage(window.document(), 0, 127.0);
        QVERIFY2(rendered, rendered ? "" : qPrintable(rendered.error().message));
        const QImage &raster = rendered.value();
        const int border = qRound(margin * 5.0);
        const int middleX = raster.width() / 2;
        const int middleY = raster.height() / 2;
        QCOMPARE(raster.pixel(border - 2, middleY), qRgb(255, 255, 255));
        QCOMPARE(raster.pixel(middleX, border - 2), qRgb(255, 255, 255));
        QVERIFY(raster.pixel(border + 2, middleY) != qRgb(255, 255, 255));
        QVERIFY(raster.pixel(middleX, border + 2) != qRgb(255, 255, 255));
    } else {
        const QRectF image = LayoutEngine::imageToPage(fitted, pixels).mapRect(sourceRect);
        QVERIFY(inset.adjusted(-0.001, -0.001, 0.001, 0.001).contains(image));
        QVERIFY(std::abs(image.width() - inset.width()) < 0.001 ||
                std::abs(image.height() - inset.height()) < 0.001);
        QVERIFY(QLineF(image.center(), inset.center()).length() < 0.001);
    }
    window.undoStackForTest()->undo();
    if (margin > 0) {
        QCOMPARE(window.document().pages.first().frames.first(), withoutMargin);
        window.undoStackForTest()->undo();
    }
    QCOMPARE(window.document().pages.first().frames.first(), before);
}

void TestDailyFlow::cropWithoutResizingKeepsGridScale()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString photo = makePhotos(directory.path()).value(1);
    QVERIFY(!photo.isEmpty());
    MainWindow window;
    openOnPhotoPaper(window, photo);
    const auto original = window.document();
    QCOMPARE(sheetSizeMm(original.pages.first()), QSizeF(100, 150));
    auto *margin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    auto *fit = window.findChild<QPushButton *>(QStringLiteral("fitButton"));
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropWithoutResizingButton"));
    auto *hint = window.findChild<QLabel *>(QStringLiteral("photoFitHint"));
    QVERIFY(margin && fill && fit);
    QVERIFY(crop && crop->isVisible() && crop->isEnabled());
    for (const auto *button : {fit, fill, crop})
        QVERIFY2(!button->icon().isNull(), qPrintable(button->objectName()));
    QVERIFY(hint);
    margin->setValue(10.0);
    fill->click();
    const auto filled = window.document();
    QVERIFY(hint->isVisible());
    const QString fillHint = hint->text();
    crop->click();
    QVERIFY(crop->isChecked());
    const QString cropHint = hint->text();
    QVERIFY(!cropHint.isEmpty() && cropHint != fillHint);
    const QSize pixels(400, 600);
    for (double inset : {10.0, 5.0, 0.0, 10.0}) {
        margin->setValue(inset);
        const Frame frame = window.document().pages.first().frames.first();
        QCOMPARE(PhotoItem::frameQuadMm(frame).boundingRect(),
                 QRectF(inset, inset, 100 - 2 * inset, 150 - 2 * inset));
        const auto image = LayoutEngine::imageToPage(frame, pixels);
        QCOMPARE(image.mapRect(QRectF(40, 40, 320, 520)), QRectF(10, 10, 80, 130));
        QCOMPARE(image.mapRect(QRectF(100, 100, 200, 400)), QRectF(25, 25, 50, 100));
    }
    const auto cropped = window.document();
    QCOMPARE(cropped.printOptions, original.printOptions);
    QCOMPARE(cropped.pages.first().paper, original.pages.first().paper);
    QCOMPARE(cropped.pages.first().borderlessOverride, original.pages.first().borderlessOverride);
    const auto saved = ProjectStore::serialize(cropped, QDir(directory.path()));
    const auto restored = ProjectStore::deserialize(saved);
    QVERIFY(restored);
    const Frame reopened = restored->pages.first().frames.first();
    QCOMPARE(reopened.fit, FitMode::Crop);
    QCOMPARE(LayoutEngine::imageSizeMm(reopened, pixels), QSizeF(100, 150));
    fit->click();
    QVERIFY(!crop->isChecked());
    QVERIFY(hint->text() != cropHint && hint->text() != fillHint);
    QCOMPARE(window.document().pages.first().frames.first().height, 120.0);
    window.undoStackForTest()->undo();
    QVERIFY(crop->isChecked());
    QCOMPARE(hint->text(), cropHint);
    fill->click();
    QCOMPARE(window.document(), filled);
}

void TestDailyFlow::photoLayerControlsFollowTheSelection()
{
    QTemporaryDir directory;
    const auto photos = makePhotos(directory.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    openOnPhotoPaper(window, photos.first());
    auto *forward = window.findChild<QPushButton *>(QStringLiteral("forwardButton"));
    auto *backward = window.findChild<QPushButton *>(QStringLiteral("backwardButton"));
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
    QVERIFY(forward && backward && crop);
    QVERIFY(forward->isHidden() && backward->isHidden());

    window.addDroppedFiles({photos.last()});
    QVERIFY(window.waitForPreview());
    const auto before = window.document();
    QCOMPARE(before.pages.first().frames.size(), 2);
    QVERIFY(forward->isVisible() && backward->isVisible());
    QVERIFY(!forward->isEnabled() && backward->isEnabled());
    crop->click();
    QVERIFY(!forward->isEnabled() && !backward->isEnabled());
    crop->click();
    backward->click();
    QVERIFY(forward->isEnabled() && !backward->isEnabled());
    QCOMPARE(window.document().pages.first().frames.first(), before.pages.first().frames.last());
    forward->click();
    QCOMPARE(window.document(), before);
}

void TestDailyFlow::fillWarningMatchesTheInset_data()
{
    QTest::addColumn<QSize>("pixels");
    QTest::addColumn<QString>("warning");
    QTest::newRow("portrait-grid")
        << QSize(2000, 3000) << QStringLiteral("Photo cropped on the left and right.");
    QTest::newRow("landscape-grid")
        << QSize(3000, 2000) << QStringLiteral("Photo cropped at the top and bottom.");
    QTest::newRow("matches-inset") << QSize(800, 1300) << QString();
}

void TestDailyFlow::fillWarningMatchesTheInset()
{
    QFETCH(QSize, pixels);
    QFETCH(QString, warning);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString photo = directory.filePath(QStringLiteral("grid.png"));
    QVERIFY(colourImage(Qt::darkBlue, pixels.width(), pixels.height()).save(photo));
    MainWindow window;
    openOnPhotoPaper(window, photo);
    auto *margin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    auto *label = window.findChild<QLabel *>(QStringLiteral("overflowLabel"));
    auto *restore = window.findChild<QPushButton *>(QStringLiteral("fitPageButton"));
    QVERIFY(margin && fill && label && restore);
    margin->setValue(10.0);
    fill->click();
    QVERIFY(window.waitForPreview(10000));
    QCOMPARE(label->isVisible(), !warning.isEmpty());
    QCOMPARE(restore->isVisible(), !warning.isEmpty());
    if (!warning.isEmpty()) {
        QCOMPARE(label->text(), warning);
        margin->setValue(0.0);
        QVERIFY(!label->isVisible() && !restore->isVisible());
    }
}

void TestDailyFlow::overflowFitMatchesSidebarAfterPaperChange_data()
{
    QTest::addColumn<double>("pageMargin");
    QTest::newRow("default-margin") << 0.0;
    QTest::newRow("five-mm-margin") << 5.0;
}

void TestDailyFlow::overflowFitMatchesSidebarAfterPaperChange()
{
    QFETCH(double, pageMargin);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QStringList photos = makePhotos(directory.path());
    QVERIFY(!photos.isEmpty());

    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(window.waitForPreview(10000));
    QCOMPARE(window.document().pages.first().paper.name, QStringLiteral("A4"));

    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    auto *sidebarFit = window.findChild<QPushButton *>(QStringLiteral("fitButton"));
    auto *overflowFit = window.findChild<QPushButton *>(QStringLiteral("fitPageButton"));
    auto *margin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
    auto *view = window.findChild<PageView *>();
    QVERIFY(fill && sidebarFit && overflowFit && margin && view);
    QVERIFY(fill->isEnabled());
    margin->setValue(pageMargin);
    window.resize(window.minimumSizeHint().width(), window.height());
    QCoreApplication::processEvents();
    const QRect canvasBeforeWarning = view->geometry();
    auto *bar = window.findChild<QWidget *>(QStringLiteral("printBar"));
    auto *warning = window.findChild<QLabel *>(QStringLiteral("overflowLabel"));
    auto *status = window.findChild<QLabel *>(QStringLiteral("statusMessage"));
    QVERIFY(bar && warning && status);
    QVERIFY(bar->isAncestorOf(warning) && bar->isAncestorOf(overflowFit));
    QVERIFY(!warning->isVisible());
    const QRect toolbarBeforeWarning = bar->geometry();
    const QSize minimumBeforeWarning = window.minimumSizeHint();

    fill->click();
    const Page filledA4 = window.document().pages.first();
    window.resize(1920, window.height());
    QCoreApplication::processEvents();
    QVERIFY(overflowFit->isVisible());
    QVERIFY(!status->isVisible());
    QCOMPARE(overflowFit->width(), overflowFit->sizeHint().width());

    window.resize(minimumBeforeWarning.width(), window.height());
    window.statusBar()->showMessage(QStringLiteral("PDF saved: photo.pdf"));
    QCoreApplication::processEvents();
    QVERIFY(warning->isVisible() && status->isVisible());
    QVERIFY(overflowFit->isVisible() && overflowFit->isEnabled());
    QVERIFY(warning->width() >= warning->minimumSizeHint().width());
    const QRect fitInToolbar(overflowFit->mapTo(bar, QPoint()), overflowFit->size());
    QVERIFY(bar->rect().contains(fitInToolbar));
    QCOMPARE(window.minimumSizeHint(), minimumBeforeWarning);
    QCOMPARE(view->geometry(), canvasBeforeWarning);
    QCOMPARE(bar->geometry(), toolbarBeforeWarning);

    QTest::mouseClick(overflowFit, Qt::LeftButton);
    QCoreApplication::processEvents();
    QCOMPARE(window.document().pages.first().frames.first().fit, FitMode::Full);
    QVERIFY(!warning->isVisible() && !overflowFit->isVisible());
    QCOMPARE(view->geometry(), canvasBeforeWarning);
    QCOMPARE(bar->geometry(), toolbarBeforeWarning);
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.first(), filledA4);
    QVERIFY(warning->isVisible());

    const QString photoPaper = QStringLiteral("10 × 15 cm");
    QComboBox *paper = nullptr;
    for (QComboBox *combo : window.findChildren<QComboBox *>()) {
        if (combo->findData(photoPaper) >= 0) {
            paper = combo;
            break;
        }
    }
    QVERIFY(paper);
    paper->setCurrentIndex(paper->findData(photoPaper));
    const Page before = window.document().pages.first();
    QCOMPARE(before.paper.name, photoPaper);
    QCOMPARE(before.frames.first().fit, FitMode::Fill);
    QVERIFY(overflowFit->isVisible());

    sidebarFit->click();
    const Frame expected = window.document().pages.first().frames.first();
    QCOMPARE(expected.fit, FitMode::Full);
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.first(), before);

    QTest::keyClick(view, Qt::Key_Escape);
    QVERIFY(view->selectedFrame().isEmpty());
    QVERIFY(!sidebarFit->isEnabled());
    QVERIFY(overflowFit->isVisible() && overflowFit->isEnabled());
    overflowFit->click();

    const Frame actual = window.document().pages.first().frames.first();
    QCOMPARE(actual.fit, FitMode::Full);
    QCOMPARE(actual, expected);
    QVERIFY(!overflowFit->isVisible());
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.first(), before);
}

void TestDailyFlow::fillMatchingPaperKeepsTheWholePhotoVisible()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString photo = directory.filePath(QStringLiteral("a4.png"));
    QVERIFY(colourImage(Qt::darkBlue, 210, 297).save(photo));

    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photo})));
    QVERIFY(window.waitForPreview(10000));

    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    auto *warning = window.findChild<QLabel *>(QStringLiteral("overflowLabel"));
    QVERIFY(fill && fill->isEnabled() && warning);
    fill->click();
    QCOMPARE(window.document().pages.first().frames.first().fit, FitMode::Fill);
    QVERIFY(!warning->isVisible());
}

void TestDailyFlow::typedDimensionsKeepThePhotoFillingItsFrame_data()
{
    QTest::addColumn<bool>("rotated");
    QTest::addColumn<QLocale>("locale");
    const QLocale ukrainian(QLocale::Ukrainian, QLocale::Ukraine);
    QTest::newRow("rotated-dot") << true << QLocale::c();
    QTest::newRow("panned-dot") << false << QLocale::c();
    QTest::newRow("rotated-comma") << true << ukrainian;
    QTest::newRow("panned-comma") << false << ukrainian;
}

void TestDailyFlow::typedDimensionsKeepThePhotoFillingItsFrame()
{
    QFETCH(bool, rotated);
    QFETCH(QLocale, locale);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("photo.png"));
    QVERIFY(colourImage(QColor(180, 36, 80), 800, 400).save(path));

    MainWindow window;
    window.resize(1280, 900);
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{path})));
    QVERIFY(window.waitForPreview(10000));
    auto *view = window.findChild<PageView *>();
    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    auto *scroll = window.findChild<QScrollArea *>(QStringLiteral("photoScroll"));
    QVERIFY(view && fill && scroll);

    const auto enter = [&window, scroll, &locale](const QString &name, double value) {
        auto *field = window.findChild<QDoubleSpinBox *>(name);
        QVERIFY(field);
        field->setLocale(locale);
        scroll->ensureWidgetVisible(field);
        field->setFocus();
        field->selectAll();
        QTest::keyClicks(field, locale.toString(value, 'f', field->decimals()));
        QTest::keyClick(field, Qt::Key_Return);
    };
    if (rotated)
        enter(QStringLiteral("angleSpin"), 35.0);
    scroll->ensureWidgetVisible(fill);
    QTest::mouseClick(fill, Qt::LeftButton);
    if (!rotated) {
        auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
        QVERIFY(crop);
        QTest::mouseClick(crop, Qt::LeftButton);
        const QPoint start = view->pageRect().center().toPoint();
        const QPoint end = start + QPoint(150, 0);
        QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(view, end);
        QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, end);
        QTest::keyClick(view, Qt::Key_Escape);
        QVERIFY(std::abs(window.document().pages.first().frames.first().cropCenter.x() - 0.5) >
                0.02);
    }

    enter(QStringLiteral("widthSpin"), 10.0);
    enter(QStringLiteral("heightSpin"), 5.0);
    const auto document = window.document();
    const Frame frame = document.pages.first().frames.first();
    QCOMPARE(frame.fit, FitMode::Fill);
    QCOMPARE(frame.width, 100.0);
    QCOMPARE(frame.height, 50.0);
    QCOMPARE(frame.imageRotationDeg, rotated ? 35.0 : 0.0);

    ImageStore store;
    const auto result = PageRenderer(store).renderPage(document, 0, 127.0);
    QVERIFY(result);
    const QImage &printed = result.value();
    for (double x : {frame.cx - 49.0, frame.cx + 49.0}) {
        for (double y : {frame.cy - 24.0, frame.cy + 24.0}) {
            const QColor pixel = printed.pixelColor(qRound(x * 5.0), qRound(y * 5.0));
            QVERIFY2(pixel.green() < 100, "Fill left blank paper inside the resized frame");
        }
    }
}

void TestDailyFlow::buttonLabelsAndMenuIconsAreVisible_data()
{
    QTest::addColumn<QFont>("font");
    QTest::newRow("default") << QApplication::font();
    QTest::newRow("dejavu") << QFont(QStringLiteral("DejaVu Sans"), 9);
}

void TestDailyFlow::buttonLabelsAndMenuIconsAreVisible()
{
    QFETCH(QFont, font);
    const QFont originalFont = QApplication::font();
    const auto restore = qScopeGuard([&] { QApplication::setFont(originalFont); });
    font.setPointSizeF(font.pointSizeF() * 1.35);
    QApplication::setFont(font);
    MainWindow window;
    window.resize(900, 600);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    QVERIFY(orientation && orientation->isVisible());
    for (const char *name : {"recheckPrinterButton", "customPaperButton", "printSettingsButton"}) {
        const auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
        QVERIFY2(button, name);
        QCOMPARE(button->height(), orientation->height());
    }

    for (const char *name : {"recheckPrinterButton", "customPaperButton", "printSettingsButton",
                             "addButton", "templatesButton", "savePdfButton", "printButton"}) {
        auto *button = window.findChild<QPushButton *>(QString::fromLatin1(name));
        QVERIFY2(button && button->isVisible(), name);
        QStyleOptionButton option;
        option.initFrom(button);
        option.text = button->text();
        option.icon = button->icon();
        option.iconSize = button->iconSize();
        const QRect contents =
            button->style()->subElementRect(QStyle::SE_PushButtonContents, &option, button);
        const int iconWidth = option.icon.isNull() ? 0 : option.iconSize.width();
        const int iconHeight = option.icon.isNull() ? 0 : option.iconSize.height();
        const int labelHeight = option.text.isEmpty() ? 0 : button->fontMetrics().height();
        const int spacing = iconWidth && !option.text.isEmpty() ? 4 : 0;
        QVERIFY2(contents.width() >=
                     button->fontMetrics().horizontalAdvance(option.text) + iconWidth + spacing,
                 name);
        QVERIFY2(contents.height() >= std::max(labelHeight, iconHeight), name);
    }

    for (QAction *heading : window.menuBar()->actions()) {
        QMenu *menu = heading->menu();
        QVERIFY(menu);
        if (menu->objectName() == QLatin1String("languageMenu")) {
            QVERIFY(!heading->text().isEmpty());
            continue;
        }
        for (QAction *action : menu->actions()) {
            if (action->isSeparator() || action->menu())
                continue;
            QVERIFY2(action->isIconVisibleInMenu() && !action->icon().isNull(),
                     qPrintable(action->text()));
            if (menu->objectName() == QStringLiteral("fileMenu"))
                QVERIFY2(!action->text().endsWith(QChar(0x2026)), qPrintable(action->text()));
        }
    }
}

void TestDailyFlow::menuHoverFollowsTheActiveRow()
{
    MainWindow window;
    window.show();
    auto *menu = window.findChild<QMenu *>(QStringLiteral("fileMenu"));
    QVERIFY(menu);
    menu->popup(window.mapToGlobal(QPoint(5, 40)));
    QTRY_VERIFY(menu->isVisible());

    QAction *first = menu->actions().first();
    menu->setActiveAction(nullptr);
    const QRect row = menu->actionGeometry(first);
    const QPoint sample(row.right() - 5, row.center().y());
    const QColor normal = menu->grab().toImage().pixelColor(sample);

    QTest::mouseMove(menu, row.center());
    QTRY_COMPARE(menu->activeAction(), first);
    QVERIFY(menu->grab().toImage().pixelColor(sample) != normal);

    QTest::keyClick(menu, Qt::Key_Down);
    QTRY_VERIFY(menu->activeAction() && menu->activeAction() != first);
    QCOMPARE(menu->grab().toImage().pixelColor(sample), normal);
}

void TestDailyFlow::primaryButtonReturnsToItsOriginalAppearance()
{
    const QByteArray oldTheme = qgetenv("PRINTYPO_THEME");
    const bool hadTheme = qEnvironmentVariableIsSet("PRINTYPO_THEME");
    const QPalette originalPalette = QApplication::palette();
    const auto restore = qScopeGuard([&] {
        if (hadTheme)
            qputenv("PRINTYPO_THEME", oldTheme);
        else
            qunsetenv("PRINTYPO_THEME");
        QApplication::setPalette(originalPalette);
    });

    for (const QByteArray &theme : {QByteArray("light"), QByteArray("dark")}) {
        qputenv("PRINTYPO_THEME", theme);
        MainWindow window;
        window.show();
        auto *button = window.findChild<QPushButton *>(QStringLiteral("addButton"));
        auto *templates = window.findChild<QPushButton *>(QStringLiteral("templatesButton"));
        QVERIFY(button);
        QVERIFY(templates);
        QTest::mouseMove(&window, QPoint(300, 30));
        QTest::qWait(50);
        const QImage normal = button->grab().toImage();
        const QPoint sample(button->width() / 2, 6);
        const QPoint templateSample(templates->width() / 2, 6);
        QCOMPARE(templates->grab().toImage().pixelColor(templateSample), normal.pixelColor(sample));
        QTest::mouseMove(button, button->rect().center());
        QTest::qWait(50);
        const QImage hovered = button->grab().toImage();
        QVERIFY(normal.pixelColor(sample) != hovered.pixelColor(sample));
        QTest::mouseMove(&window, QPoint(300, 30));
        QTest::qWait(50);
        QCOMPARE(button->grab().toImage(), normal);
    }
}

void TestDailyFlow::toolbarNoticesKeepCanvasSize()
{
    MainWindow window;
    window.show();
    auto *bar = window.findChild<QWidget *>(QStringLiteral("printBar"));
    auto *message = window.findChild<QLabel *>(QStringLiteral("statusMessage"));
    auto *view = window.findChild<PageView *>();
    auto *recheck = window.findChild<QPushButton *>(QStringLiteral("recheckPrinterButton"));
    QVERIFY(bar && message && view && recheck);
    QVERIFY(bar->isAncestorOf(message));
    QVERIFY(recheck->isVisible() && !recheck->icon().isNull());
    QVERIFY(!bar->isAncestorOf(recheck));

    for (const int width : {1920, window.minimumSizeHint().width()}) {
        window.resize(width, 900);
        QCoreApplication::processEvents();
        const QRect canvasBeforeMessage = view->geometry();
        const QRect toolbarBeforeMessage = bar->geometry();
        const QSize minimumBeforeMessage = window.minimumSizeHint();
        QVERIFY(!message->isVisible());

        const QString text =
            QStringLiteral("PDF saved: ") + QString(500, QLatin1Char('a')) + QStringLiteral(".pdf");
        window.statusBar()->showMessage(text);
        QCoreApplication::processEvents();
        QVERIFY(message->isVisible());
        QCOMPARE(message->text(), text);
        QVERIFY(message->toolTip().contains(text));
        QVERIFY(message->width() > 0);
        QCOMPARE(window.minimumSizeHint(), minimumBeforeMessage);
        QCOMPARE(view->geometry(), canvasBeforeMessage);
        QCOMPARE(bar->geometry(), toolbarBeforeMessage);

        window.statusBar()->clearMessage();
        QCoreApplication::processEvents();
        QVERIFY(!message->isVisible());
        QCOMPARE(view->geometry(), canvasBeforeMessage);
        QCOMPARE(bar->geometry(), toolbarBeforeMessage);
    }
}

void TestDailyFlow::printSettingsApplyWhenClosed()
{
    MainWindow window;
    window.resize(900, 600);
    window.show();
    auto *button = window.findChild<QPushButton *>(QStringLiteral("printSettingsButton"));
    auto *dialog = window.findChild<QDialog *>(QStringLiteral("printSettingsDialog"));
    QVERIFY(button && button->isVisible());
    QVERIFY(dialog && !dialog->isVisible());
    QTest::mouseClick(button, Qt::LeftButton);
    QTRY_VERIFY(dialog->isVisible());

    auto *media = dialog->findChild<QComboBox *>(QStringLiteral("mediaType"));
    auto *borderless = dialog->findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    auto *quality = dialog->findChild<QComboBox *>(QStringLiteral("qualityCombo"));
    auto *colour = dialog->findChild<QComboBox *>(QStringLiteral("colorCombo"));
    QVERIFY(media && media->isVisible() && !media->isEnabled());
    QVERIFY(borderless && borderless->isVisible());
    QVERIFY(quality && quality->isVisible());
    QVERIFY(colour && colour->isVisible());
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::Off)));
    quality->setCurrentIndex(quality->findText(QStringLiteral("Normal")));
    QVERIFY(!window.document().fineQuality);
    quality->setCurrentIndex(quality->findText(QStringLiteral("Best")));
    QVERIFY(window.document().fineQuality);
    quality->setCurrentIndex(quality->findText(QStringLiteral("Draft")));
    colour->setCurrentIndex(colour->findData(true));
    auto *buttons = dialog->findChild<QDialogButtonBox *>();
    QVERIFY(buttons && buttons->button(QDialogButtonBox::Close));
    QTest::mouseClick(buttons->button(QDialogButtonBox::Close), Qt::LeftButton);
    QTRY_VERIFY(!dialog->isVisible());

    const auto document = window.document();
    QCOMPARE(document.pages.first().borderlessOverride, BorderlessOverride::Off);
    QVERIFY(document.draftQuality);
    QVERIFY(document.recipe.grayscale);
    QVERIFY(!window.undoStackForTest()->canUndo());

    auto *copies = window.findChild<QSpinBox *>(QStringLiteral("printCopies"));
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    QVERIFY(copies && orientation);
    copies->setValue(3);
    orientation->setCurrentText(QStringLiteral("Automatic"));
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString path = directory.filePath(QStringLiteral("print-settings.ppj"));
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Qt::DirectConnection,
                                      Q_ARG(QString, path)));
    const auto loaded = ProjectStore{}.load(path);
    QVERIFY(loaded);
    QVERIFY(loaded->document.printOptions);
    QCOMPARE(loaded->document.printOptions->copies, 3);
    QVERIFY(loaded->document.printOptions->automaticOrientation);

    MainWindow reopened;
    QVERIFY(QMetaObject::invokeMethod(&reopened, "applyLoadedProject", Qt::DirectConnection,
                                      Q_ARG(pp::LoadedProject, loaded.value())));
    QCOMPARE(reopened.findChild<QSpinBox *>(QStringLiteral("printCopies"))->value(), 3);
    QCOMPARE(reopened.findChild<QComboBox *>(QStringLiteral("pageOrientation"))->currentText(),
             QStringLiteral("Automatic"));
    QVERIFY(reopened.document().draftQuality);
    QVERIFY(reopened.document().recipe.grayscale);
    QCOMPARE(reopened.document().pages.first().borderlessOverride, BorderlessOverride::Off);
}

void TestDailyFlow::relinkRepairsDuplicatesTogether()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QCOMPARE(photos.size(), 3);
    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(QMetaObject::invokeMethod(&window, "duplicatePage"));
    const QString path = dir.filePath(QStringLiteral("copies.ppj"));
    QVERIFY(ProjectStore{}.save(path, window.document(), SaveMode::Normal));
    const QString moved = dir.filePath(QStringLiteral("moved.png"));
    QVERIFY(QFile::rename(photos.first(), moved));
    const auto loaded = ProjectStore{}.load(path);
    QVERIFY(loaded);
    QCOMPARE(loaded->issues.size(), 2);

    MainWindow reopened;
    reopened.show();
    int prompts = 0;
    QTimer timer;
    connect(&timer, &QTimer::timeout, &reopened, [&] {
        auto *dialog = QApplication::activeModalWidget();
        if (auto *box = qobject_cast<QMessageBox *>(dialog)) {
            ++prompts;
            for (auto *button : box->buttons()) {
                if (button->text() == QStringLiteral("Find the photo")) {
                    button->click();
                    return;
                }
            }
            box->reject();
        } else if (auto *picker = qobject_cast<QFileDialog *>(dialog)) {
            picker->findChild<QLineEdit *>(QStringLiteral("fileNameEdit"))->setText(moved);
            QMetaObject::invokeMethod(picker, "accept", Qt::QueuedConnection);
        }
    });
    timer.start(20);
    QVERIFY(QMetaObject::invokeMethod(&reopened, "applyLoadedProject",
                                      Q_ARG(pp::LoadedProject, loaded.value())));
    timer.stop();
    QCOMPARE(prompts, 1);
    QCOMPARE(reopened.document().currentPage, loaded->document.currentPage);
    for (const auto &page : reopened.document().pages)
        QCOMPARE(page.frames.first().sourcePath, moved);
    reopened.undoStackForTest()->undo();
    QCOMPARE(reopened.document(), loaded->document);
}

void TestDailyFlow::unusedThumbnailsFinishLoading()
{
    QTemporaryDir dir;
    MainWindow window;
    window.show();
    LoadedProject loaded;
    loaded.document = window.document();
    auto &page = loaded.document.pages.first();
    const auto image = colourImage(Qt::red, 120, 80);
    for (int i = 0; i < 28; ++i) {
        const QString path = dir.filePath(QStringLiteral("%1.png").arg(i));
        QVERIFY(image.save(path));
        page.unusedPhotos.append({path, fileSha256(path)});
    }
    QVERIFY(
        QMetaObject::invokeMethod(&window, "applyLoadedProject", Q_ARG(pp::LoadedProject, loaded)));
    auto *list = window.findChild<PhotoListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 28);
    QTRY_VERIFY(!list->item(27)->icon().isNull());
    for (int i = 0; i < list->count(); ++i)
        QVERIFY(!list->item(i)->icon().isNull());
}

void TestDailyFlow::projectNamesAndReopenedThumbnail()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QStringList photos = makePhotos(directory.path());
    QCOMPARE(photos.size(), 3);

    const auto useFileDialog = [](MainWindow &window, const char *action,
                                  const QString &path = {}) {
        QString suggestedName;
        QTimer timer;
        timer.setSingleShot(true);
        QObject::connect(&timer, &QTimer::timeout, &window, [&] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            suggestedName = QFileInfo(dialog->selectedFiles().value(0)).fileName();
            if (path.isEmpty()) {
                dialog->reject();
            } else {
                dialog->selectFile(path);
                QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
            }
        });
        timer.start(0);
        QMetaObject::invokeMethod(&window, action, Qt::DirectConnection);
        return suggestedName;
    };

    MainWindow window;
    window.show();
    QCOMPARE(window.windowTitle(), QStringLiteral("Printypo"));
    QCOMPARE(useFileDialog(window, "saveProjectAs"), QStringLiteral("Untitled.ppj"));
    QCOMPARE(useFileDialog(window, "savePdfAll"), QStringLiteral("Untitled.pdf"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QCOMPARE(window.windowTitle(), QStringLiteral("Untitled *"));
    QCOMPARE(useFileDialog(window, "savePdfAll"), QStringLiteral("photo-1.pdf"));

    const QString project = directory.filePath(QStringLiteral("demo.ppj"));
    QCOMPARE(useFileDialog(window, "saveProjectAs", project), QStringLiteral("photo-1.ppj"));
    QVERIFY(QFile::exists(project));
    QCOMPARE(window.windowTitle(), QStringLiteral("demo"));
    QCOMPARE(useFileDialog(window, "saveProjectAs"), QStringLiteral("demo.ppj"));
    QCOMPARE(useFileDialog(window, "savePortableCopy"), QStringLiteral("demo-portable.ppj"));
    QCOMPARE(useFileDialog(window, "savePdfAll"), QStringLiteral("demo.pdf"));
    QCOMPARE(useFileDialog(window, "savePdfCurrent"), QStringLiteral("demo.pdf"));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage", Qt::DirectConnection));
    QCOMPARE(window.windowTitle(), QStringLiteral("demo *"));
    QCOMPARE(useFileDialog(window, "savePdfCurrent"), QStringLiteral("demo-page-2.pdf"));
    QTimer::singleShot(0, &window, [] {
        if (auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            prompt->done(QMessageBox::Discard);
    });
    QVERIFY(window.close());

    MainWindow reopened;
    reopened.show();
    useFileDialog(reopened, "openProject", project);
    QCOMPARE(reopened.windowTitle(), QStringLiteral("demo"));
    QVERIFY(reopened.waitForPreview(10000));
    auto *list = reopened.findChild<PhotoListWidget *>();
    auto *canvas = reopened.findChild<PageView *>();
    QVERIFY(list && canvas);
    QCOMPARE(list->count(), 1);
    QVERIFY(!list->item(0)->icon().isNull());
    const QRect placedTile = list->visualItemRect(list->item(0));
    QVERIFY(placedTile.width() >= list->iconSize().width());
    QVERIFY(placedTile.height() >= list->iconSize().height());
    const QImage tile = list->viewport()->grab(placedTile).toImage();
    int photoPixels = 0;
    for (int x = 0; x < tile.width(); ++x) {
        const QRgb pixel = tile.pixel(x, tile.height() / 2);
        if (qRed(pixel) > qBlue(pixel) + 70)
            ++photoPixels;
    }
    QVERIFY(photoPixels >= 50);

    list->setCurrentRow(0);
    canvas->setFocus();
    QTest::keyClick(canvas, Qt::Key_Delete);
    QCOMPARE(reopened.document().pages.first().unusedPhotos.size(), 1);
    QCOMPARE(list->count(), 1);
    QCOMPARE(list->visualItemRect(list->item(0)).size(), placedTile.size());
}

void TestDailyFlow::saveAsConfirmsReplacementAfterAddingExtension_data()
{
    QTest::addColumn<QString>("typedName");
    QTest::addColumn<bool>("portable");
    QTest::newRow("no extension") << QStringLiteral("demo") << false;
    QTest::newRow("different extension") << QStringLiteral("demo.v2") << false;
    QTest::newRow("portable copy") << QStringLiteral("demo") << true;
}

void TestDailyFlow::saveAsConfirmsReplacementAfterAddingExtension()
{
    QFETCH(QString, typedName);
    QFETCH(bool, portable);
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    MainWindow window;
    window.show();

    const QString fileName = typedName + QStringLiteral(".ppj");
    const QString path = directory.filePath(fileName);
    ProjectStore store;
    QVERIFY(store.save(path, window.document(), SaveMode::Normal));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage", Qt::DirectConnection));

    QVERIFY(saveWithAnswer(window, directory, typedName, portable, QMessageBox::No));
    const auto kept = store.load(path);
    QVERIFY(kept);
    QCOMPARE(kept.value().document.pages.size(), 1);
    QCOMPARE(window.windowTitle(), QStringLiteral("Untitled *"));

    QVERIFY(saveWithAnswer(window, directory, typedName, portable, QMessageBox::Yes));
    const auto replaced = store.load(path);
    QVERIFY(replaced);
    QCOMPARE(replaced.value().document.pages.size(), 2);
    QCOMPARE(window.windowTitle(), portable ? QStringLiteral("Untitled *") : typedName);
}

void TestDailyFlow::ukrainianReplacementButtons()
{
    QVERIFY(i18n::installLanguage("uk"));
    const auto restore = qScopeGuard([] { i18n::installLanguage("en"); });
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    MainWindow window;
    window.show();
    const auto path = directory.filePath("demo.ppj");
    ProjectStore store;
    QVERIFY(store.save(path, window.document(), SaveMode::Normal));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QStringList names{QStringLiteral("demo")};
#ifdef Q_OS_WIN
    names << QStringLiteral("demo.ppj");
#endif
    for (const auto &name : names) {
        QStringList labels;
        const bool asked = saveWithAnswer(window, directory, name, false, QMessageBox::No, &labels);
        QCOMPARE(labels, QStringList({QStringLiteral("Так"), QStringLiteral("Ні")}));
        QVERIFY(asked);
        const auto kept = store.load(path);
        QVERIFY(kept);
        QCOMPARE(kept->document.pages.size(), 1);
    }
}

void TestDailyFlow::savingCannotReplaceAnotherOpenProject_data()
{
    QTest::addColumn<bool>("portable");
    QTest::newRow("save as") << false;
    QTest::newRow("portable copy") << true;
}

void TestDailyFlow::savingCannotReplaceAnotherOpenProject()
{
    QFETCH(bool, portable);
    QTemporaryDir dir;
    const QString firstPath = dir.filePath(QStringLiteral("first.ppj"));
    const QString secondPath = dir.filePath(QStringLiteral("second.ppj"));
    MainWindow first;
    first.show();
    QVERIFY(QMetaObject::invokeMethod(&first, "saveProjectTo", Q_ARG(QString, firstPath)));
    MainWindow second;
    second.show();
    QVERIFY(QMetaObject::invokeMethod(&second, "saveProjectTo", Q_ARG(QString, secondPath)));
    QVERIFY(QMetaObject::invokeMethod(&second, "addPage"));
    QVERIFY(saveWithAnswer(second, dir, QStringLiteral("first"), portable, QMessageBox::Yes));

    ProjectStore store;
    const auto firstSaved = store.load(firstPath);
    QVERIFY(firstSaved);
    QCOMPARE(firstSaved->document.pages.size(), 1);
    QCOMPARE(second.statusBar()->currentMessage(),
             QStringLiteral("This project is open in another window. Choose a different name."));
    QCOMPARE(second.windowTitle(), QStringLiteral("second *"));
    QVERIFY(QMetaObject::invokeMethod(&second, "saveProject"));
    const auto secondSaved = store.load(secondPath);
    QVERIFY(secondSaved);
    QCOMPARE(secondSaved->document.pages.size(), 2);
}

void TestDailyFlow::separateLaunchCannotReplaceOpenProject()
{
    const QString otherPath = qEnvironmentVariable("PRINTYPO_TEST_OPEN_PROJECT");
    MainWindow window;
    window.show();
    if (!otherPath.isEmpty()) {
        const auto before = window.document();
        window.openProject(otherPath);
        QCOMPARE(window.document(), before);
        QCOMPARE(window.statusBar()->currentMessage(),
                 QStringLiteral("This project is open in another window."));
        QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
        QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, otherPath)));
        QCOMPARE(window.windowTitle(), QStringLiteral("Untitled *"));
        QCOMPARE(
            window.statusBar()->currentMessage(),
            QStringLiteral("This project is open in another window. Choose a different name."));
        return;
    }

    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("first.ppj"));
    const QString next = dir.filePath(QStringLiteral("next.ppj"));
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, path)));
    QVERIFY(QMetaObject::invokeMethod(&window, "duplicatePage"));
    QProcess other;
    auto environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("PRINTYPO_TEST_OPEN_PROJECT"), path);
    other.setProcessEnvironment(environment);
    other.start(QCoreApplication::applicationFilePath(),
                {QString::fromLatin1(QTest::currentTestFunction())});
    QVERIFY(other.waitForFinished());
    QCOMPARE(other.exitStatus(), QProcess::NormalExit);
    QVERIFY2(other.exitCode() == 0, other.readAllStandardOutput().constData());
    const auto saved = ProjectStore().load(path);
    QVERIFY(saved);
    QCOMPARE(saved->document.pages.size(), 1);
    QCOMPARE(window.document().pages.size(), 2);
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, next)));
    MainWindow reopened;
    reopened.openProject(path);
    QCOMPARE(reopened.windowTitle(), QStringLiteral("first"));
}

void TestDailyFlow::ctrlPTriggersPrint()
{
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    window.show();
    window.activateWindow();
    QTRY_VERIFY(window.isActiveWindow());
    auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
    QVERIFY(print);
    QSignalSpy clicked(print, &QPushButton::clicked);
    QTest::keyClick(&window, Qt::Key_P, Qt::ControlModifier);
    QTRY_COMPARE(clicked.size(), 1);
}

void TestDailyFlow::pdfUsesProjectDimensionsWithPhotoPrinter()
{
    QTemporaryDir dir;
    const auto photos = makePhotos(dir.path());
    QVERIFY(!photos.isEmpty());
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    window.show();
    PrinterCapabilities printer;
    printer.queueName = QStringLiteral("Photo");
    printer.pageSizes.append({QStringLiteral("4x6"), QStringLiteral("4x6"), 101.6, 152.4});
    const QList<PrinterCapabilities> printers{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    for (auto *combo : window.findChildren<QComboBox *>()) {
        const int metric = combo->findText(QStringLiteral("10 × 15 cm"));
        if (metric >= 0)
            combo->setCurrentIndex(metric);
    }
    QCOMPARE(sheetSizeMm(window.document().pages.first()), QSizeF(100, 150));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    const QSizeF sheet = sheetSizeMm(window.document().pages.first());
    QCOMPARE(sheet, QSizeF(150, 100));
    const QString path = dir.filePath(QStringLiteral("metric.pdf"));
    QTimer::singleShot(0, &window, [path] {
        if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
            dialog->selectFile(path);
            QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
        }
    });
    QVERIFY(QMetaObject::invokeMethod(&window, "savePdfAll"));
    QTRY_VERIFY_WITH_TIMEOUT(QFile::exists(path), 10000);
    QProcess info;
    info.start(QStringLiteral("pdfinfo"), {path});
    QVERIFY(info.waitForFinished());
    const auto output = QString::fromLatin1(info.readAllStandardOutput());
    const QRegularExpression size(QStringLiteral(R"(Page size:\s+([\d.]+) x ([\d.]+))"));
    const auto match = size.match(output);
    QVERIFY2(match.hasMatch(), qPrintable(output));
    QVERIFY(std::abs(match.captured(1).toDouble() * 25.4 / 72 - sheet.width()) < 0.01);
    QVERIFY(std::abs(match.captured(2).toDouble() * 25.4 / 72 - sheet.height()) < 0.01);
}

void TestDailyFlow::exportPdfFromPrintBarWithoutPrinter()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QStringList photos = makePhotos(directory.path());
    QVERIFY(!photos.isEmpty());
    MainWindow window;
    selectNormalQuality(window);
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    QVERIFY(window.waitForPreview(10000));
    auto *bar = window.findChild<QWidget *>(QStringLiteral("printBar"));
    QVERIFY(bar);
    auto *save = bar->findChild<QPushButton *>(QStringLiteral("savePdfButton"));
    auto *print = bar->findChild<QPushButton *>(QStringLiteral("printButton"));
    QVERIFY(save && save->isVisible() && save->isEnabled());
    QVERIFY(print && print->isVisible());
    QVERIFY(save->geometry().right() < print->geometry().left());
    auto *message = bar->findChild<QLabel *>(QStringLiteral("statusMessage"));
    QVERIFY(message);
    const auto savePdf = [&](const QString &typedName, const QString &name) {
        const QString output = directory.filePath(name);
        QTimer::singleShot(0, &window, [path = directory.filePath(typedName)] {
            if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                dialog->selectFile(path);
                QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
            }
        });
        QTest::mouseClick(save, Qt::LeftButton);
        QTRY_COMPARE_WITH_TIMEOUT(message->text(), QStringLiteral("PDF saved: ") + name, 30000);
        QVERIFY(message->isVisible());
        QFile pdf(output);
        QVERIFY(pdf.open(QIODevice::ReadOnly));
        QCOMPARE(pdf.read(5), QByteArray("%PDF-"));
    };
    savePdf(QStringLiteral("photo"), QStringLiteral("photo.pdf"));

    auto *borderless = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(borderless);
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::On)));
    savePdf(QStringLiteral("borderless.pdf"), QStringLiteral("borderless.pdf"));
}

void TestDailyFlow::keyboardOpensFileMenuAndExportsPdf()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    MainWindow window;
    selectNormalQuality(window);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *fileMenu = window.findChild<QMenu *>(QStringLiteral("fileMenu"));
    QVERIFY(fileMenu);
#if defined(Q_OS_MACOS)
    window.menuBar()->setNativeMenuBar(false);
    window.menuBar()->setActiveAction(fileMenu->menuAction());
    QTest::keyClick(window.menuBar(), Qt::Key_Down);
#else
    QTest::keyClick(&window, Qt::Key_F, Qt::AltModifier);
#endif
    QTRY_VERIFY(fileMenu->isVisible());
    QTest::keyClick(fileMenu, Qt::Key_Escape);
    QVERIFY(!fileMenu->isVisible());

    QVERIFY(QMetaObject::invokeMethod(&window, "addPage", Qt::DirectConnection));
    QCOMPARE(window.document().pages.size(), 2);

    const auto exportWith = [&window](Qt::KeyboardModifiers keys, const QString &path) {
        QTimer watch;
        QObject::connect(&watch, &QTimer::timeout, &window, [&] {
            if (auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget())) {
                watch.stop();
                dialog->setDirectory(QFileInfo(path).absolutePath());
                if (auto *name = dialog->findChild<QLineEdit *>(QStringLiteral("fileNameEdit")))
                    name->setText(QFileInfo(path).fileName());
                else
                    dialog->selectFile(path);
                QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection);
            }
        });
        watch.start(10);
        QTest::keyClick(&window, Qt::Key_E, keys);
        return QTest::qWaitFor([&] { return QFile::exists(path); }, 15000);
    };
    const auto pageCount = [](const QString &path) {
        QProcess info;
        info.start(QStringLiteral("pdfinfo"), {path});
        if (!info.waitForFinished() || info.exitCode() != 0)
            return -1;
        const QRegularExpression pages(QStringLiteral("(?m)^Pages:\\s*(\\d+)"));
        return pages.match(QString::fromUtf8(info.readAllStandardOutput())).captured(1).toInt();
    };

    const QString all = directory.filePath(QStringLiteral("all.pdf"));
    QVERIFY(exportWith(Qt::ControlModifier, all));
    QTRY_VERIFY(window.statusBar()->currentMessage().contains(QStringLiteral("all.pdf")));
    QCOMPARE(pageCount(all), 2);

    auto *borderless = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(borderless);
    QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 0)));
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::On)));
    QVERIFY(QMetaObject::invokeMethod(&window, "pageSelected", Q_ARG(int, 1)));
    const auto document = window.document();
    QCOMPARE(document.pages.first().borderlessOverride, BorderlessOverride::On);
    QCOMPARE(document.pages.last().borderlessOverride, BorderlessOverride::Auto);
    const QString current = directory.filePath(QStringLiteral("current.pdf"));
    QAction *currentAction = nullptr;
    for (QAction *action : fileMenu->actions()) {
        if (action->shortcut() == QKeySequence(QStringLiteral("Ctrl+Shift+E"))) {
            currentAction = action;
            break;
        }
    }
    QVERIFY(currentAction);
    QSignalSpy triggered(currentAction, &QAction::triggered);
    QStringList exportMessages;
    const auto messageConnection = connect(window.statusBar(), &QStatusBar::messageChanged, &window,
                                           [&exportMessages](const QString &message) {
                                               if (!message.isEmpty())
                                                   exportMessages.append(message);
                                           });
    const auto disconnectMessages = qScopeGuard([&] { disconnect(messageConnection); });
    window.activateWindow();
    window.findChild<PageView *>()->setFocus();
    QTest::qWait(50);
    QVERIFY2(exportWith(Qt::ControlModifier | Qt::ShiftModifier, current),
             qPrintable(QStringLiteral("The action fired %1 time(s). %2")
                            .arg(triggered.size())
                            .arg(exportMessages.join(QStringLiteral(" / ")))));
    QCOMPARE(pageCount(current), 1);
}

void TestDailyFlow::saveConfirmationFitsItsButtons()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QStringList photos = makePhotos(directory.path());
    QVERIFY(!photos.isEmpty());
    QVERIFY(i18n::installLanguage(QStringLiteral("uk")));
    const auto restore = qScopeGuard([] { i18n::installLanguage(QString()); });
    MainWindow window;
    window.show();
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                      Q_ARG(QStringList, QStringList{photos.first()})));
    bool foundDialog = false;
    bool allFit = true;
    bool textOnly = true;
    QTimer::singleShot(0, &window, [&] {
        auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
        if (!box)
            return;
        foundDialog = true;
        textOnly = box->icon() == QMessageBox::NoIcon;
        for (const auto role : {QMessageBox::Save, QMessageBox::Discard, QMessageBox::Cancel}) {
            auto *button = qobject_cast<QPushButton *>(box->button(role));
            if (!button) {
                textOnly = false;
                continue;
            }
            QStyleOptionButton option;
            option.initFrom(button);
            option.text = button->text();
            option.icon = button->icon();
            option.iconSize = button->iconSize();
            const QRect contents =
                button->style()->subElementRect(QStyle::SE_PushButtonContents, &option, button);
            textOnly &= option.icon.isNull() && !option.text.isEmpty();
            allFit &= contents.width() >= button->fontMetrics().horizontalAdvance(option.text);
        }
        box->button(QMessageBox::Cancel)->click();
    });
    window.close();
    QVERIFY(foundDialog);
    QVERIFY(allFit);
    QVERIFY(textOnly);
}

QTEST_MAIN(TestDailyFlow)
#include "tst_daily_flow.moc"
