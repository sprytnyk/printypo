#include "CupsBackend.h"

#include "PageRenderer.h"
#include "PaperCatalog.h"

#include <cups/cups.h>

#include <QByteArray>
#include <QCoreApplication>
#include <QFileInfo>
#include <QHash>
#include <QUrl>

#include <optional>

namespace pp {

namespace {

QString serverQueueName(const QString &destination)
{
    return destination.section(QLatin1Char('/'), 0, 0);
}

struct MediaGeometry {
    int width;
    int height;
    int leftMargin;
    int topMargin;
    int rightMargin;
    int bottomMargin;

    bool operator==(const MediaGeometry &) const = default;
};

bool readIppInteger(ipp_t *collection, const char *name, int &value)
{
    auto *attribute = ippFindAttribute(collection, name, IPP_TAG_INTEGER);
    if (!attribute || ippGetCount(attribute) != 1)
        return false;
    value = ippGetInteger(attribute, 0);
    return true;
}

std::optional<MediaGeometry> mediaGeometry(ipp_t *media)
{
    if (!media)
        return std::nullopt;
    auto *size = ippFindAttribute(media, "media-size", IPP_TAG_BEGIN_COLLECTION);
    if (!size)
        return std::nullopt;
    auto *dimensions = ippGetCollection(size, 0);
    if (!dimensions)
        return std::nullopt;

    MediaGeometry geometry{};
    if (!readIppInteger(dimensions, "x-dimension", geometry.width) ||
        !readIppInteger(dimensions, "y-dimension", geometry.height) ||
        !readIppInteger(media, "media-left-margin", geometry.leftMargin) ||
        !readIppInteger(media, "media-top-margin", geometry.topMargin) ||
        !readIppInteger(media, "media-right-margin", geometry.rightMargin) ||
        !readIppInteger(media, "media-bottom-margin", geometry.bottomMargin)) {
        return std::nullopt;
    }
    return geometry;
}

bool hasUnsupportedAttributes(ipp_t *response)
{
    for (auto *attribute = ippFirstAttribute(response); attribute;
         attribute = ippNextAttribute(response)) {
        if (ippGetGroupTag(attribute) == IPP_TAG_UNSUPPORTED_GROUP && ippGetName(attribute))
            return true;
    }
    return false;
}

}

void restrictBorderlessMedia(PrinterCapabilities &printer, ipp_t *attributes)
{
    auto *database =
        attributes ? ippFindAttribute(attributes, "media-col-database", IPP_TAG_BEGIN_COLLECTION)
                   : nullptr;
    printer.borderlessUnverified = !database;
    QHash<QSize, QStringList> bySize;
    for (int i = 0; database && i < ippGetCount(database); ++i) {
        auto *entry = ippGetCollection(database, i);
        const auto media = mediaGeometry(entry);
        if (!media || media->leftMargin || media->topMargin || media->rightMargin ||
            media->bottomMargin)
            continue;
        const QSize size(media->width, media->height);
        auto *types = ippFindAttribute(entry, "media-type", IPP_TAG_KEYWORD);
        if (!types) {
            bySize.insert(size, {});
            continue;
        }
        if (bySize.contains(size) && bySize.value(size).isEmpty())
            continue;
        auto &allowed = bySize[size];
        for (int j = 0; j < ippGetCount(types); ++j) {
            const auto type = QString::fromUtf8(ippGetString(types, j, nullptr));
            if (!allowed.contains(type))
                allowed.append(type);
        }
    }
    const auto findMedia = [&bySize](const PageSizeCapability &page) {
        const QSize size(qRound(page.widthMm * 100), qRound(page.heightMm * 100));
        const auto exact = bySize.constFind(size);
        if (exact != bySize.cend() || page.ippMedia)
            return exact;
        for (auto it = bySize.cbegin(); it != bySize.cend(); ++it) {
            const QSize reported = it.key();
            if (samePaperSize(page.widthMm, page.heightMm, reported.width() / 100.0,
                              reported.height() / 100.0))
                return it;
        }
        return bySize.cend();
    };
    for (auto it = printer.pageSizes.begin(); it != printer.pageSizes.end();) {
        if (it->borderless) {
            const auto match = findMedia(*it);
            if (match == bySize.cend()) {
                it = printer.pageSizes.erase(it);
                continue;
            }
            it->borderlessMediaTypes = *match;
        }
        ++it;
    }
}

std::shared_ptr<PrintBackend> createPrintBackend() { return std::make_shared<CupsBackend>(); }

CupsBackend::CupsBackend(CupsCall *call) : m_call(call)
{
    if (!m_call) {
        m_owned = std::make_unique<RealCupsCall>();
        m_call = m_owned.get();
    }
}

Result<PrintTicket> CupsBackend::resolve(const PrinterCapabilities &printer,
                                         const PrintSelection &selection) const
{
    return PrinterAdapter::resolve(printer, selection);
}

ipp_t *RealCupsCall::makePrintRequest(const QByteArray &printerUri, const QStringList &options,
                                      const char *user)
{
    ipp_t *request = ippNewRequest(IPP_OP_PRINT_JOB);
    ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr,
                 printerUri.constData());
    ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", nullptr, user);
    ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_NAME, "job-name", nullptr, "Printypo");
    ippAddString(request, IPP_TAG_OPERATION, IPP_TAG_MIMETYPE, "document-format", nullptr,
                 "application/pdf");
    ippAddBoolean(request, IPP_TAG_OPERATION, "ipp-attribute-fidelity", 1);

    cups_option_t *cupsOptions = nullptr;
    int count = 0;
    for (const QString &option : options) {
        const qsizetype equals = option.indexOf(QLatin1Char('='));
        if (equals <= 0)
            continue;
        const QByteArray key = option.left(equals).toUtf8();
        const QByteArray value = option.mid(equals + 1).toUtf8();
        if (key == "print-quality") {
            ippAddInteger(request, IPP_TAG_JOB, IPP_TAG_ENUM, "print-quality", value.toInt());
            continue;
        }
        count = cupsAddOption(key.constData(), value.constData(), count, &cupsOptions);
    }
    cupsEncodeOptions2(request, count, cupsOptions, IPP_TAG_JOB);
    cupsFreeOptions(count, cupsOptions);
    return request;
}

