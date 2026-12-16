#include "Document.h"
#include "FakeCupsBackend.h"
#include "ImageSource.h"
#include "JobController.h"
#include "JobJournal.h"
#include "PaperGeometry.h"

#include <cups/ipp.h>

#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageWriter>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <cmath>
#include <memory>
#include <thread>

#if defined(Q_OS_UNIX)
#include <sys/stat.h>
#endif

using namespace pp;

namespace {

quint64 inodeOf(const QString &path)
{
#if defined(Q_OS_UNIX)
    struct stat info {
    };
    if (::stat(QFile::encodeName(path).constData(), &info) != 0)
        return 0;
    return static_cast<quint64>(info.st_ino);
#else
    Q_UNUSED(path);
    return 0;
#endif
}

/// A journal above the compaction threshold whose live records alone keep it
/// there, so a rewrite cannot bring it back under the limit.
void writeFatJournal(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    const QString padding(4096, QLatin1Char('x'));
    for (int i = 0; i < 300; ++i) {
        QJsonObject object;
        object.insert(QStringLiteral("id"), QUuid::createUuid().toString(QUuid::WithoutBraces));
        object.insert(QStringLiteral("state"), QStringLiteral("queued"));
        object.insert(QStringLiteral("detail"), padding);
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
        file.write("\n");
    }
}

/// Fails the durability step and then refuses the rollback: the one combination
/// that can leave a journal record on disk while the append reports failure. A
/// healthy filesystem cannot be made to do either on demand.
class UnwithdrawableJournal : public JobJournal
{
public:
    using JobJournal::JobJournal;

protected:
    Result<void> syncFile(QFile &) override
    {
        return error(QStringLiteral("journal-write"), QStringLiteral("sync failed"));
    }

    bool truncateTo(QFile &, qint64) override { return false; }
};

QImage solid(const QColor &colour)
{
    QImage image(160, 120, QImage::Format_RGB32);
    image.setColorSpace(QColorSpace(QColorSpace::SRgb));
    image.fill(colour);
    return image;
}

PaperSpec a4()
{
    PaperSpec paper;
    paper.name = QStringLiteral("A4");
    paper.sheetWidthMm = 210.0;
    paper.sheetHeightMm = 297.0;
    return paper;
}

PrintTicket ticketFor(const PaperSpec &paper, int resolutionDpi = 150)
{
    PrintTicket ticket;
    ticket.valid = true;
    ticket.queueName = QStringLiteral("FakeQueue");
    ticket.driverIdentity = QStringLiteral("brother-native");
    ticket.ppdFingerprint = QStringLiteral("fingerprint");
    ticket.geometry = PaperGeometry::forPaper(paper, false);
    ticket.driverPageSizeOption = QStringLiteral("A4");
    ticket.mediaTypeOption = QStringLiteral("Glossy");
    ticket.qualityOption = QStringLiteral("Fine");
    // Most cases exercise job handling and only need a small spool raster.
    ticket.printResolutionDpi = resolutionDpi;
    ticket.colorOption = QStringLiteral("FullColor");
    ticket.duplexOption = QStringLiteral("None");
    ticket.copies = 1;
    return ticket;
}

DocumentSnapshot documentWith(const SourceImage &source)
{
    DocumentSnapshot document;
    Page page;
    page.id = QStringLiteral("page");
    page.paper = a4();
    Frame frame;
    frame.id = QStringLiteral("frame");
    frame.sourcePath = source.path;
    frame.sourceSha256 = source.sha256;
    frame.cx = 105.0;
    frame.cy = 148.5;
    frame.width = 100.0;
    frame.height = 80.0;
    page.frames.append(frame);
    document.pages.append(page);
    return document;
}

} // namespace

class TestJobController : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void knownJobIsSubmittedExactlyOnce();
    void resolvedTicketReachesTheBackend();
    void rejectedSubmitIsJournaled();
    void uncertainSubmitIsJournaledWithoutRetry();
    void doubleClickDoesNotSubmitTwice();
    void concurrentStartsSubmitOnce();
    void missingOrChangedSourceStopsBeforeSubmit();
    void cancelledStartNeverSubmits();
    void failedJournalIntentLeavesNoSpoolOrManifest();
    void unwithdrawableIntentKeepsTheSpoolAsEvidence();
    void failedIntentDoesNotBlockTheRetry();
    void artifactsAreClearedTogether();
    void unrecordedOutcomeIsReported();
    void compactionIsNotRepeatedOnEveryPrint();
    void realAdapterClassifiesUncertainWithoutRetry();
    void realAdapterSendsTheResolvedOptions();
    void driverQualityKeepsTheIppQuality();
    void warnOnlyForPagesReachingPrinterMargins();
    void mixedOrientationsUseOnePrintTicket();
    void mediaCheckRequiresOneMatchingSizeAndMarginCombination();
    void borderlessPlacementCoversThePage();
    void borderlessCentersTheOvershoot();
    void borderlessTicketProducesFullBleedPdf();

private:
    QTemporaryDir m_dir;
    QString m_imagePath;
    QByteArray m_sha;
    SourceImage m_source;
    JobConfig m_config;
};

