#pragma once

#include "PaperGeometry.h"
#include "Result.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>

#include <cmath>
#include <optional>

namespace pp {

struct PageSizeCapability {
    QString option;
    QString displayName;
    double widthMm = 0.0; ///< logical driver page
    double heightMm = 0.0;
    bool borderless = false;
    QRectF imageableMm; ///< physical coordinates, top-left origin
    bool imageableKnown = false;
    bool ippMedia = false;
    QStringList borderlessMediaTypes{}; ///< Empty if the device does not distinguish paper types.
};

struct MediaTypeCapability {
    QString option;
    QString displayName;
    bool photo = false;
};

struct PrinterCapabilities {
    QString queueName; ///< CUPS destination, optionally queue/instance
    QString displayName;
    QString manufacturer;
    QString modelName;
    QString nickName;
    QString driverIdentity; ///< brother-native, ipp-everywhere, unknown
    QString ppdFileName;
    QString ppdFingerprint;
    QString deviceUri;
    int localIppPort = 0; ///< Local IPP-over-USB endpoint from a driverless PPD.
    bool borderlessUnverified = false;
    bool online = true;

    QList<PageSizeCapability> pageSizes;
    // Width and height ranges in millimetres. An empty report means fixed sizes only.
    std::optional<QList<QRectF>> customMediaRangesMm;
    QList<MediaTypeCapability> mediaTypes;
    QList<QString> qualityOptions;
    QList<int> ippQualities;
    int defaultIppQuality = 4;
    QList<QString> colorOptions;
    QList<QString> duplexOptions;
    QList<QString> resolutionOptions; ///< PPD keywords, e.g. 300dpi, 600dpi
    QString resolutionOptionName;     ///< the PPD option, normally "Resolution"
    QString defaultResolution;

    QString defaultPageSize;
    QString defaultMediaType;
    QString defaultQuality;
    QString defaultColor;
    QString defaultDuplex;

    bool borderlessSupported() const;
    const PageSizeCapability *findPageSize(const QString &option) const;
};

/// User-facing choice. Everyday names only; the adapter fills technical options.
struct PrintSelection {
    QString queueName;
    PaperSpec paper;
    QString mediaTypeOption;
    bool landscape = false;
    bool borderless = false;
    bool fineQuality = true;
    bool draftQuality = false;
    bool color = true;
    int copies = 1;
    int firstPage = 1;
    int lastPage = -1;
    bool scaleToFit = false;
};

/// Fully resolved, explicit print intent. Nothing is left implicit.
/// The only error channel is the Result returned by PrinterAdapter::resolve();
/// `valid` exists so that a default-constructed or deserialised ticket is
/// visibly unusable and is set to true exactly where resolve() succeeds. It is
/// never a second, contradicting error report.
struct PrintTicket {
    bool valid = false;
    QString queueName;
    QString driverIdentity;
    QString ppdFingerprint;
    PaperGeometry geometry;

    QString pageSizeOption;
    QString mediaCollection;
    QString mediaTypeOption;
    QString qualityOption;
    int ippPrintQuality = 5;
    QString colorOption;
    QString duplexOption;
    QString resolutionOption; ///< empty when the queue has no resolution option
    QString resolutionValue;
    int printResolutionDpi = 0;

    int copies = 1;
    int firstPage = 1;
    int lastPage = -1;
    bool scaleToFit = false;
};

/// Treat sizes within 0.01 mm as equal to allow for rounding.
inline bool sameMillimetres(double a, double b)
{
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) < 0.01;
}

class PrinterAdapter
{
public:
    /// Driver option for a user-defined size, e.g. "Custom.120x180mm".
    static QString customPageSizeOption(double widthMm, double heightMm);

    /// True when both dimensions fit the custom range the queue advertises
    /// (88.9-215.9 mm by 127-355.6 mm, in either orientation).
    static bool customSizeInRange(double widthMm, double heightMm);

    static bool supportsPaperSize(const PrinterCapabilities &capabilities, const PaperSpec &paper);
    static bool supportsBorderless(const PrinterCapabilities &capabilities, const PaperSpec &paper,
                                   bool landscape, const QString &mediaType = {});

    static Result<PrintTicket> resolve(const PrinterCapabilities &capabilities,
                                       const PrintSelection &selection);
};

} // namespace pp
