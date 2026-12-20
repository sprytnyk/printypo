#include "AppSettings.h"
#include "FakeCupsBackend.h"
#include "MainWindow.h"
#include "PaperCatalog.h"
#include "PhotoItem.h"
#include "ProjectStore.h"
#include "Translation.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPixmap>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSettings>
#include <QSlider>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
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

}

class TestWindowSmoke : public QObject
{
    Q_OBJECT

private slots:
    void windowShowsTheRealPhoto();
    void emptyStateUsesPlainLanguage();
    void landscapePhotoPaperChangesTheSheet();
    void printChoicesReachTheDocument();
    void copiesLeaveSpaceOnBothSides();
    void injectedBackendPrintsFromTheWindow();
    void chooseBetweenQueuesForTheSamePrinter();
    void refreshKeepsUnavailableQueueWithoutPrinting();
    void missingBorderlessDataKeepsKnownMargins();
    void printSettingsShowAutomaticBorders();
    void paperSizeExampleLeavesSettingsAlone_data();
    void paperSizeExampleLeavesSettingsAlone();
    void reopeningProjectKeepsOneEditor();
    void rememberedChoicesComeBack();
    void batchPreviewAndPrinting_data();
    void batchPreviewAndPrinting();
};

void TestWindowSmoke::windowShowsTheRealPhoto()
{
    QVERIFY(QFileInfo::exists(kRealPhoto));
    MainWindow window;
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const bool invoked = QMetaObject::invokeMethod(&window, "addDroppedFiles", Qt::DirectConnection,
                                                   Q_ARG(QStringList, QStringList{kRealPhoto}));
    QVERIFY(invoked);
    QTest::qWait(400);

    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 1);

    auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
    auto *pdf = window.findChild<QPushButton *>(QStringLiteral("savePdfButton"));
    QVERIFY(print && pdf);
    QCOMPARE(print->isEnabled(), createPrintBackend()->canPrint());
    QVERIFY(pdf->isEnabled());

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
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *list = window.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 0);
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
    QVERIFY(QTest::qWaitForWindowExposed(&window));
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
    QVERIFY(QTest::qWaitForWindowExposed(&window));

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
    QCOMPARE(quality->currentIndex(), 0);
    QCOMPARE(colour->currentIndex(), 0);

    quality->setCurrentIndex(1);
    colour->setCurrentIndex(1);
    QTest::qWait(50);

    const DocumentSnapshot document = window.document();
    QVERIFY(!document.fineQuality);
    QVERIFY(document.recipe.grayscale);
}

void TestWindowSmoke::copiesLeaveSpaceOnBothSides()
{
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *copies = window.findChild<QSpinBox *>(QStringLiteral("printCopies"));
    QVERIFY(copies);
    auto *editor = copies->findChild<QLineEdit *>();
    QVERIFY(editor);
    for (int count : {1, 99}) {
        copies->setValue(count);
        editor->repaint();
        const int textWidth = editor->fontMetrics().horizontalAdvance(editor->text());
        const int margin = (editor->width() - textWidth) / 2;
        QVERIFY(margin > 0);
        const int y = editor->height() / 2;
        QCOMPARE(editor->cursorPositionAt(QPoint(margin, y)), 0);
        QCOMPARE(editor->cursorPositionAt(QPoint(editor->width() - margin, y)),
                 editor->text().size());
    }
}

void TestWindowSmoke::chooseBetweenQueuesForTheSamePrinter()
{
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    PrinterCapabilities printer;
    printer.displayName = QStringLiteral("Canon E3600 series");
    printer.queueName = QStringLiteral("Studio_USB");
    printer.pageSizes.append({QStringLiteral("A4"), {}, 210, 297});
    QList<PrinterCapabilities> printers{printer};
    printer.queueName = QStringLiteral("Studio_WiFi");
    printers.append(printer);
    printer.displayName = QStringLiteral("Epson ET-2850");
    printer.queueName = QStringLiteral("Office");
    printer.online = false;
    printers.append(printer);
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *combo = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
    QVERIFY(combo);
    const auto before = window.document();
    combo->showPopup();
    auto *list = combo->view();
    QTRY_VERIFY(list->isVisible());
    QVERIFY(list->window()->grab().save(evidenceDir() + QStringLiteral("/printer-menu.png")));
    QVERIFY(combo->grab().save(evidenceDir() + QStringLiteral("/printer-field.png")));
    QVERIFY(list->sizeHintForRow(0) >= 2 * list->fontMetrics().height());
    QVERIFY(combo->itemData(2, Qt::AccessibleDescriptionRole)
                .toString()
                .contains(QStringLiteral("Printer unavailable.")));
    QTest::keyClick(list, Qt::Key_Down);
    QCOMPARE(list->currentIndex().row(), 1);
    QTest::keyClick(list, Qt::Key_Escape);
    QCOMPARE(combo->currentData(), printers.first().queueName);
    QCOMPARE(window.document(), before);

    combo->showPopup();
    QCOMPARE(list->currentIndex().row(), combo->currentIndex());
    QTest::keyClick(list, Qt::Key_Down);
    QTest::keyClick(list, Qt::Key_Return);
    QCOMPARE(combo->currentData(), printers.at(1).queueName);
    QVERIFY(combo->currentText().contains(printers.at(1).queueName));
    QVERIFY(window.document().printOptions);
    QCOMPARE(window.document().printOptions->queueName, printers.at(1).queueName);
}