void TestJobController::initTestCase()
{
    QVERIFY(m_dir.isValid());
    m_imagePath = m_dir.filePath(QStringLiteral("photo.png"));
    QImageWriter writer(m_imagePath, "png");
    QVERIFY(writer.write(solid(QColor(120, 160, 90))));
    m_sha = fileSha256(m_imagePath);
    ImageStore store;
    const auto loaded = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(loaded.ok());
    m_source = loaded.value();
    m_config.workDir = m_dir.filePath(QStringLiteral("jobs"));
    m_config.journalPath = m_dir.filePath(QStringLiteral("jobs.jsonl"));
}

void TestJobController::knownJobIsSubmittedExactlyOnce()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    backend.outcome.jobId = 42;
    ImageStore store;
    JobController controller(store, m_config, &backend);

    const auto result = controller.start(documentWith(m_source), ticketFor(a4()));
    if (!result)
        QFAIL(qPrintable(result.error().message));
    QCOMPARE(backend.submits, 1);
    QCOMPARE(result.value().status, SubmitStatus::KnownJob);
    QCOMPARE(result.value().message, QStringLiteral("Sent to the printer."));
    QVERIFY(result.value().pdfPath.isEmpty()); // normal closure drops the spool
    QVERIFY(QFileInfo::exists(controller.lastManifestPath()));
    QVERIFY(controller.lastPdfPath().isEmpty());

    JobJournal journal(m_config.journalPath);
    const QList<JobRecord> entries = journal.entries();
    QCOMPARE(entries.size(), 2);
    QCOMPARE(entries.at(0).state, QStringLiteral("intent"));
    QCOMPARE(entries.at(0).queue, QStringLiteral("FakeQueue"));
    QCOMPARE(entries.at(1).state, QStringLiteral("queued"));
    QCOMPARE(entries.at(1).jobId, 42);
    QVERIFY(QFile::remove(m_config.journalPath));
}

void TestJobController::resolvedTicketReachesTheBackend()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    backend.outcome.jobId = 11;
    ImageStore store;
    JobController controller(store, m_config, &backend);

    PrintTicket ticket = ticketFor(a4());
    ticket.duplexOption = QStringLiteral("DuplexNoTumble");
    ticket.qualityOption = QStringLiteral("High");
    ticket.colorOption = QStringLiteral("RGB");
    ticket.mediaTypeOption = QStringLiteral("PhotographicGlossy");
    ticket.driverPageSizeOption = QStringLiteral("4x6");
    ticket.scaleToFit = true;
    ticket.copies = 2;

    const auto result = controller.start(documentWith(m_source), ticket);
    QVERIFY(result.ok());
    QCOMPARE(backend.submits, 1);
    // The adapter's resolved ticket is what the backend saw; nothing is
    // re-derived or dropped on the way.
    QCOMPARE(backend.lastTicket.duplexOption, QStringLiteral("DuplexNoTumble"));
    QCOMPARE(backend.lastTicket.qualityOption, QStringLiteral("High"));
    QCOMPARE(backend.lastTicket.colorOption, QStringLiteral("RGB"));
    QCOMPARE(backend.lastTicket.mediaTypeOption, QStringLiteral("PhotographicGlossy"));
    QCOMPARE(backend.lastTicket.driverPageSizeOption, QStringLiteral("4x6"));
    QVERIFY(backend.lastTicket.scaleToFit);
    QCOMPARE(backend.lastTicket.copies, 2);
    QVERIFY(!backend.lastArtifact.path.isEmpty());
    QCOMPARE(backend.queues, QStringList{QStringLiteral("FakeQueue")});
    QFile::remove(m_config.journalPath);
}

void TestJobController::rejectedSubmitIsJournaled()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::Rejected;
    ImageStore store;
    JobController controller(store, m_config, &backend);
    const auto result = controller.start(documentWith(m_source), ticketFor(a4()));
    if (!result)
        QFAIL(qPrintable(result.error().message));
    QCOMPARE(backend.submits, 1);
    QCOMPARE(result.value().status, SubmitStatus::Rejected);
    QVERIFY(result.value().message.contains(QStringLiteral("did not accept")));

    JobJournal journal(m_config.journalPath);
    const QList<JobRecord> entries = journal.entries();
    QCOMPARE(entries.last().state, QStringLiteral("rejected"));
    QVERIFY(QFile::remove(m_config.journalPath));
}

void TestJobController::uncertainSubmitIsJournaledWithoutRetry()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::Uncertain;
    ImageStore store;
    JobController controller(store, m_config, &backend);
    const auto result = controller.start(documentWith(m_source), ticketFor(a4()));
    if (!result)
        QFAIL(qPrintable(result.error().message));
    QCOMPARE(backend.submits, 1);
    QCOMPARE(result.value().status, SubmitStatus::Uncertain);
    QVERIFY(result.value().message.contains(QStringLiteral("do not know")));
    // Evidence: both the spool and the manifest survive an uncertain job, and
    // the reported path is the file that really is on disk.
    QVERIFY(QFileInfo::exists(result.value().pdfPath));
    QVERIFY(QFileInfo::exists(controller.lastManifestPath()));
    QCOMPARE(controller.lastPdfPath(), result.value().pdfPath);
    QFile::remove(result.value().pdfPath);
    QFile::remove(controller.lastManifestPath());

    JobJournal journal(m_config.journalPath);
    QCOMPARE(journal.uncertainCount(), 1);

    // A later controller only reads the journal; it never resubmits.
    FakeCupsBackend secondBackend;
    JobController second(store, m_config, &secondBackend);
    QCOMPARE(secondBackend.submits, 0);
    QCOMPARE(JobJournal(m_config.journalPath).uncertainCount(), 1);
    QVERIFY(QFile::remove(m_config.journalPath));
}

