#include "AppSettings.h"
#include "CupsBackend.h"
#include "MainWindow.h"
#include "PaperCatalog.h"
#include "PrinterCatalog.h"

#include <cups/cups.h>
#include <poll.h>
#include <sys/socket.h>

#include <QComboBox>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <thread>

using namespace pp;

namespace {

using Message = std::unique_ptr<ipp_t, decltype(&ippDelete)>;

void addPrinter(ipp_t *response, const QByteArray &deviceUri, bool acceptingJobs,
                const QByteArray &model)
{
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_NAME, "printer-name", nullptr, "Studio");
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_TEXT, "printer-info", nullptr, "Studio Photos");
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_URI, "printer-uri-supported", nullptr,
                 "ipp://localhost/printers/Studio");
    ippAddBoolean(response, IPP_TAG_PRINTER, "printer-is-accepting-jobs", acceptingJobs);
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_URI, "device-uri", nullptr,
                 deviceUri.constData());
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_TEXT, "printer-make-and-model", nullptr,
                 model.constData());
}

void addMedia(ipp_t *response, bool borderless, bool glossyOnly, QSize paper)
{
    Message fixed(ippNew(), ippDelete);
    ippAddInteger(fixed.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "x-dimension", paper.width());
    ippAddInteger(fixed.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "y-dimension", paper.height());
    Message roll(ippNew(), ippDelete);
    ippAddInteger(roll.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "x-dimension", 10160);
    ippAddRange(roll.get(), IPP_TAG_ZERO, "y-dimension", 10000, 30000);
    const ipp_t *sizes[] = {fixed.get(), roll.get()};
    ippAddCollections(response, IPP_TAG_PRINTER, "media-size-supported", 2, sizes);
    Message sheet(ippNew(), ippDelete);
    ippAddCollection(sheet.get(), IPP_TAG_ZERO, "media-size", fixed.get());
    for (const char *name :
         {"media-left-margin", "media-top-margin", "media-right-margin", "media-bottom-margin"})
        ippAddInteger(sheet.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, name, borderless ? 0 : 300);
    if (glossyOnly)
        ippAddString(sheet.get(), IPP_TAG_ZERO, IPP_TAG_KEYWORD, "media-type", nullptr,
                     "photographic-glossy");
    ippAddCollection(response, IPP_TAG_PRINTER, "media-col-database", sheet.get());
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, "media-type-supported", nullptr,
                 "photographic-glossy");
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, "print-color-mode-supported", nullptr,
                 "color");
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, "sides-supported", nullptr,
                 "one-sided");
    const int qualities[] = {3, 4, 5};
    ippAddIntegers(response, IPP_TAG_PRINTER, IPP_TAG_ENUM, "print-quality-supported", 3,
                   qualities);
    ippAddInteger(response, IPP_TAG_PRINTER, IPP_TAG_ENUM, "print-quality-default", 5);
}

struct FakeQueue {
    QByteArray model = "Example Photo 1000";
    QByteArray deviceUri = "file:/dev/null";
    QByteArray namedDeviceUri;
    bool acceptingJobs = true;
    bool offline = false;
    QSize paper{21000, 29700};
    QList<QSize> readySizes;
    QByteArrayList readyTypes;
    QByteArray readyName;
    int readyQueries = 0;
    bool borderless = false;
    bool glossyOnly = false;
    QByteArray mediaPath;
    bool failMediaQuery = false;
    bool unsupportedQuality = false;
    int mediaQueries = 0;
    int jobs = 0;
    int copies = 0;
    QByteArray document;

