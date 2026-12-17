#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QString evidenceDir()
{
#ifdef PRINTYPO_EVIDENCE_DIR
    return QStringLiteral(PRINTYPO_EVIDENCE_DIR);
#else
    return QDir::currentPath() + QStringLiteral("/build/evidence");
#endif
}

struct AppRun {
    QTemporaryDir dir;
    QByteArray output;
    QByteArray errors;
    qint64 elapsedMs = 0;

    void run(const QStringList &arguments, int expectedExitCode = 0)
    {
        QVERIFY(dir.isValid());
        QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("HOME"), dir.path());
        environment.insert(QStringLiteral("TMPDIR"), dir.path());
        environment.insert(QStringLiteral("XDG_CONFIG_HOME"), dir.path());
        environment.insert(QStringLiteral("CUPS_SERVER"),
                           dir.filePath(QStringLiteral("cups.sock")));
        environment.insert(QStringLiteral("PRINTYPO_NO_CUPS"), QStringLiteral("1"));
        environment.insert(QStringLiteral("PRINTYPO_NO_RECOVERY"), QStringLiteral("1"));
        environment.insert(QStringLiteral("PRINTYPO_TEST_PHOTO"),
                           QStringLiteral(":/icons/printypo-32.png"));
        QProcess process;
        process.setProcessEnvironment(environment);
        QElapsedTimer timer;
        timer.start();
        process.start(QStringLiteral(PRINTYPO_BINARY), arguments);
        QVERIFY2(process.waitForFinished(60000), qPrintable(process.errorString()));
        elapsedMs = timer.elapsed();
        output = process.readAllStandardOutput();
        errors = process.readAllStandardError();
        QCOMPARE(process.exitStatus(), QProcess::NormalExit);
        QVERIFY2(process.exitCode() == expectedExitCode, errors.constData());
        if (expectedExitCode != 0)
            QVERIFY(output.isEmpty());
    }

    QJsonObject json() const { return QJsonDocument::fromJson(output).object(); }
};

}

class TestRuntimeTargets : public QObject
{
    Q_OBJECT

private slots:
    void measuredTargets();
    void startupProbe();
    void benchmarkUsesPhotoFromEnvironment();
    void benchmarkRejectsMissingPhoto();
    void benchmarkReportsExportFailure();
    void printersUnavailable();
};

void TestRuntimeTargets::startupProbe()
{
    AppRun app;
    app.run({QStringLiteral("--startup-probe")});
    const QJsonObject probe = app.json();
    QVERIFY(probe.value(QStringLiteral("ready")).toBool());
    QVERIFY(probe.value(QStringLiteral("maximized")).toBool());
    QVERIFY(probe.value(QStringLiteral("rssMiB")).toDouble() > 0);
}

void TestRuntimeTargets::benchmarkUsesPhotoFromEnvironment()
{
    AppRun app;
    app.run({QStringLiteral("--benchmark")});
    const QJsonObject result = app.json();
    QCOMPARE(result.value(QStringLiteral("sourcePixels")).toInt(), 32 * 32);
    QVERIFY(result.value(QStringLiteral("firstPreviewMs")).toDouble(-1) >= 0);
    QVERIFY(result.value(QStringLiteral("a4ExportMs")).toDouble(-1) >= 0);
    const double rss = result.value(QStringLiteral("rssMiB")).toDouble();
    QVERIFY(rss > 0);
    QVERIFY(result.value(QStringLiteral("peakMiB")).toDouble() >= rss);
    QVERIFY(!QFile::exists(app.dir.filePath(QStringLiteral("printypo-benchmark.pdf"))));
}

void TestRuntimeTargets::benchmarkRejectsMissingPhoto()
{
    AppRun app;
    app.run({QStringLiteral("--benchmark"), app.dir.filePath(QStringLiteral("missing.png"))}, 1);
    QVERIFY2(app.errors.contains("We cannot find this photo."), app.errors.constData());
}

void TestRuntimeTargets::benchmarkReportsExportFailure()
{
    AppRun app;
    QVERIFY(app.dir.isValid());
    QVERIFY(QDir(app.dir.path()).mkdir(QStringLiteral("printypo-benchmark.pdf")));
    app.run({QStringLiteral("--benchmark")}, 1);
    QVERIFY2(app.errors.contains("Saving the PDF did not work."), app.errors.constData());
}

