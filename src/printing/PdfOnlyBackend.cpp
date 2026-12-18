#include "PrintBackend.h"

#include <QCoreApplication>

namespace pp {

namespace {

Error printerUnavailable()
{
    return error(QStringLiteral("printer-unavailable"),
                 QCoreApplication::translate("Printypo", "Printer unavailable."));
}

class PdfOnlyBackend final : public PrintBackend
{
public:
    bool canPrint() const override { return false; }

    Result<QList<PrinterCapabilities>> refresh(const std::stop_token &) const override
    {
        return printerUnavailable();
    }

    PrinterConnection checkConnection(const PrinterCapabilities &) const override
    {
        return PrinterConnection::Unknown;
    }

    QList<LoadedPaper> loadedPaper(const PrinterCapabilities &) const override { return {}; }

    Result<PrintTicket> resolve(const PrinterCapabilities &, const PrintSelection &) const override
    {
        return printerUnavailable();
    }

    SubmitOutcome submit(const QString &, const ExportArtifact &, const PrintTicket &) override
    {
        return {SubmitStatus::Rejected, -1, {}, printerUnavailable().message};
    }
};

}

std::shared_ptr<PrintBackend> createPrintBackend() { return std::make_shared<PdfOnlyBackend>(); }

}
