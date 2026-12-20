#include "JobController.h"

#include "JobJournal.h"
#include "PhotoItem.h"
#include "SheetLayout.h"
#include "SlotGeometry.h"
#include "TextGeometry.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace pp {

namespace {

QString stateFor(SubmitStatus status)
{
    switch (status) {
    case SubmitStatus::KnownJob:
        return QStringLiteral("queued");
    case SubmitStatus::Rejected:
        return QStringLiteral("rejected");
    case SubmitStatus::Uncertain:
        return QStringLiteral("uncertain");
    }
    return QStringLiteral("uncertain");
}

QString messageFor(SubmitStatus status)
{
    switch (status) {
    case SubmitStatus::KnownJob:
        return QCoreApplication::translate("Printypo", "Sent to the printer.");
    case SubmitStatus::Rejected:
        return QCoreApplication::translate("Printypo", "The printer did not accept the job.");
    case SubmitStatus::Uncertain:
        return QCoreApplication::translate("Printypo",
                                           "We do not know whether printing started. Check the "
                                           "printer before you start it again.");
    }
    return QCoreApplication::translate("Printypo", "We do not know whether printing started.");
}

class BusyGuard
{
public:
    explicit BusyGuard(std::atomic<bool> &flag) : m_flag(flag) {}
    ~BusyGuard() { m_flag.store(false, std::memory_order_release); }
    BusyGuard(const BusyGuard &) = delete;
    BusyGuard &operator=(const BusyGuard &) = delete;

private:
    std::atomic<bool> &m_flag;
};

void removeFile(const QString &path)
{
    if (path.isEmpty())
        return;
    if (QFileInfo::exists(path) && !QFile::remove(path))
        qWarning("JobController: cannot remove %s", qPrintable(path));
}

}

BorderlessPlacement borderlessPlacement(const QSizeF &sheetMm, const QSizeF &driverPageMm,
                                        const QPointF &originMm)
{
    BorderlessPlacement placement;
    placement.offsetMm = originMm;
    if (!(sheetMm.width() > 0.0) || !(sheetMm.height() > 0.0))
        return placement;

    const double cover =
        std::max(driverPageMm.width() / sheetMm.width(), driverPageMm.height() / sheetMm.height());
    if (!(cover > 1.0 + 1e-9))
        return placement;

    const double minX = driverPageMm.width() - sheetMm.width() * cover;
    const double minY = driverPageMm.height() - sheetMm.height() * cover;
    const auto keepCovered = [](double value, double minimum) {
        return std::min(0.0, std::max(value, minimum));
    };
    placement.scale = cover;
    if (originMm.isNull()) {
        placement.offsetMm = QPointF(std::min(0.0, minX / 2.0), std::min(0.0, minY / 2.0));
        return placement;
    }
    placement.offsetMm = QPointF(keepCovered(originMm.x(), minX), keepCovered(originMm.y(), minY));
    return placement;
}

RenderOptions printRenderOptions(const PrintTicket &ticket)
{
    RenderOptions options;
    options.verifySources = true;
    const bool fine = ticket.quality == PrintQuality::Fine;
    double ppi = fine ? 1200.0 : 300.0;
    if (ticket.printResolutionDpi > 0)
        ppi = std::min(ppi, static_cast<double>(ticket.printResolutionDpi));
    else if (fine)
        ppi = 600.0;
    options.printPpi = std::clamp(ppi, 150.0, 1200.0);
    options.printLandscape = ticket.geometry.landscape;
    options.mediaSizeMm = ticket.geometry.driverPageSizeMm();
    options.contentOffsetMm = ticket.geometry.sheetOriginInDriverPageMm;
    if (ticket.geometry.rotateToPortraitFeed) {
        options.printLandscape = false;
        options.rotateLandscapeClockwise = true;
        if (ticket.geometry.landscape)
            options.mediaSizeMm.transpose();
    } else if (ticket.geometry.borderless) {
        const BorderlessPlacement placement = borderlessPlacement(
            ticket.geometry.sheetSizeMm(), options.mediaSizeMm, options.contentOffsetMm);
        options.contentScale = placement.scale;
        options.contentOffsetMm = placement.offsetMm;
    }
    return options;
}