void TestWindowSmoke::refreshKeepsUnavailableQueueWithoutPrinting()
{
    qunsetenv("PRINTYPO_NO_CUPS");
    const auto restore = qScopeGuard([] { qputenv("PRINTYPO_NO_CUPS", "1"); });
    auto backend = std::make_shared<FakeCupsBackend>();
    PrinterCapabilities printer;
    printer.queueName = printer.displayName = QStringLiteral("Studio");
    printer.pageSizes.append({QStringLiteral("A4"), {}, 210, 297});
    backend->printers.append(printer);
    MainWindow window(nullptr, backend);
    auto *combo = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
    auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
    auto *refresh = window.findChild<QPushButton *>(QStringLiteral("recheckPrinterButton"));
    QVERIFY(combo && print && refresh);
    QTRY_VERIFY(refresh->isEnabled());
    QVERIFY(print->isEnabled());
    const auto before = window.document();
    backend->printers.first().online = false;
    refresh->click();
    QTRY_VERIFY(refresh->isEnabled());
    QCOMPARE(combo->currentData().toString(), printer.queueName);
    QVERIFY(!print->isEnabled());
    QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
    QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Printer unavailable."));
    backend->printers.first().online = true;
    refresh->click();
    QTRY_VERIFY(print->isEnabled());
    QCOMPARE(window.document(), before);
    QCOMPARE(backend->submits, 0);
}

void TestWindowSmoke::missingBorderlessDataKeepsKnownMargins()
{
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    PrinterCapabilities printer;
    printer.queueName = printer.displayName = QStringLiteral("Studio");
    printer.pageSizes.append(
        {QStringLiteral("A4"), {}, 210, 297, false, QRectF(3.4, 5, 203.2, 287), true, true});
    printer.borderlessUnverified = true;
    QList<PrinterCapabilities> printers{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    QLabel *hint = nullptr;
    for (auto *label : window.findChildren<QLabel *>()) {
        if (label->text().contains(QStringLiteral("Printer margins in mm")))
            hint = label;
    }
    QVERIFY(hint);
    QVERIFY2(hint->text().contains(QStringLiteral("confirm borderless printing")),
             qPrintable(hint->text()));
    auto *borderless = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(borderless);
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::Off)));
    QVERIFY(!hint->text().contains(QStringLiteral("could not confirm")));
    QVERIFY(hint->text().contains(QStringLiteral("Printer margins in mm")));
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::Auto)));
    QVERIFY(hint->text().contains(QStringLiteral("confirm borderless printing")));
    printers.first().borderlessUnverified = false;
    printers.first().pageSizes.append({QStringLiteral("A4.Full"), {}, 210, 297, true});
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    QVERIFY(!hint->text().contains(QStringLiteral("could not confirm")));
}