void TestJobController::doubleClickDoesNotSubmitTwice()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    backend.outcome.jobId = 7;
    ImageStore store;
    JobController controller(store, m_config, &backend);

    const auto first = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(first.ok());
    const auto second = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(!second.ok());
    QCOMPARE(second.error().code, QStringLiteral("job-double"));
    QCOMPARE(backend.submits, 1);
    QVERIFY(QFile::remove(m_config.journalPath));
}

void TestJobController::concurrentStartsSubmitOnce()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    backend.outcome.jobId = 21;
    ImageStore store;
    JobController controller(store, m_config, &backend);

    std::atomic<bool> go{false};
    std::atomic<int> accepted{0};
    const DocumentSnapshot document = documentWith(m_source);
    const PrintTicket ticket = ticketFor(a4());
    auto worker = [&] {
        while (!go.load())
            std::this_thread::yield();
        const auto result = controller.start(document, ticket);
        if (result)
            ++accepted;
    };
    std::thread first(worker);
    std::thread second(worker);
    go.store(true);
    first.join();
    second.join();

    // Whichever gate stops the second call (busy or the 1200 ms window), one
    // user action still yields exactly one CUPS submission.
    QCOMPARE(backend.submits, 1);
    QCOMPARE(accepted.load(), 1);
    QVERIFY(!controller.busy());
    QFile::remove(m_config.journalPath);
}

void TestJobController::cancelledStartNeverSubmits()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    ImageStore store;

    std::stop_source stop;
    stop.request_stop();
    JobConfig config;
    config.workDir = m_dir.filePath(QStringLiteral("cancelled-jobs"));
    config.journalPath = m_dir.filePath(QStringLiteral("cancelled-jobs.jsonl"));
    JobController controller(store, config, &backend);

    const auto result = controller.start(documentWith(m_source), ticketFor(a4()), stop.get_token());
    QVERIFY(!result.ok());
    QCOMPARE(result.error().code, QStringLiteral("cancelled"));
    QCOMPARE(backend.submits, 0);
    QVERIFY(!QFileInfo::exists(config.journalPath));
    QVERIFY(!controller.busy());
    const QDir workDir(config.workDir);
    QVERIFY2(workDir.entryList(QDir::Files).isEmpty(),
             qPrintable(workDir.entryList(QDir::Files).join(QLatin1Char(' '))));
}

void TestJobController::failedJournalIntentLeavesNoSpoolOrManifest()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    ImageStore store;
    JobConfig config;
    config.workDir = m_dir.filePath(QStringLiteral("failed-jobs"));
    config.journalPath = m_dir.path(); // a directory: the journal cannot open it
    JobController controller(store, config, &backend);

    const auto result = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(!result.ok());
    QCOMPARE(result.error().code, QStringLiteral("journal-write"));
    QCOMPARE(backend.submits, 0);
    // The PDF was already rendered, but without a durable intent no job exists
    // and nothing may be left behind.
    const QDir workDir(config.workDir);
    QVERIFY2(workDir.entryList(QDir::Files).isEmpty(),
             qPrintable(workDir.entryList(QDir::Files).join(QLatin1Char(' '))));
    QVERIFY(!controller.busy());
}

void TestJobController::unwithdrawableIntentKeepsTheSpoolAsEvidence()
{
    JobConfig config;
    config.workDir = m_dir.filePath(QStringLiteral("ghost-jobs"));
    config.journalPath = m_dir.filePath(QStringLiteral("ghost-jobs.jsonl"));
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    backend.outcome.jobId = 31;
    ImageStore store;

    auto journal = std::make_unique<UnwithdrawableJournal>(config.journalPath);
    JobController controller(store, config, &backend, std::move(journal));

    const auto result = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(!result.ok());
    QCOMPARE(result.error().code, QStringLiteral("journal-uncertain"));
    QCOMPARE(backend.submits, 0);
    QVERIFY(!controller.busy());

    // The record is on disk after all. Deleting the spool would leave an intent
    // that nothing can settle, so the spool and the manifest stay and the
    // reported paths keep pointing at them.
    QCOMPARE(JobJournal(config.journalPath).uncertainCount(), 1);
    QVERIFY(QFileInfo::exists(controller.lastPdfPath()));
    QVERIFY(QFileInfo::exists(controller.lastManifestPath()));
    QCOMPARE(QDir(config.workDir).entryList(QDir::Files).size(), 2);

    QDir(config.workDir).removeRecursively();
    QFile::remove(config.journalPath);
}