    void addReadyMedia(ipp_t *response)
    {
        ++readyQueries;
        ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, "media-default", nullptr,
                     "iso_a4_210x297mm");
        if (!readyName.isEmpty())
            ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_KEYWORD, "media-ready", nullptr,
                         readyName.constData());
        ipp_attribute_t *ready = nullptr;
        for (qsizetype i = 0; i < readySizes.size(); ++i) {
            const QSize size = readySizes.at(i);
            Message dimensions(ippNew(), ippDelete);
            ippAddInteger(dimensions.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "x-dimension",
                          size.width());
            ippAddInteger(dimensions.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "y-dimension",
                          size.height());
            Message media(ippNew(), ippDelete);
            ippAddCollection(media.get(), IPP_TAG_ZERO, "media-size", dimensions.get());
            if (!readyTypes.value(i).isEmpty())
                ippAddString(media.get(), IPP_TAG_ZERO, IPP_TAG_KEYWORD, "media-type", nullptr,
                             readyTypes.at(i).constData());
            if (ready)
                ippSetCollection(response, &ready, ippGetCount(ready), media.get());
            else
                ready = ippAddCollection(response, IPP_TAG_PRINTER, "media-col-ready", media.get());
        }
    }

    void reply(http_t *http)
    {
        httpSetTimeout(http, 2, nullptr, nullptr);
        char path[1024];
        const auto method = httpReadRequest(http, path, sizeof(path));
        if (method == HTTP_STATE_ERROR || httpUpdate(http) != HTTP_STATUS_OK)
            return;
        if (method != HTTP_STATE_POST) {
            httpWriteResponse(http, HTTP_STATUS_NOT_FOUND);
            return;
        }
        if (httpGetExpect(http) == HTTP_STATUS_CONTINUE)
            httpWriteResponse(http, HTTP_STATUS_CONTINUE);
        Message request(ippNew(), ippDelete);
        if (ippRead(http, request.get()) != IPP_STATE_DATA)
            return;
        Message response(ippNewResponse(request.get()), ippDelete);
        switch (ippGetOperation(request.get())) {
        case IPP_OP_CUPS_GET_PRINTERS:
            addPrinter(response.get(), deviceUri, acceptingJobs, model);
            if (offline) {
                const char *reasons[] = {"marker-supply-low-warning", "offline-report"};
                ippAddStrings(response.get(), IPP_TAG_PRINTER, IPP_TAG_KEYWORD,
                              "printer-state-reasons", 2, nullptr, reasons);
            }
            break;
        case IPP_OP_GET_PRINTER_ATTRIBUTES: {
            ++mediaQueries;
            mediaPath = path;
            if (failMediaQuery) {
                ippSetStatusCode(response.get(), IPP_STATUS_ERROR_SERVICE_UNAVAILABLE);
                break;
            }
            addPrinter(response.get(), namedDeviceUri.isEmpty() ? deviceUri : namedDeviceUri,
                       acceptingJobs, model);
            addMedia(response.get(), borderless, glossyOnly, paper);
            auto *fields = ippFindAttribute(request.get(), "requested-attributes", IPP_TAG_KEYWORD);
            if (ippContainsString(fields, "media-col-ready") &&
                ippContainsString(fields, "media-ready")) {
                addReadyMedia(response.get());
            }
            break;
        }
        case IPP_OP_PRINT_JOB:
            ++jobs;
            if (auto *attr = ippFindAttribute(request.get(), "copies", IPP_TAG_INTEGER))
                copies = ippGetInteger(attr, 0);
            char buffer[1024];
            while (const auto count = httpRead2(http, buffer, sizeof(buffer))) {
                if (count < 0)
                    return;
                document.append(buffer, count);
            }
            if (unsupportedQuality)
                ippAddInteger(response.get(), IPP_TAG_UNSUPPORTED_GROUP, IPP_TAG_ENUM,
                              "print-quality", 5);
            ippAddInteger(response.get(), IPP_TAG_JOB, IPP_TAG_INTEGER, "job-id", 42);
            break;
        default:
            ippSetStatusCode(response.get(), IPP_STATUS_ERROR_NOT_FOUND);
        }
        httpSetField(http, HTTP_FIELD_CONNECTION, "close");
        httpSetField(http, HTTP_FIELD_CONTENT_TYPE, "application/ipp");
        httpSetLength(http, ippLength(response.get()));
        httpWriteResponse(http, HTTP_STATUS_OK);
        ippWrite(http, response.get());
    }

    std::jthread serve(QTcpServer &server)
    {
        server.pauseAccepting();
        const int listener = int(server.socketDescriptor());
        return std::jthread([this, listener](const std::stop_token &stop) {
            pollfd fd{listener, POLLIN, 0};
            while (!stop.stop_requested()) {
                if (poll(&fd, 1, 50) <= 0)
                    continue;
                std::unique_ptr<http_t, decltype(&httpClose)> connection(
                    httpAcceptConnection(listener, 1), httpClose);
                if (!connection)
                    continue;
                const std::stop_callback interrupt(
                    stop, [fd = httpGetFd(connection.get())] { shutdown(fd, SHUT_RDWR); });
                reply(connection.get());
            }
        });
    }
};
}

