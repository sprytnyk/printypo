#include "WindowsIpp.h"
#include "WindowsPrintSchema.h"

#ifdef Q_OS_WIN
#include "WindowsBackend.h"
#endif

#include "FakeCupsBackend.h"
#include "JobController.h"
#include "MainWindow.h"
#include "PaperCatalog.h"
#include "Translation.h"

#include <QColorSpace>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QTimer>
#include <QtTest>

using namespace pp;

namespace {

const QString canon = "http://www.canon.com/ns/printschema/inkjet/v100#";

PrinterCapabilities photoPrinter()
{
    PrinterCapabilities printer;
    printer.queueName = "Studio";
    printer.driverIdentity = "Canon E3600 series";
    printer.pageSizes = {{"ISOA4", "A4", 210, 297}, {"NorthAmerica4x6", "4x6", 101.6, 152.4}};
    printer.mediaTypes = {{"Plain", {}},
                          {"PhotographicGlossy", {}},
                          {"PhotographicMatte", {}},
                          {canon + "PhotoPaperPlusGlossy2", {}},
                          {canon + "GlossyPaperStandard", {}},
                          {"urn:other#GlossyPaperStandard", {}}};
    printer.colorOptions = {"Color"};
    printer.qualityOptions = {"Normal", "High"};
    return printer;
}

struct WindowsTestPrinter : FakeCupsBackend {
    Result<PrintTicket> resolve(const PrinterCapabilities &printer,
                                const PrintSelection &selection) const override
    {
        return win::select(printer, selection);
    }
};

}

class WindowsPrinting : public QObject
{
    Q_OBJECT

private slots:
    void queryOnlyLocalWsdPrinters()
    {
        const QString port = "WSD-12345678-1234-1234-1234-123456789abc";
        const QString location = "http://192.168.1.10:80/wsd/print";
        QCOMPARE(win::ippEndpoint(port, location), QUrl("http://192.168.1.10:631/ipp/print"));
        QVERIFY(win::ippEndpoint("USB001", location).isEmpty());
        QVERIFY(win::ippEndpoint(port, "http://192.0.2.10/wsd").isEmpty());
        QVERIFY(win::ippEndpoint(port, "http://localhost/wsd").isEmpty());
        QVERIFY(win::ippEndpoint(port, "http://192.168.1.10/office").isEmpty());
        QVERIFY(win::ippEndpoint(port, "http://user@192.168.1.10/wsd").isEmpty());
    }

    void readWifiPaper()
    {
        const QString model = "Example Printer";
        const QByteArray header = QByteArray::fromHex("020000000000000104");
        const auto field = [](int tag, QByteArray name, QByteArray value) {
            return QByteArray(1, char(tag)) + '\0' + char(name.size()) + name + '\0' +
                   char(value.size()) + value;
        };
        const QByteArray printer = field(0x41, "printer-make-and-model", "Example Printer");
        const QByteArray names = field(0x44, "media-ready", "na_index-4x6_4x6in");
        const QByteArray photo =
            field(0x4a, {}, "media-size") + field(0x34, {}, {}) + field(0x4a, {}, "x-dimension") +
            field(0x21, {}, QByteArray::fromHex("000027b0")) + field(0x4a, {}, "y-dimension") +
            field(0x21, {}, QByteArray::fromHex("00003b88")) + field(0x37, {}, {}) +
            field(0x4a, {}, "media-type") + field(0x44, {}, "photographic") + field(0x37, {}, {});
        const auto response = header + printer + names + field(0x34, "media-col-ready", {}) +
                              photo + field(0x34, {}, {}) + photo + '\x03';
        const auto ready = win::ippPaper(response, model);
        QCOMPARE(ready.size(), 1);
        QCOMPARE(ready.first().sizeMm, QSizeF(101.6, 152.4));
        QCOMPARE(ready.first().mediaType, QStringLiteral("photographic"));
        const auto canonReport = [&](const QByteArray &device) {
            auto reply = response;
            reply.replace(printer, field(0x41, "printer-make-and-model", device));
            reply.replace(field(0x44, {}, "photographic"), field(0x44, {}, "com.canon-mtgr"));
            return win::ippPaper(reply, QString::fromLatin1(device));
        };
        const auto glossy = canonReport("Canon E3600 series");
        QCOMPARE(glossy.size(), 1);
        QCOMPARE(glossy.first().alternateMediaType, QStringLiteral("com.canon-mtglossy"));
        auto rounded = response;
        rounded.replace(field(0x21, {}, QByteArray::fromHex("000027b0")),
                        field(0x21, {}, QByteArray::fromHex("000027b1")));
        QCOMPARE(win::ippPaper(rounded, model).size(), 1);
        const auto other = canonReport("Canon Other");
        QCOMPARE(other.size(), 1);
        QVERIFY(other.first().alternateMediaType.isEmpty());
        PrintTicket ticket;
        ticket.geometry = PaperGeometry::forPaper(defaultPapers().at(4), false);
        QVERIFY(paperMismatchWarning(ticket, ready).isEmpty());
        QVERIFY(win::ippPaper(response, "Another Printer").isEmpty());
        for (qsizetype i = 0; i < response.size(); ++i)
            QVERIFY(win::ippPaper(response.left(i), model).isEmpty());
        auto error = response;
        error[2] = 4;
        QVERIFY(win::ippPaper(error, model).isEmpty());
        const auto sizeReport = [&](const QByteArray &attribute) {
            return header + printer + field(0x44, attribute, "iso_a4_210x297mm") + '\x03';
        };
        QVERIFY(win::ippPaper(sizeReport("media-default"), model).isEmpty());
        const auto a4 = win::ippPaper(sizeReport("media-ready"), model);
        QCOMPARE(a4.size(), 1);
        QCOMPARE(a4.first().sizeMm, QSizeF(210, 297));
        QVERIFY(!paperMismatchWarning(ticket, a4).isEmpty());
    }

