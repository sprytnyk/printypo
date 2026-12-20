#include "PrintTicket.h"

#include "PaperCatalog.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace pp {

namespace {

constexpr double kCustomMinWidthMm = 88.9;
constexpr double kCustomMaxWidthMm = 215.9;
constexpr double kCustomMinHeightMm = 127.0;
constexpr double kCustomMaxHeightMm = 355.6;

int resolutionDpi(const QString &keyword)
{
    static const QRegularExpression re(QStringLiteral("([0-9]+)"));
    int best = 0;
    auto it = re.globalMatch(keyword);
    while (it.hasNext()) {
        const int value = it.next().captured(1).toInt();
        if (value > 0 && (best == 0 || value < best))
            best = value;
    }
    return best;
}

bool isA4(const PaperSpec &paper)
{
    return samePaperSize(paper.sheetWidthMm, paper.sheetHeightMm, 210.0, 297.0);
}

struct PhotoMapping {
    double width;
    double height;
    QStringList bordered;
    QStringList borderless;
};

const PhotoMapping *photoMapping(const PaperSpec &paper)
{
    static const PhotoMapping mappings[] = {
        {88.9,
         127.0,
         {QStringLiteral("BrPhotoL_S"), QStringLiteral("3.5x5")},
         {QStringLiteral("BrPhotoL_B"), QStringLiteral("3.5x5.Borderless")}},
        {100.0,
         150.0,
         {QStringLiteral("BrPostC4x6_S"), QStringLiteral("4x6")},
         {QStringLiteral("BrPostC4x6_B"), QStringLiteral("4x6.Borderless")}},
        {127.0,
         177.8,
         {QStringLiteral("BrPhoto2L_S"), QStringLiteral("5x7")},
         {QStringLiteral("BrPhoto2L_B"), QStringLiteral("5x7.Borderless")}},
    };
    const bool fourBySix = samePaperSize(paper.sheetWidthMm, paper.sheetHeightMm, 101.6, 152.4);
    const double width = fourBySix ? 100.0 : paper.sheetWidthMm;
    const double height = fourBySix ? 150.0 : paper.sheetHeightMm;
    for (const PhotoMapping &mapping : mappings) {
        if (samePaperSize(width, height, mapping.width, mapping.height))
            return &mapping;
    }
    return nullptr;
}

const PageSizeCapability *findNamed(const PrinterCapabilities &capabilities,
                                    const QStringList &names, bool borderless)
{
    for (const QString &name : names) {
        for (const PageSizeCapability &page : capabilities.pageSizes) {
            if (page.option.compare(name, Qt::CaseInsensitive) == 0 &&
                page.borderless == borderless)
                return &page;
        }
    }
    return nullptr;
}

const PageSizeCapability *findBorderlessVariant(const PrinterCapabilities &capabilities,
                                                const PageSizeCapability &page)
{
    for (const PageSizeCapability &candidate : capabilities.pageSizes) {
        if (candidate.borderless &&
            samePaperSize(candidate.widthMm, candidate.heightMm, page.widthMm, page.heightMm))
            return &candidate;
    }
    return nullptr;
}

const PageSizeCapability *findBySize(const PrinterCapabilities &capabilities, double width,
                                     double height, bool borderless)
{
    for (const PageSizeCapability &page : capabilities.pageSizes) {
        if (page.borderless == borderless &&
            samePaperSize(page.widthMm, page.heightMm, width, height))
            return &page;
    }
    return nullptr;
}

struct ChosenPage {
    PageSizeCapability page;
    bool found = false;
    bool useOptionDimensions = false;
};

bool declaresDriverPageDimension(const PaperSpec &paper)
{
    return (std::isfinite(paper.driverPageWidthMm) && paper.driverPageWidthMm > 0.0) ||
           (std::isfinite(paper.driverPageHeightMm) && paper.driverPageHeightMm > 0.0);
}

QString dimensionText(double millimetres)
{
    QString text = QString::number(millimetres, 'f', 1);
    if (text.endsWith(QLatin1String(".0")))
        text.chop(2);
    return text;
}

bool acceptsCustomSize(const PrinterCapabilities &capabilities, double width, double height)
{
    if (!capabilities.customMediaRangesMm)
        return PrinterAdapter::customSizeInRange(width, height);
    for (const QRectF &range : *capabilities.customMediaRangesMm) {
        constexpr double rounding = 0.005;
        const QRectF allowed = range.adjusted(-rounding, -rounding, rounding, rounding);
        if (allowed.contains(width, height) || allowed.contains(height, width))
            return true;
    }
    return false;
}

ChosenPage choosePage(const PrinterCapabilities &capabilities, const PrintSelection &selection)
{
    ChosenPage chosen;
    const PaperSpec &paper = selection.paper;
    const QSizeF target = PaperGeometry::forPaper(paper, selection.landscape).driverPageSizeMm();
    const double targetWidth = target.width();
    const double targetHeight = target.height();

    if (paper.custom && !photoMapping(paper)) {
        if (const auto *page = findBySize(capabilities, targetWidth, targetHeight, false))
            return {*page, true};
        if (!acceptsCustomSize(capabilities, targetWidth, targetHeight))
            return chosen;
        chosen.page.option = PrinterAdapter::customPageSizeOption(targetWidth, targetHeight);
        chosen.page.displayName = chosen.page.option;
        chosen.page.widthMm = targetWidth;
        chosen.page.heightMm = targetHeight;
        chosen.found = true;
        return chosen;
    }

    QStringList names;
    if (const PhotoMapping *mapping = photoMapping(paper)) {
        names = selection.borderless ? mapping->borderless : mapping->bordered;
    } else if (isA4(paper)) {
        names = selection.borderless
                    ? QStringList{QStringLiteral("A4.Borderless"), QStringLiteral("BrA4_B")}
                    : QStringList{QStringLiteral("A4")};
    }

    if (const PageSizeCapability *page = findNamed(capabilities, names, selection.borderless)) {
        if (!declaresDriverPageDimension(paper)) {
            chosen.page = *page;
            chosen.found = true;
            chosen.useOptionDimensions = true;
            return chosen;
        }
        if (samePaperSize(page->widthMm, page->heightMm, targetWidth, targetHeight)) {
            chosen.page = *page;
            chosen.found = true;
            return chosen;
        }
    }
    if (const PageSizeCapability *page =
            findBySize(capabilities, targetWidth, targetHeight, selection.borderless)) {
        chosen.page = *page;
        chosen.found = true;
        return chosen;
    }
    return chosen;
}

ChosenPage choosePrintPage(const PrinterCapabilities &capabilities, const PrintSelection &selection)
{
    if (selection.borderless && selection.paper.custom && !photoMapping(selection.paper))
        return {};

    ChosenPage chosen = choosePage(capabilities, selection);
    if (chosen.found || !selection.borderless)
        return chosen;

    PrintSelection bordered = selection;
    bordered.borderless = false;
    ChosenPage borderedPage = choosePage(capabilities, bordered);
    if (!borderedPage.found)
        return {};
    if (const auto *variant = findBorderlessVariant(capabilities, borderedPage.page)) {
        borderedPage.page = *variant;
        return borderedPage;
    }
    return {};
}

QString pickOption(const QStringList &options, std::initializer_list<const char *> preferred)
{
    for (const char *wanted : preferred) {
        for (const QString &option : options) {
            if (option.compare(QLatin1String(wanted), Qt::CaseInsensitive) == 0)
                return option;
        }
    }
    return {};
}

QString pickMedia(const PrinterCapabilities &capabilities, PaperType type)
{
    if (capabilities.automaticMedia)
        return capabilities.automaticMedia->value(type);
    if (capabilities.mediaTypes.isEmpty())
        return {};

    QStringList preferred;
    switch (type) {
    case PaperType::Glossy:
        preferred = {QStringLiteral("PhotographicGlossy"), QStringLiteral("Glossy"),
                     QStringLiteral("Photo"), QStringLiteral("photographic-glossy"),
                     QStringLiteral("com.brother-bp-71")};
        break;
    case PaperType::Matte:
        preferred = {QStringLiteral("Inkjet"), QStringLiteral("StationeryInkjet"),
                     QStringLiteral("Matte"), QStringLiteral("photographic-matte")};
        break;
    case PaperType::Plain:
        preferred = {QStringLiteral("Plain"), QStringLiteral("Stationery")};
        break;
    }
    for (const QString &wanted : preferred) {
        for (const MediaTypeCapability &media : capabilities.mediaTypes) {
            if (media.option.compare(wanted, Qt::CaseInsensitive) == 0)
                return media.option;
        }
    }

    for (const MediaTypeCapability &media : capabilities.mediaTypes) {
        if (media.photo == (type == PaperType::Glossy))
            return media.option;
    }
    return {};
}

QString ippTypeForPpdOption(const QString &option)
{
    if (option == QLatin1String("Stationery"))
        return QStringLiteral("stationery");
    if (option == QLatin1String("Com.canonMtgr"))
        return QStringLiteral("com.canon-mtgr");
    if (option == QLatin1String("Com.canonMtglossy"))
        return QStringLiteral("com.canon-mtglossy");
    return {};
}

bool allowsMedia(const PrinterCapabilities &printer, const PageSizeCapability &page,
                 const QString &media)
{
    if (page.borderlessMediaTypes.isEmpty())
        return true;
    if (printer.driverIdentity == QLatin1String("brother-native") &&
        media == QLatin1String("Glossy") &&
        page.borderlessMediaTypes.contains(QStringLiteral("photographic-glossy")))
        return true;
    for (QString type : page.borderlessMediaTypes) {
        if (type == media || type.remove(QLatin1Char('-')).compare(media, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

}

QString PrinterAdapter::customPageSizeOption(double widthMm, double heightMm)
{
    return QStringLiteral("Custom.%1x%2mm").arg(dimensionText(widthMm), dimensionText(heightMm));
}

bool PrinterAdapter::customSizeInRange(double widthMm, double heightMm)
{
    const auto inRange = [](double value, double low, double high) {
        return value >= low - kPaperSizeToleranceMm && value <= high + kPaperSizeToleranceMm;
    };
    return (inRange(widthMm, kCustomMinWidthMm, kCustomMaxWidthMm) &&
            inRange(heightMm, kCustomMinHeightMm, kCustomMaxHeightMm)) ||
           (inRange(heightMm, kCustomMinWidthMm, kCustomMaxWidthMm) &&
            inRange(widthMm, kCustomMinHeightMm, kCustomMaxHeightMm));
}

bool PrinterAdapter::supportsPaperSize(const PrinterCapabilities &capabilities,
                                       const PaperSpec &paper)
{
    PrintSelection selection;
    selection.paper = paper;
    if (choosePrintPage(capabilities, selection).found)
        return true;
    selection.borderless = true;
    return choosePrintPage(capabilities, selection).found;
}

bool PrinterAdapter::supportsDraft(const PrinterCapabilities &capabilities, const PaperSpec &paper,
                                   const QString &mediaType)
{
    return !capabilities.draftMediaTypes ||
           capabilities.draftMediaTypes->contains(
               mediaType.isEmpty() ? pickMedia(capabilities, paper.type) : mediaType);
}

bool PrinterAdapter::supportsBorderless(const PrinterCapabilities &capabilities,
                                        const PaperSpec &paper, bool landscape,
                                        const QString &mediaType)
{
    PrintSelection selection;
    selection.paper = paper;
    selection.landscape = landscape;
    selection.borderless = true;
    const ChosenPage chosen = choosePrintPage(capabilities, selection);
    return chosen.found &&
           allowsMedia(capabilities, chosen.page,
                       mediaType.isEmpty() ? pickMedia(capabilities, paper.type) : mediaType);
}

Result<PrintTicket> PrinterAdapter::resolvePaper(const PrinterCapabilities &capabilities,
                                                 const PrintSelection &selection,
                                                 PageSizeCapability *selectedPage)
{
    if (capabilities.queueName.isEmpty())
        return error(QStringLiteral("no-queue"),
                     QCoreApplication::translate("Printypo", "Choose a printer."));
    if (selection.copies < 1 || selection.copies > 99)
        return error(QStringLiteral("copies"),
                     QCoreApplication::translate("Printypo",
                                                 "The number of copies must be between 1 and 99."));

    const PaperSpec &paper = selection.paper;
    if (selection.borderless && paper.custom && !photoMapping(paper)) {
        return error(QStringLiteral("borderless-unsupported"),
                     QCoreApplication::translate("Printypo",
                                                 "This paper cannot be printed without a border."));
    }
    const ChosenPage chosen = choosePrintPage(capabilities, selection);
    if (!chosen.found) {
        if (!capabilities.customMediaRangesMm && paper.custom && !photoMapping(paper)) {
            return error(
                QStringLiteral("custom-size-range"),
                QCoreApplication::translate(
                    "Printypo", "Use paper 8.9 to 21.6 cm wide and 12.7 to 35.6 cm long."));
        }
        if (selection.borderless && capabilities.borderlessUnverified)
            return error(QStringLiteral("borderless-unverified"),
                         QCoreApplication::translate(
                             "Printypo",
                             "The printer could not confirm borderless printing for this paper."));
        PrintSelection opposite = selection;
        opposite.borderless = !selection.borderless;
        if (!choosePrintPage(capabilities, opposite).found) {
            return error(QStringLiteral("paper-unsupported"),
                         QCoreApplication::translate(
                             "Printypo", "We cannot print on this paper. Choose another paper."));
        }
        if (selection.borderless) {
            return error(QStringLiteral("borderless-unsupported"),
                         QCoreApplication::translate(
                             "Printypo", "This paper cannot be printed without a border."));
        }
        return error(QStringLiteral("bordered-unsupported"),
                     QCoreApplication::translate("Printypo", "This printer only supports "
                                                             "borderless printing on this paper."));
    }

    PrintTicket ticket;
    ticket.queueName = capabilities.queueName;
    ticket.driverIdentity = capabilities.driverIdentity;
    ticket.driverPageSizeOption = chosen.page.option;
    const auto &mediaTypes = capabilities.mediaTypes;
    ticket.mediaTypeOption = selection.mediaTypeOption.isEmpty()
                                 ? pickMedia(capabilities, paper.type)
                                 : selection.mediaTypeOption;
    if ((!selection.mediaTypeOption.isEmpty() || !mediaTypes.isEmpty()) &&
        std::none_of(mediaTypes.cbegin(), mediaTypes.cend(), [&](const MediaTypeCapability &media) {
            return media.option == ticket.mediaTypeOption;
        })) {
        return error(QStringLiteral("media-unsupported"),
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support the selected paper type."));
    }
    if (!allowsMedia(capabilities, chosen.page, ticket.mediaTypeOption))
        return error(QStringLiteral("borderless-unsupported"),
                     QCoreApplication::translate("Printypo",
                                                 "This paper cannot be printed without a border."));
    if (selection.draftQuality)
        ticket.quality = PrintQuality::Draft;
    else if (!selection.fineQuality)
        ticket.quality = PrintQuality::Normal;
    ticket.copies = selection.copies;
    ticket.firstPage = std::max(1, selection.firstPage);
    ticket.lastPage = selection.lastPage >= ticket.firstPage ? selection.lastPage : -1;
    ticket.scaleToFit = selection.scaleToFit;

    ticket.geometry = PaperGeometry::forPaper(paper, selection.landscape);
    const bool wideMedia = chosen.page.widthMm > chosen.page.heightMm;
    if (chosen.useOptionDimensions) {
        QSizeF media(chosen.page.widthMm, chosen.page.heightMm);
        if (wideMedia != (paper.sheetWidthMm > paper.sheetHeightMm))
            media.transpose();
        ticket.geometry.paper.driverPageWidthMm = media.width();
        ticket.geometry.paper.driverPageHeightMm = media.height();
    }
    ticket.geometry.driverPageSizeOption = chosen.page.option;
    ticket.geometry.borderless = chosen.page.borderless;
    ticket.geometry.imageableMm = chosen.page.imageableMm;
    ticket.geometry.imageableKnown = chosen.page.imageableKnown;
    if (selectedPage)
        *selectedPage = chosen.page;
    return ticket;
}

Result<PrintTicket> PrinterAdapter::resolve(const PrinterCapabilities &capabilities,
                                            const PrintSelection &selection)
{
    PageSizeCapability media;
    auto resolved = resolvePaper(capabilities, selection, &media);
    if (!resolved)
        return resolved.error();
    PrintTicket &ticket = resolved.value();
    auto &geometry = ticket.geometry;
    const auto &paper = selection.paper;
    const QSizeF sheet = geometry.sheetSizeMm();
    geometry.rotateToPortraitFeed =
        !media.borderless && paper.sheetWidthMm == 100 && paper.sheetHeightMm == 150 &&
        sameMillimetres(media.widthMm, 101.6) && sameMillimetres(media.heightMm, 152.4);
    QRectF area = media.imageableMm;
    if (media.imageableKnown && geometry.rotateToPortraitFeed && selection.landscape) {
        area = QRectF(area.top(), sheet.height() - area.right(), area.height(), area.width());
    } else if (media.imageableKnown && media.widthMm != media.heightMm &&
               (media.widthMm > media.heightMm) != (sheet.width() > sheet.height())) {
        area = QRectF(media.heightMm - area.bottom(), area.left(), area.height(), area.width());
    }
    geometry.imageableMm = area.translated(-geometry.sheetOriginInDriverPageMm);

    ticket.ppdFingerprint = capabilities.ppdFingerprint;
    ticket.ippMediaType = ippTypeForPpdOption(ticket.mediaTypeOption);
    if (selection.draftQuality) {
        ticket.qualityOption = pickOption(capabilities.qualityOptions, {"Draft", "Fast"});
    } else if (selection.fineQuality) {
        ticket.qualityOption = pickOption(capabilities.qualityOptions, {"Fine", "High", "Best"});
    } else {
        ticket.qualityOption = pickOption(capabilities.qualityOptions, {"Normal", "Standard"});
    }
    const bool hasIppQuality = !capabilities.ippQualities.isEmpty();
    const bool missingIppQuality =
        hasIppQuality && !capabilities.ippQualities.contains(int(ticket.quality));
    const bool checkDriverQuality =
        capabilities.driverIdentity != QLatin1String("ipp") || !hasIppQuality;
    const bool missingDriverQuality = checkDriverQuality &&
                                      !capabilities.qualityOptions.isEmpty() &&
                                      ticket.qualityOption.isEmpty();
    if (missingIppQuality || missingDriverQuality) {
        return error(QStringLiteral("quality-unsupported"),
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support the selected print quality."));
    }
    if (media.ippMedia && media.imageableKnown) {
        const auto hundredths = [](double mm) { return qRound(std::max(0.0, mm) * 100.0); };
        ticket.mediaCollection =
            QStringLiteral("{media-size={x-dimension=%1 y-dimension=%2} media-left-margin=%3 "
                           "media-top-margin=%4 media-right-margin=%5 media-bottom-margin=%6")
                .arg(hundredths(media.widthMm))
                .arg(hundredths(media.heightMm))
                .arg(hundredths(media.imageableMm.left()))
                .arg(hundredths(media.imageableMm.top()))
                .arg(hundredths(media.widthMm - media.imageableMm.right()))
                .arg(hundredths(media.heightMm - media.imageableMm.bottom()));
        if (!ticket.mediaTypeOption.isEmpty())
            ticket.mediaCollection += QStringLiteral(" media-type=") + ticket.mediaTypeOption;
        ticket.mediaCollection += QLatin1Char('}');
    }
    const int wantedDpi = ticket.quality == PrintQuality::Fine ? 1200 : 300;
    if (!capabilities.resolutionOptions.isEmpty()) {
        int chosenDpi = 0;
        QString chosenKeyword;
        int largestDpi = 0;
        QString largestKeyword;
        for (const QString &keyword : capabilities.resolutionOptions) {
            const int dpi = resolutionDpi(keyword);
            if (dpi <= 0)
                continue;
            if (dpi >= wantedDpi && (chosenDpi == 0 || dpi < chosenDpi)) {
                chosenDpi = dpi;
                chosenKeyword = keyword;
            }
            if (dpi > largestDpi) {
                largestDpi = dpi;
                largestKeyword = keyword;
            }
        }
        if (chosenDpi == 0 && largestDpi > 0) {
            chosenDpi = largestDpi;
            chosenKeyword = largestKeyword;
        }
        if (chosenDpi > 0) {
            ticket.resolutionOption = capabilities.resolutionOptionName;
            ticket.resolutionValue = chosenKeyword;
            ticket.printResolutionDpi = chosenDpi;
        }
    }

    ticket.colorOption =
        selection.color
            ? pickOption(capabilities.colorOptions, {"FullColor", "RGB", "sRGB", "CMYK", "Color"})
            : pickOption(capabilities.colorOptions,
                         {"Gray", "Grayscale", "Mono", "monochrome", "Black", "K"});
    if (!capabilities.colorOptions.isEmpty() && ticket.colorOption.isEmpty()) {
        return error(QStringLiteral("color-unsupported"),
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support the selected colour mode."));
    }
    ticket.duplexOption = pickOption(capabilities.duplexOptions, {"one-sided", "None"});
    if (!capabilities.duplexOptions.isEmpty() && ticket.duplexOption.isEmpty()) {
        return error(QStringLiteral("single-sided-unsupported"),
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support single-sided printing."));
    }
    ticket.valid = true;
    return ticket;
}

}
