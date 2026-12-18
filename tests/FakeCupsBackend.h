#pragma once

#include "PageRenderer.h"
#include "PrintBackend.h"

#include <QList>

namespace pp {

class FakeCupsBackend : public PrintBackend
{
public:
    QList<PrinterCapabilities> printers;
    mutable QString checkedQueue;
    SubmitOutcome outcome;
    int submits = 0;
    QStringList queues;
    ExportArtifact lastArtifact;
    PrintTicket lastTicket;

    Result<QList<PrinterCapabilities>> refresh(const std::stop_token &) const override
    {
        return printers;
    }

    PrinterConnection checkConnection(const PrinterCapabilities &) const override
    {
        return PrinterConnection::Unknown;
    }

    QList<LoadedPaper> loadedPaper(const PrinterCapabilities &printer) const override
    {
        checkedQueue = printer.queueName;
        return {};
    }

    Result<PrintTicket> resolve(const PrinterCapabilities &printer,
                                const PrintSelection &selection) const override
    {
        return PrinterAdapter::resolve(printer, selection);
    }

    SubmitOutcome submit(const QString &queue, const ExportArtifact &artifact,
                         const PrintTicket &ticket) override
    {
        ++submits;
        queues.append(queue);
        lastArtifact = artifact;
        lastTicket = ticket;
        return outcome;
    }
};

}
