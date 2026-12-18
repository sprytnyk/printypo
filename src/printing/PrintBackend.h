#pragma once

#include "PrintTicket.h"

#include <memory>
#include <stop_token>

namespace pp {

struct ExportArtifact;

enum class PrinterConnection { Connected, MatchingUsbPrinter, NotDetected, Unknown };

enum class SubmitStatus { KnownJob, Rejected, Uncertain };

struct SubmitOutcome {
    SubmitStatus status = SubmitStatus::Uncertain;
    qint64 jobId = -1;
    QString detail;
    QString message;
};

class PrintBackend
{
public:
    virtual ~PrintBackend() = default;
    virtual bool canPrint() const { return true; }
    virtual Result<QList<PrinterCapabilities>> refresh(const std::stop_token &token = {}) const = 0;
    virtual PrinterConnection checkConnection(const PrinterCapabilities &printer) const = 0;
    virtual QList<LoadedPaper> loadedPaper(const PrinterCapabilities &printer) const = 0;
    virtual Result<PrintTicket> resolve(const PrinterCapabilities &printer,
                                        const PrintSelection &selection) const = 0;
    virtual SubmitOutcome submit(const QString &queue, const ExportArtifact &artifact,
                                 const PrintTicket &ticket) = 0;
};

std::shared_ptr<PrintBackend> createPrintBackend();

}