void TestWindowSmoke::printSettingsShowAutomaticBorders()
{
    MainWindow window(nullptr, std::make_shared<FakeCupsBackend>());
    PrinterCapabilities printer;
    printer.queueName = printer.displayName = QStringLiteral("Studio");
    printer.pageSizes = {
        {QStringLiteral("A4"), {}, 210, 297, false, {}},
        {QStringLiteral("A4.Full"), {}, 210, 297, true, {}},
        {QStringLiteral("4x6"), {}, 101.6, 152.4, false, QRectF(3, 5, 95.6, 142.4), true},
        {QStringLiteral("4x6.Borderless"), {}, 101.6, 152.4, true, {}}};
    printer.pageSizes.last().borderlessMediaTypes = {QStringLiteral("Glossy")};
    printer.mediaTypes = {
        {QStringLiteral("Glossy"), QStringLiteral("Glossy Photo Paper (GP-501)"), true},
        {QStringLiteral("Plain"), QStringLiteral("Plain paper"), false}};
    QList<PrinterCapabilities> printers{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    auto *dialog = window.findChild<QDialog *>(QStringLiteral("printSettingsDialog"));
    auto *button = window.findChild<QPushButton *>(QStringLiteral("printSettingsButton"));
    auto *media = window.findChild<QComboBox *>(QStringLiteral("mediaType"));
    auto *borderless = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(dialog && button && media && borderless);
    media->setCurrentIndex(media->findData(QStringLiteral("Glossy")));
    button->click();
    QTRY_VERIFY(dialog->isVisible());
    auto *hint = dialog->findChild<QLabel *>(QStringLiteral("paperHint"));
    QVERIFY(hint && hint->isVisible());
    QVERIFY(hint->text().contains(QStringLiteral("Automatic will print with borders.")));
    dialog->close();

    auto *paper = window.findChild<QComboBox *>(QStringLiteral("paperSize"));
    QVERIFY(paper);
    const int photo = paper->findText(QStringLiteral("10 × 15 cm"), Qt::MatchStartsWith);
    QVERIFY(photo >= 0);
    paper->setCurrentIndex(photo);
    button->click();
    QTRY_VERIFY(dialog->isVisible());
    QCOMPARE(borderless->currentData().toInt(), int(BorderlessOverride::Auto));
    QVERIFY(hint->text().contains(QStringLiteral("Automatic will print without borders.")));
    QTRY_VERIFY(hint->height() >= hint->heightForWidth(hint->width()));
    const auto textBounds =
        hint->fontMetrics().boundingRect(hint->contentsRect(), Qt::TextWordWrap, hint->text());
    QVERIFY(hint->contentsRect().height() > textBounds.height());
    QVERIFY(dialog->grab().save(evidenceDir() + QStringLiteral("/settings-photo.png")));
    QCoreApplication::processEvents();
    const QRect initialGeometry = dialog->geometry();
    const auto checkLayout = [&] {
        QCoreApplication::processEvents();
        QCOMPARE(dialog->geometry(), initialGeometry);
        QVERIFY(hint->height() >= hint->heightForWidth(hint->width()));
    };
    for (auto mode : {BorderlessOverride::Off, BorderlessOverride::On, BorderlessOverride::Auto}) {
        borderless->setCurrentIndex(borderless->findData(int(mode)));
        checkLayout();
    }
    media->setCurrentIndex(media->findData(QStringLiteral("Plain")));
    QVERIFY(hint->text().contains(QStringLiteral("Automatic will print with borders.")));
    QVERIFY(hint->text().contains(QStringLiteral("Printer margins in mm")));
    QTRY_VERIFY(hint->height() >= hint->heightForWidth(hint->width()));
    QTRY_VERIFY(dialog->height() >= dialog->heightForWidth(dialog->width()));
    QVERIFY(dialog->grab().save(evidenceDir() + QStringLiteral("/settings-plain.png")));
    checkLayout();
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::Off)));
    QVERIFY(!hint->text().contains(QStringLiteral("Automatic")));
    QVERIFY(hint->text().contains(QStringLiteral("white margins")));
    checkLayout();
    borderless->setCurrentIndex(borderless->findData(int(BorderlessOverride::Auto)));
    checkLayout();
}

void TestWindowSmoke::paperSizeExampleLeavesSettingsAlone_data()
{
    QTest::addColumn<bool>("landscape");
    QTest::newRow("portrait") << false;
    QTest::newRow("landscape") << true;
}