void TestJobController::failedIntentDoesNotBlockTheRetry()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    ImageStore store;
    JobConfig config;
    config.workDir = m_dir.filePath(QStringLiteral("retry-jobs"));
    config.journalPath = m_dir.path(); // a directory: the journal cannot open it
    JobController controller(store, config, &backend);

    const auto first = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(!first.ok());
    QCOMPARE(first.error().code, QStringLiteral("journal-write"));
    QCOMPARE(backend.submits, 0);

    // Nothing was submitted, so the double-start window must not have been
    // opened: an immediate retry has to reach the journal again instead of
    // being turned away with "A nyomtatás már elindult."
    const auto second = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(!second.ok());
    QCOMPARE(second.error().code, QStringLiteral("journal-write"));
    QCOMPARE(backend.submits, 0);
    const QDir workDir(config.workDir);
    QVERIFY2(workDir.entryList(QDir::Files).isEmpty(),
             qPrintable(workDir.entryList(QDir::Files).join(QLatin1Char(' '))));
}

void TestJobController::artifactsAreClearedTogether()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::Uncertain; // keeps the spool as evidence
    ImageStore store;
    JobController controller(store, m_config, &backend);

    const auto first = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(first.ok());
    const QString manifest = controller.lastManifestPath();
    const QString pdf = controller.lastPdfPath();
    QVERIFY(QFileInfo::exists(manifest));
    QVERIFY(QFileInfo::exists(pdf));

    // The double-start window belongs to a real submission.
    QTest::qWait(1250);
    DocumentSnapshot missing = documentWith(m_source);
    missing.pages[0].frames[0].sourcePath = m_dir.filePath(QStringLiteral("missing.png"));
    const auto second = controller.start(missing, ticketFor(a4()));
    QVERIFY(!second.ok());

    // A half pair would point at the previous job's manifest next to a spool
    // that no longer belongs to it.
    QVERIFY(controller.lastManifestPath().isEmpty());
    QVERIFY(controller.lastPdfPath().isEmpty());

    QFile::remove(pdf);
    QFile::remove(manifest);
    QFile::remove(m_config.journalPath);
}

namespace {
/// Removes the journal while the submit call is in flight, so the intent is
/// durable but the outcome cannot be written.
class JournalBreakingBackend : public CupsBackend
{
public:
    QString journalPath;
    SubmitOutcome outcome;
    int submits = 0;

    SubmitOutcome submit(const QString &, const ExportArtifact &, const PrintTicket &) override
    {
        ++submits;
        QFile::remove(journalPath);
        QDir().mkpath(journalPath);
        return outcome;
    }
};
} // namespace

void TestJobController::unrecordedOutcomeIsReported()
{
    JobConfig config;
    config.workDir = m_dir.filePath(QStringLiteral("unrecorded-jobs"));
    config.journalPath = m_dir.filePath(QStringLiteral("unrecorded-jobs.jsonl"));
    JournalBreakingBackend backend;
    backend.journalPath = config.journalPath;
    backend.outcome.status = SubmitStatus::KnownJob;
    backend.outcome.jobId = 12;
    ImageStore store;
    JobController controller(store, config, &backend);

    const auto result = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(result.ok());
    QCOMPARE(backend.submits, 1);
    // The intent is on disk, the outcome is not: the job is uncertain and the
    // message says so instead of reporting a clean send.
    QCOMPARE(result.value().status, SubmitStatus::Uncertain);
    QVERIFY(result.value().message.contains(QStringLiteral("print log")));
    // The spool survives as the only evidence.
    QVERIFY(QFileInfo::exists(result.value().pdfPath));

    QDir(config.workDir).removeRecursively();
    QDir(config.journalPath).removeRecursively();
}

void TestJobController::compactionIsNotRepeatedOnEveryPrint()
{
    JobConfig config;
    config.workDir = m_dir.filePath(QStringLiteral("compacting-jobs"));
    config.journalPath = m_dir.filePath(QStringLiteral("compacting.jsonl"));
    writeFatJournal(config.journalPath);
    QVERIFY(QFileInfo(config.journalPath).size() > (qint64{1} << 20));
    const quint64 fatInode = inodeOf(config.journalPath);

    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    ImageStore store;
    JobController controller(store, config, &backend);

    const auto first = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(first.ok());
    // The live records keep the journal above the threshold, so this print did
    // rewrite it.
    QVERIFY(QFileInfo(config.journalPath).size() > (qint64{1} << 20));
    const quint64 compactedInode = inodeOf(config.journalPath);
#if defined(Q_OS_UNIX)
    QVERIFY(fatInode != 0);
    QVERIFY2(compactedInode != fatInode, "the first print should compact");
#endif

    QTest::qWait(1250);
    const auto second = controller.start(documentWith(m_source), ticketFor(a4()));
    QVERIFY(second.ok());
    // The next print must not read and rewrite the whole journal again: the
    // controller keeps one journal for the session, so it still remembers when
    // it last compacted.
#if defined(Q_OS_UNIX)
    QCOMPARE(inodeOf(config.journalPath), compactedInode);
#endif

    QDir(config.workDir).removeRecursively();
    QFile::remove(config.journalPath);
}

