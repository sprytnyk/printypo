#include "PrinterCatalog.h"

#include "CupsBackend.h"
#include "LegacyPpdReader.h"
#include "PaperCatalog.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QJsonArray>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QUrlQuery>

#include <algorithm>
#include <cups/cups.h>
#include <cups/ppd.h>
#include <cups/pwg.h>
#include <initializer_list>
#include <memory>
#include <utility>

extern "C" __attribute__((weak)) void _cupsSetError(ipp_status_t status, const char *message,
                                                    int localize);

namespace pp {

namespace {

QString optionValue(cups_dest_t *dest, const char *name)
{
    const char *value = cupsGetOption(name, dest->num_options, dest->options);
    return value ? QString::fromLocal8Bit(value) : QString();
}

QByteArray readUsbAttribute(const QDir &device, const QString &name)
{
    QFile file(device.filePath(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll().trimmed() : QByteArray();
}

struct UsbPrinter {
    QString manufacturer;
    QString model;
    QByteArray serial;
};

QList<UsbPrinter> usbPrinters(const QDir &devices)
{
    QList<UsbPrinter> printers;
    for (const QString &entry : devices.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const qsizetype separator = entry.indexOf(QLatin1Char(':'));
        if (separator < 0)
            continue;

        const QDir interface(devices.filePath(entry));
        if (readUsbAttribute(interface, QStringLiteral("bInterfaceClass")) != "07")
            continue;
        const QDir printer(devices.filePath(entry.left(separator)));
        printers.append({
            QString::fromUtf8(readUsbAttribute(printer, QStringLiteral("manufacturer"))),
            QString::fromUtf8(readUsbAttribute(printer, QStringLiteral("product"))),
            readUsbAttribute(printer, QStringLiteral("serial")),
        });
    }
    return printers;
}

QString normalizePrinterModel(QString name)
{
    static const QRegularExpression driverSuffix(
        QStringLiteral(R"((?:,\s*driverless\b.*|[\s_-]+(?:\(USB\)|USB|IPP Everywhere))$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression separators(QStringLiteral(R"([^\p{L}\p{N}]+)"));
    name = name.trimmed();
    name.remove(driverSuffix);
    return name.remove(separators).toCaseFolded();
}

bool localScheduler()
{
    const QString server = QString::fromLocal8Bit(cupsServer());
    return server.startsWith(QLatin1Char('/')) || server == QLatin1String("localhost") ||
           QHostAddress(server).isLoopback();
}

auto suppressPasswordPrompt()
{
    const auto skipPasswordPrompt = [](const char *, http_t *, const char *, const char *,
                                       void *) -> const char * { return nullptr; };
    cupsSetPasswordCB2(skipPasswordPrompt, nullptr);
    return qScopeGuard([] { cupsSetPasswordCB2(nullptr, nullptr); });
}

using IppMessage = std::unique_ptr<ipp_t, decltype(&ippDelete)>;

IppMessage queryMedia(http_t *connection, const QByteArray &uri, const char *resource,
                      std::initializer_list<const char *> fields)
{
    auto *query = ippNewRequest(IPP_OP_GET_PRINTER_ATTRIBUTES);
    ippAddString(query, IPP_TAG_OPERATION, IPP_TAG_URI, "printer-uri", nullptr, uri.constData());
    ippAddStrings(query, IPP_TAG_OPERATION, IPP_TAG_KEYWORD, "requested-attributes",
                  int(fields.size()), nullptr, fields.begin());
    IppMessage response(cupsDoRequest(connection, query, resource), ippDelete);
    if (response && ippGetStatusCode(response.get()) != IPP_STATUS_OK)
        response.reset();
    return response;
}

IppMessage deviceMedia(cups_dest_t *dest, const PrinterCapabilities &printer,
                       std::initializer_list<const char *> fields)
{
    IppMessage response(nullptr, ippDelete);
    QByteArray uri = printer.deviceUri.toUtf8();
    char resource[HTTP_MAX_URI] = "/ipp/print";
    std::unique_ptr<http_t, decltype(&httpClose)> connection(nullptr, httpClose);
    if (uri.startsWith("implicitclass://")) {
        const int port = printer.localIppPort;
        if (port < 1024)
            return response;
        uri = "ipp://localhost:" + QByteArray::number(port) + resource;
        connection.reset(httpConnect2("localhost", port, nullptr, AF_UNSPEC, HTTP_ENCRYPTION_NEVER,
                                      1, 500, nullptr));
    } else if (uri.startsWith("ipp://") || uri.startsWith("ipps://")) {
        connection.reset(cupsConnectDest(dest, CUPS_DEST_FLAGS_DEVICE, 1000, nullptr, resource,
                                         sizeof(resource), nullptr, nullptr));
        uri = optionValue(dest, "device-uri").toUtf8();
    }
    if (!connection)
        return response;
    httpSetTimeout(connection.get(), 2.0, nullptr, nullptr);
    response = queryMedia(connection.get(), uri, resource, fields);
    if (response) {
        auto *model = ippFindAttribute(response.get(), "printer-make-and-model", IPP_TAG_TEXT);
        const QString name =
            normalizePrinterModel(QString::fromUtf8(ippGetString(model, 0, nullptr)));
        if (name.isEmpty() ||
            (name != normalizePrinterModel(QString::fromUtf8(dest->name)) &&
             name != normalizePrinterModel(printer.displayName) &&
             name != normalizePrinterModel(optionValue(dest, "printer-make-and-model")) &&
             name != normalizePrinterModel(printer.modelName)))
            response.reset();
    }
    return response;
}

QList<QSizeF> readySizes(ipp_t *response)
{
    QList<QSizeF> sizes;
    const auto addNamedSize = [&](const char *keyword) {
        if (!keyword)
            return;
        auto *media = pwgMediaForPWG(keyword);
        if (!media)
            media = pwgMediaForPPD(keyword);
        if (media && media->width > 0 && media->length > 0)
            sizes.append(QSizeF(media->width / 100.0, media->length / 100.0));
    };
    auto *ready = ippFindAttribute(response, "media-col-ready", IPP_TAG_BEGIN_COLLECTION);
    for (int i = 0; i < ippGetCount(ready); ++i) {
        auto *entry = ippGetCollection(ready, i);
        auto *size =
            ippGetCollection(ippFindAttribute(entry, "media-size", IPP_TAG_BEGIN_COLLECTION), 0);
        const int width = ippGetInteger(ippFindAttribute(size, "x-dimension", IPP_TAG_INTEGER), 0);
        const int height = ippGetInteger(ippFindAttribute(size, "y-dimension", IPP_TAG_INTEGER), 0);
        if (width > 0 && height > 0)
            sizes.append(QSizeF(width / 100.0, height / 100.0));
        else
            addNamedSize(
                ippGetString(ippFindAttribute(entry, "media-size-name", IPP_TAG_ZERO), 0, nullptr));
    }
    auto *names = ippFindAttribute(response, "media-ready", IPP_TAG_ZERO);
    for (int i = 0; i < ippGetCount(names); ++i)
        addNamedSize(ippGetString(names, i, nullptr));
    return sizes;
}

PrinterConnection checkDiscoveredUsbPrinter(const QList<UsbPrinter> &printers,
                                            const QStringList &printerNames)
{
    for (const QString &name : printerNames) {
        const QString model = normalizePrinterModel(name);
        if (model.isEmpty())
            continue;
        for (const UsbPrinter &printer : printers) {
            if (printer.model.isEmpty())
                continue;
            if (model == normalizePrinterModel(printer.model) ||
                model == normalizePrinterModel(printer.manufacturer + printer.model))
                return PrinterConnection::MatchingUsbPrinter;
        }
    }
    return PrinterConnection::Unknown;
}

QJsonObject pageToJson(const PageSizeCapability &page)
{
    QJsonObject object;
    object.insert(QStringLiteral("option"), page.option);
    object.insert(QStringLiteral("display"), page.displayName);
    object.insert(QStringLiteral("widthMm"), page.widthMm);
    object.insert(QStringLiteral("heightMm"), page.heightMm);
    object.insert(QStringLiteral("borderless"), page.borderless);
    if (!page.borderlessMediaTypes.isEmpty())
        object.insert(QStringLiteral("borderlessMediaTypes"),
                      QJsonArray::fromStringList(page.borderlessMediaTypes));
    object.insert(QStringLiteral("imageableKnown"), page.imageableKnown);
    if (page.ippMedia)
        object.insert(QStringLiteral("ippMedia"), true);
    if (page.imageableKnown) {
        object.insert(QStringLiteral("imageableMm"),
                      QJsonArray{page.imageableMm.left(), page.imageableMm.top(),
                                 page.imageableMm.right(), page.imageableMm.bottom()});
    }
    return object;
}

PageSizeCapability pageFromJson(const QJsonObject &object)
{
    PageSizeCapability page;
    page.option = object.value(QStringLiteral("option")).toString();
    page.displayName = object.value(QStringLiteral("display")).toString();
    page.widthMm = object.value(QStringLiteral("widthMm")).toDouble();
    page.heightMm = object.value(QStringLiteral("heightMm")).toDouble();
    page.borderless = object.value(QStringLiteral("borderless")).toBool();
    for (const auto &type : object.value(QStringLiteral("borderlessMediaTypes")).toArray())
        page.borderlessMediaTypes.append(type.toString());
    page.imageableKnown = object.value(QStringLiteral("imageableKnown")).toBool();
    page.ippMedia = object.value(QStringLiteral("ippMedia")).toBool();
    const QJsonArray area = object.value(QStringLiteral("imageableMm")).toArray();
    if (area.size() == 4) {
        page.imageableMm = QRectF(area.at(0).toDouble(), area.at(1).toDouble(),
                                  area.at(2).toDouble() - area.at(0).toDouble(),
                                  area.at(3).toDouble() - area.at(1).toDouble());
    }
    return page;
}

void readCustomMediaRanges(ipp_attribute_t *sizes, PrinterCapabilities &printer)
{
    if (!sizes || ippGetValueTag(sizes) != IPP_TAG_BEGIN_COLLECTION)
        return;
    const auto dimensionLimits = [](ipp_attribute_t *dimension) -> std::pair<int, int> {
        if (ippGetValueTag(dimension) == IPP_TAG_RANGE) {
            int maximum = 0;
            const int minimum = ippGetRange(dimension, 0, &maximum);
            return {minimum, maximum};
        }
        if (ippGetValueTag(dimension) == IPP_TAG_INTEGER) {
            const int fixed = ippGetInteger(dimension, 0);
            return {fixed, fixed};
        }
        return {};
    };
    auto &ranges = printer.customMediaRangesMm.emplace();
    for (int i = 0; i < ippGetCount(sizes); ++i) {
        auto *size = ippGetCollection(sizes, i);
        auto *width = ippFindAttribute(size, "x-dimension", IPP_TAG_ZERO);
        auto *height = ippFindAttribute(size, "y-dimension", IPP_TAG_ZERO);
        if (ippGetValueTag(width) != IPP_TAG_RANGE && ippGetValueTag(height) != IPP_TAG_RANGE)
            continue;
        const auto [minWidth, maxWidth] = dimensionLimits(width);
        const auto [minHeight, maxHeight] = dimensionLimits(height);
        if (minWidth > 0 && minHeight > 0 && maxWidth >= minWidth && maxHeight >= minHeight) {
            ranges.append(QRectF(QPointF(minWidth / 100.0, minHeight / 100.0),
                                 QPointF(maxWidth / 100.0, maxHeight / 100.0)));
        }
    }
}

void readIppCapabilities(cups_dest_t *dest, PrinterCapabilities &printer)
{
    std::unique_ptr<cups_dinfo_t, decltype(&cupsFreeDestInfo)> info(
        cupsCopyDestInfo(CUPS_HTTP_DEFAULT, dest), &cupsFreeDestInfo);
    if (!info)
        return;

    readCustomMediaRanges(cupsFindDestSupported(CUPS_HTTP_DEFAULT, dest, info.get(), "media-size"),
                          printer);
    if (!printer.pageSizes.isEmpty())
        return;

    for (const unsigned flags :
         {unsigned(CUPS_MEDIA_FLAGS_DEFAULT), unsigned(CUPS_MEDIA_FLAGS_BORDERLESS)}) {
        const int count = cupsGetDestMediaCount(CUPS_HTTP_DEFAULT, dest, info.get(), flags);
        for (int index = 0; index < count; ++index) {
            cups_size_t size{};
            if (!cupsGetDestMediaByIndex(CUPS_HTTP_DEFAULT, dest, info.get(), index, flags,
                                         &size) ||
                size.width <= 0 || size.length <= 0)
                continue;
            const bool borderless =
                size.left == 0 && size.top == 0 && size.right == 0 && size.bottom == 0;
            const QString option = QString::fromUtf8(size.media);
            const auto &pages = printer.pageSizes;
            if (std::any_of(pages.cbegin(), pages.cend(), [&](const PageSizeCapability &page) {
                    return page.option == option && page.borderless == borderless;
                }))
                continue;
            const char *label =
                cupsLocalizeDestMedia(CUPS_HTTP_DEFAULT, dest, info.get(), flags, &size);
            const QRectF imageable(
                QPointF(size.left / 100.0, size.top / 100.0),
                QPointF((size.width - size.right) / 100.0, (size.length - size.bottom) / 100.0));
            printer.pageSizes.append({option, label ? QString::fromUtf8(label) : option,
                                      size.width / 100.0, size.length / 100.0, borderless,
                                      imageable, imageable.isValid(), true});
        }
    }

    const auto readKeywords = [&](const char *option, auto accept) {
        ipp_attribute_t *values =
            cupsFindDestSupported(CUPS_HTTP_DEFAULT, dest, info.get(), option);
        for (int i = 0; values && i < ippGetCount(values); ++i) {
            if (const char *keyword = ippGetString(values, i, nullptr))
                accept(keyword);
        }
    };
    readKeywords("media-type", [&](const char *keyword) {
        const QString option = QString::fromUtf8(keyword);
        const char *label =
            cupsLocalizeDestValue(CUPS_HTTP_DEFAULT, dest, info.get(), "media-type", keyword);
        MediaTypeCapability media{option, QString::fromUtf8(label),
                                  option.startsWith(QLatin1String("photographic"))};
        media.displayName = printerMediaTypeLabel(media);
        printer.mediaTypes.append(media);
    });
    readKeywords("print-color-mode", [&](const char *keyword) {
        printer.colorOptions.append(QString::fromUtf8(keyword));
    });
    readKeywords("sides", [&](const char *keyword) {
        printer.duplexOptions.append(QString::fromUtf8(keyword));
    });
    if (ipp_attribute_t *quality =
            cupsFindDestSupported(CUPS_HTTP_DEFAULT, dest, info.get(), "print-quality")) {
        for (int i = 0; i < ippGetCount(quality); ++i) {
            const int value = ippGetInteger(quality, i);
            if (value >= 3 && value <= 5 && !printer.ippQualities.contains(value))
                printer.ippQualities.append(value);
        }
    }
    if (ipp_attribute_t *quality =
            cupsFindDestDefault(CUPS_HTTP_DEFAULT, dest, info.get(), "print-quality")) {
        printer.defaultIppQuality = ippGetInteger(quality, 0);
    }
}

PrinterCapabilities readQueue(cups_dest_t *dest, const QString &name)
{
    PrinterCapabilities capabilities;
    capabilities.driverIdentity = QStringLiteral("unknown");

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
    const char *ppdPath = cupsGetPPD(dest->name);
#pragma GCC diagnostic pop
    if (ppdPath) {
        const QString tempPpd = QString::fromLocal8Bit(ppdPath);
        const auto parsed = LegacyPpdReader::readFile(QFileInfo(tempPpd), name);
        if (!QFile::remove(tempPpd))
            qWarning("Could not remove the temporary PPD %s", qUtf8Printable(tempPpd));
        if (parsed)
            capabilities = parsed.value();
    }
    const bool hasPpdPageSizes = !capabilities.pageSizes.isEmpty();
    readIppCapabilities(dest, capabilities);
    if (!hasPpdPageSizes && !capabilities.pageSizes.isEmpty())
        capabilities.driverIdentity = QStringLiteral("ipp");

    capabilities.queueName = name;
    capabilities.displayName = optionValue(dest, "printer-info");
    if (capabilities.displayName.isEmpty())
        capabilities.displayName = name;
    capabilities.deviceUri = optionValue(dest, "device-uri");
    const QString scheme = QUrl(capabilities.deviceUri).scheme();
    if (localScheduler() && capabilities.borderlessSupported() &&
        (scheme == QLatin1String("implicitclass") || scheme == QLatin1String("ipp") ||
         scheme == QLatin1String("ipps"))) {
        const auto media =
            deviceMedia(dest, capabilities, {"printer-make-and-model", "media-col-database"});
        restrictBorderlessMedia(capabilities, media.get());
    }
    capabilities.online = optionValue(dest, "printer-is-accepting-jobs") != QLatin1String("false");
    return capabilities;
}

}

void clearCupsError()
{
    if (_cupsSetError)
        _cupsSetError(IPP_STATUS_OK, nullptr, 0);
}

LookupAnswer classifyDestinationLookup(int count, int lastError)
{
    if (count > 0)
        return LookupAnswer::Printers;
    if (count < 0 || lastError != IPP_STATUS_OK)
        return LookupAnswer::Unavailable;
    return LookupAnswer::NoPrinters;
}

QList<QSizeF> PrinterCatalog::readyPaperSizes(const PrinterCapabilities &printer)
{
    if (!localScheduler())
        return {};
    const auto restorePasswordCallback = suppressPasswordPrompt();
    const QString queue = printer.queueName.section(QLatin1Char('/'), 0, 0);
    IppMessage response(nullptr, ippDelete);
    const QString scheme = QUrl(printer.deviceUri).scheme();
    if (scheme == QLatin1String("usb") || scheme == QLatin1String("dnssd") ||
        (scheme == QLatin1String("implicitclass") && !printer.localIppPort)) {
        const auto resource = "/printers/" + QUrl::toPercentEncoding(queue);
        const auto uri = "ipp://localhost:" + QByteArray::number(ippPort()) + resource;
        response = queryMedia(CUPS_HTTP_DEFAULT, uri, resource.constData(),
                              {"media-col-ready", "media-ready"});
    } else if (scheme == QLatin1String("ipp") || scheme == QLatin1String("ipps") ||
               scheme == QLatin1String("implicitclass")) {
        cups_dest_t *dest = nullptr;
        if (cupsAddDest(queue.toUtf8().constData(), nullptr, 0, &dest) != 1)
            return {};
        const auto freeDest = qScopeGuard([dest] { cupsFreeDests(1, dest); });
        dest->num_options = cupsAddOption("device-uri", printer.deviceUri.toUtf8().constData(),
                                          dest->num_options, &dest->options);
        response = deviceMedia(dest, printer,
                               {"printer-make-and-model", "media-col-ready", "media-ready"});
    }
    if (!response)
        return {};

    return readySizes(response.get());
}

PrinterConnection PrinterCatalog::checkConnection(const QString &queue)
{
    if (!localScheduler())
        return PrinterConnection::Unknown;

    const QByteArray queueName = queue.section(QLatin1Char('/'), 0, 0).toUtf8();
    if (queueName.isEmpty())
        return PrinterConnection::Unknown;

    const auto restorePasswordCallback = suppressPasswordPrompt();
    cups_dest_t *destination = cupsGetNamedDest(CUPS_HTTP_DEFAULT, queueName.constData(), nullptr);
    if (!destination)
        return PrinterConnection::Unknown;
    const auto freeDestination = qScopeGuard([destination] { cupsFreeDests(1, destination); });

    const QString deviceUri = optionValue(destination, "device-uri");
    const QStringList printerNames{optionValue(destination, "printer-make-and-model"),
                                   optionValue(destination, "printer-info"),
                                   QString::fromUtf8(queueName)};
    return checkUsbConnection(deviceUri, printerNames, QStringLiteral("/sys/bus/usb/devices"));
}

PrinterConnection PrinterCatalog::checkUsbConnection(const QString &deviceUri,
                                                     const QStringList &printerNames,
                                                     const QString &devicesPath)
{
    const QDir devices(devicesPath);
    if (!devices.isReadable())
        return PrinterConnection::Unknown;

    if (deviceUri.startsWith(QLatin1String("implicitclass://")))
        return checkDiscoveredUsbPrinter(usbPrinters(devices), printerNames);
    constexpr auto usbPrefix = QLatin1String("usb://");
    if (!deviceUri.startsWith(usbPrefix))
        return PrinterConnection::Unknown;

    const QString device = deviceUri.mid(usbPrefix.size()).section(QLatin1Char('?'), 0, 0);
    const QString manufacturer =
        QUrl::fromPercentEncoding(device.section(QLatin1Char('/'), 0, 0).toUtf8());
    const QString model = QUrl::fromPercentEncoding(device.section(QLatin1Char('/'), 1).toUtf8());
    if (manufacturer.isEmpty() || model.isEmpty())
        return PrinterConnection::Unknown;
    const QUrlQuery query(deviceUri.section(QLatin1Char('?'), 1));
    const QByteArray serial =
        query.queryItemValue(QStringLiteral("serial"), QUrl::FullyDecoded).toUtf8();

    bool matchingPrinterWithoutSerial = false;
    for (const UsbPrinter &printer : usbPrinters(devices)) {
        if (!serial.isEmpty() && printer.serial == serial)
            return PrinterConnection::Connected;

        const bool sameModel =
            printer.manufacturer.compare(manufacturer, Qt::CaseInsensitive) == 0 &&
            printer.model.compare(model, Qt::CaseInsensitive) == 0;
        if (!sameModel)
            continue;
        if (serial.isEmpty())
            return PrinterConnection::Connected;
        if (printer.serial.isEmpty())
            matchingPrinterWithoutSerial = true;
    }
    return matchingPrinterWithoutSerial ? PrinterConnection::Unknown
                                        : PrinterConnection::NotDetected;
}

Result<QList<PrinterCapabilities>> PrinterCatalog::refresh(const std::stop_token &token) const
{
    clearCupsError();
    cups_dest_t *dests = nullptr;
    const int count = cupsGetDests(&dests);
    const int lastError = int(cupsLastError());
    const auto releaseDests = qScopeGuard([dests, count] {
        if (dests)
            cupsFreeDests(count, dests);
    });
    switch (classifyDestinationLookup(count, lastError)) {
    case LookupAnswer::Unavailable:
        return error(QStringLiteral("cups-unavailable"),
                     QCoreApplication::translate("Printypo", "Printer unavailable."));
    case LookupAnswer::NoPrinters:
        return error(QStringLiteral("no-printers"),
                     QCoreApplication::translate("Printypo", "No printer"));
    case LookupAnswer::Printers:
        break;
    }

    QList<PrinterCapabilities> result;
    for (int i = 0; i < count; ++i) {
        if (token.stop_requested())
            return error(QStringLiteral("cups-cancelled"),
                         QCoreApplication::translate("Printypo", "The operation was cancelled."));
        cups_dest_t *dest = &dests[i];
        const QString name = QString::fromLocal8Bit(dest->name);
        const auto base = std::find_if(result.cbegin(), result.cend(),
                                       [&](const auto &p) { return p.queueName == name; });
        PrinterCapabilities capabilities = base == result.cend() ? readQueue(dest, name) : *base;
        if (dest->instance && dest->instance[0]) {
            const QString instance = QString::fromLocal8Bit(dest->instance);
            capabilities.queueName += QLatin1Char('/') + instance;
            capabilities.displayName += QStringLiteral(" · ") + instance;
        }
        result.append(capabilities);
    }
    return result;
}

Result<PrinterCapabilities> PrinterCatalog::fromPpdText(const QString &queueName,
                                                        const QByteArray &ppd)
{
    return LegacyPpdReader::parse(ppd, queueName);
}

Result<PrinterCapabilities> PrinterCatalog::fromPpdFile(const QString &queueName,
                                                        const QString &path)
{
    return LegacyPpdReader::readFile(QFileInfo(path), queueName);
}

QJsonObject capabilitiesToJson(const PrinterCapabilities &capabilities)
{
    QJsonObject object;
    object.insert(QStringLiteral("queue"), capabilities.queueName);
    object.insert(QStringLiteral("display"), capabilities.displayName);
    object.insert(QStringLiteral("manufacturer"), capabilities.manufacturer);
    object.insert(QStringLiteral("model"), capabilities.modelName);
    object.insert(QStringLiteral("nickName"), capabilities.nickName);
    object.insert(QStringLiteral("driverIdentity"), capabilities.driverIdentity);
    object.insert(QStringLiteral("ppdFileName"), capabilities.ppdFileName);
    object.insert(QStringLiteral("ppdFingerprint"), capabilities.ppdFingerprint);
    object.insert(QStringLiteral("deviceUri"), capabilities.deviceUri);
    object.insert(QStringLiteral("online"), capabilities.online);
    if (capabilities.borderlessUnverified)
        object.insert(QStringLiteral("borderlessUnverified"), true);

    QJsonArray pages;
    for (const PageSizeCapability &page : capabilities.pageSizes)
        pages.append(pageToJson(page));
    object.insert(QStringLiteral("pageSizes"), pages);
    if (capabilities.customMediaRangesMm) {
        QJsonArray ranges;
        for (const QRectF &range : *capabilities.customMediaRangesMm)
            ranges.append(QJsonArray{range.left(), range.top(), range.right(), range.bottom()});
        object.insert(QStringLiteral("customMediaRangesMm"), ranges);
    }

    QJsonArray media;
    for (const MediaTypeCapability &type : capabilities.mediaTypes) {
        media.append(QJsonObject{{QStringLiteral("option"), type.option},
                                 {QStringLiteral("display"), type.displayName},
                                 {QStringLiteral("photo"), type.photo}});
    }
    object.insert(QStringLiteral("mediaTypes"), media);

    auto stringArray = [](const QList<QString> &values) {
        QJsonArray array;
        for (const QString &value : values)
            array.append(value);
        return array;
    };
    object.insert(QStringLiteral("qualityOptions"), stringArray(capabilities.qualityOptions));
    if (!capabilities.ippQualities.isEmpty()) {
        QJsonArray qualities;
        for (const int quality : capabilities.ippQualities)
            qualities.append(quality);
        object.insert(QStringLiteral("ippQualities"), qualities);
        object.insert(QStringLiteral("defaultIppQuality"), capabilities.defaultIppQuality);
    }
    object.insert(QStringLiteral("resolutionOptions"), stringArray(capabilities.resolutionOptions));
    object.insert(QStringLiteral("resolutionOptionName"), capabilities.resolutionOptionName);
    object.insert(QStringLiteral("colorOptions"), stringArray(capabilities.colorOptions));
    object.insert(QStringLiteral("duplexOptions"), stringArray(capabilities.duplexOptions));
    object.insert(QStringLiteral("defaultPageSize"), capabilities.defaultPageSize);
    object.insert(QStringLiteral("defaultMediaType"), capabilities.defaultMediaType);
    object.insert(QStringLiteral("defaultQuality"), capabilities.defaultQuality);
    object.insert(QStringLiteral("defaultResolution"), capabilities.defaultResolution);
    object.insert(QStringLiteral("defaultColor"), capabilities.defaultColor);
    object.insert(QStringLiteral("defaultDuplex"), capabilities.defaultDuplex);
    return object;
}

PrinterCapabilities capabilitiesFromJson(const QJsonObject &object)
{
    PrinterCapabilities capabilities;
    capabilities.queueName = object.value(QStringLiteral("queue")).toString();
    capabilities.displayName = object.value(QStringLiteral("display")).toString();
    capabilities.manufacturer = object.value(QStringLiteral("manufacturer")).toString();
    capabilities.modelName = object.value(QStringLiteral("model")).toString();
    capabilities.nickName = object.value(QStringLiteral("nickName")).toString();
    capabilities.driverIdentity = object.value(QStringLiteral("driverIdentity")).toString();
    capabilities.ppdFileName = object.value(QStringLiteral("ppdFileName")).toString();
    capabilities.ppdFingerprint = object.value(QStringLiteral("ppdFingerprint")).toString();
    capabilities.deviceUri = object.value(QStringLiteral("deviceUri")).toString();
    capabilities.online = object.value(QStringLiteral("online")).toBool(true);
    capabilities.borderlessUnverified =
        object.value(QStringLiteral("borderlessUnverified")).toBool();

    for (const QJsonValue value : object.value(QStringLiteral("pageSizes")).toArray())
        capabilities.pageSizes.append(pageFromJson(value.toObject()));
    if (object.contains(QStringLiteral("customMediaRangesMm"))) {
        auto &ranges = capabilities.customMediaRangesMm.emplace();
        for (const QJsonValue &value :
             object.value(QStringLiteral("customMediaRangesMm")).toArray()) {
            const QJsonArray range = value.toArray();
            if (range.size() == 4) {
                ranges.append(QRectF(QPointF(range.at(0).toDouble(), range.at(1).toDouble()),
                                     QPointF(range.at(2).toDouble(), range.at(3).toDouble())));
            }
        }
    }
    for (const QJsonValue value : object.value(QStringLiteral("mediaTypes")).toArray()) {
        const QJsonObject media = value.toObject();
        capabilities.mediaTypes.append({media.value(QStringLiteral("option")).toString(),
                                        media.value(QStringLiteral("display")).toString(),
                                        media.value(QStringLiteral("photo")).toBool()});
    }
    auto readArray = [&](const QString &key) {
        QList<QString> values;
        for (const QJsonValue value : object.value(key).toArray())
            values.append(value.toString());
        return values;
    };
    capabilities.qualityOptions = readArray(QStringLiteral("qualityOptions"));
    for (const QJsonValue quality : object.value(QStringLiteral("ippQualities")).toArray())
        capabilities.ippQualities.append(quality.toInt());
    capabilities.defaultIppQuality = object.value(QStringLiteral("defaultIppQuality")).toInt(4);
    capabilities.resolutionOptions = readArray(QStringLiteral("resolutionOptions"));
    capabilities.colorOptions = readArray(QStringLiteral("colorOptions"));
    capabilities.duplexOptions = readArray(QStringLiteral("duplexOptions"));
    capabilities.defaultPageSize = object.value(QStringLiteral("defaultPageSize")).toString();
    capabilities.defaultMediaType = object.value(QStringLiteral("defaultMediaType")).toString();
    capabilities.defaultQuality = object.value(QStringLiteral("defaultQuality")).toString();
    capabilities.resolutionOptionName =
        object.value(QStringLiteral("resolutionOptionName")).toString();
    capabilities.defaultResolution = object.value(QStringLiteral("defaultResolution")).toString();
    capabilities.defaultColor = object.value(QStringLiteral("defaultColor")).toString();
    capabilities.defaultDuplex = object.value(QStringLiteral("defaultDuplex")).toString();
    return capabilities;
}

}