    void paperNamesFollowTheAppLanguage()
    {
        const auto restore = qScopeGuard([] { i18n::installLanguage("en"); });
        QFile file(QFINDTESTDATA("fixtures/windows-forms.xml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto media = win::capabilities(file.readAll(), {}).mediaTypes;
        QCOMPARE(media.size(), 3);
        QCOMPARE(media[0].option, QStringLiteral("Plain"));
        QCOMPARE(media[1].option, canon + "GlossyPaperStandard");
        for (const auto &code : {"en", "uk", "en"}) {
            QVERIFY(i18n::installLanguage(code));
            const bool ukrainian = i18n::activeLanguage() == "uk";
            QCOMPARE(printerMediaTypeLabel(media[0]),
                     ukrainian ? QStringLiteral("Звичайний папір") : QStringLiteral("Plain paper"));
            QCOMPARE(printerMediaTypeLabel(media[1]),
                     ukrainian ? QStringLiteral("Глянцевий фотопапір (GP-501)")
                               : QStringLiteral("Glossy Photo Paper (GP-501)"));
            QCOMPARE(printerMediaTypeLabel(media[2]), QStringLiteral("Studio paper"));
        }
    }

    void borderlessDependsOnSizeAndMedia()
    {
        QFile file(QFINDTESTDATA("fixtures/windows-borderless.xml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray xml = file.readAll();
        const QByteArray photo = QByteArray(xml).replace("k:PrintTicketSettings", "k:None");
        const QByteArray smallOnly = QByteArray(photo).replace(
            R"(k:ISOA4" constrained="k:None)", R"(k:ISOA4" constrained="k:PrintTicketSettings)");
        const auto query = [&](const QByteArray &ticket) {
            if (!ticket.contains(":PhotoPaperPlusGlossy2") || !ticket.contains(":Borderless"))
                return QByteArray();
            return smallOnly;
        };
        auto printer = win::capabilities(xml, {}, query);
        printer.queueName = "Studio";
        const auto a4 = defaultPapers().first();
        const auto photoPaper = defaultPapers().at(4);
        const QString glossy = canon + "PhotoPaperPlusGlossy2";
        QVERIFY(!PrinterAdapter::supportsBorderless(printer, a4, false, glossy));
        QVERIFY(!PrinterAdapter::supportsBorderless(printer, photoPaper, false, "Plain"));
        QVERIFY(PrinterAdapter::supportsBorderless(printer, photoPaper, true, glossy));
        PrintSelection selection;
        selection.paper = a4;
        selection.mediaTypeOption = glossy;
        QVERIFY(win::select(printer, selection));
        selection.borderless = true;
        QVERIFY(!win::select(printer, selection));
        const auto unrestricted =
            win::capabilities(xml, {}, [&](const QByteArray &) { return photo; });
        QVERIFY(PrinterAdapter::supportsBorderless(unrestricted, a4, false, glossy));

        auto backend = std::make_shared<WindowsTestPrinter>();
        backend->printers.append(printer);
        printer.queueName = "USB";
        backend->printers.append(printer);
        MainWindow window(nullptr, backend);
        if (qEnvironmentVariableIsSet("PRINTYPO_NO_CUPS"))
            QVERIFY(QMetaObject::invokeMethod(
                &window, "applyDiscoveredPrinters",
                Q_ARG(QList<pp::PrinterCapabilities>, backend->printers)));
        auto *paper = window.findChild<QComboBox *>("paperSize");
        auto *media = window.findChild<QComboBox *>("mediaType");
        auto *borders = window.findChild<QComboBox *>("borderlessCombo");
        auto *queue = window.findChild<QComboBox *>("printerCombo");
        QVERIFY(paper && media && borders && queue);
        QTRY_VERIFY(media->findData(glossy) >= 0);
        const int on = borders->findData(int(BorderlessOverride::On));
        QVERIFY(on >= 0);
        const auto enabled = [&] {
            return borders->model()->index(on, 0).flags().testFlag(Qt::ItemIsEnabled);
        };
        paper->setCurrentIndex(paper->findData(a4.name));
        media->setCurrentIndex(media->findData("Plain"));
        QVERIFY(!enabled());
        media->setCurrentIndex(media->findData(glossy));
        QVERIFY(!enabled());
        paper->setCurrentIndex(paper->findData(photoPaper.name));
        QVERIFY(enabled());
        borders->setCurrentIndex(on);
        paper->setCurrentIndex(paper->findData(a4.name));
        QVERIFY(!enabled());
        QCOMPARE(borders->currentData().toInt(), int(BorderlessOverride::Off));
        QCOMPARE(media->currentData().toString(), glossy);

        paper->setCurrentIndex(paper->findData(photoPaper.name));
        QTest::keyClick(queue, Qt::Key_Down);
        media->setCurrentIndex(media->findData("Plain"));
        QTest::keyClick(queue, Qt::Key_Up);
        QCOMPARE(media->currentData().toString(), glossy);
        QVERIFY(enabled());
        borders->setCurrentIndex(on);
        QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::On);
        QTest::keyClick(queue, Qt::Key_Down);
        QCOMPARE(media->currentData().toString(), QStringLiteral("Plain"));
        QVERIFY(!enabled());
        QCOMPARE(borders->currentData().toInt(), int(BorderlessOverride::Off));
        QCOMPARE(window.document().pages.first().borderlessOverride, BorderlessOverride::Off);
        QCOMPARE(backend->submits, 0);
    }

    void draftDependsOnPaperType()
    {
        QFile file(QFINDTESTDATA("fixtures/windows-borderless.xml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray xml = file.readAll();
        const auto query = [&](const QByteArray &ticket) {
            if (ticket.contains(":Plain"))
                return xml;
            return QByteArray(xml).replace(R"(k:Draft" constrained="k:None)",
                                           R"(k:Draft" constrained="k:PrintTicketSettings)");
        };
        auto printer = win::capabilities(xml, {}, query);
        printer.queueName = "Studio";
        PrintSelection selection;
        selection.paper = defaultPapers().first();
        selection.draftQuality = true;
        QVERIFY(win::select(printer, selection));
        const QString pp201 = canon + "PhotoPaperPlusGlossy2";
        const QString gp501 = canon + "GlossyPaperStandard";
        for (const auto &type : {pp201, gp501}) {
            selection.mediaTypeOption = type;
            const auto result = win::select(printer, selection);
            QVERIFY(!result);
            QCOMPARE(result.error().code, QStringLiteral("quality-unsupported"));
        }
        auto unrestricted = win::capabilities(xml, {}, [&](const QByteArray &) { return xml; });
        unrestricted.queueName = "Studio";
        QVERIFY(win::select(unrestricted, selection));

        auto backend = std::make_shared<WindowsTestPrinter>();
        backend->printers.append(printer);
        printer.queueName = "USB";
        backend->printers.append(printer);
        MainWindow window(nullptr, backend);
        if (qEnvironmentVariableIsSet("PRINTYPO_NO_CUPS"))
            QVERIFY(QMetaObject::invokeMethod(
                &window, "applyDiscoveredPrinters",
                Q_ARG(QList<pp::PrinterCapabilities>, backend->printers)));
        auto *media = window.findChild<QComboBox *>("mediaType");
        auto *quality = window.findChild<QComboBox *>("qualityCombo");
        auto *paper = window.findChild<QComboBox *>("paperSize");
        auto *queue = window.findChild<QComboBox *>("printerCombo");
        QVERIFY(media && quality && paper && queue);
        QTRY_VERIFY(media->findData(gp501) >= 0);
        const auto draftEnabled = [&] {
            return quality->model()->index(2, 0).flags().testFlag(Qt::ItemIsEnabled);
        };
        paper->setCurrentIndex(paper->findData(defaultPapers().first().name));
        media->setCurrentIndex(media->findData("Plain"));
        QVERIFY(draftEnabled());
        quality->setCurrentIndex(2);
        QVERIFY(window.document().draftQuality);
        media->setCurrentIndex(media->findData(pp201));
        QVERIFY(!draftEnabled());
        QCOMPARE(quality->currentIndex(), 1);
        QVERIFY(!window.document().draftQuality && !window.document().fineQuality);
        media->setCurrentIndex(media->findData(gp501));
        QVERIFY(!draftEnabled());
        media->setCurrentIndex(0);
        QVERIFY(draftEnabled());
        quality->setCurrentIndex(2);
        paper->setCurrentIndex(paper->findData(defaultPapers().at(4).name));
        QVERIFY(!draftEnabled());
        QCOMPARE(quality->currentIndex(), 1);
        QVERIFY(!window.document().draftQuality && !window.document().fineQuality);

        media->setCurrentIndex(media->findData(pp201));
        QTest::keyClick(queue, Qt::Key_Down);
        media->setCurrentIndex(media->findData("Plain"));
        QVERIFY(draftEnabled());
        quality->setCurrentIndex(2);
        QVERIFY(window.document().draftQuality);
        QTest::keyClick(queue, Qt::Key_Up);
        QCOMPARE(media->currentData().toString(), pp201);
        QVERIFY(!draftEnabled());
        QCOMPARE(quality->currentIndex(), 1);
        QVERIFY(!window.document().draftQuality && !window.document().fineQuality);
        QCOMPARE(backend->submits, 0);
    }

    void batchQualityFollowsPaper_data()
    {
        QTest::addColumn<QString>("paper");
        QTest::addColumn<bool>("draft");
        QTest::newRow("plain") << QStringLiteral("A4") << true;
        QTest::newRow("glossy") << QStringLiteral("10 × 15 cm") << false;
    }

    void batchQualityFollowsPaper()
    {
        QFETCH(QString, paper);
        QFETCH(bool, draft);
        auto printer = photoPrinter();
        printer.qualityOptions.append("Draft");
        printer.draftMediaTypes = QStringList{"Plain"};
        auto backend = std::make_shared<WindowsTestPrinter>();
        backend->printers.append(printer);
        MainWindow window(nullptr, backend);
        if (qEnvironmentVariableIsSet("PRINTYPO_NO_CUPS"))
            QVERIFY(QMetaObject::invokeMethod(
                &window, "applyDiscoveredPrinters",
                Q_ARG(QList<pp::PrinterCapabilities>, backend->printers)));
        auto *quality = window.findChild<QComboBox *>("qualityCombo");
        auto *queue = window.findChild<QComboBox *>("printerCombo");
        QVERIFY(quality && queue);
        QTRY_COMPARE(queue->currentData().toString(), printer.queueName);
        quality->setCurrentIndex(2);
        QVERIFY(window.document().draftQuality);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("before.ppj");
        QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, path)));
        QVERIFY(QFileInfo::exists(path));
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = window.findChild<QDialog *>("batchPhotosDialog");
            QVERIFY(dialog);
            auto cancel = qScopeGuard([&] { dialog->reject(); });
            auto *papers = dialog->findChild<QComboBox *>("batchPhotosPaper");
            auto *create = dialog->findChild<QPushButton *>("batchPhotosCreate");
            QVERIFY(papers && create);
            const int index = papers->findData(paper);
            QVERIFY(index >= 0);
            papers->setCurrentIndex(index);
            QTRY_VERIFY(create->isEnabled());
            cancel.dismiss();
            create->click();
        });
        const QStringList photos{":/icons/printypo-32.png"};
        QVERIFY(QMetaObject::invokeMethod(&window, "createPhotoBatch", Q_ARG(QStringList, photos)));
        const auto document = window.document();
        QCOMPARE(document.pages.first().frames.size(), 1);
        QCOMPARE(document.pages.first().paper.name, paper);
        QCOMPARE(document.draftQuality, draft);
        QVERIFY(!document.fineQuality);
        QCOMPARE(quality->currentIndex(), draft ? 2 : 1);
    }