void TestWindowSmoke::paperSizeExampleLeavesSettingsAlone()
{
    QFETCH(bool, landscape);
    auto backend = std::make_shared<FakeCupsBackend>();
    PrinterCapabilities printer;
    printer.queueName = printer.displayName = QStringLiteral("Studio");
    printer.pageSizes = {
        {QStringLiteral("A4"), {}, 210, 297},
        {QStringLiteral("4x6"), {}, 101.6, 152.4, false, QRectF(3, 3, 94, 144), true},
        {QStringLiteral("4x6.Borderless"), {}, 101.6, 152.4, true}};
    MainWindow window(nullptr, backend);
    QList<PrinterCapabilities> printers{printer};
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    auto *queues = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
    auto *paper = window.findChild<QComboBox *>(QStringLiteral("paperSize"));
    auto *settings = window.findChild<QPushButton *>(QStringLiteral("printSettingsButton"));
    auto *why = window.findChild<QPushButton *>(QStringLiteral("whyTwoSizes"));
    auto *borders = window.findChild<QComboBox *>(QStringLiteral("borderlessCombo"));
    QVERIFY(queues && paper && settings && why && borders);
    QCOMPARE(queues->currentData().toString(), printer.queueName);
    auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
    auto *view = window.findChild<PageView *>();
    QVERIFY(orientation && view);
    window.resize(1280, 800);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    orientation->setCurrentIndex(landscape ? 1 : 0);
    settings->click();
    auto *dialogSettings = window.findChild<QDialog *>(QStringLiteral("printSettingsDialog"));
    QVERIFY(dialogSettings && dialogSettings->isVisible());
    QVERIFY(!why->isVisible());
    paper->setCurrentText(QStringLiteral("10 × 15 cm"));
    borders->setCurrentIndex(borders->findData(int(BorderlessOverride::Off)));
    QVERIFY(!why->isVisible());
    borders->setCurrentIndex(borders->findData(int(BorderlessOverride::Auto)));
    window.addDroppedFiles({kRealPhoto});
    QVERIFY(window.waitForPreview());
    auto *margin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
    auto *fill = window.findChild<QPushButton *>(QStringLiteral("fillButton"));
    QVERIFY(margin && fill);
    fill->click();
    margin->setValue(5);
    const auto orangeEdges = [view] {
        const QImage image = view->grab().toImage();
        const QRectF sheet = view->pageRect();
        const auto orange = [&](double x, double y) {
            const QPoint point = (QPointF(x, y) * image.devicePixelRatio()).toPoint();
            return image.pixelColor(point) == QColor(255, 194, 128);
        };
        Qt::Edges edges;
        if (orange(sheet.right() + 3, sheet.center().y()))
            edges |= Qt::RightEdge;
        if (orange(sheet.left() + sheet.width() / 4, sheet.top() - 3))
            edges |= Qt::TopEdge;
        if (orange(sheet.center().x(), sheet.bottom() + 3))
            edges |= Qt::BottomEdge;
        return edges;
    };
    QVERIFY(!why->isVisible());
    QCOMPARE(orangeEdges(), Qt::Edges());
    const auto canvasSize = view->size();
    borders->setCurrentIndex(borders->findData(int(BorderlessOverride::Off)));
    QTRY_VERIFY(why->isVisible());
    dialogSettings->close();
    QVERIFY(why->isVisible());
    auto *tabs = window.findChild<QTabWidget *>(QStringLiteral("inspectorTabs"));
    auto *legend = window.findChild<QWidget *>(QStringLiteral("paperLegend"));
    QVERIFY(legend && tabs && legend->isAncestorOf(why));
    QCOMPARE(legend->parentWidget(), tabs->parentWidget());
    QVERIFY(legend->geometry().top() > tabs->geometry().bottom());
    const auto labels = legend->findChildren<QLabel *>();
    for (const QString &text :
         {QStringLiteral("Blank paper"), QStringLiteral("Printer can’t print here"),
          QStringLiteral("Outside the sheet")}) {
        QVERIFY(std::ranges::any_of(
            labels, [&](QLabel *label) { return label->isVisible() && label->text() == text; }));
    }
    const auto position = legend->geometry();
    for (int i = 0; i < tabs->count(); ++i) {
        tabs->setCurrentIndex(i);
        QVERIFY(why->isVisible());
        QCOMPARE(legend->geometry(), position);
        QCOMPARE(view->size(), canvasSize);
    }
    QVERIFY(!why->isDefault());
    QVERIFY(window.waitForPreview());
    QTRY_VERIFY(!view->compositionPending());
    const Qt::Edges expectedEdges = Qt::RightEdge | (landscape ? Qt::TopEdge : Qt::BottomEdge);
    QCOMPARE(orangeEdges(), expectedEdges);
    const auto prefix = evidenceDir() + (landscape ? QStringLiteral("/landscape-paper-sizes")
                                                   : QStringLiteral("/paper-sizes"));
    QVERIFY(view->grab().save(prefix + QStringLiteral("-editor.png")));
    QVERIFY(window.grab().save(prefix + QStringLiteral("-sidebar.png")));
    const auto before = window.document();
    why->click();
    auto *dialog = window.findChild<QDialog *>(QStringLiteral("paperSizeExample"));
    QVERIFY(dialog && dialog->isVisible());
    auto *slider = dialog->findChild<QSlider *>();
    auto *zoom = dialog->findChild<QPushButton *>(QStringLiteral("paperSizeZoom"));
    auto *photo = dialog->findChild<QLabel *>(QStringLiteral("examplePhotoSize"));
    auto *gaps = dialog->findChild<QLabel *>(QStringLiteral("driverPageGaps"));
    QVERIFY(slider && zoom && photo && gaps);
    auto *help = dialog->findChild<QLabel *>(QStringLiteral("paperSizeHelp"));
    QVERIFY(help && help->wordWrap());
    QVERIFY(help->fontInfo().pixelSize() > zoom->fontInfo().pixelSize());
    QCOMPARE(slider->value(), 5);
    QVERIFY(photo->text().contains(landscape ? QStringLiteral("140 × 90 mm")
                                             : QStringLiteral("90 × 140 mm")));
    QVERIFY(gaps->text().contains(QLocale().toString(6.6)));
    QVERIFY(gaps->text().contains(QLocale().toString(7.4)));
    QVERIFY(dialog->grab().save(prefix + QStringLiteral(".png")));
    zoom->click();
    QVERIFY(zoom->isChecked());
    QVERIFY(dialog->grab().save(prefix + QStringLiteral("-zoom.png")));
    slider->setValue(10);
    QVERIFY(photo->text().contains(landscape ? QStringLiteral("130 × 80 mm")
                                             : QStringLiteral("80 × 130 mm")));
    QVERIFY(gaps->text().contains(QLocale().toString(11.6)));
    QVERIFY(gaps->text().contains(QLocale().toString(12.4)));
    auto *preview = dialog->findChild<QAbstractButton *>(QStringLiteral("paperComparison"));
    QVERIFY(preview);
    QTest::mouseClick(preview, Qt::LeftButton);
    QVERIFY(!zoom->isChecked());
    dialog->close();
    QCOMPARE(margin->value(), 5);
    QCOMPARE(window.document(), before);
    QCOMPARE(queues->currentData().toString(), printer.queueName);
    QCOMPARE(paper->currentText(), QStringLiteral("10 × 15 cm"));
    QCOMPARE(borders->currentData().toInt(), int(BorderlessOverride::Off));
    QCOMPARE(backend->submits, 0);
    borders->setCurrentIndex(borders->findData(int(BorderlessOverride::On)));
    QVERIFY(!why->isVisible());
    QVERIFY(!legend->isVisible());
    QCOMPARE(orangeEdges(), Qt::Edges());
    borders->setCurrentIndex(borders->findData(int(BorderlessOverride::Off)));
    paper->setCurrentText(QStringLiteral("4 × 6 in"));
    QCOMPARE(paper->currentText(), QStringLiteral("4 × 6 in"));
    QVERIFY(!why->isVisible());
    QCOMPARE(orangeEdges(), Qt::Edges());
    paper->setCurrentText(QStringLiteral("10 × 15 cm"));
    QVERIFY(why->isVisible());
    printers.first().pageSizes[1].imageableKnown = false;
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    QVERIFY(why->isVisible());
    for (const auto *label : labels) {
        if (label->text() == QStringLiteral("Printer can’t print here"))
            QVERIFY(!label->isVisible());
    }
    printers.clear();
    QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                      Q_ARG(QList<pp::PrinterCapabilities>, printers)));
    QVERIFY(!why->isVisible());
    QCOMPARE(orangeEdges(), Qt::Edges());
    QCOMPARE(window.document(), before);
}

