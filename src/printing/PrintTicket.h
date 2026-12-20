#pragma once

#include "PaperGeometry.h"
#include "Result.h"

#include <QList>
#include <QMap>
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
    double widthMm = 0.0;
    double heightMm = 0.0;
    bool borderless = false;
    QRectF imageableMm;
    bool imageableKnown = false;
    bool ippMedia = false;
    QStringList borderlessMediaTypes{};
};

struct MediaTypeCapability {
    QString option;
    QString displayName;
    bool photo = false;
    QString ippMediaType{};
};

struct LoadedPaper {
    QSizeF sizeMm;
    QString mediaType;
    QString alternateMediaType{};
};

struct PrinterCapabilities {
    QString queueName;
    QString displayName;
    QString manufacturer;
    QString modelName;
    QString nickName;
    QString driverIdentity;
    QString ppdFileName;
    QString ppdFingerprint;
    QString deviceUri;
    QString cupsMakeAndModel;
    int localIppPort = 0;
    bool borderlessUnverified = false;
    bool offlineReported = false;
    bool online = true;

    QList<PageSizeCapability> pageSizes;
    std::optional<QList<QRectF>> customMediaRangesMm;
    QList<MediaTypeCapability> mediaTypes;
    std::optional<QMap<PaperType, QString>> automaticMedia;
    std::optional<QStringList> draftMediaTypes;
    QList<QString> qualityOptions;
    QList<int> ippQualities;
    int defaultIppQuality = 4;
    QList<QString> colorOptions;
    QList<QString> duplexOptions;
    QList<QString> resolutionOptions;
    QString resolutionOptionName;
    QString defaultResolution;

    QString defaultPageSize;
    QString defaultMediaType;
    QString defaultQuality;
    QString defaultColor;
    QString defaultDuplex;

    bool borderlessSupported() const;
    const PageSizeCapability *findPageSize(const QString &option) const;
};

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

    bool operator==(const PrintSelection &) const = default;
};

enum class PrintQuality { Draft = 3, Normal = 4, Fine = 5 };

struct PrintTicket {
    bool valid = false;
    QString queueName;
    QString driverIdentity;
    QString ppdFingerprint;
    PaperGeometry geometry;

    QString driverPageSizeOption;
    QString mediaCollection;
    QString mediaTypeOption;
    QString ippMediaType;
    QString qualityOption;
    PrintQuality quality = PrintQuality::Fine;
    QString colorOption;
    QString duplexOption;
    QString resolutionOption;
    QString resolutionValue;
    int printResolutionDpi = 0;

    int copies = 1;
    int firstPage = 1;
    int lastPage = -1;
    bool scaleToFit = false;
};

inline bool sameMillimetres(double a, double b)
{
    return std::isfinite(a) && std::isfinite(b) && std::abs(a - b) < 0.01;
}

class PrinterAdapter
{
public:
    static QString customPageSizeOption(double widthMm, double heightMm);

    static bool customSizeInRange(double widthMm, double heightMm);

    static bool supportsPaperSize(const PrinterCapabilities &capabilities, const PaperSpec &paper);
    static bool supportsDraft(const PrinterCapabilities &capabilities, const PaperSpec &paper,
                              const QString &mediaType);
    static bool supportsBorderless(const PrinterCapabilities &capabilities, const PaperSpec &paper,
                                   bool landscape, const QString &mediaType = {});

    static Result<PrintTicket> resolvePaper(const PrinterCapabilities &capabilities,
                                            const PrintSelection &selection,
                                            PageSizeCapability *selectedPage = nullptr);

    static Result<PrintTicket> resolve(const PrinterCapabilities &capabilities,
                                       const PrintSelection &selection);
};

}
