#pragma once

#include "PageRenderer.h"
#include "PrintTicket.h"

#include <QString>

#include <memory>

namespace pp {

enum class SubmitStatus { KnownJob, Rejected, Uncertain };

struct SubmitOutcome {
    SubmitStatus status = SubmitStatus::Uncertain;
    qint64 jobId = -1;
    QString detail; ///< diagnostic detail for the print log
};

struct QueuedPrintJob {
    int id;
    QString title;
    enum class State { Waiting, Held, Printing, Stopped, Other } state;
};

/// Makes one submission attempt per print action.
class CupsBackend
{
public:
    virtual ~CupsBackend() = default;
    virtual SubmitOutcome submit(const QString &queue, const ExportArtifact &artifact,
                                 const PrintTicket &ticket) = 0;
};

/// Result of the libcups call. Tests supply this result without a printer.
struct CupsCallResult {
    int jobId = 0;
    int ippStatus = 0;
    QString detail;
};

class CupsCall
{
public:
    virtual ~CupsCall() = default;
    virtual CupsCallResult printFile(const QString &queue, const QString &pdfPath,
                                     const QStringList &options) = 0;
};

class RealCupsCall : public CupsCall
{
public:
    CupsCallResult printFile(const QString &queue, const QString &pdfPath,
                             const QStringList &options) override;
};

class RealCupsBackend : public CupsBackend
{
public:
    RealCupsBackend();
    explicit RealCupsBackend(CupsCall *call);
    SubmitOutcome submit(const QString &queue, const ExportArtifact &artifact,
                         const PrintTicket &ticket) override;
    static Result<QList<QueuedPrintJob>> activeJobs(const QString &queue);
    static Result<void> cancelJob(const QString &queue, int jobId);

private:
    std::unique_ptr<CupsCall> m_owned;
    CupsCall *m_call;
};

} // namespace pp