void TestWindowSmoke::injectedBackendPrintsFromTheWindow()
{
    QTemporaryDir data;
    QVERIFY(data.isValid());
    const QByteArray oldDataHome = qgetenv("XDG_DATA_HOME");
    const auto restore = qScopeGuard([&] {
        qputenv("XDG_DATA_HOME", oldDataHome);
        qputenv("PRINTYPO_NO_CUPS", "1");
    });
    qputenv("XDG_DATA_HOME", QFile::encodeName(data.path()));
    qunsetenv("PRINTYPO_NO_CUPS");

    auto backend = std::make_shared<FakeCupsBackend>();
    PrinterCapabilities printer;
    printer.queueName = QStringLiteral("Studio");
    printer.displayName = QStringLiteral("Photo printer");
    printer.pageSizes.append({QStringLiteral("A4"), QStringLiteral("A4"), 210, 297});
    printer.resolutionOptions = {QStringLiteral("150dpi")};
    backend->printers.append(printer);
    backend->outcome.status = SubmitStatus::KnownJob;
    backend->outcome.jobId = 42;

    MainWindow window(nullptr, backend);
    auto *printers = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
    auto *copies = window.findChild<QSpinBox *>(QStringLiteral("printCopies"));
    auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
    QVERIFY(printers && copies && print);
    QTRY_COMPARE(printers->currentText(), printer.displayName);
    window.addDroppedFiles({QStringLiteral(":/icons/printypo-32.png")});
    QCOMPARE(window.document().pages.first().frames.size(), 1);
    copies->setValue(2);
    const auto before = window.document();
    print->click();
    QVERIFY(!print->isEnabled());
    QTRY_VERIFY_WITH_TIMEOUT(print->isEnabled(), 10000);
    QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Sent to the printer."));
    QCOMPARE(backend->checkedQueue, printer.queueName);
    QCOMPARE(backend->queues, QStringList{printer.queueName});
    QCOMPARE(backend->lastTicket.copies, 2);
    QCOMPARE(backend->lastArtifact.pageCount, 1);
    QCOMPARE(window.document(), before);
}

void TestWindowSmoke::reopeningProjectKeepsOneEditor()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("photos.ppj"));
    MainWindow first;
    first.show();
    QVERIFY(QMetaObject::invokeMethod(&first, "saveProjectTo", Q_ARG(QString, path)));
    QVERIFY(QFile::exists(path));
    QVERIFY(QMetaObject::invokeMethod(&first, "duplicatePage"));
    QCOMPARE(first.document().pages.size(), 2);
    first.showMinimized();

    MainWindow second;
    second.show();
    const auto before = second.document();
    second.openProject(path);
    QCOMPARE(second.document(), before);
    QTRY_VERIFY(!first.isMinimized());
    QCOMPARE(first.document().pages.size(), 2);

    const QString other = dir.filePath(QStringLiteral("other.ppj"));
    QVERIFY(QFile::copy(path, other));
    second.openProject(other);
    QCOMPARE(second.windowTitle(), QStringLiteral("other"));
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
#if defined(Q_OS_MACOS)
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope,
                       profile.filePath(QStringLiteral("sprytnyk.dev")));