RealCupsCall::MediaCheck RealCupsCall::checkMediaCollection(ipp_t *request,
                                                            ipp_t *printerAttributes)
{
    auto *collection = ippFindAttribute(request, "media-col", IPP_TAG_BEGIN_COLLECTION);
    auto *database =
        ippFindAttribute(printerAttributes, "media-col-database", IPP_TAG_BEGIN_COLLECTION);
    if (!collection || !database)
        return MediaCheck::UnsupportedGeometry;
    auto *requested = ippGetCollection(collection, 0);
    const auto geometry = mediaGeometry(requested);
    if (!geometry)
        return MediaCheck::UnsupportedGeometry;
    auto *type = ippFindAttribute(requested, "media-type", IPP_TAG_KEYWORD);
    const char *requestedType = type ? ippGetString(type, 0, nullptr) : nullptr;
    auto mismatch = MediaCheck::UnsupportedGeometry;
    for (int i = 0; i < ippGetCount(database); ++i) {
        auto *entry = ippGetCollection(database, i);
        if (mediaGeometry(entry) != geometry)
            continue;
        auto *types = ippFindAttribute(entry, "media-type", IPP_TAG_KEYWORD);
        if (!requestedType || !types || ippContainsString(types, requestedType))
            return MediaCheck::Supported;
        mismatch = MediaCheck::UnsupportedType;
    }
    return mismatch;
}