    void checkWindowsMedia()
    {
        const auto printer = photoPrinter();
        PrintSelection selection;
        selection.paper = defaultPapers().first();
        selection.mediaTypeOption = "PhotographicGlossy";
        const auto a4 = win::select(printer, selection);
        QVERIFY(a4);
        const LoadedPaper plain{{210, 297}, "stationery"};
        const LoadedPaper glossy{{210, 297}, "photographic-glossy"};
        const auto warning = paperMismatchWarning(a4.value(), {plain});
        QVERIFY(warning.contains("Glossy"));
        QVERIFY(warning.contains("Plain paper"));
        QVERIFY(paperMismatchWarning(a4.value(), {plain, glossy}).isEmpty());
        QVERIFY(paperMismatchWarning(a4.value(), {{{210, 297}, {}}}).isEmpty());
        selection.mediaTypeOption = "PhotographicMatte";
        const auto matte = win::select(printer, selection);
        QVERIFY(matte);
        QVERIFY(paperMismatchWarning(matte.value(), {glossy}).contains("Matte"));

        const LoadedPaper photo{{101.6, 152.4}, "com.canon-mtgr", "com.canon-mtglossy"};
        for (int index : {4, 5}) {
            selection.paper = defaultPapers().at(index);
            for (const auto &option : {"PhotoPaperPlusGlossy2", "GlossyPaperStandard"}) {
                selection.mediaTypeOption = canon + option;
                const auto ticket = win::select(printer, selection);
                QVERIFY(ticket);
                QCOMPARE(ticket->mediaTypeOption, selection.mediaTypeOption);
                QVERIFY(paperMismatchWarning(ticket.value(), {photo}).isEmpty());
                QVERIFY(!paperMismatchWarning(ticket.value(), {plain}).isEmpty());
            }
            selection.mediaTypeOption = "Plain";
            const auto normal = win::select(printer, selection);
            QVERIFY(normal);
            const auto message = paperMismatchWarning(normal.value(), {photo});
            QVERIFY(message.contains("Plain paper"));
            QVERIFY(message.contains("PP-201"));
            selection.mediaTypeOption = "urn:other#GlossyPaperStandard";
            const auto unknown = win::select(printer, selection);
            QVERIFY(unknown);
            QVERIFY(paperMismatchWarning(unknown.value(), {photo}).isEmpty());
            QVERIFY(!paperMismatchWarning(unknown.value(), {plain}).isEmpty());
        }
    }