#endif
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
    custom.sheetWidthMm = 150.0;
    custom.sheetHeightMm = 150.0;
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
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QList<QComboBox *> combos = window.findChildren<QComboBox *>();
        QVERIFY(combos.size() >= 3);
        QVERIFY(combos.at(1)->currentText().startsWith(QStringLiteral("A4")));
        QCOMPARE(combos.at(2)->currentText(), QStringLiteral("Automatic"));
        for (int i = 0; i < combos.at(1)->count(); ++i) {
            if (combos.at(1)->itemText(i).startsWith(QStringLiteral("10 × 15 cm")))
                combos.at(1)->setCurrentIndex(i);
        }
        combos.at(2)->setCurrentIndex(1);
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
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        const QList<QComboBox *> combos = window.findChildren<QComboBox *>();
        QVERIFY(combos.size() >= 3);
        QVERIFY(combos.at(1)->currentText().startsWith(QStringLiteral("10 × 15 cm")));
        QCOMPARE(combos.at(2)->currentIndex(), 1);
        const DocumentSnapshot document = window.document();
        QCOMPARE(document.pages.first().paper.name, QStringLiteral("10 × 15 cm"));
        QVERIFY(document.pages.first().landscape);
        combos.at(2)->setCurrentText(QStringLiteral("Portrait"));
    }
    {
        MainWindow window;
        auto *orientation = window.findChild<QComboBox *>(QStringLiteral("pageOrientation"));
        QVERIFY(orientation);
        QCOMPARE(orientation->currentText(), QStringLiteral("Portrait"));
        QVERIFY(!window.document().pages.first().landscape);
    }
    QCOMPARE(appSettings().value(QStringLiteral("paper/name")).toString(),
             QStringLiteral("10 × 15 cm"));
    QCOMPARE(legacy.value(QStringLiteral("paper/name")).toString(), QStringLiteral("A5"));
    QCOMPARE(legacy.value(QStringLiteral("customPapers/1/name")).toString(),
             QStringLiteral("Custom square"));
    const auto checkMargin = [](double expected, double next) {
        MainWindow window;
        window.addDroppedFiles({QStringLiteral(":/icons/printypo-32.png")});
        auto *margin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
        QVERIFY(margin);
        QCOMPARE(margin->value(), expected);
        margin->setValue(next);
        QCOMPARE(appSettings().value(QStringLiteral("photo/pageMarginMm")).toDouble(), next);
    };
    checkMargin(0, 5);
    checkMargin(5, 0);
    checkMargin(0, 0);
}

void TestWindowSmoke::batchPreviewAndPrinting_data()
{
    QTest::addColumn<bool>("borderless");
    QTest::addColumn<QString>("paperName");
    QTest::addColumn<int>("count");
    QTest::addColumn<bool>("cancelSetup");
    QTest::newRow("5 mm on 4x6") << false << QStringLiteral("10,16 × 15,24 cm") << 36 << false;
    QTest::newRow("borderless on 10x15") << true << QStringLiteral("10 × 15 cm") << 36 << false;
    QTest::newRow("two-photo navigation")
        << false << QStringLiteral("10,16 × 15,24 cm") << 2 << true;
}

