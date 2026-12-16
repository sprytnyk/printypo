#include "PrintTicket.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace pp {

namespace {

constexpr double kTolerance = 0.45;

// Custom media range advertised by the DCP-T730DW IPP queue
// (media-col-database: 88.9-215.9 mm wide, 127-355.6 mm high).
constexpr double kCustomMinWidthMm = 88.9;
constexpr double kCustomMaxWidthMm = 215.9;
constexpr double kCustomMinHeightMm = 127.0;
constexpr double kCustomMaxHeightMm = 355.6;

/// The limiting resolution of a CUPS keyword such as "600dpi" or "1200x600dpi".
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

bool approx(double a, double b, double tolerance = kTolerance)
{
    return std::abs(a - b) <= tolerance;
}

bool sameSize(double width, double height, double otherWidth, double otherHeight)
{
    return (approx(width, otherWidth) && approx(height, otherHeight)) ||
           (approx(width, otherHeight) && approx(height, otherWidth));
}

bool isA4(const PaperSpec &paper)
{
    return sameSize(paper.physicalWidthMm, paper.physicalHeightMm, 210.0, 297.0);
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
    for (const PhotoMapping &mapping : mappings) {
        if (sameSize(paper.physicalWidthMm, paper.physicalHeightMm, mapping.width, mapping.height))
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
            sameSize(candidate.widthMm, candidate.heightMm, page.widthMm, page.heightMm))
            return &candidate;
    }
    return nullptr;
}

const PageSizeCapability *findBySize(const PrinterCapabilities &capabilities, double width,
                                     double height, bool borderless)
{
    for (const PageSizeCapability &page : capabilities.pageSizes) {
        if (page.borderless == borderless && sameSize(page.widthMm, page.heightMm, width, height))
            return &page;
    }
    return nullptr;
}

struct ChosenPage {
    PageSizeCapability page;
    bool found = false;
    /// The page came from the driver's own name for a paper that declares no
    /// logical size, so the sheet it describes may be taken as the logical
    /// sheet. A named page that merely agrees with a declared logical size is
    /// not marked, because there the declared size stays authoritative.
    bool named = false;
};

/// Whether the paper declares a logical sheet at all. A half declaration counts:
/// PaperGeometry then falls back to the physical sheet for the whole rectangle,
/// and the one axis the user did declare must not be silently ignored.
bool declaresAnyLogicalAxis(const PaperSpec &paper)
{
    return (std::isfinite(paper.logicalWidthMm) && paper.logicalWidthMm > 0.0) ||
           (std::isfinite(paper.logicalHeightMm) && paper.logicalHeightMm > 0.0);
}

QString dimensionText(double millimetres)
{
    QString text = QString::number(millimetres, 'f', 1);
    if (text.endsWith(QLatin1String(".0")))
        text.chop(2);
    return text;
}