    void cancelWrongPaperType()
    {
        struct Printer : WindowsTestPrinter {
            QList<LoadedPaper> loadedPaper(const PrinterCapabilities &) const override
            {
                return {{{210, 297}, "stationery"}};
            }
        };
        const bool disabled = qEnvironmentVariableIsSet("PRINTYPO_NO_CUPS");
        const auto restore = qScopeGuard([&] {
            if (disabled)
                qputenv("PRINTYPO_NO_CUPS", "1");
        });
        qunsetenv("PRINTYPO_NO_CUPS");
        auto backend = std::make_shared<Printer>();
        backend->printers.append(photoPrinter());
        MainWindow window(nullptr, backend);
        auto *media = window.findChild<QComboBox *>("mediaType");
        auto *print = window.findChild<QPushButton *>("printButton");
        QVERIFY(media && print);
        const QString glossy = canon + "GlossyPaperStandard";
        QTRY_VERIFY(media->findData(glossy) >= 0);
        window.addDroppedFiles({":/icons/printypo-32.png"});
        media->setCurrentIndex(media->findData(glossy));
        const auto before = window.document();
        QString warning;
        bool defaultsToNo = false;
        QTimer answer;
        connect(&answer, &QTimer::timeout, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warning = box->text();
                defaultsToNo = box->defaultButton() == box->button(QMessageBox::No);
                box->done(QMessageBox::No);
            }
        });
        answer.start(5);
        QVERIFY(print->isEnabled());
        print->click();
        QTRY_VERIFY(print->isEnabled());
        QVERIFY2(warning.contains("GP-501"), qPrintable(warning));
        QVERIFY(warning.contains("Plain paper"));
        QVERIFY(defaultsToNo);
        QCOMPARE(backend->submits, 0);
        QCOMPARE(window.document(), before);
        QCOMPARE(media->currentData().toString(), glossy);
    }

    void landscapeMarginsMatchTheSheet()
    {
        auto backend = std::make_shared<WindowsTestPrinter>();
        auto printer = photoPrinter();
        printer.pageSizes[1].imageableMm = QRectF(3.4, 3, 95, 145);
        printer.pageSizes[1].imageableKnown = true;
        backend->printers.append(printer);
        MainWindow window(nullptr, backend);
        if (qEnvironmentVariableIsSet("PRINTYPO_NO_CUPS"))
            QVERIFY(QMetaObject::invokeMethod(
                &window, "applyDiscoveredPrinters",
                Q_ARG(QList<pp::PrinterCapabilities>, backend->printers)));
        auto *orientation = window.findChild<QComboBox *>("pageOrientation");
        auto *paper = window.findChild<QComboBox *>("paperSize");
        auto *borders = window.findChild<QComboBox *>("borderlessCombo");
        auto *fill = window.findChild<QPushButton *>("fillButton");
        auto *margin = window.findChild<QDoubleSpinBox *>("photoPageMargin");
        auto *hint = window.findChild<QLabel *>("paperHint");
        auto *print = window.findChild<QPushButton *>("printButton");
        QVERIFY(orientation && paper && borders && fill && margin && hint && print);
        auto *queue = window.findChild<QComboBox *>("printerCombo");
        QVERIFY(queue);
        QTRY_COMPARE(queue->currentData().toString(), printer.queueName);
        orientation->setCurrentIndex(1);
        paper->setCurrentText(QStringLiteral("10 × 15 cm"));
        borders->setCurrentIndex(borders->findData(int(BorderlessOverride::Off)));
        window.addDroppedFiles({":/icons/printypo-32.png"});
        QVERIFY(window.waitForPreview());
        fill->click();
        margin->setValue(0);
        QCOMPARE(sheetSizeMm(window.document().pages.first()), QSizeF(150, 100));
        QString warning;
        QTimer answer;
        connect(&answer, &QTimer::timeout, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warning = box->text();
                box->done(QMessageBox::No);
            }
        });
        answer.start(5);
        QVERIFY(print->isEnabled());
        print->click();
        QVERIFY2(warning.contains("cut off"), qPrintable(warning));
        QCOMPARE(backend->submits, 0);
        QStringList margins;
        for (double mm : {2.0, 3.4, 3.0, 1.6})
            margins << QLocale().toString(mm, 'f', 1);
        const QString expected = margins.join(" / ");
        QVERIFY2(hint->text().contains(expected), qPrintable(hint->text()));
        QVERIFY2(warning.contains(expected), qPrintable(warning));

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto path = dir.filePath("portrait.png");
        QImage portrait(100, 150, QImage::Format_RGB32);
        portrait.fill(Qt::blue);
        QVERIFY(portrait.save(path));
        orientation->setCurrentIndex(2);
        QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
        window.addDroppedFiles({path});
        QVERIFY(window.waitForPreview());
        fill->click();
        margin->setValue(0);
        QVERIFY(window.document().pages.first().landscape);
        QVERIFY(!window.document().pages.last().landscape);
        warning.clear();
        print->click();
        QVERIFY2(warning.contains("Landscape") && warning.contains(expected), qPrintable(warning));
        QVERIFY2(warning.contains("Portrait") && warning.contains(hint->text().section('\n', -1)),
                 qPrintable(warning));
        QCOMPARE(backend->submits, 0);
    }

    void onlyUseReportedTrayMedia()
    {
        const QString first = "\\Printer.Layout.InputBins.Tray1:";
        const QString second = "\\Printer.Layout.InputBins.Tray2:";
        QMap<QString, QString> values{{"\\Printer.Layout:MediaSize", "iso_a4_210x297mm"},
                                      {first + "MediaType", "photographic"}};
        QVERIFY(win::trayPaper(values).isEmpty());
        values[first + "MediaSize"] = "na_index-4x6_4x6in";
        values[second + "MediaSize"] = "iso_a4_210x297mm";
        values[second + "Level"] = "0";
        auto paper = win::trayPaper(values);
        QCOMPARE(paper.size(), 1);
        QCOMPARE(paper.first().sizeMm, QSizeF(101.6, 152.4));
        QCOMPARE(paper.first().mediaType, QStringLiteral("photographic"));
        PrintTicket ticket;
        ticket.geometry = PaperGeometry::forPaper(defaultPapers().at(4), false);
        QVERIFY(paperMismatchWarning(ticket, paper).isEmpty());
        values[second + "Level"] = "20";
        QCOMPARE(win::trayPaper(values).size(), 2);
        values[first + "Installed"] = "0";
        paper = win::trayPaper(values);
        QCOMPARE(paper.size(), 1);
        QCOMPARE(paper.first().sizeMm, QSizeF(210, 297));
        QVERIFY(paper.first().mediaType.isEmpty());
        QVERIFY(!paperMismatchWarning(ticket, paper).isEmpty());
        values[second + "MediaSize"] = "unknown";
        QVERIFY(win::trayPaper(values).isEmpty());
    }

    void offerOnlyPhysicalForms()
    {
        QFile file(QFINDTESTDATA("fixtures/windows-forms.xml"));
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto printer = win::capabilities(file.readAll(), {{210, 297}, {297, 420}});
        QCOMPARE(printer.pageSizes.size(), 1);
        QCOMPARE(printer.pageSizes.first().option, QStringLiteral("ISOA4"));
    }

    void refuseDriverSubstitutions()
    {
        PrintTicket ticket;
        ticket.driverPageSizeOption = "NorthAmerica4x6";
        ticket.mediaTypeOption = "urn:example#PhotoPaperPlusGlossy2";
        ticket.qualityOption = "High";
        ticket.colorOption = "Color";
        ticket.duplexOption = "OneSided";
        ticket.geometry.borderless = true;
        ticket.copies = 3;
        const QByteArray xml = win::requestXml(ticket);
        QVERIFY(win::checkSettings(ticket, xml));
        QVERIFY(win::checkSettings(ticket, QByteArray(xml).replace("v0", "driver")));
        for (const auto &value : {"NorthAmerica4x6", "PhotoPaperPlusGlossy2", "High", "Color",
                                  "OneSided", "Portrait", "Borderless", "None"}) {
            const QByteArray changed =
                QByteArray(xml).replace(QByteArray(":") + value + '"', ":Other\"");
            QVERIFY2(!win::checkSettings(ticket, changed), value);
        }
        QVERIFY(!win::checkSettings(ticket, QByteArray(xml).replace(">1<", ">3<")));
        QVERIFY(!win::checkSettings(ticket, QByteArray(xml).replace("urn:example", "urn:other")));

        const QByteArray layout =
            R"(<psf:Feature name="psk:JobNUpAllDocumentsContiguously"><psf:Option>)"
            R"(<psf:ScoredProperty name="psk:PagesPerSheet"><psf:Value xsi:type="xsd:integer">)"
            "1</psf:Value></psf:ScoredProperty></psf:Option></psf:Feature>";
        const auto withLayout = [&](const QByteArray &feature) {
            QByteArray settings = xml;
            settings.insert(settings.indexOf("</psf:PrintTicket>"), feature);
            return win::checkSettings(ticket, settings);
        };
        QVERIFY(withLayout(layout));
        QVERIFY(!withLayout(QByteArray(layout).replace(">1<", ">2<")));
        QVERIFY(!withLayout(QByteArray(layout).replace(
            "<psf:Option>", "<psf:Option name=\"psk:PagesPerSheet_2\">")));

        const QList<LoadedPaper> ready{{QSizeF(210, 297), {}}};
        ticket.geometry = PaperGeometry::forPaper(defaultPapers().at(4), false);
        QVERIFY(!paperMismatchWarning(ticket, ready).isEmpty());
        QCOMPARE(ticket.geometry.sheetSizeMm(), QSizeF(100, 150));
    }

    void mixedPagesKeepFiveMillimetreMargins()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        DocumentSnapshot document;
        const auto paper = defaultPapers().at(4);
        for (bool landscape : {true, false}) {
            Page page;
            page.landscape = landscape;
            page.paper = paper;
            Frame frame;
            frame.id = makeId("frame");
            frame.sourcePath = dir.filePath(frame.id + ".png");
            frame.width = landscape ? 140 : 90;
            frame.height = landscape ? 90 : 140;
            frame.cx = 5 + frame.width / 2;
            frame.cy = 5 + frame.height / 2;
            frame.fit = FitMode::Fill;
            QImage image(int(frame.width * 3), int(frame.height * 3), QImage::Format_RGB32);
            image.setColorSpace(QColorSpace(QColorSpace::SRgb));
            image.fill(landscape ? Qt::red : Qt::blue);
            QVERIFY(image.save(frame.sourcePath));
            frame.sourceSha256 = fileSha256(frame.sourcePath);
            page.frames.append(frame);
            document.pages.append(page);
        }
        ImageStore store;
        PageRenderer renderer(store);
        PrintSelection selection;
        selection.paper = paper;
        selection.landscape = true;
        selection.mediaTypeOption = canon + "PhotoPaperPlusGlossy2";
        auto ticket = win::select(photoPrinter(), selection);
        QVERIFY(ticket);
        QCOMPARE(ticket->geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));
        ticket->printResolutionDpi = 254;
        const auto pdf = renderer.writePdf(document, dir.filePath("print.pdf"), {},
                                           printRenderOptions(ticket.value()));
        QVERIFY(pdf);
        QCOMPARE(pdf->rasters.size(), 2);
        QFile file(pdf->path);
        QVERIFY(file.open(QIODevice::ReadOnly));