class TestCups : public QObject
{
    Q_OBJECT

    QTemporaryDir dir;
    QTcpServer server;

    static bool finishBackgroundWork()
    {
        if (!QThreadPool::globalInstance()->waitForDone(15000))
            return false;
        QCoreApplication::sendPostedEvents();
        return true;
    }

    static bool waitForPrinters(MainWindow &window)
    {
        if (!finishBackgroundWork())
            return false;
        auto *refresh = window.findChild<QPushButton *>(QStringLiteral("recheckPrinterButton"));
        return refresh && refresh->isEnabled();
    }

private slots:
    void initTestCase()
    {
        QVERIFY(dir.isValid());
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, dir.path());
        QCoreApplication::setOrganizationName(QStringLiteral("PrintypoTest"));
        QVERIFY2(server.listen(QHostAddress::LocalHost), qPrintable(server.errorString()));
        const QByteArray host = server.serverAddress().toString().toLatin1();
        const QByteArray endpoint = host + ":" + QByteArray::number(server.serverPort());
        QVERIFY(qputenv("DBUS_SYSTEM_BUS_ADDRESS",
                        "unix:path=" + QFile::encodeName(dir.filePath(QStringLiteral("no-bus")))));
        QVERIFY(qputenv("CUPS_SERVER", endpoint));
        QVERIFY(qunsetenv("PRINTYPO_NO_CUPS"));
        QVERIFY(qputenv("XDG_DATA_HOME", QFile::encodeName(dir.path())));
        cupsSetServer(endpoint.constData());
        cupsSetUser("printypo-test");
        QCOMPARE(QByteArray(cupsServer()), host);
        QCOMPARE(ippPort(), server.serverPort());
    }

    void printersCommand()
    {
        FakeQueue queue;
        queue.acceptingJobs = false;
        auto worker = queue.serve(server);
        QProcess process;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("HOME"), dir.path());
        environment.insert(QStringLiteral("XDG_CONFIG_HOME"), dir.path());
        process.setProcessEnvironment(environment);
        process.start(QStringLiteral(PRINTYPO_BINARY), {QStringLiteral("--printers")});
        QVERIFY(process.waitForFinished(10000));
        QCOMPARE(process.exitStatus(), QProcess::NormalExit);
        QVERIFY2(process.exitCode() == 0, process.readAllStandardError().constData());
        const auto result = QJsonDocument::fromJson(process.readAllStandardOutput());
        QVERIFY(result.isObject());
        const auto printer = capabilitiesFromJson(result.object());
        QCOMPARE(printer.queueName, QStringLiteral("Studio"));
        QCOMPARE(printer.displayName, QStringLiteral("Studio Photos"));
        QVERIFY(!printer.online);
        QCOMPARE(printer.driverIdentity, QStringLiteral("ipp"));
        QCOMPARE(printer.pageSizes.size(), 1);
        const auto &a4 = printer.pageSizes.front();
        QVERIFY(a4.ippMedia);
        QVERIFY(a4.imageableKnown);
        QCOMPARE(a4.widthMm, 210);
        QCOMPARE(a4.heightMm, 297);
        QCOMPARE(a4.imageableMm, QRectF(3, 3, 204, 291));
        QCOMPARE(printer.customMediaRangesMm.value_or(QList<QRectF>{}),
                 QList<QRectF>{QRectF(101.6, 100, 0, 200)});
        QCOMPARE(printer.mediaTypes.size(), 1);
        QVERIFY(printer.mediaTypes.front().photo);
        QCOMPARE(printer.mediaTypes.front().option, QStringLiteral("photographic-glossy"));
        QCOMPARE(printer.colorOptions, QStringList{QStringLiteral("color")});
        QCOMPARE(printer.duplexOptions, QStringList{QStringLiteral("one-sided")});
        QCOMPARE(printer.ippQualities, QList<int>({3, 4, 5}));
        QCOMPARE(printer.defaultIppQuality, 5);
    }