/// A user-defined sheet never borrows a fixed page mode unless its physical
/// size is exactly one of them; otherwise the driver gets its custom option.
ChosenPage choosePage(const PrinterCapabilities &capabilities, const PrintSelection &selection)
{
    ChosenPage chosen;
    const PaperSpec &paper = selection.paper;
    // The driver page and the PDF media box must describe the same sheet, so the
    // logical size is used only when both of its axes are declared, exactly as
    // PaperGeometry decides it. A per-axis fallback here produced a page option
    // for one sheet and a media box for another. The landscape flag is part of
    // the same decision: the box is rotated by the ticket geometry, so the sheet
    // this option names has to be rotated by the same amount.
    const QSizeF target = PaperGeometry::forPaper(paper, selection.landscape).logicalSizeMm();
    const double targetWidth = target.width();
    const double targetHeight = target.height();

    if (paper.custom && !photoMapping(paper)) {
        // The custom option names the sheet the driver will be asked for, and
        // that sheet is the logical one: the media box is built from the same
        // size, so the option and the PDF cannot describe two different sheets.
        chosen.page.option = PrinterAdapter::customPageSizeOption(targetWidth, targetHeight);
        chosen.page.displayName = chosen.page.option;
        chosen.page.widthMm = targetWidth;
        chosen.page.heightMm = targetHeight;
        chosen.page.borderless = false;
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
        // A named mode is the driver's own page for this paper, so it has
        // authority over the exact sheet only when the paper declares no
        // logical size at all: the photo papers are sold by their centimetre
        // name and made in inches, and a 4x6 mode is 1.6 mm larger than the
        // 10 x 15 cm paper it prints. That authority stops where the paper
        // declares a logical size. The mode then has to agree with it within
        // sameSize(), otherwise the project contradicts itself and nothing is
        // printed below; when it agrees, the declared sheet stands, because
        // rewriting it with the mode's slightly different millimetres would
        // silently invalidate every paper preset saved against that context.
        if (!declaresAnyLogicalAxis(paper)) {
            chosen.page = *page;
            chosen.found = true;
            chosen.named = true;
            return chosen;
        }
        if (sameSize(page->widthMm, page->heightMm, targetWidth, targetHeight)) {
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
    // No fallback to the physical size: the media box is the logical sheet, so a
    // driver page of the physical size would print the logical page onto a
    // smaller sheet. When the logical size is not declared the target above is
    // already the physical sheet, so nothing is lost here.
    return chosen;
}

ChosenPage choosePrintPage(const PrinterCapabilities &capabilities, const PrintSelection &selection)
{
    if (selection.borderless && selection.paper.custom && !photoMapping(selection.paper))
        return {};

    ChosenPage chosen = choosePage(capabilities, selection);
    if (chosen.found || !selection.borderless)
        return chosen;

    // If the paper has no logical size, a named bordered mode can identify the
    // driver's sheet. Use those dimensions to find the borderless mode.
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

QString pickOption(const QList<QString> &options, const QStringList &preferred)
{
    for (const QString &wanted : preferred) {
        for (const QString &option : options) {
            if (option.compare(wanted, Qt::CaseInsensitive) == 0)
                return option;
        }
    }
    return {};
}

QString pickMedia(const PrinterCapabilities &capabilities, PaperType type)
{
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
        // The driver has no matt keyword; matt photo paper is sent as inkjet.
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

bool allowsMedia(const PageSizeCapability &page, const QString &media)
{
    if (page.borderlessMediaTypes.isEmpty())
        return true;
    // Driverless PPD keywords omit IPP hyphens (com.canon-mtglossy -> Com.canonMtglossy).
    for (QString type : page.borderlessMediaTypes) {
        if (type == media || type.remove(QLatin1Char('-')).compare(media, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

} // namespace

QString PrinterAdapter::customPageSizeOption(double widthMm, double heightMm)
{
    return QStringLiteral("Custom.%1x%2mm").arg(dimensionText(widthMm), dimensionText(heightMm));
}

bool PrinterAdapter::customSizeInRange(double widthMm, double heightMm)
{
    const auto inRange = [](double value, double low, double high) {
        return value >= low - kTolerance && value <= high + kTolerance;
    };
    return (inRange(widthMm, kCustomMinWidthMm, kCustomMaxWidthMm) &&
            inRange(heightMm, kCustomMinHeightMm, kCustomMaxHeightMm)) ||
           (inRange(heightMm, kCustomMinWidthMm, kCustomMaxWidthMm) &&
            inRange(widthMm, kCustomMinHeightMm, kCustomMaxHeightMm));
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
           allowsMedia(chosen.page,
                       mediaType.isEmpty() ? pickMedia(capabilities, paper.type) : mediaType);
}

Result<PrintTicket> PrinterAdapter::resolve(const PrinterCapabilities &capabilities,
                                            const PrintSelection &selection)
{
    if (capabilities.queueName.isEmpty())
        return error(QStringLiteral("no-queue"),
                     QCoreApplication::translate("Printypo", "Choose a printer."));
    if (selection.copies < 1 || selection.copies > 99)
        return error(QStringLiteral("copies"),
                     QCoreApplication::translate("Printypo",
                                                 "The number of copies must be between 1 and 99."));

    const PaperSpec &paper = selection.paper;
    // A custom option does not advertise a borderless mode. Fixed sizes are
    // checked against the printer's actual page capabilities below.
    if (selection.borderless && paper.custom && !photoMapping(paper)) {
        return error(QStringLiteral("borderless-unsupported"),
                     QCoreApplication::translate("Printypo",
                                                 "This paper cannot be printed without a border."));
    }
    // The sheet the driver is asked for is the logical one, so the custom range
    // is checked against the same size the page option and the media box use,
    // rotation included.
    const QSizeF driverSheet = PaperGeometry::forPaper(paper, selection.landscape).logicalSizeMm();
    if (paper.custom && !photoMapping(paper) &&
        !customSizeInRange(driverSheet.width(), driverSheet.height())) {
        return error(QStringLiteral("custom-size-range"),
                     QCoreApplication::translate(
                         "Printypo", "Use paper 8.9 to 21.6 cm wide and 12.7 to 35.6 cm long."));
    }

    const ChosenPage chosen = choosePrintPage(capabilities, selection);
    if (!chosen.found) {
        if (selection.borderless && capabilities.borderlessUnverified)
            return error(QStringLiteral("borderless-unverified"),
                         QCoreApplication::translate(
                             "Printypo",
                             "The printer could not confirm the selected paper size and margins."));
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
    ticket.valid = true;
    ticket.queueName = capabilities.queueName;
    ticket.driverIdentity = capabilities.driverIdentity;
    ticket.ppdFingerprint = capabilities.ppdFingerprint;
    ticket.pageSizeOption = chosen.page.option;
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
    if (!allowsMedia(chosen.page, ticket.mediaTypeOption))
        return error(QStringLiteral("borderless-unsupported"),
                     QCoreApplication::translate("Printypo",
                                                 "This paper cannot be printed without a border."));
    QStringList qualityNames;
    if (selection.draftQuality) {
        ticket.ippPrintQuality = 3;
        qualityNames = {QStringLiteral("Draft"), QStringLiteral("Fast")};
    } else if (selection.fineQuality) {
        ticket.ippPrintQuality = 5;
        qualityNames = {QStringLiteral("Fine"), QStringLiteral("High"), QStringLiteral("Best")};
    } else {
        ticket.ippPrintQuality = 4;
        qualityNames = {QStringLiteral("Normal"), QStringLiteral("Standard")};
    }
    ticket.qualityOption = pickOption(capabilities.qualityOptions, qualityNames);
    const bool hasIppQuality = !capabilities.ippQualities.isEmpty();
    const bool missingIppQuality =
        hasIppQuality && !capabilities.ippQualities.contains(ticket.ippPrintQuality);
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
    if (chosen.page.ippMedia && chosen.page.imageableKnown) {
        const PageSizeCapability &media = chosen.page;
        // IPP media names can be shared between bordered and borderless modes.
        // Send the dimensions and margins explicitly for these destinations.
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
    // Pick the lowest available resolution that meets the requested quality.
    // If none is high enough, use the highest available resolution.
    const int wantedDpi = ticket.ippPrintQuality == 5 ? 1200 : 300;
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
            ? pickOption(capabilities.colorOptions,
                         {QStringLiteral("FullColor"), QStringLiteral("RGB"),
                          QStringLiteral("sRGB"), QStringLiteral("CMYK"), QStringLiteral("Color")})
            : pickOption(capabilities.colorOptions,
                         {QStringLiteral("Gray"), QStringLiteral("Grayscale"),
                          QStringLiteral("Mono"), QStringLiteral("monochrome"),
                          QStringLiteral("Black"), QStringLiteral("K")});
    if (!capabilities.colorOptions.isEmpty() && ticket.colorOption.isEmpty()) {
        return error(QStringLiteral("color-unsupported"),
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support the selected colour mode."));
    }
    ticket.duplexOption = pickOption(capabilities.duplexOptions,
                                     {QStringLiteral("one-sided"), QStringLiteral("None")});
    if (!capabilities.duplexOptions.isEmpty() && ticket.duplexOption.isEmpty()) {
        return error(QStringLiteral("single-sided-unsupported"),
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support single-sided printing."));
    }
    ticket.copies = selection.copies;
    ticket.firstPage = std::max(1, selection.firstPage);
    ticket.lastPage = selection.lastPage >= ticket.firstPage ? selection.lastPage : -1;
    ticket.scaleToFit = selection.scaleToFit;

    ticket.geometry = PaperGeometry::forPaper(paper, selection.landscape);
    if (chosen.named) {
        // The named mode is the driver's own page for a paper that declares no
        // logical sheet, so it decides the sheet. The media box is built from
        // the same rectangle, which keeps the option and the box on one sheet
        // even when a 4x6 mode is 1.6 mm larger than the 10 x 15 cm paper.
        //
        // PageSizeCapability documents a portrait-ordered page only by
        // convention, and PaperGeometry rotates the logical sheet by the
        // landscape flag. Store the page the way the rest of the model stores a
        // sheet, shortest side as width, so a driver that reports a landscape
        // page as 152.4 x 101.6 still yields a portrait media box that the
        // landscape flag rotates, not the double rotation an as-is copy caused.
        ticket.geometry.paper.logicalWidthMm = std::min(chosen.page.widthMm, chosen.page.heightMm);
        ticket.geometry.paper.logicalHeightMm = std::max(chosen.page.widthMm, chosen.page.heightMm);
    }
    ticket.geometry.pageSizeOption = chosen.page.option;
    ticket.geometry.borderless = chosen.page.borderless;
    QRectF area = chosen.page.imageableMm;
    if (chosen.page.imageableKnown && chosen.page.widthMm != chosen.page.heightMm &&
        (chosen.page.widthMm > chosen.page.heightMm) != selection.landscape) {
        // Rotate the printable rectangle with the PDF. IPP margins above stay
        // in the printer's native sheet coordinates.
        area =
            QRectF(chosen.page.heightMm - area.bottom(), area.left(), area.height(), area.width());
    }
    ticket.geometry.imageableMm = area.translated(-ticket.geometry.physicalOriginInLogicalMm);
    ticket.geometry.imageableKnown = chosen.page.imageableKnown;
    return ticket;
}

} // namespace pp