#ifdef Q_OS_WIN
        const HDC dc = CreateCompatibleDC(nullptr);
        QVERIFY(dc);
        const auto release = qScopeGuard([&] { DeleteDC(dc); });
        const HBITMAP bitmap = CreateBitmap(950, 1450, 1, 32, nullptr);
        QVERIFY(bitmap);
        const auto previous = SelectObject(dc, bitmap);
        const auto restore = qScopeGuard([&] {
            SelectObject(dc, previous);
            DeleteObject(bitmap);
        });
#endif
        for (int i = 0; i < 2; ++i) {
            const auto &raster = pdf->rasters.at(i);
            QCOMPARE(raster.placementMm, QRectF(0, 0, 100, 150));
            const QImage image = raster.read(file);
            QCOMPARE(image.size(), QSize(1000, 1500));
#ifdef Q_OS_WIN
            const QPoint offset(34, 30);
            QVERIFY(win::drawPage(dc, image, raster.placementMm, {254, 254}, offset));
#endif
            const auto check = [&](int inset, QColor colour) {
                for (const QPoint &point : {QPoint(inset, 750), QPoint(999 - inset, 750),
                                            QPoint(500, inset), QPoint(500, 1499 - inset)}) {
                    QCOMPARE(image.pixelColor(point), colour);
#ifdef Q_OS_WIN
                    const QPoint p = point - offset;
                    QCOMPARE(GetPixel(dc, p.x(), p.y()),
                             RGB(colour.red(), colour.green(), colour.blue()));
#endif
                }
            };
            check(48, Qt::white);
            check(52, i == 0 ? Qt::red : Qt::blue);
        }
    }