void TestJobController::missingOrChangedSourceStopsBeforeSubmit()
{
    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::KnownJob;
    ImageStore store;
    JobController controller(store, m_config, &backend);

    DocumentSnapshot missing = documentWith(m_source);
    missing.pages[0].frames[0].sourcePath = m_dir.filePath(QStringLiteral("missing.png"));
    const auto missingResult = controller.start(missing, ticketFor(a4()));
    QVERIFY(!missingResult.ok());
    QCOMPARE(backend.submits, 0);

    DocumentSnapshot changed = documentWith(m_source);
    changed.pages[0].frames[0].sourceSha256 = QByteArrayLiteral("deadbeef");
    const auto changedResult = controller.start(changed, ticketFor(a4()));
    QVERIFY(!changedResult.ok());
    QCOMPARE(changedResult.error().code, QStringLiteral("source-changed"));
    QCOMPARE(backend.submits, 0);
    QVERIFY(!QFileInfo::exists(m_config.journalPath));
}

namespace {
class StubCupsCall : public CupsCall
{
public:
    CupsCallResult result;
    int calls = 0;
    QString queue;
    QStringList options;
    CupsCallResult printFile(const QString &destination, const QFileInfo &,
                             const QStringList &sent) override
    {
        ++calls;
        queue = destination;
        options = sent;
        return result;
    }
};
} // namespace

void TestJobController::realAdapterClassifiesUncertainWithoutRetry()
{
    StubCupsCall call;
    call.result.jobId = 0;
    call.result.ippStatus = IPP_STATUS_ERROR_TIMEOUT;
    call.result.detail = QStringLiteral("timeout");
    RealCupsBackend backend(&call);

    PrintTicket ticket = ticketFor(a4());
    ExportArtifact artifact;
    artifact.path = m_imagePath;
    const SubmitOutcome outcome = backend.submit(ticket.queueName, artifact, ticket);
    QCOMPARE(call.calls, 1);
    QCOMPARE(call.queue, ticket.queueName);
    QCOMPARE(outcome.status, SubmitStatus::Uncertain);

    StubCupsCall known;
    known.result.jobId = 9;
    RealCupsBackend knownBackend(&known);
    ticket.queueName += QStringLiteral("/photo-premium-borderless");
    const SubmitOutcome knownOutcome = knownBackend.submit(ticket.queueName, artifact, ticket);
    QCOMPARE(known.calls, 1);
    QCOMPARE(known.queue, QStringLiteral("FakeQueue"));
    QCOMPARE(knownOutcome.status, SubmitStatus::KnownJob);
    QCOMPARE(knownOutcome.jobId, 9);

    StubCupsCall changed;
    changed.result.jobId = 10;
    changed.result.ippStatus = IPP_STATUS_OK_IGNORED_OR_SUBSTITUTED;
    RealCupsBackend changedBackend(&changed);
    const SubmitOutcome changedOutcome = changedBackend.submit(ticket.queueName, artifact, ticket);
    QCOMPARE(changed.calls, 1);
    QCOMPARE(changedOutcome.status, SubmitStatus::Uncertain);
    QCOMPARE(changedOutcome.jobId, 10);

    changed.result.ippStatus = IPP_STATUS_OK;
    changed.result.unsupportedAttributes = true;
    QCOMPARE(changedBackend.submit(ticket.queueName, artifact, ticket).status,
             SubmitStatus::Uncertain);

    call.result.mediaCheckError = QStringLiteral("Media check failed before submission.");
    const SubmitOutcome blocked = backend.submit(ticket.queueName, artifact, ticket);
    QCOMPARE(blocked.status, SubmitStatus::Rejected);
    QCOMPARE(blocked.jobId, -1);
    QCOMPARE(blocked.message, call.result.mediaCheckError);
}

void TestJobController::realAdapterSendsTheResolvedOptions()
{
    StubCupsCall call;
    call.result.jobId = 5;
    RealCupsBackend backend(&call);

    PrintTicket ticket = ticketFor(a4());
    ticket.duplexOption = QStringLiteral("DuplexNoTumble");
    ticket.scaleToFit = true;
    ticket.ippPrintQuality = 3;
    ExportArtifact artifact;
    artifact.path = m_imagePath;
    const SubmitOutcome outcome = backend.submit(ticket.queueName, artifact, ticket);
    QCOMPARE(outcome.status, SubmitStatus::KnownJob);

    // Both resolved values reach CUPS instead of being replaced by constants.
    QVERIFY2(call.options.contains(QStringLiteral("Duplex=DuplexNoTumble")),
             qPrintable(call.options.join(QLatin1Char(' '))));
    QVERIFY2(call.options.contains(QStringLiteral("fit-to-page=true")),
             qPrintable(call.options.join(QLatin1Char(' '))));
    QVERIFY(call.options.contains(QStringLiteral("print-scaling=fit")));
    QVERIFY(call.options.contains(QStringLiteral("print-quality=3")));
    const std::unique_ptr<ipp_t, decltype(&ippDelete)> request(
        RealCupsCall::makePrintRequest(QByteArrayLiteral("ipp://localhost/printers/FakeQueue"),
                                       call.options, "printypo-test"),
        ippDelete);
    QCOMPARE(ippGetOperation(request.get()), IPP_OP_PRINT_JOB);
    auto *fidelity = ippFindAttribute(request.get(), "ipp-attribute-fidelity", IPP_TAG_BOOLEAN);
    QVERIFY(fidelity);
    QCOMPARE(ippGetGroupTag(fidelity), IPP_TAG_OPERATION);
    QVERIFY(ippGetBoolean(fidelity, 0));
    auto *numberUp = ippFindAttribute(request.get(), "number-up", IPP_TAG_INTEGER);
    QVERIFY(numberUp);
    QCOMPARE(ippGetInteger(numberUp, 0), 1);
    // CUPS uses print-scaling and fit-to-page.
    for (const QString &option : call.options)
        QVERIFY(!option.startsWith(QStringLiteral("cupsScaleToFit")));

    StubCupsCall plain;
    plain.result.jobId = 6;
    RealCupsBackend plainBackend(&plain);
    PrintTicket withoutDuplex = ticketFor(a4());
    withoutDuplex.driverIdentity = QStringLiteral("unknown");
    withoutDuplex.duplexOption.clear();
    withoutDuplex.scaleToFit = false;
    QCOMPARE(plainBackend.submit(withoutDuplex.queueName, artifact, withoutDuplex).status,
             SubmitStatus::KnownJob);
    // A queue without a legacy Duplex group still gets the single-sided request.
    for (const QString &option : plain.options)
        QVERIFY(!option.startsWith(QStringLiteral("Duplex=")));
    QVERIFY(plain.options.contains(QStringLiteral("fit-to-page=false")));
    QVERIFY(plain.options.contains(QStringLiteral("print-scaling=none")));
    QVERIFY(plain.options.contains(QStringLiteral("sides=one-sided")));
}

