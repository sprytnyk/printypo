#include "CupsBackend.h"
#include "PrinterCatalog.h"

#include <cups/cups.h>

#include <QByteArray>
#include <QCoreApplication>

namespace pp {

namespace {

QString serverQueueName(const QString &destination)
{
    // The local CUPS client handles instances. The server uses the queue name.
    return destination.section(QLatin1Char('/'), 0, 0);
}

} // namespace

RealCupsBackend::RealCupsBackend() : m_owned(new RealCupsCall), m_call(m_owned.get()) {}

// The caller owns any injected CupsCall and must keep it alive for the backend.
RealCupsBackend::RealCupsBackend(CupsCall *call) : m_call(call)
{
    if (!m_call) {
        m_owned = std::make_unique<RealCupsCall>();
        m_call = m_owned.get();
    }
}

CupsCallResult RealCupsCall::printFile(const QString &queue, const QString &pdfPath,
                                       const QStringList &options)
{
    cups_option_t *cupsOptions = nullptr;
    int count = 0;
    for (const QString &option : options) {
        const int equals = option.indexOf(QLatin1Char('='));
        if (equals <= 0)
            continue;
        const QByteArray key = option.left(equals).toUtf8();
        const QByteArray value = option.mid(equals + 1).toUtf8();
        count = cupsAddOption(key.constData(), value.constData(), count, &cupsOptions);
    }

    const QByteArray queueName = queue.toUtf8();
    const QByteArray path = pdfPath.toUtf8();
    const int jobId =
        cupsPrintFile(queueName.constData(), path.constData(), "Printypo", count, cupsOptions);
    cupsFreeOptions(count, cupsOptions);

    CupsCallResult result;
    result.jobId = jobId;
    result.ippStatus = static_cast<int>(cupsLastError());
    result.detail = QStringLiteral("cupsLastError=%1 %2")
                        .arg(result.ippStatus)
                        .arg(QString::fromLocal8Bit(cupsLastErrorString()));
    return result;
}

SubmitOutcome RealCupsBackend::submit(const QString &queue, const ExportArtifact &artifact,
                                      const PrintTicket &ticket)
{
    QStringList options;
    auto add = [&options](const QString &key, const QString &value) {
        if (!value.isEmpty())
            options.append(key + QLatin1Char('=') + value);
    };

    if (ticket.mediaCollection.isEmpty())
        add(QStringLiteral("media"), ticket.pageSizeOption);
    else
        add(QStringLiteral("media-col"), ticket.mediaCollection);
    add(QStringLiteral("copies"), QString::number(ticket.copies));
    // The PDF already matches the logical media size. Send the fit-to-page
    // value from the ticket with the other job settings.
    add(QStringLiteral("fit-to-page"),
        ticket.scaleToFit ? QStringLiteral("true") : QStringLiteral("false"));
    add(QStringLiteral("job-name"), QStringLiteral("Printypo"));
    add(QStringLiteral("document-format"), QStringLiteral("application/pdf"));
    add(QStringLiteral("print-quality"), QString::number(ticket.ippPrintQuality));
    if (ticket.lastPage >= ticket.firstPage)
        add(QStringLiteral("page-ranges"),
            QStringLiteral("%1-%2").arg(ticket.firstPage).arg(ticket.lastPage));

    if (ticket.driverIdentity == QLatin1String("brother-native")) {
        add(QStringLiteral("BRMediaType"), ticket.mediaTypeOption);
        add(QStringLiteral("BRResolution"), ticket.qualityOption);
        add(QStringLiteral("BRMonoColor"), ticket.colorOption);
    } else if (ticket.driverIdentity == QLatin1String("ipp")) {
        if (ticket.mediaCollection.isEmpty())
            add(QStringLiteral("media-type"), ticket.mediaTypeOption);
        add(QStringLiteral("print-color-mode"), ticket.colorOption);
        add(QStringLiteral("print-scaling"),
            ticket.scaleToFit ? QStringLiteral("fit") : QStringLiteral("none"));
    } else {
        add(QStringLiteral("media-type"), ticket.mediaTypeOption);
        add(QStringLiteral("cupsPrintQuality"), ticket.qualityOption);
        add(QStringLiteral("ColorModel"), ticket.colorOption);
        if (!ticket.resolutionOption.isEmpty() && !ticket.resolutionValue.isEmpty())
            add(ticket.resolutionOption, ticket.resolutionValue);
    }
    // The adapter already resolved the single-sided option for this queue.
    // An empty value means the queue exposes no Duplex group at all; then the
    // driver default applies and sending a made-up keyword would be wrong.
    add(QStringLiteral("Duplex"), ticket.duplexOption);

    const CupsCallResult call = m_call->printFile(serverQueueName(queue), artifact.path, options);
    SubmitOutcome outcome;
    outcome.detail = call.detail;
    if (call.jobId > 0) {
        outcome.status = SubmitStatus::KnownJob;
        outcome.jobId = call.jobId;
        return outcome;
    }
    const int status = call.ippStatus;
    if (status == IPP_STATUS_ERROR_TIMEOUT || status == IPP_STATUS_ERROR_SERVICE_UNAVAILABLE ||
        status == IPP_STATUS_ERROR_INTERNAL) {
        outcome.status = SubmitStatus::Uncertain;
    } else {
        outcome.status = SubmitStatus::Rejected;
    }
    return outcome;
}

Result<QList<QueuedPrintJob>> RealCupsBackend::activeJobs(const QString &queue)
{
    cups_job_t *jobs = nullptr;
    clearCupsError();
    const QByteArray queueName = serverQueueName(queue).toUtf8();
    const int count =
        cupsGetJobs2(CUPS_HTTP_DEFAULT, &jobs, queueName.constData(), 1, CUPS_WHICHJOBS_ACTIVE);
    const ipp_status_t status = cupsLastError();
    QList<QueuedPrintJob> result;
    for (int i = 0; i < count; ++i) {
        const cups_job_t &job = jobs[i];
        using State = QueuedPrintJob::State;
        State state = State::Other;
        switch (job.state) {
        case IPP_JSTATE_PENDING:
            state = State::Waiting;
            break;
        case IPP_JSTATE_HELD:
            state = State::Held;
            break;
        case IPP_JSTATE_PROCESSING:
            state = State::Printing;
            break;
        case IPP_JSTATE_STOPPED:
            state = State::Stopped;
            break;
        default:
            break;
        }
        result.append({job.id, QString::fromUtf8(job.title), state});
    }
    if (jobs)
        cupsFreeJobs(count, jobs);
    if (count < 0 || (count == 0 && status >= IPP_STATUS_ERROR_BAD_REQUEST))
        return error(QStringLiteral("queue-read"),
                     QCoreApplication::translate("Printypo", "The print queue could not be read."));
    return result;
}

Result<void> RealCupsBackend::cancelJob(const QString &queue, int jobId)
{
    // Job id zero means all jobs to libcups. Always address an individual job.
    const QByteArray queueName = serverQueueName(queue).toUtf8();
    if (!queueName.isEmpty() && jobId > 0) {
        const ipp_status_t status =
            cupsCancelJob2(CUPS_HTTP_DEFAULT, queueName.constData(), jobId, 0);
        if (status < IPP_STATUS_ERROR_BAD_REQUEST)
            return {};
    }
    return error(QStringLiteral("queue-cancel"),
                 QCoreApplication::translate("Printypo", "The print job could not be cancelled."));
}

} // namespace pp