#ifdef Q_OS_WIN
    void installedDriver()
    {
        const QString queue = qEnvironmentVariable("PRINTYPO_TEST_PRINTER");
        if (queue.isEmpty())
            QSKIP("Set PRINTYPO_TEST_PRINTER for a read-only check.");
        const auto printer = win::inspectPrinter(queue);
        QVERIFY(printer);
        QVERIFY(!printer->pageSizes.isEmpty());
        const auto backend = createPrintBackend();
        qInfo() << printer->pageSizes.size() << "paper modes," << printer->mediaTypes.size()
                << "media types";
        const auto ready = backend->loadedPaper(printer.value());
        qInfo() << ready.size() << "reported tray sizes";
        for (const auto &loaded : ready)
            qInfo() << "Ready" << loaded.sizeMm << loaded.mediaType;
        if (!ready.isEmpty()) {
            const auto size = ready.first().sizeMm;
            PrintSelection selection;
            selection.paper =
                defaultPapers().at(samePaperSize(size.width(), size.height(), 210, 297) ? 0 : 4);
            for (const auto &media : printer->mediaTypes) {
                selection.mediaTypeOption = media.option;
                const auto ticket = backend->resolve(printer.value(), selection);
                if (ticket)
                    qInfo() << media.option.section('#', -1)
                            << (paperMismatchWarning(ticket.value(), ready).isEmpty() ? "no warning"
                                                                                      : "warning");
            }
        }
        for (int index : {0, 4, 5}) {
            PrintSelection selection;
            selection.queueName = queue;
            selection.paper = defaultPapers().at(index);
            selection.borderless = index == 5;
            selection.color = index != 0;
            selection.draftQuality = index == 0;
            selection.landscape = index == 4;
            const auto ticket = backend->resolve(printer.value(), selection);
            if (!ticket)
                QFAIL(qPrintable(ticket.error().code));
            QVERIFY(ticket->valid);
            QVERIFY(ticket->geometry.imageableKnown);
            qInfo() << ticket->driverPageSizeOption << ticket->geometry.imageableMm
                    << ticket->printResolutionDpi;
            if (index == 4) {
                selection.draftQuality = true;
                const auto draft = backend->resolve(printer.value(), selection);
                if (draft)
                    QCOMPARE(draft->quality, PrintQuality::Draft);
                else
                    QCOMPARE(draft.error().code, QStringLiteral("quality-unsupported"));
            }
        }
    }
#endif
};

QTEST_MAIN(WindowsPrinting)
#include "tst_windows_printing.moc"