QList<int> pagesOutsidePrintableArea(const DocumentSnapshot &document,
                                     const PaperGeometry &geometry)
{
    if (geometry.borderless || !geometry.imageableKnown || !geometry.imageableMm.isValid())
        return {};
    if (geometry.imageableMm.contains(geometry.sheetRectMm()))
        return {};
    const auto clipped = [&](const Page &page) {
        const QRectF sheet(QPointF(), sheetSizeMm(page));
        const QRectF printable =
            geometry.printableArea(page.landscape).adjusted(-0.05, -0.05, 0.05, 0.05);
        for (const Frame &frame : page.frames) {
            QRectF bounds = PhotoItem::frameQuadMm(frame).boundingRect().intersected(sheet);
            if (!frame.slotId.isEmpty()) {
                if (const Slot *slot = SlotGeometry::slotById(page, frame.slotId))
                    bounds = bounds.intersected(SlotGeometry::slotCellMm(page, *slot));
            }
            if (!bounds.isEmpty() && !printable.contains(bounds))
                return true;
        }
        for (const TextItem &text : page.texts) {
            if (text.opacity > 0 &&
                !printable.contains(TextGeometry::textQuadMm(text).boundingRect()))
                return true;
        }
        if (page.cutGuides == CutGuides::Print) {
            for (const QLineF &line : SheetLayout::cutGuideLinesMm(page)) {
                if (!printable.contains(line.p1()) || !printable.contains(line.p2()))
                    return true;
            }
        }
        return false;
    };
    QList<int> pages;
    for (int i = 0; i < document.pages.size(); ++i) {
        if (clipped(document.pages.at(i)))
            pages.append(i + 1);
    }
    return pages;
}

JobController::JobController(ImageStore &store, JobConfig config, PrintBackend *backend,
                             std::unique_ptr<JobJournal> journal)
    : m_store(store), m_config(std::move(config)), m_backend(backend), m_renderer(store),
      m_journal(journal ? std::move(journal) : std::make_unique<JobJournal>(m_config.journalPath))
{
}

QString JobController::lastManifestPath() const
{
    QMutexLocker locker(&m_artifactMutex);
    return m_lastManifest;
}

QString JobController::lastPdfPath() const
{
    QMutexLocker locker(&m_artifactMutex);
    return m_lastPdf;
}

void JobController::clearArtifacts()
{
    QMutexLocker locker(&m_artifactMutex);
    m_lastManifest.clear();
    m_lastPdf.clear();
}

Result<JobResult> JobController::start(const DocumentSnapshot &document, const PrintTicket &ticket,
                                       const std::stop_token &token)
{
    if (!ticket.valid || ticket.queueName.isEmpty())
        return error(QStringLiteral("job-ticket"),
                     QCoreApplication::translate("Printypo", "Choose a printer and paper."));
    if (document.pages.isEmpty())
        return error(QStringLiteral("job-empty"),
                     QCoreApplication::translate("Printypo", "There is nothing to print."));

    bool idle = false;
    if (!m_busy.compare_exchange_strong(idle, true))
        return error(QStringLiteral("job-busy"),
                     QCoreApplication::translate("Printypo", "A print is already in progress."));
    BusyGuard gate(m_busy);

    const qint64 lastStart = m_lastStartMsecs.load(std::memory_order_acquire);
    if (lastStart > 0 && QDateTime::currentMSecsSinceEpoch() - lastStart < 1200) {
        return error(QStringLiteral("job-double"),
                     QCoreApplication::translate(
                         "Printypo", "The print has already started. Wait for the result."));
    }

    clearArtifacts();

    const QUuid id = QUuid::createUuid();
    if (!QDir().mkpath(m_config.workDir))
        return error(QStringLiteral("job-dir"),
                     QCoreApplication::translate("Printypo", "Preparing the print did not work."));
    const QString base = QDir(m_config.workDir).filePath(id.toString(QUuid::WithoutBraces));
    const QString pdfPath = base + QStringLiteral(".pdf");
    const QString manifestPath = base + QStringLiteral(".json");

    const auto artifact = m_renderer.writePdf(document, pdfPath, token, printRenderOptions(ticket));
    if (!artifact) {
        removeFile(pdfPath);
        return artifact.error();
    }

    if (token.stop_requested()) {
        removeFile(pdfPath);
        return error(QStringLiteral("cancelled"),
                     QCoreApplication::translate("Printypo", "The operation was cancelled."));
    }

    const auto manifest = writeManifest(manifestPath, id, artifact.value(), ticket, document);
    if (!manifest) {
        removeFile(pdfPath);
        return manifest.error();
    }
    {
        QMutexLocker locker(&m_artifactMutex);
        m_lastManifest = manifestPath;
    }

    if (token.stop_requested()) {
        removeFile(pdfPath);
        removeFile(manifestPath);
        clearArtifacts();
        return error(QStringLiteral("cancelled"),
                     QCoreApplication::translate("Printypo", "The operation was cancelled."));
    }

    const auto intent = m_journal->appendIntent(
        id, ticket.queueName, QString::fromLatin1(artifact.value().sha256.toHex()));
    if (!intent) {
        if (intent.error().code == QLatin1String("journal-uncertain")) {
            {
                QMutexLocker locker(&m_artifactMutex);
                m_lastPdf = pdfPath;
            }
            return error(
                QStringLiteral("journal-uncertain"),
                QCoreApplication::translate(
                    "Printypo",
                    "The journal entry could not be removed. Printing did not start, but the "
                    "journal may report an uncertain job, so the print file is kept."));
        }
        removeFile(pdfPath);
        removeFile(manifestPath);
        clearArtifacts();
        return intent.error();
    }

    m_lastStartMsecs.store(QDateTime::currentMSecsSinceEpoch(), std::memory_order_release);

    const SubmitOutcome outcome = m_backend->submit(ticket.queueName, artifact.value(), ticket);

    SubmitStatus status = outcome.status;
    QString message = outcome.message.isEmpty() ? messageFor(status) : outcome.message;
    const auto recorded =
        m_journal->appendOutcome(id, stateFor(outcome.status), outcome.jobId, outcome.detail);
    if (!recorded) {
        const auto fallback = m_journal->appendOutcome(
            id, QStringLiteral("uncertain"), outcome.jobId,
            outcome.detail + QStringLiteral(" journal=") + recorded.error().code);
        status = SubmitStatus::Uncertain;
        message = messageFor(status);
        if (!fallback) {
            message += QStringLiteral(" ") +
                       QCoreApplication::translate(
                           "Printypo", "The result could not be written to the print log.");
        }
    }

    const bool keepSpool = status == SubmitStatus::Uncertain;
    if (!keepSpool)
        removeFile(pdfPath);

    JobResult result;
    result.id = id;
    result.status = status;
    result.message = message;
    result.pdfPath = keepSpool ? pdfPath : QString();
    {
        QMutexLocker locker(&m_artifactMutex);
        m_lastPdf = result.pdfPath;
    }
    return result;
}