#ifdef Q_OS_MACOS
    void offlineQueueStillAcceptsJobs()
    {
        FakeQueue queue;
        queue.offline = true;
        queue.deviceUri = "ippusb://Studio._ipp._tcp.local./";
        auto scheduler = queue.serve(server);
        CupsBackend backend;
        const auto printers = backend.refresh();
        QVERIFY(printers && printers->size() == 1);
        QVERIFY(!printers->first().online);
        QCOMPARE(backend.checkConnection(printers->first()), PrinterConnection::NotDetected);
    }

    void connectionUsesDiscoveredDevice()
    {
        QTcpServer printer;
        QVERIFY(printer.listen(QHostAddress::LocalHost));
        printer.pauseAccepting();
        FakeQueue device;
        FakeQueue queue;
        queue.deviceUri = "ipp://127.0.0.1:" + QByteArray::number(printer.serverPort()) + "/photos";
        queue.namedDeviceUri = "ippusb://Studio._ipp._tcp.local./";
        auto scheduler = queue.serve(server);
        auto worker = device.serve(printer);
        CupsBackend backend;
        const auto printers = backend.refresh();
        QVERIFY(printers && printers->size() == 1);
        QCOMPARE(backend.checkConnection(printers->first()), PrinterConnection::Connected);
        worker.request_stop();
        worker.join();
        QCOMPARE(device.mediaPath, QByteArray("/photos"));
        QCOMPARE(device.jobs, 0);
    }