void TestJobController::mixedOrientationsUseOnePrintTicket()
{
    auto document = documentWith(m_source);
    Page landscape = document.pages.first();
    landscape.landscape = true;
    auto &frame = landscape.frames.first();
    frame.cx = 270;
    frame.cy = 30;
    frame.width = 40;
    frame.height = 30;
    document.pages.append(landscape);

    auto ticket = ticketFor(a4());
    ticket.geometry.imageableKnown = true;
    ticket.geometry.imageableMm = QRectF(5, 5, 200, 287);
    QVERIFY(pagesOutsidePrintableArea(document, ticket.geometry).isEmpty());
    ticket.geometry.imageableMm.setTop(10);
    QCOMPARE(pagesOutsidePrintableArea(document, ticket.geometry), QList<int>{2});

    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::Uncertain; // Keep the submitted PDF.
    ImageStore store;
    JobController controller(store, m_config, &backend);
    const auto result = controller.start(document, ticket);
    QVERIFY(result);
    const auto base = m_dir.filePath(QStringLiteral("mixed"));
    QProcess render;
    render.start(QStringLiteral("pdftoppm"),
                 {QStringLiteral("-f"), QStringLiteral("2"), QStringLiteral("-singlefile"),
                  QStringLiteral("-r"), QStringLiteral("25.4"), QStringLiteral("-png"),
                  result->pdfPath, base});
    QVERIFY(render.waitForFinished());
    const QImage page(base + QStringLiteral(".png"));
    QVERIFY(!page.isNull());
    // At one pixel per mm, rotating the sheet moves the centre to (30, 297 - 270).
    QVERIFY(page.pixelColor(30, 27).red() < 180);
}

void TestJobController::warnOnlyForPagesReachingPrinterMargins()
{
    auto document = documentWith(m_source);
    auto &page = document.pages.first();
    page.landscape = true;
    Frame &frame = page.frames.first();
    frame.cx = 148.5;
    frame.cy = 105;
    frame.width = 277;
    frame.height = 190;
    PaperGeometry geometry = PaperGeometry::forPaper(page.paper, true);
    geometry.imageableKnown = true;
    geometry.imageableMm = QRectF(5, 3.4, 287, 203.2);
    QVERIFY(pagesOutsidePrintableArea(document, geometry).isEmpty());

    Page tight = page;
    tight.frames.first().width = 293;
    tight.frames.first().height = 206;
    document.pages.append(tight);
    Page layout = tight;
    layout.slotList.append(Slot{QStringLiteral("cell")});
    layout.slotStyle.marginMm = 10;
    layout.frames.first().slotId = layout.slotList.first().id;
    document.pages.append(layout);
    QCOMPARE(pagesOutsidePrintableArea(document, geometry), QList<int>{2});

    document.pages.last().slotStyle.marginMm = 2;
    QCOMPARE(pagesOutsidePrintableArea(document, geometry), QList<int>({2, 3}));
    geometry.borderless = true;
    QVERIFY(pagesOutsidePrintableArea(document, geometry).isEmpty());
    geometry.borderless = false;
    geometry.imageableKnown = false;
    QVERIFY(pagesOutsidePrintableArea(document, geometry).isEmpty());
}

void TestJobController::driverQualityKeepsTheIppQuality()
{
    for (const auto &paper : {QStringLiteral("A4"), QStringLiteral("4x6")}) {
        StubCupsCall call;
        RealCupsBackend backend(&call);
        auto ticket = ticketFor(a4());
        ticket.driverIdentity = QStringLiteral("unknown");
        ticket.driverPageSizeOption = paper;
        ticket.qualityOption = QStringLiteral("Draft");
        ticket.ippPrintQuality = 3;
        backend.submit(ticket.queueName, {}, ticket);
        const std::unique_ptr<ipp_t, decltype(&ippDelete)> request(
            RealCupsCall::makePrintRequest("ipp://localhost/printers/test", call.options, "test"),
            ippDelete);
        auto *quality = ippFindAttribute(request.get(), "print-quality", IPP_TAG_ENUM);
        QVERIFY(quality);
        QCOMPARE(ippGetInteger(quality, 0), 3);
        QVERIFY(ippFindAttribute(request.get(), "cupsPrintQuality", IPP_TAG_ZERO));
    }
}

