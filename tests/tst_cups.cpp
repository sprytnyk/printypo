#include "CupsBackend.h"
#include "MainWindow.h"
#include "PrinterCatalog.h"

#include <cups/cups.h>
#include <poll.h>

#include <QComboBox>
#include <QLocalServer>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSpinBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>
#include <thread>

using namespace pp;

namespace {

using Message = std::unique_ptr<ipp_t, decltype(&ippDelete)>;

void addPrinter(ipp_t *response)
{
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_NAME, "printer-name", nullptr, "Studio");
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_TEXT, "printer-info", nullptr, "Studio Photos");
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_URI, "printer-uri-supported", nullptr,
                 "ipp://localhost/printers/Studio");
    ippAddBoolean(response, IPP_TAG_PRINTER, "printer-is-accepting-jobs", 0);
    ippAddString(response, IPP_TAG_PRINTER, IPP_TAG_URI, "device-uri", nullptr, "file:/dev/null");
}

void addMedia(ipp_t *response)
{
    Message fixed(ippNew(), ippDelete);
    ippAddInteger(fixed.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "x-dimension", 21000);
    ippAddInteger(fixed.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "y-dimension", 29700);
    Message roll(ippNew(), ippDelete);
    ippAddInteger(roll.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, "x-dimension", 10160);
    ippAddRange(roll.get(), IPP_TAG_ZERO, "y-dimension", 10000, 30000);
    const ipp_t *sizes[] = {fixed.get(), roll.get()};
    ippAddCollections(response, IPP_TAG_PRINTER, "media-size-supported", 2, sizes);
    Message a4(ippNew(), ippDelete);
    ippAddCollection(a4.get(), IPP_TAG_ZERO, "media-size", fixed.get());
    for (const char *name :
         {"media-left-margin", "media-top-margin", "media-right-margin", "media-bottom-margin"})
        ippAddInteger(a4.get(), IPP_TAG_ZERO, IPP_TAG_INTEGER, name, 300);
    ippAddCollection(response, IPP_TAG_PRINTER, "media-col-database", a4.get());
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
    bool failMediaQuery = false;
    bool unsupportedQuality = false;
    int mediaQueries = 0;
    int jobs = 0;
    int copies = 0;
    QByteArray document;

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
            addPrinter(response.get());
            break;
        case IPP_OP_GET_PRINTER_ATTRIBUTES:
            ++mediaQueries;
            if (failMediaQuery) {
                ippSetStatusCode(response.get(), IPP_STATUS_ERROR_SERVICE_UNAVAILABLE);
                break;
            }
            addPrinter(response.get());
            addMedia(response.get());
            break;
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

    std::jthread serve(const QLocalServer &server)
    {
        return std::jthread(
            [this, listener = int(server.socketDescriptor())](const std::stop_token &stop) {
                pollfd fd{listener, POLLIN, 0};
                while (!stop.stop_requested()) {
                    if (poll(&fd, 1, 50) <= 0)
                        continue;
                    std::unique_ptr<http_t, decltype(&httpClose)> connection(
                        httpAcceptConnection(listener, 1), httpClose);
                    if (connection)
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
    QLocalServer server;

private slots:
    void initTestCase()
    {
        QVERIFY(dir.isValid());
        QVERIFY2(server.listen(dir.filePath(QStringLiteral("cups.sock"))),
                 qPrintable(server.errorString()));
        const QByteArray socket = QFile::encodeName(server.fullServerName());
        QVERIFY(qputenv("CUPS_SERVER", socket));
        QVERIFY(qunsetenv("PRINTYPO_NO_CUPS"));
        QVERIFY(qputenv("XDG_DATA_HOME", QFile::encodeName(dir.path())));
        cupsSetServer(socket.constData());
        cupsSetUser("printypo-test");
        QCOMPARE(QByteArray(cupsServer()), socket);
    }

    void printersCommand()
    {
        FakeQueue queue;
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
            result = RealCupsBackend().submit(QStringLiteral("Studio"), artifact, ticket);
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

    void decliningClippingWarningStopsPrint()
    {
        FakeQueue queue;
        auto worker = queue.serve(server);
        MainWindow window;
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

    void printButtonSubmitsOneSnapshot()
    {
        FakeQueue queue;
        auto worker = queue.serve(server);
        MainWindow window;
        auto *printer = window.findChild<QComboBox *>(QStringLiteral("printerCombo"));
        auto *copies = window.findChild<QSpinBox *>(QStringLiteral("printCopies"));
        auto *print = window.findChild<QPushButton *>(QStringLiteral("printButton"));
        QVERIFY(printer && copies && print);
        QCOMPARE(printer->currentData().toString(), QStringLiteral("Studio"));
        LoadedProject project;
        project.document = window.document();
        project.document.printOptions = ProjectPrintOptions{
            QStringLiteral("Studio"), QStringLiteral("photographic-glossy"), 2, false};
        TextItem text;
        text.id = QStringLiteral("caption");
        text.text = QStringLiteral("Studio proof");
        text.cx = 105;
        text.cy = 148;
        project.document.pages.first().texts.append(text);
        QVERIFY(QMetaObject::invokeMethod(&window, "applyLoadedProject",
                                          Q_ARG(pp::LoadedProject, project)));
        QCOMPARE(copies->value(), 2);
        print->click();
        QVERIFY2(!print->isEnabled(), qPrintable(window.statusBar()->currentMessage()));
        QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Waiting to print."));
        copies->setValue(4);
        QVERIFY(QMetaObject::invokeMethod(&window, "printNow"));
        QVERIFY(QThreadPool::globalInstance()->waitForDone(15000));
        worker.request_stop();
        worker.join();
        QTRY_VERIFY(print->isEnabled());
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