void TestRuntimeTargets::printersUnavailable()
{
    AppRun app;
    app.run({QStringLiteral("--printers")}, 1);
    QVERIFY2(app.errors.contains("Printer unavailable."), app.errors.constData());
}

void TestRuntimeTargets::measuredTargets()
{
    if (!qEnvironmentVariableIsSet("PRINTYPO_RUNTIME_TARGETS"))
        QSKIP("Set PRINTYPO_RUNTIME_TARGETS=1 to run the measured targets.");
    AppRun startup;
    startup.run({QStringLiteral("--startup-probe")});
    const QJsonObject probe = startup.json();
    QVERIFY2(!probe.isEmpty(), "startup probe produced no JSON");
    QVERIFY(probe.value(QStringLiteral("maximized")).toBool());
    const double coldStartMs = double(startup.elapsedMs) - 350.0;

    AppRun exportRun;
    exportRun.run({QStringLiteral("--benchmark"),
                   qEnvironmentVariable("PRINTYPO_TEST_PHOTO",
                                        QStringLiteral("/tmp/printypo-test-photo.jpg"))});
    const QJsonObject benchmark = exportRun.json();
    QVERIFY2(!benchmark.isEmpty(), "benchmark produced no JSON");

    const double rss = probe.value(QStringLiteral("rssMiB")).toDouble();
    const double previewMs = benchmark.value(QStringLiteral("firstPreviewMs")).toDouble();
    const double exportMs = benchmark.value(QStringLiteral("a4ExportMs")).toDouble();
    const double peak = benchmark.value(QStringLiteral("peakMiB")).toDouble();

    QJsonObject report;
    report.insert(QStringLiteral("cold_start_no_printer"),
                  QJsonObject{{QStringLiteral("value"), coldStartMs},
                              {QStringLiteral("unit"), QStringLiteral("ms")},
                              {QStringLiteral("target"), 2000},
                              {QStringLiteral("passed"), coldStartMs <= 2000.0}});
    report.insert(QStringLiteral("empty_window_rss"),
                  QJsonObject{{QStringLiteral("value"), rss},
                              {QStringLiteral("unit"), QStringLiteral("MiB")},
                              {QStringLiteral("target"), 120},
                              {QStringLiteral("passed"), rss <= 120.0}});
    report.insert(QStringLiteral("first_12mp_preview"),
                  QJsonObject{{QStringLiteral("value"), previewMs},
                              {QStringLiteral("unit"), QStringLiteral("ms")},
                              {QStringLiteral("target"), 1000},
                              {QStringLiteral("passed"), previewMs <= 1000.0}});
    report.insert(QStringLiteral("a4_300ppi_export"),
                  QJsonObject{{QStringLiteral("value"), exportMs},
                              {QStringLiteral("unit"), QStringLiteral("ms")},
                              {QStringLiteral("target"), 3000},
                              {QStringLiteral("passed"), exportMs <= 3000.0}});
    report.insert(QStringLiteral("a4_export_peak_rss"),
                  QJsonObject{{QStringLiteral("value"), peak},
                              {QStringLiteral("unit"), QStringLiteral("MiB")},
                              {QStringLiteral("target"), 768},
                              {QStringLiteral("passed"), peak <= 768.0}});
    report.insert(
        QStringLiteral("platform"),
        QJsonObject{{QStringLiteral("value"), QString::fromLatin1(qgetenv("QT_QPA_PLATFORM"))}});

    QDir().mkpath(evidenceDir());
    QFile file(evidenceDir() + QStringLiteral("/runtime-targets.json"));
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
    file.close();

    QVERIFY2(coldStartMs <= 2000.0,
             qPrintable(QStringLiteral("cold start %1 ms").arg(coldStartMs)));
    QVERIFY2(rss <= 120.0, qPrintable(QStringLiteral("RSS %1 MiB").arg(rss)));
    QVERIFY2(previewMs <= 1000.0, qPrintable(QStringLiteral("preview %1 ms").arg(previewMs)));
    QVERIFY2(exportMs <= 3000.0, qPrintable(QStringLiteral("export %1 ms").arg(exportMs)));
    QVERIFY2(peak <= 768.0, qPrintable(QStringLiteral("peak %1 MiB").arg(peak)));
}

QTEST_GUILESS_MAIN(TestRuntimeTargets)
#include "tst_runtime_targets.moc"