void TestJobController::mediaCheckRequiresOneMatchingSizeAndMarginCombination()
{
    using Message = std::unique_ptr<ipp_t, decltype(&ippDelete)>;
    const auto mediaRequest = [](int width, int margin, const QString &type) {
        const QString media =
            QStringLiteral("media-col={media-size={x-dimension=%1 y-dimension=15240} "
                           "media-left-margin=%2 media-top-margin=%2 media-right-margin=%2 "
                           "media-bottom-margin=%2 media-type=%3}")
                .arg(width)
                .arg(margin)
                .arg(type);
        return Message(
            RealCupsCall::makePrintRequest(QByteArrayLiteral("ipp://localhost/printers/FakeQueue"),
                                           {media}, "printypo-test"),
            ippDelete);
    };
    const QString glossy = QStringLiteral("photographic-glossy");
    const auto matching = mediaRequest(10160, 300, glossy);
    const auto otherSize = mediaRequest(10000, 400, glossy);
    const auto unsupportedMargins = mediaRequest(10160, 400, glossy);
    const auto otherType = mediaRequest(10160, 300, QStringLiteral("stationery"));
    Message printer(ippNew(), ippDelete);
    QVERIFY(!RealCupsCall::mediaCollectionSupported(matching.get(), printer.get()));

    const ipp_t *entries[] = {
        ippGetCollection(ippFindAttribute(matching.get(), "media-col", IPP_TAG_BEGIN_COLLECTION),
                         0),
        ippGetCollection(ippFindAttribute(otherSize.get(), "media-col", IPP_TAG_BEGIN_COLLECTION),
                         0),
    };
    ippAddCollections(printer.get(), IPP_TAG_PRINTER, "media-col-database", 2, entries);
    QVERIFY(RealCupsCall::mediaCollectionSupported(matching.get(), printer.get()));
    QVERIFY(!RealCupsCall::mediaCollectionSupported(unsupportedMargins.get(), printer.get()));
    QVERIFY(!RealCupsCall::mediaCollectionSupported(otherType.get(), printer.get()));
}

void TestJobController::borderlessPlacementCoversThePage()
{
    const BorderlessPlacement plain =
        borderlessPlacement(QSizeF(100.0, 150.0), QSizeF(101.6, 152.4), QPointF(0.0, 0.0));
    QVERIFY(std::abs(plain.scale - 1.016) < 1e-9);
    QCOMPARE(plain.offsetMm, QPointF(0.0, 0.0));

    // A declared origin that still covers (negative, i.e. already bleeding off
    // the left edge) is kept on that axis instead of being replaced by a
    // constant; the axis the ratio fills exactly stays at the page edge.
    const BorderlessPlacement kept =
        borderlessPlacement(QSizeF(100.0, 150.0), QSizeF(101.6, 154.0), QPointF(-0.5, -0.5));
    QVERIFY(std::abs(kept.scale - 154.0 / 150.0) < 1e-9);
    QCOMPARE(kept.offsetMm, QPointF(-0.5, 0.0));

    // An origin with a positive margin would leave a white edge, so it moves
    // just far enough to cover, and no further.
    const BorderlessPlacement moved =
        borderlessPlacement(QSizeF(100.0, 150.0), QSizeF(101.6, 154.0), QPointF(0.5, 0.5));
    QCOMPARE(moved.offsetMm, QPointF(0.0, 0.0));

    // The enlarged content must cover [0, logical] in both directions.
    const QSizeF physical(100.0, 150.0);
    const QSizeF logical(101.6, 154.0);
    for (const QPointF &origin :
         {QPointF(0.0, 0.0), QPointF(-0.5, -0.5), QPointF(0.5, 0.5), QPointF(-9.0, 9.0)}) {
        const BorderlessPlacement placement = borderlessPlacement(physical, logical, origin);
        QVERIFY(placement.scale >= 1.0);
        QVERIFY(placement.offsetMm.x() <= 0.0);
        QVERIFY(placement.offsetMm.y() <= 0.0);
        QVERIFY(placement.offsetMm.x() + physical.width() * placement.scale >=
                logical.width() - 1e-9);
        QVERIFY(placement.offsetMm.y() + physical.height() * placement.scale >=
                logical.height() - 1e-9);
    }

    // Degenerate geometry is left untouched instead of dividing by zero.
    const BorderlessPlacement square =
        borderlessPlacement(QSizeF(0.0, 0.0), QSizeF(101.6, 152.4), QPointF(0.0, 0.0));
    QCOMPARE(square.scale, 1.0);
}

