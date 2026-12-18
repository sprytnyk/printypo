#include "PrinterCatalog.h"

#include <QJsonArray>

#include <algorithm>

namespace pp {

namespace {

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

}

bool PrinterCapabilities::borderlessSupported() const
{
    return std::any_of(pageSizes.begin(), pageSizes.end(),
                       [](const PageSizeCapability &page) { return page.borderless; });
}

const PageSizeCapability *PrinterCapabilities::findPageSize(const QString &option) const
{
    for (const PageSizeCapability &page : pageSizes) {
        if (page.option == option)
            return &page;
    }
    return nullptr;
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