CupsCallResult RealCupsCall::printFile(const QString &queue, const QFileInfo &pdfFile,
                                       const QStringList &options)
{
    const QByteArray resource = QByteArrayLiteral("/printers/") + QUrl::toPercentEncoding(queue);
    const QByteArray printerUri =
        QByteArrayLiteral("ipp://localhost:") + QByteArray::number(ippPort()) + resource;
    using IppMessage = std::unique_ptr<ipp_t, decltype(&ippDelete)>;
    const char *user = cupsUser();
    IppMessage request(makePrintRequest(printerUri, options, user), ippDelete);
    CupsCallResult result;
    if (ippFindAttribute(request.get(), "media-col", IPP_TAG_ZERO)) {
        ipp_t *query = ippNewRequest(IPP_OP_GET_PRINTER_ATTRIBUTES);
        ippAddString(query, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr,
                     printerUri.constData());
        ippAddString(query, IPP_TAG_OPERATION, IPP_TAG_NAME, "requesting-user-name", nullptr, user);
        ippAddString(query, IPP_TAG_OPERATION, IPP_TAG_KEYWORD, "requested-attributes", nullptr,
                     "media-col-database");
        const IppMessage printer(cupsDoRequest(CUPS_HTTP_DEFAULT, query, resource.constData()),
                                 ippDelete);
        const bool querySucceeded = printer && ippGetStatusCode(printer.get()) == IPP_STATUS_OK;
        const auto check = querySucceeded ? checkMediaCollection(request.get(), printer.get())
                                          : MediaCheck::UnsupportedGeometry;
        if (check != MediaCheck::Supported) {
            result.ippStatus = static_cast<int>(cupsLastError());
            if (check == MediaCheck::UnsupportedType) {
                result.detail =
                    QStringLiteral("The queue did not advertise the requested media type.");
                result.mediaCheckError = QCoreApplication::translate(
                    "Printypo", "This printer does not support the selected paper type.");
                return result;
            }
            if (querySucceeded) {
                result.detail =
                    QStringLiteral("The queue did not advertise the requested media geometry.");
            } else {
                result.detail = QStringLiteral("Get-Printer-Attributes (media-col-database): %1 %2")
                                    .arg(result.ippStatus)
                                    .arg(QString::fromLocal8Bit(cupsLastErrorString()));
            }
            result.mediaCheckError = QCoreApplication::translate(
                "Printypo", "The printer could not confirm the selected paper size and margins.");
            return result;
        }
    }

    const QByteArray path = pdfFile.filePath().toUtf8();
    const IppMessage response(cupsDoFileRequest(CUPS_HTTP_DEFAULT, request.release(),
                                                resource.constData(), path.constData()),
                              ippDelete);
    result.ippStatus = response ? ippGetStatusCode(response.get()) : cupsLastError();
    if (response) {
        if (auto *jobId = ippFindAttribute(response.get(), "job-id", IPP_TAG_INTEGER))
            result.jobId = ippGetInteger(jobId, 0);
        result.unsupportedAttributes = hasUnsupportedAttributes(response.get());
    }
    result.detail = QStringLiteral("cupsLastError=%1 %2")
                        .arg(result.ippStatus)
                        .arg(QString::fromLocal8Bit(cupsLastErrorString()));
    return result;
}

SubmitOutcome CupsBackend::submit(const QString &queue, const ExportArtifact &artifact,
                                  const PrintTicket &ticket)
{
    QStringList options;
    auto add = [&options](const QString &key, const QString &value) {
        if (!value.isEmpty())
            options.append(key + QLatin1Char('=') + value);
    };

    if (ticket.mediaCollection.isEmpty())
        add(QStringLiteral("media"), ticket.driverPageSizeOption);
    else
        add(QStringLiteral("media-col"), ticket.mediaCollection);
    add(QStringLiteral("copies"), QString::number(ticket.copies));
    add(QStringLiteral("number-up"), QStringLiteral("1"));
    add(QStringLiteral("print-scaling"),
        ticket.scaleToFit ? QStringLiteral("fit") : QStringLiteral("none"));
    add(QStringLiteral("fit-to-page"),
        ticket.scaleToFit ? QStringLiteral("true") : QStringLiteral("false"));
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
    } else {
        add(QStringLiteral("media-type"), ticket.mediaTypeOption);
        add(QStringLiteral("cupsPrintQuality"), ticket.qualityOption);
        add(QStringLiteral("ColorModel"), ticket.colorOption);
        if (!ticket.resolutionOption.isEmpty() && !ticket.resolutionValue.isEmpty())
            add(ticket.resolutionOption, ticket.resolutionValue);
    }
    if (ticket.duplexOption.isEmpty() || ticket.duplexOption == QLatin1String("None") ||
        ticket.duplexOption == QLatin1String("one-sided")) {
        add(QStringLiteral("sides"), QStringLiteral("one-sided"));
    }
    if (ticket.duplexOption != QLatin1String("one-sided"))
        add(QStringLiteral("Duplex"), ticket.duplexOption);

    const CupsCallResult call =
        m_call->printFile(serverQueueName(queue), QFileInfo(artifact.path), options);
    SubmitOutcome outcome;
    outcome.detail = call.detail;
    if (!call.mediaCheckError.isEmpty()) {
        outcome.status = SubmitStatus::Rejected;
        outcome.message = call.mediaCheckError;
        return outcome;
    }
    const int status = call.ippStatus;
    if (call.jobId > 0) {
        const bool acceptedAsRequested = status == IPP_STATUS_OK && !call.unsupportedAttributes;
        outcome.status = acceptedAsRequested ? SubmitStatus::KnownJob : SubmitStatus::Uncertain;
        outcome.jobId = call.jobId;
        return outcome;
    }
    if (status < IPP_STATUS_ERROR_BAD_REQUEST || status == IPP_STATUS_ERROR_TIMEOUT ||
        status == IPP_STATUS_ERROR_SERVICE_UNAVAILABLE || status == IPP_STATUS_ERROR_INTERNAL) {
        outcome.status = SubmitStatus::Uncertain;
    } else {
        outcome.status = SubmitStatus::Rejected;
    }
    return outcome;
}

}