void TestJobController::borderlessCentersTheOvershoot()
{
    // Mismatched aspect ratios: the sheet is wider than the page, so the cover
    // ratio comes from the width and the height overshoots. The declared (0,0)
    // origin is the default, not a corner anchor: anchoring it there cropped
    // the photograph on one edge only.
    const QSizeF physical(100.0, 150.0);
    const QSizeF logical(152.4, 101.6);
    const BorderlessPlacement placement = borderlessPlacement(physical, logical, QPointF(0.0, 0.0));
    const double cover = logical.width() / physical.width();
    QVERIFY(std::abs(placement.scale - cover) < 1e-9);

    const double wantX = (logical.width() - physical.width() * cover) / 2.0;
    const double wantY = (logical.height() - physical.height() * cover) / 2.0;
    QVERIFY(std::abs(placement.offsetMm.x() - wantX) < 1e-9);
    QVERIFY(std::abs(placement.offsetMm.y() - wantY) < 1e-9);
    // About 63.5 mm has to be cut, not zero.
    QVERIFY2(wantY < -60.0, qPrintable(QString::number(wantY)));

    // The enlarged content still reaches every edge, and the same amount is cut
    // above as below instead of all of it at the bottom.
    const double top = placement.offsetMm.y();
    const double bottom = placement.offsetMm.y() + physical.height() * placement.scale;
    QVERIFY(top <= 0.0);
    QVERIFY(bottom >= logical.height() - 1e-9);
    QVERIFY(std::abs(-top - (bottom - logical.height())) < 1e-9);
    QVERIFY(placement.offsetMm.x() <= 0.0);
    QVERIFY(placement.offsetMm.x() + physical.width() * placement.scale >= logical.width() - 1e-9);

    // A genuinely declared, nonzero origin is kept when it can still cover: the
    // centering applies to the default only.
    const BorderlessPlacement kept = borderlessPlacement(physical, logical, QPointF(0.0, -70.0));
    QCOMPARE(kept.offsetMm, QPointF(0.0, -70.0));
}

void TestJobController::borderlessTicketProducesFullBleedPdf()
{
    PaperSpec photo;
    photo.name = QStringLiteral("10 × 15 cm");
    photo.sheetWidthMm = 100.0;
    photo.sheetHeightMm = 150.0;
    photo.driverPageWidthMm = 101.6;
    photo.driverPageHeightMm = 152.4;

    DocumentSnapshot document = documentWith(m_source);
    document.pages[0].paper = photo;
    Frame &frame = document.pages[0].frames[0];
    frame.cx = 50.0;
    frame.cy = 75.0;
    frame.width = 100.0;
    frame.height = 150.0;
    frame.fit = FitMode::Fill;

    // Leave the resolution unadvertised to exercise the 600 dpi Fine fallback.
    PrintTicket ticket = ticketFor(photo, 0);
    ticket.geometry = PaperGeometry::forPaper(photo, false);
    ticket.geometry.borderless = true;
    ticket.driverPageSizeOption = QStringLiteral("BrPostC4x6_B");
    ticket.mediaTypeOption = QStringLiteral("Glossy");

    FakeCupsBackend backend;
    backend.outcome.status = SubmitStatus::Uncertain; // keeps the spool for inspection
    ImageStore store;
    JobController controller(store, m_config, &backend);
    const auto result = controller.start(document, ticket);
    if (!result)
        QFAIL(qPrintable(result.error().message));
    QVERIFY(QFileInfo::exists(result.value().pdfPath));
    QProcess process;
    process.start(QStringLiteral("pdfinfo"), {result.value().pdfPath});
    QVERIFY(process.waitForFinished(30000));
    const QString info = QString::fromLocal8Bit(process.readAllStandardOutput());
    QVERIFY2(info.contains(QStringLiteral("288 x 432 pts")), qPrintable(info));

    QProcess images;
    images.start(QStringLiteral("pdfimages"), {QStringLiteral("-list"), result.value().pdfPath});
    QVERIFY(images.waitForFinished(30000));
    const QString imageList = QString::fromLocal8Bit(images.readAllStandardOutput());
    QVERIFY2(imageList.contains(QStringLiteral("590")) || imageList.contains(QStringLiteral("600")),
             qPrintable(imageList));

    const QString base = m_dir.filePath(QStringLiteral("borderless-job"));
    process.start(QStringLiteral("pdftoppm"),
                  {QStringLiteral("-r"), QStringLiteral("150"), QStringLiteral("-png"),
                   QStringLiteral("-singlefile"), result.value().pdfPath, base});
    QVERIFY(process.waitForFinished(30000));
    QCOMPARE(process.exitCode(), 0);
    const QImage page(base + QStringLiteral(".png"));
    QVERIFY(!page.isNull());
    const double pxPerMm = 150.0 / 25.4;
    const QRgb corner = page.pixel(qRound(0.8 * pxPerMm), qRound(0.8 * pxPerMm));
    QVERIFY2(qGreen(corner) > 140 && qBlue(corner) < 120,
             qPrintable(QStringLiteral("corner %1/%2/%3")
                            .arg(qRed(corner))
                            .arg(qGreen(corner))
                            .arg(qBlue(corner))));
    QFile::remove(result.value().pdfPath); // uncertain evidence, removed by this test
    QFile::remove(m_config.journalPath);
}

QTEST_GUILESS_MAIN(TestJobController)
#include "tst_job_controller.moc"
