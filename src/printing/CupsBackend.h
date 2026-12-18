#pragma once

#include "PrintBackend.h"

#include <QString>

#include <memory>

struct _ipp_s;
class QFileInfo;

namespace pp {

void restrictBorderlessMedia(PrinterCapabilities &printer, _ipp_s *attributes);

struct CupsCallResult {
    int jobId = 0;
    int ippStatus = 0;
    QString detail;
    QString mediaCheckError;
    bool unsupportedAttributes = false;
};

class CupsCall
{
public:
    virtual ~CupsCall() = default;
    virtual CupsCallResult printFile(const QString &queue, const QFileInfo &pdfFile,
                                     const QStringList &options) = 0;
};

class RealCupsCall : public CupsCall
{
public:
    static _ipp_s *makePrintRequest(const QByteArray &printerUri, const QStringList &options,
                                    const char *user);
    enum class MediaCheck { Supported, UnsupportedGeometry, UnsupportedType };
    static MediaCheck checkMediaCollection(_ipp_s *request, _ipp_s *printerAttributes);
    CupsCallResult printFile(const QString &queue, const QFileInfo &pdfFile,
                             const QStringList &options) override;
};

class CupsBackend final : public PrintBackend
{
public:
    explicit CupsBackend(CupsCall *call = nullptr);
    Result<QList<PrinterCapabilities>> refresh(const std::stop_token &token = {}) const override;
    PrinterConnection checkConnection(const PrinterCapabilities &printer) const override;
    QList<LoadedPaper> loadedPaper(const PrinterCapabilities &printer) const override;
    Result<PrintTicket> resolve(const PrinterCapabilities &printer,
                                const PrintSelection &selection) const override;
    SubmitOutcome submit(const QString &queue, const ExportArtifact &artifact,
                         const PrintTicket &ticket) override;

private:
    std::unique_ptr<CupsCall> m_owned;
    CupsCall *m_call;
};

}
