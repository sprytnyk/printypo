#pragma once

#include "PageRenderer.h"
#include "PrintTicket.h"

#include <QString>

#include <memory>

struct _ipp_s;
class QFileInfo;

namespace pp {

/// Keep only borderless size/type combinations confirmed by the device.
void restrictBorderlessMedia(PrinterCapabilities &printer, _ipp_s *attributes);

enum class SubmitStatus { KnownJob, Rejected, Uncertain };

struct SubmitOutcome {
    SubmitStatus status = SubmitStatus::Uncertain;
    qint64 jobId = -1;
    QString detail;  ///< diagnostic detail for the print log
    QString message; ///< optional explanation to show in the window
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
    QString mediaCheckError; ///< a failed check before any job was submitted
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
    /// The caller owns the request. libcups frees it on submission.
    static _ipp_s *makePrintRequest(const QByteArray &printerUri, const QStringList &options,
                                    const char *user);
    static bool mediaCollectionSupported(_ipp_s *request, _ipp_s *printerAttributes);
    CupsCallResult printFile(const QString &queue, const QFileInfo &pdfFile,
                             const QStringList &options) override;
};

class RealCupsBackend : public CupsBackend
{
public:
    RealCupsBackend();
    explicit RealCupsBackend(CupsCall *call);
    SubmitOutcome submit(const QString &queue, const ExportArtifact &artifact,
                         const PrintTicket &ticket) override;

private:
    std::unique_ptr<CupsCall> m_owned;
    CupsCall *m_call;
};

} // namespace pp