void TestWindowSmoke::batchPreviewAndPrinting()
{
    QFETCH(bool, borderless);
    QFETCH(QString, paperName);
    QFETCH(int, count);
    QFETCH(bool, cancelSetup);
    const QString caption = borderless ? paperName : QStringLiteral("4 × 6 in");
    const QString oldLanguage = i18n::activeLanguage();
    const auto restoreLanguage = qScopeGuard([&] { i18n::installLanguage(oldLanguage); });
    QVERIFY(i18n::installLanguage(QStringLiteral("en")));
    QTemporaryDir roll;
    QVERIFY(roll.isValid());
    QStringList paths;
    for (int i = count; i >= 1; --i) {
        QImage scan(i == 2 ? QSize(120, 220) : QSize(220, 120), QImage::Format_RGB32);
        scan.fill(i == 2 ? Qt::blue : Qt::red);
        const QString path = roll.filePath(QStringLiteral("Scan %1.jpg").arg(i));
        QVERIFY(scan.save(path));
        paths.append(path);
    }

    MainWindow window;
    window.show();
    const DocumentSnapshot before = window.document();
    bool clickedCancel = false;
    QTimer driveSetup;
    connect(&driveSetup, &QTimer::timeout, &window, [&] {
        auto *dialog = window.findChild<QDialog *>(QStringLiteral("batchPhotosDialog"));
        if (!dialog || !dialog->isVisible())
            return;
        auto *create = dialog->findChild<QPushButton *>(QStringLiteral("batchPhotosCreate"));
        if (!create || !create->isEnabled())
            return;
        driveSetup.stop();
        QCOMPARE(dialog->windowTitle(), QStringLiteral("Add as batch"));
        auto *paper = dialog->findChild<QComboBox *>(QStringLiteral("batchPhotosPaper"));
        QVERIFY(paper);
        const int choice = paper->findData(paperName);
        QVERIFY(choice >= 0);
        paper->setCurrentIndex(choice);
        QCOMPARE(paper->currentText(), caption);
        QVERIFY(dialog->width() >= 760 && dialog->height() >= 620);
        auto *layout = dialog->findChild<QComboBox *>(QStringLiteral("batchPhotosLayout"));
        QVERIFY(layout);
        layout->setCurrentIndex(borderless ? 1 : 0);
        auto *previous = dialog->findChild<QPushButton *>(QStringLiteral("batchPhotosPrevious"));
        auto *next = dialog->findChild<QPushButton *>(QStringLiteral("batchPhotosNext"));
        auto *position = dialog->findChild<QLabel *>(QStringLiteral("batchPhotosPreviewNumber"));
        QVERIFY(previous && next && position);
        QCOMPARE(previous->text(), QStringLiteral("<"));
        QCOMPARE(next->text(), QStringLiteral(">"));
        const QString first = QStringLiteral("1 / %1").arg(count);
        QCOMPARE(position->text(), first);
        QVERIFY(!previous->isEnabled());
        QVERIFY(next->isEnabled());
        QVERIFY(create->isDefault());
        QCOMPARE(create->text(), QStringLiteral("Create %1 pages").arg(count));
        auto *buttons = dialog->findChild<QDialogButtonBox *>();
        QVERIFY(buttons);
        QPushButton *cancel = nullptr;
        for (auto *candidate : buttons->buttons()) {
            if (buttons->buttonRole(candidate) == QDialogButtonBox::RejectRole) {
                cancel = qobject_cast<QPushButton *>(candidate);
                break;
            }
        }
        QVERIFY(cancel);
        const auto buttonFill = [](QPushButton &target) {
            return target.grab().toImage().pixelColor(10, target.height() / 2);
        };
        const QColor primaryColour = window.palette().color(QPalette::Highlight);
        QTest::mouseMove(dialog, QPoint(5, 5));
        create->setFocus();
        QCOMPARE(dialog->focusWidget(), create);
        const QColor cancelColour = buttonFill(*cancel);
        QCOMPARE(buttonFill(*create), primaryColour);
        QTest::mousePress(next, Qt::LeftButton);
        QCOMPARE(buttonFill(*cancel), cancelColour);
        QTest::mouseRelease(next, Qt::LeftButton);
        QCOMPARE(position->text(), QStringLiteral("2 / %1").arg(count));
        QCOMPARE(dialog->focusWidget(), create);
        QVERIFY(create->isEnabled());
        QCOMPARE(buttonFill(*create), primaryColour);
        QCOMPARE(buttonFill(*cancel), cancelColour);
        QTest::mousePress(previous, Qt::LeftButton);
        QCOMPARE(buttonFill(*cancel), cancelColour);
        QTest::mouseRelease(previous, Qt::LeftButton);
        QCOMPARE(dialog->focusWidget(), create);
        QVERIFY(create->isDefault());
        QCOMPARE(buttonFill(*create), primaryColour);
        QCOMPARE(buttonFill(*cancel), cancelColour);
        QCOMPARE(position->text(), first);
        next->setFocus(Qt::TabFocusReason);
        QCOMPARE(dialog->focusWidget(), next);
        QTest::keyClick(next, Qt::Key_Space);
        QCOMPARE(position->text(), QStringLiteral("2 / %1").arg(count));
        QTest::mouseClick(previous, Qt::LeftButton);
        QCOMPARE(position->text(), first);
        for (int i = 1; i < count; ++i)
            next->click();
        QCOMPARE(position->text(), QStringLiteral("%1 / %1").arg(count));
        QVERIFY(!next->isEnabled());
        QVERIFY(create->isEnabled());
        if (cancelSetup) {
            QTest::mouseClick(cancel, Qt::LeftButton);
            clickedCancel = true;
            return;
        }
        create->click();
    });
    driveSetup.start(10);
    QTimer setupTimeout;
    setupTimeout.setSingleShot(true);
    connect(&setupTimeout, &QTimer::timeout, &window, [&] {
        if (auto *dialog = window.findChild<QDialog *>(QStringLiteral("batchPhotosDialog")))
            dialog->reject();
    });
    setupTimeout.start(10000);
    QVERIFY(QMetaObject::invokeMethod(&window, "createPhotoBatch", Qt::DirectConnection,
                                      Q_ARG(QStringList, paths)));
    driveSetup.stop();
    setupTimeout.stop();

    const DocumentSnapshot batch = window.document();
    if (cancelSetup) {
        QVERIFY(clickedCancel);
        QCOMPARE(batch, before);
        return;
    }
    QCOMPARE(batch.pages.size(), count);
    QVERIFY(window.borderlessConsistentForTest());
    auto *pageInfo = window.findChild<QLabel *>(QStringLiteral("pageInfoLabel"));
    QVERIFY(pageInfo);
    QCOMPARE(pageInfo->text(), borderless ? QStringLiteral("15 × 10 cm") : caption);
    for (int i = 0; i < batch.pages.size(); ++i) {
        const Page &page = batch.pages.at(i);
        QCOMPARE(page.paper.name, paperName);
        QVERIFY(page.landscape);
        QCOMPARE(page.borderlessOverride,
                 borderless ? BorderlessOverride::On : BorderlessOverride::Off);
        QCOMPARE(page.frames.size(), 1);
        const Frame &frame = page.frames.first();
        QCOMPARE(QFileInfo(frame.sourcePath).fileName(), QStringLiteral("Scan %1.jpg").arg(i + 1));
        QCOMPARE(frame.angleDeg, i == 1 ? 90.0 : 0.0);
        const QRectF bounds = PhotoItem::frameQuadMm(frame).boundingRect();
        const double margin = borderless ? 0.0 : 5.0;
        const QRectF sheet(QPointF(), sheetSizeMm(page));
        QCOMPARE(bounds, sheet.adjusted(margin, margin, -margin, -margin));
    }

    QVERIFY(window.waitForPreview(10000));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    const QPoint centre = view->pageRect().center().toPoint();
    QTest::mouseClick(view, Qt::LeftButton, Qt::NoModifier, centre);
    auto *margin = window.findChild<QDoubleSpinBox *>(QStringLiteral("photoPageMargin"));
    QVERIFY(margin);
    const double initialMargin = borderless ? 0.0 : 5.0;
    QCOMPARE(margin->value(), initialMargin);
    const double changedMargin = initialMargin + 2.0;
    margin->setValue(changedMargin);
    const DocumentSnapshot changed = window.document();
    QCOMPARE(changed.pages.first().frames.first().pageMarginMm,
             std::optional<double>(changedMargin));
    QCOMPARE(changed.pages.first().borderlessOverride, batch.pages.first().borderlessOverride);
    QCOMPARE(changed.pages.sliced(1), batch.pages.sliced(1));
    const QString projectPath = roll.filePath(QStringLiteral("batch.ppj"));
    ProjectStore projects;
    QVERIFY(projects.save(projectPath, changed, SaveMode::Normal));
    const auto loaded = projects.load(projectPath);
    QVERIFY(loaded);
    QCOMPARE(loaded->document, changed);
    window.undoStackForTest()->undo();
    QCOMPARE(margin->value(), initialMargin);
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
    QVERIFY(crop && crop->isEnabled());
    crop->click();
    const QPoint shifted = centre + QPoint(30, 0);
    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, centre);
    QTest::mouseMove(view, shifted);
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, shifted);
    QTest::keyClick(view, Qt::Key_Escape);
    const DocumentSnapshot edited = window.document();
    QVERIFY(edited.pages.first().frames.first().cropCenter !=
            batch.pages.first().frames.first().cropCenter);
    QCOMPARE(edited.pages.first().borderlessOverride, batch.pages.first().borderlessOverride);
    QCOMPARE(edited.pages.sliced(1), batch.pages.sliced(1));

    PrinterCapabilities printer;
    printer.queueName = QStringLiteral("Test printer");
    printer.pageSizes.append({borderless ? QStringLiteral("4x6.Borderless") : QStringLiteral("4x6"),
                              {},
                              101.6,
                              152.4,
                              borderless});
    PrintSelection selection;
    selection.paper = edited.pages.first().paper;
    selection.landscape = edited.pages.first().landscape;
    selection.borderless = borderless;
    auto ticket = PrinterAdapter::resolve(printer, selection);
    QVERIFY2(ticket, ticket ? "" : qPrintable(ticket.error().message));
    ticket.value().printResolutionDpi = 150;
    ImageStore store;
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::Uncertain;
    JobController job(
        store,
        {roll.filePath(QStringLiteral("jobs")), roll.filePath(QStringLiteral("journal.jsonl"))},
        &backend);
    const auto printed = job.start(edited, ticket.value());
    QVERIFY2(printed, printed ? "" : qPrintable(printed.error().message));
    QCOMPARE(backend.submits, 1);
    QCOMPARE(backend.lastArtifact.pageCount, count);
    QCOMPARE(backend.lastTicket.geometry.borderless, borderless);

    QProcess pdf;
    const QString raster = roll.filePath(QStringLiteral("first-page"));
    pdf.start(QStringLiteral("pdftoppm"),
              {QStringLiteral("-singlefile"), QStringLiteral("-png"), QStringLiteral("-r"),
               QStringLiteral("254"), printed->pdfPath, raster});
    QVERIFY(pdf.waitForFinished(5000));
    QCOMPARE(pdf.exitCode(), 0);
    const QImage firstPage(raster + QStringLiteral(".png"));
    QVERIFY(!firstPage.isNull());
    const int midY = firstPage.height() / 2;
    QCOMPARE(firstPage.pixelColor(48, midY).green() > 240, !borderless);
    QVERIFY(firstPage.pixelColor(52, midY).green() < 20);
    QCOMPARE(firstPage.pixelColor(firstPage.width() - 49, midY).green() > 240, !borderless);
    QVERIFY(firstPage.pixelColor(firstPage.width() - 53, midY).green() < 20);
}

QTEST_MAIN(TestWindowSmoke)
#include "tst_window_smoke.moc"