Result<void> JobController::writeManifest(const QString &path, const QUuid &id,
                                          const ExportArtifact &pdf, const PrintTicket &ticket,
                                          const DocumentSnapshot &document) const
{
    QJsonObject manifest;
    manifest.insert(QStringLiteral("id"), id.toString(QUuid::WithoutBraces));
    manifest.insert(QStringLiteral("createdAt"),
                    QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    manifest.insert(QStringLiteral("program"), QStringLiteral("Printypo"));
    manifest.insert(QStringLiteral("queue"), ticket.queueName);
    manifest.insert(QStringLiteral("driverIdentity"), ticket.driverIdentity);
    if (!ticket.ppdFingerprint.isEmpty())
        manifest.insert(QStringLiteral("ppdFingerprint"), ticket.ppdFingerprint);
    manifest.insert(QStringLiteral("pageSizeOption"), ticket.driverPageSizeOption);
    manifest.insert(QStringLiteral("mediaTypeOption"), ticket.mediaTypeOption);
    manifest.insert(QStringLiteral("qualityOption"), ticket.qualityOption);
    manifest.insert(QStringLiteral("printQuality"), int(ticket.quality));
    manifest.insert(QStringLiteral("printResolutionDpi"), ticket.printResolutionDpi);
    manifest.insert(QStringLiteral("colorOption"), ticket.colorOption);
    manifest.insert(QStringLiteral("duplexOption"), ticket.duplexOption);
    manifest.insert(QStringLiteral("copies"), ticket.copies);
    manifest.insert(QStringLiteral("logicalWidthMm"), pdf.firstPageSizeMm.width());
    manifest.insert(QStringLiteral("logicalHeightMm"), pdf.firstPageSizeMm.height());
    manifest.insert(QStringLiteral("pdfSha256"), QString::fromLatin1(pdf.sha256.toHex()));
    manifest.insert(QStringLiteral("recipeDigest"),
                    QString::fromLatin1(document.recipe.digest().toHex()));

    QJsonArray pages;
    for (const Page &page : document.pages) {
        QJsonArray frames;
        for (const Frame &frame : page.frames) {
            frames.append(QJsonObject{
                {QStringLiteral("sha256"), QString::fromLatin1(frame.sourceSha256.toHex())},
                {QStringLiteral("sourcePixels"), QJsonValue::Null}});
        }
        pages.append(QJsonObject{{QStringLiteral("paper"), page.paper.name},
                                 {QStringLiteral("landscape"), page.landscape},
                                 {QStringLiteral("frames"), frames}});
    }
    manifest.insert(QStringLiteral("pages"), pages);

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return error(
            QStringLiteral("manifest-write"),
            QCoreApplication::translate("Printypo", "The print manifest cannot be written."));
    const QByteArray data = QJsonDocument(manifest).toJson(QJsonDocument::Indented);
    if (file.write(data) != data.size() || !file.commit())
        return error(
            QStringLiteral("manifest-write"),
            QCoreApplication::translate("Printypo", "The print manifest cannot be written."));
    return Result<void>();
}

}