#endif

    void wifiBorderlessUsesDeviceMedia()
    {
        QTcpServer printer;
        QVERIFY(printer.listen(QHostAddress::LocalHost));
        printer.pauseAccepting();
        FakeQueue device;
        device.borderless = true;
        device.glossyOnly = true;
        FakeQueue queue;
        queue.borderless = true;
        queue.deviceUri = "ipp://127.0.0.1:" + QByteArray::number(printer.serverPort()) + "/photos";
        auto scheduler = queue.serve(server);
        auto worker = device.serve(printer);
        const auto printers = CupsBackend().refresh();
        worker.request_stop();
        worker.join();
        QVERIFY(printers);
        QCOMPARE(printers->size(), 1);
        const auto &studio = printers->front();
        QVERIFY(studio.borderlessSupported());
        QCOMPARE(device.mediaPath, QByteArray("/photos"));
        QCOMPARE(studio.pageSizes.front().borderlessMediaTypes,
                 QStringList{QStringLiteral("photographic-glossy")});
    }

    void undiscoveredDeviceCannotConfirmBorderless()
    {
        FakeQueue queue;
        queue.borderless = true;
        queue.deviceUri = "implicitclass://Studio/";
        auto worker = queue.serve(server);
        const auto printers = CupsBackend().refresh();
        QVERIFY(printers);
        QCOMPARE(printers->size(), 1);
        const auto &studio = printers->front();
        QVERIFY(studio.borderlessUnverified);
        QVERIFY(!studio.borderlessSupported());
    }

    void wifiDiscoveryRunsInBackground()
    {
        QTcpServer printer;
        QVERIFY(printer.listen(QHostAddress::LocalHost));
        printer.pauseAccepting();
        FakeQueue device;
        device.borderless = true;
        FakeQueue queue;
        queue.borderless = true;
        queue.deviceUri = "ipp://127.0.0.1:" + QByteArray::number(printer.serverPort()) + "/photos";
        auto scheduler = queue.serve(server);
        auto worker = device.serve(printer);
        MainWindow window;
        auto *refresh = window.findChild<QPushButton *>(QStringLiteral("recheckPrinterButton"));
        auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
        auto *combo = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
        QVERIFY(refresh && print && combo);
        QVERIFY(!refresh->isEnabled());
        QVERIFY(!print->isEnabled());
        QVERIFY(waitForPrinters(window));
        QCOMPARE(combo->currentData().toString(), QStringLiteral("Studio"));
        QVERIFY(print->isEnabled());
        refresh->click();
        QVERIFY(!refresh->isEnabled());
        QVERIFY(!print->isEnabled());
        LoadedProject project;
        project.document = window.document();
        project.document.printOptions = ProjectPrintOptions{QStringLiteral("USB"), {}, 2, false};
        QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                          Q_ARG(pp::LoadedProject, project)));
        QVERIFY(!print->isEnabled());
        QVERIFY(waitForPrinters(window));
        QCOMPARE(combo->currentIndex(), -1);
        QCOMPARE(window.document(), project.document);
        QVERIFY(print->isEnabled());
        worker.request_stop();
        worker.join();
        QCOMPARE(device.mediaQueries, 2);
    }

    void missingDefaultPrinterFallsBackOnlyAtStartup()
    {
        appSettings().setValue(QStringLiteral("printer/queue"), QStringLiteral("USB"));
        QVERIFY(qunsetenv("PRINTYPO_NO_SETTINGS"));
        const auto restore = qScopeGuard([] { qputenv("PRINTYPO_NO_SETTINGS", "1"); });
        FakeQueue queue;
        auto worker = queue.serve(server);
        MainWindow window;
        QVERIFY(waitForPrinters(window));
        auto *combo = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
        QVERIFY(combo);
        QCOMPARE(combo->currentData().toString(), QStringLiteral("Studio"));
        PrinterCapabilities wifi;
        wifi.queueName = QStringLiteral("WiFi");
        wifi.displayName = QStringLiteral("Studio Photos");
        const QList<PrinterCapabilities> printers{wifi};
        QVERIFY(QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                          Q_ARG(QList<pp::PrinterCapabilities>, printers)));
        QCOMPARE(combo->currentIndex(), -1);
        QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
        QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Choose a printer."));
        combo->setCurrentIndex(0);
        QCOMPARE(combo->currentData().toString(), wifi.queueName);
        QVERIFY(QMetaObject::invokeMethod(&window, "refreshPrinters"));
        QVERIFY(waitForPrinters(window));
        QCOMPARE(combo->currentIndex(), -1);

        LoadedProject project;
        project.document = window.document();
        project.document.printOptions = ProjectPrintOptions{QStringLiteral("USB"), {}, 1, false};
        QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                          Q_ARG(pp::LoadedProject, project)));
        QCOMPARE(combo->currentIndex(), -1);
        QCOMPARE(combo->placeholderText(), QStringLiteral("Choose a printer."));
    }

    void submit_data()
    {
        QTest::addColumn<int>("margin");
        QTest::addColumn<bool>("failQuery");
        QTest::addColumn<bool>("unsupportedQuality");
        QTest::addColumn<SubmitStatus>("expected");
        QTest::newRow("accepted") << 300 << false << false << SubmitStatus::KnownJob;
        QTest::newRow("quality ignored") << 300 << false << true << SubmitStatus::Uncertain;
        QTest::newRow("unsupported margins") << 0 << false << false << SubmitStatus::Rejected;
        QTest::newRow("media query failed") << 300 << true << false << SubmitStatus::Rejected;
    }

    void submit()
    {
        QFETCH(int, margin);
        QFETCH(bool, failQuery);
        QFETCH(bool, unsupportedQuality);
        QFETCH(SubmitStatus, expected);
        const QByteArray pdf = "%PDF-1.4\n%%EOF\n";
        QFile file(dir.filePath(QStringLiteral("job.pdf")));
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(pdf), pdf.size());
        file.close();
        ExportArtifact artifact;
        artifact.path = file.fileName();
        PrintTicket ticket;
        ticket.driverIdentity = QStringLiteral("ipp");
        ticket.mediaCollection =
            QStringLiteral("{media-size={x-dimension=21000 y-dimension=29700} "
                           "media-left-margin=%1 media-top-margin=%1 media-right-margin=%1 "
                           "media-bottom-margin=%1}")
                .arg(margin);

        FakeQueue queue;
        queue.failMediaQuery = failQuery;
        queue.unsupportedQuality = unsupportedQuality;
        SubmitOutcome result;
        {
            auto worker = queue.serve(server);
            result = CupsBackend().submit(QStringLiteral("Studio"), artifact, ticket);
        }
        QCOMPARE(queue.mediaQueries, 1);
        QCOMPARE(result.status, expected);
        if (expected == SubmitStatus::Rejected) {
            QCOMPARE(queue.jobs, 0);
            QCOMPARE(result.jobId, -1);
            QVERIFY(!result.message.isEmpty());
        } else {
            QCOMPARE(queue.jobs, 1);
            QCOMPARE(queue.document, pdf);
            QCOMPARE(result.jobId, 42);
        }
    }

    void paperTypeUnavailableAtSubmission()
    {
        FakeQueue queue;
        queue.glossyOnly = true;
        PrintTicket ticket;
        ticket.driverIdentity = QStringLiteral("ipp");
        ticket.mediaCollection =
            QStringLiteral("{media-size={x-dimension=21000 y-dimension=29700} "
                           "media-left-margin=300 media-top-margin=300 media-right-margin=300 "
                           "media-bottom-margin=300 media-type=photographic-matte}");
        SubmitOutcome result;
        {
            auto worker = queue.serve(server);
            result = CupsBackend().submit(QStringLiteral("Studio"), {}, ticket);
        }
        QCOMPARE(result.status, SubmitStatus::Rejected);
        QCOMPARE(result.message,
                 QStringLiteral("This printer does not support the selected paper type."));
        QCOMPARE(queue.jobs, 0);
    }

    void decliningClippingWarningStopsPrint()
    {
        FakeQueue queue;
        auto worker = queue.serve(server);
        MainWindow window;
        QVERIFY(waitForPrinters(window));
        LoadedProject project;
        project.document = window.document();
        project.document.printOptions = ProjectPrintOptions{
            QStringLiteral("Studio"), QStringLiteral("photographic-glossy"), 1, false};
        TextItem text;
        text.id = QStringLiteral("caption");
        text.text = QStringLiteral("Proof");
        text.cx = 105;
        text.cy = 2;
        Page second = project.document.pages.first();
        second.id = makeId(QStringLiteral("page"));
        second.texts.append(text);
        project.document.pages.append(second);
        QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                          Q_ARG(pp::LoadedProject, project)));
        QString warning;
        bool defaultsToNo = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warning = box->text();
                defaultsToNo = box->defaultButton() == box->button(QMessageBox::No);
                box->done(QMessageBox::No);
            }
        });
        QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
        QVERIFY2(warning.contains(QStringLiteral("these pages: 2. Print anyway?")),
                 qPrintable(warning));
        QVERIFY(defaultsToNo);
        auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
        QVERIFY(print && print->isEnabled());
        worker.request_stop();
        worker.join();
        QCOMPARE(queue.jobs, 0);
    }

    void queueAloneCannotReportLoadedPaper_data()
    {
        QTest::addColumn<QString>("uri");
        QTest::newRow("USB") << QStringLiteral("usb://Studio/Photos");
        QTest::newRow("DNS-SD") << QStringLiteral("dnssd://Studio._ipp._tcp.local/");
        QTest::newRow("implicit class") << QStringLiteral("implicitclass://Studio/");
    }

    void queueAloneCannotReportLoadedPaper()
    {
        QFETCH(QString, uri);
        PrinterCapabilities printer;
        printer.queueName = QStringLiteral("Studio/Photo");
        printer.deviceUri = uri;
        FakeQueue queue;
        queue.deviceUri = uri.toUtf8();
        queue.readyName = "iso_a4_210x297mm";
        queue.readySizes = {{21000, 29700}};
        auto worker = queue.serve(server);
        QVERIFY(CupsBackend().loadedPaper(printer).isEmpty());
    }

    void canonGlossyPaper_data()
    {
        QTest::addColumn<QByteArray>("model");
        QTest::addColumn<int>("paperIndex");
        QTest::addColumn<QString>("selected");
        QTest::addColumn<bool>("warn");
        const QByteArray canon("Canon E3600 series");
        const QString glossy = QStringLiteral("com.canon-mtglossy");
        QTest::newRow("10x15 cm") << canon << 4 << glossy << false;
        QTest::newRow("4x6 in") << canon << 5 << glossy << false;
        QTest::newRow("wrong size") << canon << 0 << glossy << true;
        QTest::newRow("matte") << canon << 5 << QStringLiteral("photographic-matte") << true;
        QTest::newRow("other model") << QByteArray("Canon Other") << 5 << glossy << true;
    }

    void canonGlossyPaper()
    {
        QFETCH(QByteArray, model);
        QFETCH(int, paperIndex);
        QFETCH(QString, selected);
        QFETCH(bool, warn);
        FakeQueue device;
        device.model = model;
        device.readySizes = {{10160, 15240}};
        device.readyTypes = {"com.canon-mtgr"};
        auto worker = device.serve(server);
        PrinterCapabilities printer;
        printer.queueName = QStringLiteral("Studio");
        printer.cupsMakeAndModel = QString::fromUtf8(model);
        printer.deviceUri = QStringLiteral("implicitclass://Studio/");
        printer.localIppPort = server.serverPort();
        const auto ready = CupsBackend().loadedPaper(printer);
        QCOMPARE(ready.size(), 1);
        QCOMPARE(ready.first().mediaType, QStringLiteral("com.canon-mtgr"));

        PrintTicket ticket;
        ticket.driverIdentity = QStringLiteral("ipp");
        ticket.geometry = PaperGeometry::forPaper(defaultPapers().at(paperIndex), false);
        ticket.mediaTypeOption = selected;
        const auto warning = paperMismatchWarning(ticket, ready);
        QCOMPARE(!warning.isEmpty(), warn);
    }

    void paperCheck_data()
    {
        QTest::addColumn<bool>("usb");
        QTest::addColumn<QList<QSize>>("sizes");
        QTest::addColumn<QByteArray>("name");
        QTest::addColumn<bool>("warn");
        QTest::addColumn<bool>("accept");
        QTest::addColumn<QByteArrayList>("types");
        const QList<QSize> a4{{21000, 29700}};
        const QList<QSize> a5{{14800, 21000}};
        const QByteArrayList matte{"photographic-matte"};
        QTest::newRow("A4 default only")
            << false << QList<QSize>() << QByteArray() << false << false << QByteArrayList{};
        QTest::newRow("wifi discovered through implicit class")
            << false << a4 << QByteArray() << true << false << QByteArrayList{};
        QTest::newRow("wifi print anyway")
            << false << a4 << QByteArray() << true << true << QByteArrayList{};
        QTest::newRow("usb cancel") << true << QList<QSize>() << QByteArray("iso_a4_210x297mm")
                                    << true << false << QByteArrayList{};
        QTest::newRow("second tray rotated")
            << false << QList<QSize>{{21000, 29700}, {21000, 14800}} << QByteArray() << false
            << false << QByteArrayList{};
        QTest::newRow("matte instead of glossy")
            << false << a5 << QByteArray("iso_a5_148x210mm") << true << false << matte;
        QTest::newRow("matte print anyway") << false << a5 << QByteArray() << true << true << matte;
        QTest::newRow("matching type in second tray")
            << false << a5 + a5 << QByteArray() << false << false
            << QByteArrayList{"photographic-matte", "photographic-glossy"};
        QTest::newRow("glossy in wrong tray")
            << false << a5 + a4 << QByteArray() << true << false
            << QByteArrayList{"photographic-matte", "photographic-glossy"};
    }

    void paperCheck()
    {
        QFETCH(bool, usb);
        QFETCH(QList<QSize>, sizes);
        QFETCH(QByteArray, name);
        QFETCH(bool, warn);
        QFETCH(bool, accept);
        QFETCH(QByteArrayList, types);
        QTcpServer printer;
        QVERIFY(printer.listen(QHostAddress::LocalHost));
        printer.pauseAccepting();
        FakeQueue device;
        device.readySizes = sizes;
        device.readyTypes = types;
        device.readyName = name;
        FakeQueue queue;
        queue.paper = QSize(14800, 21000);
        queue.readyName = "iso_a4_210x297mm";
        queue.deviceUri =
            usb ? QByteArray("implicitclass://Studio/")
                : "ipp://127.0.0.1:" + QByteArray::number(printer.serverPort()) + "/photos";
        if (warn && !accept)
            queue.namedDeviceUri = usb ? "usb://Studio/Photos" : "implicitclass://Studio/";
        auto scheduler = queue.serve(server);
        auto worker = device.serve(printer);
        MainWindow window;
        QVERIFY(waitForPrinters(window));
        if (usb) {
            auto printers = CupsBackend().refresh();
            QVERIFY(printers && printers->size() == 1);
            printers->first().localIppPort = printer.serverPort();
            QVERIFY(
                QMetaObject::invokeMethod(&window, "applyDiscoveredPrinters",
                                          Q_ARG(QList<pp::PrinterCapabilities>, printers.value())));
        }
        LoadedProject project;
        project.document = window.document();
        project.document.printOptions = ProjectPrintOptions{
            QStringLiteral("Studio"), QStringLiteral("photographic-glossy"), 1, false};
        project.document.fineQuality = false;
        auto &page = project.document.pages.first();
        page.paper = defaultPapers().at(1);
        TextItem text;
        text.id = QStringLiteral("caption");
        text.text = QStringLiteral("Proof");
        text.cx = 74;
        text.cy = 105;
        page.texts.append(text);
        QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                          Q_ARG(pp::LoadedProject, project)));
        const auto before = window.document();
        auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
        QVERIFY(print);
        QString warning;
        bool defaultsToNo = false;
        QTimer answer;
        connect(&answer, &QTimer::timeout, &window, [&] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warning = box->text();
                defaultsToNo = box->defaultButton() == box->button(QMessageBox::No);
                box->done(accept ? QMessageBox::Yes : QMessageBox::No);
            }
        });
        answer.start(5);
        print->click();
        QVERIFY(finishBackgroundWork());
        QVERIFY(finishBackgroundWork());
        worker.request_stop();
        worker.join();
        scheduler.request_stop();
        scheduler.join();
        QVERIFY(print->isEnabled());
        QCOMPARE(window.document(), before);
        QCOMPARE(queue.jobs, warn && !accept ? 0 : 1);
        QCOMPARE(device.readyQueries, 1);
        QCOMPARE(device.mediaPath, usb ? QByteArray("/ipp/print") : QByteArray("/photos"));
        QCOMPARE(!warning.isEmpty(), warn);
        if (warn) {
            QVERIFY(defaultsToNo);
            QVERIFY(warning.contains(QStringLiteral("A5")));
            if (types.isEmpty()) {
                QVERIFY(warning.contains(QStringLiteral("A4")));
            } else {
                QVERIFY(warning.contains(QStringLiteral("glossy"), Qt::CaseInsensitive));
                QVERIFY(warning.contains(QStringLiteral("matte"), Qt::CaseInsensitive));
            }
        }
    }

    void printButtonSubmitsOneSnapshot()
    {
        FakeQueue queue;
        auto worker = queue.serve(server);
        MainWindow window;
        QVERIFY(waitForPrinters(window));
        auto *printer = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
        auto *copies = window.findChild<QSpinBox *>(QStringLiteral("printCopies"));
        auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
        QVERIFY(printer && copies && print);
        QCOMPARE(printer->currentData().toString(), QStringLiteral("Studio"));
        LoadedProject project;
        project.document = window.document();
        project.document.printOptions = ProjectPrintOptions{
            QStringLiteral("Studio"), QStringLiteral("photographic-glossy"), 2, false};
        project.document.fineQuality = false;
        TextItem text;
        text.id = QStringLiteral("caption");
        text.text = QStringLiteral("Studio proof");
        text.cx = 105;
        text.cy = 148;
        project.document.pages.first().texts.append(text);
        QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                          Q_ARG(pp::LoadedProject, project)));
        QCOMPARE(copies->value(), 2);
        window.show();
        print->click();
        QVERIFY2(!print->isEnabled(), qPrintable(window.statusBar()->currentMessage()));
        QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Waiting to print."));
        QVERIFY(!window.close());
        copies->setValue(4);
        QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
        QVERIFY(finishBackgroundWork());
        QVERIFY(finishBackgroundWork());
        worker.request_stop();
        worker.join();
        QVERIFY(print->isEnabled());
        QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Sent to the printer."));
        QCOMPARE(queue.jobs, 1);
        QCOMPARE(queue.copies, 2);
        QVERIFY(queue.document.startsWith("%PDF-"));
        QCOMPARE(copies->value(), 4);
        QCOMPARE(JobJournal().uncertainCount(), 0);
    }
};

QTEST_MAIN(TestCups)
#include "tst_cups.moc"
