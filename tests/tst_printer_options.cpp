#include "CupsBackend.h"
#include "LegacyPpdReader.h"
#include "PaperCatalog.h"
#include "PrintTicket.h"
#include "PrinterCatalog.h"

#include <cups/cups.h>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#if defined(Q_OS_LINUX)
extern "C" __attribute__((weak)) void _cupsSetError(ipp_status_t status, const char *message,
                                                    int localize);
#endif

using namespace pp;

namespace {

QString fixtureDir()
{
#ifdef PRINTYPO_SOURCE_DIR
    return QStringLiteral(PRINTYPO_SOURCE_DIR) + QStringLiteral("/tests/fixtures/ppd");
#else
    return QStringLiteral("tests/fixtures/ppd");
#endif
}

PrinterCapabilities nativeCaps()
{
    const auto parsed = PrinterCatalog::fromPpdFile(
        QStringLiteral("DCPT730DW"), fixtureDir() + QStringLiteral("/brother-native.ppd"));
    return parsed.ok() ? parsed.value() : PrinterCapabilities{};
}

PrinterCapabilities ippCaps()
{
    const auto parsed = PrinterCatalog::fromPpdFile(
        QStringLiteral("DCP-T730DW"), fixtureDir() + QStringLiteral("/ipp-everywhere.ppd"));
    return parsed.ok() ? parsed.value() : PrinterCapabilities{};
}

PrinterCapabilities genericCaps()
{
    const auto parsed = PrinterCatalog::fromPpdFile(
        QStringLiteral("Generic"), fixtureDir() + QStringLiteral("/generic-resolution.ppd"));
    return parsed.ok() ? parsed.value() : PrinterCapabilities{};
}

using Message = std::unique_ptr<ipp_t, decltype(&ippDelete)>;

Message borderlessDevice(int width, int height, const QString &type)
{
    const QString media =
        QStringLiteral("media-col={media-size={x-dimension=%1 y-dimension=%2} "
                       "media-left-margin=0 media-top-margin=0 media-right-margin=0 "
                       "media-bottom-margin=0 media-type=%3}")
            .arg(width)
            .arg(height)
            .arg(type);
    const Message request(
        RealCupsCall::makePrintRequest("ipp://localhost/ipp/print", {media}, "test"), ippDelete);
    Message device(ippNew(), ippDelete);
    auto *collection = ippFindAttribute(request.get(), "media-col", IPP_TAG_BEGIN_COLLECTION);
    ippAddCollection(device.get(), IPP_TAG_PRINTER, "media-col-database",
                     ippGetCollection(collection, 0));
    return device;
}

PrintSelection photoSelection()
{
    PrintSelection selection;
    selection.paper.name = QStringLiteral("10 × 15 cm");
    selection.paper.sheetWidthMm = 100.0;
    selection.paper.sheetHeightMm = 150.0;
    selection.paper.driverPageWidthMm = 101.6;
    selection.paper.driverPageHeightMm = 152.4;
    selection.paper.type = PaperType::Glossy;
    selection.fineQuality = true;
    selection.color = true;
    return selection;
}

PrintSelection a4Selection()
{
    PrintSelection selection;
    selection.paper.name = QStringLiteral("A4");
    selection.paper.sheetWidthMm = 210.0;
    selection.paper.sheetHeightMm = 297.0;
    return selection;
}

PrintSelection customSelection(QSizeF sizeMm)
{
    PrintSelection selection;
    selection.paper.name = QStringLiteral("Egyedi");
    selection.paper.sheetWidthMm = sizeMm.width();
    selection.paper.sheetHeightMm = sizeMm.height();
    selection.paper.type = PaperType::Glossy;
    selection.paper.custom = true;
    return selection;
}

}

class TestPrinterOptions : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void nativeDriverHasItsOwnOptions();
    void ippQueueUsesItsOwnCapabilities();
    void paperTypeLabelsKeepTheDriverOptions();
    void twoQueuesStayDistinct();
    void adapterMapsNativePhotoPaper();
    void adapterMapsIppPhotoPaper();
    void unknownDriverGetsNoBrotherOptions();
    void unsupportedBorderlessIsRejected();
    void borderedChoiceIsRejectedWhenOnlyBorderlessIsAvailable();
    void advertisedA4BorderlessIsUsable();
    void roundedPpdSizeKeepsVerifiedBorderlessMedia();
    void brotherGlossyMatchesBorderlessPhotoPaper();
    void landscapePrintableAreaFollowsTheSheet();
    void deviceLimitsBorderlessBySizeAndType();
    void canonPpdChecksLoadedPaperType();
    void driverlessOptionsPreservePaperAndMargins();
    void unknownPaperIsRejected();
    void unknownImageableAreaStaysUnknown();
    void borderlessPhotoPaperUsesBorderlessMedia();
    void smallerPhotoPapersMapToTheirOwnModes();
    void paperTypesChooseTheirOwnMedia();
    void customSizeUsesTheCustomOption();
    void customSizeOutsideTheRangeIsRejected();
    void customSizeUsesTheAdvertisedRange();
    void customBorderlessIsRejected();
    void qualityChoiceMapsToTheHighAndNormalOptions();
    void resolutionGroupIsRead();
    void resolutionFollowsTheQualityLevel();
    void midResolutionQueueStaysAtSixHundred();
    void lowResolutionQueueIsRespected();
    void highResolutionQueueKeepsItsOption();
    void colourChoiceMapsToGrayAndMono();
    void copiesAndPageRangeAreChecked();
    void twoSidedDefaultDoesNotReplaceSingleSided();
    void halfDeclaredLogicalSizeKeepsOneSheet();
    void adapterPageDescribesTheSameSheetAsTheMediaBox();
    void landscapeCustomPageMatchesTheMediaBox();
    void namedModeIsReconciledWithTheMediaBox();
    void landscapeOrderedDriverPageIsNormalised();
    void wideCustomPaperUsesMatchingDriverOrientation();
    void toleranceMatchedNamedPageKeepsTheDeclaredSheet();
    void destinationLookupNeedsTheStatus();
#if defined(Q_OS_LINUX)
    void stickyCupsErrorIsClearedBeforeTheLookup();
#endif
    void usbConnectionTracksTheSelectedDevice();
};

void TestPrinterOptions::initTestCase()
{
    QVERIFY(QFile::exists(fixtureDir() + QStringLiteral("/brother-native.ppd")));
    QVERIFY(QFile::exists(fixtureDir() + QStringLiteral("/ipp-everywhere.ppd")));
}

void TestPrinterOptions::nativeDriverHasItsOwnOptions()
{
    const PrinterCapabilities capabilities = nativeCaps();
    QCOMPARE(capabilities.queueName, QStringLiteral("DCPT730DW"));
    QCOMPARE(capabilities.driverIdentity, QStringLiteral("brother-native"));
    QCOMPARE(capabilities.manufacturer, QStringLiteral("Brother"));
    QVERIFY(!capabilities.ppdFingerprint.isEmpty());
    QCOMPARE(capabilities.defaultPageSize, QStringLiteral("BrPostC4x6_S"));
    QCOMPARE(capabilities.defaultMediaType, QStringLiteral("Glossy"));
    QCOMPARE(capabilities.defaultQuality, QStringLiteral("Fine"));
    QCOMPARE(capabilities.defaultColor, QStringLiteral("FullColor"));
    QCOMPARE(capabilities.defaultDuplex, QStringLiteral("None"));
    QVERIFY(capabilities.borderlessSupported());

    const PageSizeCapability *page = capabilities.findPageSize(QStringLiteral("BrPostC4x6_S"));
    QVERIFY(page);
    QVERIFY(std::abs(page->widthMm - 101.6) < 0.05);
    QVERIFY(std::abs(page->heightMm - 152.4) < 0.05);
    QVERIFY(page->imageableKnown);
    QVERIFY(std::abs(page->imageableMm.left() - 3.175) < 0.05);
    QVERIFY(std::abs(page->imageableMm.right() - 98.425) < 0.05);

    const PageSizeCapability *borderless =
        capabilities.findPageSize(QStringLiteral("BrPostC4x6_B"));
    QVERIFY(borderless);
    QVERIFY(borderless->borderless);
    QVERIFY(borderless->imageableKnown);
    QCOMPARE(borderless->imageableMm.left(), 0.0);
}

void TestPrinterOptions::ippQueueUsesItsOwnCapabilities()
{
    const PrinterCapabilities capabilities = ippCaps();
    QCOMPARE(capabilities.queueName, QStringLiteral("DCP-T730DW"));
    QCOMPARE(capabilities.driverIdentity, QStringLiteral("ipp-everywhere"));
    QCOMPARE(capabilities.defaultPageSize, QStringLiteral("A4"));
    QCOMPARE(capabilities.defaultMediaType, QStringLiteral("Stationery"));
    QCOMPARE(capabilities.defaultQuality, QStringLiteral("Normal"));
    QCOMPARE(capabilities.defaultColor, QStringLiteral("RGB"));

    const PageSizeCapability *page = capabilities.findPageSize(QStringLiteral("4x6"));
    QVERIFY(page);
    QVERIFY(std::abs(page->widthMm - 101.6) < 0.05);
    QVERIFY(std::abs(page->heightMm - 152.4) < 0.05);
    QVERIFY(page->imageableKnown);

    bool hasGlossy = false;
    for (const MediaTypeCapability &type : capabilities.mediaTypes) {
        if (type.photo && type.option.contains(QStringLiteral("Glossy")))
            hasGlossy = true;
    }
    QVERIFY(hasGlossy);
}

void TestPrinterOptions::twoQueuesStayDistinct()
{
    const PrinterCapabilities native = nativeCaps();
    const PrinterCapabilities ipp = ippCaps();
    QVERIFY(native.queueName != ipp.queueName);
    QVERIFY(native.driverIdentity != ipp.driverIdentity);
    QVERIFY(native.ppdFingerprint != ipp.ppdFingerprint);
    QVERIFY(native.pageSizes.size() != ipp.pageSizes.size());
}

void TestPrinterOptions::paperTypeLabelsKeepTheDriverOptions()
{
    const auto parsed = PrinterCatalog::fromPpdText(QStringLiteral("PhotoPrinter"), R"ppd(
*MediaType Com.canonMtgr/com.canonmtgr: ""
*MediaType Com.canonMtglossy: ""
*MediaType Com.canonMthagakia: ""
*MediaType Stationery/Plain paper from the driver: ""
*MediaType photographic-semi-gloss: ""
*MediaType StationeryInkjet: ""
*MediaType vendor.unlisted: ""
)ppd");
    QVERIFY(parsed);
    const auto &media = parsed.value().mediaTypes;
    QCOMPARE(media.size(), 7);
    QCOMPARE(media.at(0).option, QStringLiteral("Com.canonMtgr"));
    QCOMPARE(media.at(0).displayName, QStringLiteral("Photo Paper Plus Glossy II (PP-201)"));
    QCOMPARE(media.at(1).option, QStringLiteral("Com.canonMtglossy"));
    QCOMPARE(media.at(1).displayName, QStringLiteral("Glossy Photo Paper (GP-501)"));
    QCOMPARE(media.at(2).displayName, QStringLiteral("Hagaki (A)"));
    QCOMPARE(media.at(3).displayName, QStringLiteral("Plain paper from the driver"));
    QCOMPARE(media.at(4).option, QStringLiteral("photographic-semi-gloss"));
    QCOMPARE(media.at(4).displayName, QStringLiteral("Photographic semi gloss"));
    QCOMPARE(media.at(5).displayName, QStringLiteral("Stationery Inkjet"));
    QCOMPARE(media.at(6).displayName, media.at(6).option);
}

void TestPrinterOptions::adapterMapsNativePhotoPaper()
{
    const auto ticket = PrinterAdapter::resolve(nativeCaps(), photoSelection());
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    const PrintTicket &value = ticket.value();
    QCOMPARE(value.driverPageSizeOption, QStringLiteral("BrPostC4x6_S"));
    QCOMPARE(value.mediaTypeOption, QStringLiteral("Glossy"));
    QCOMPARE(value.qualityOption, QStringLiteral("Fine"));
    QCOMPARE(value.colorOption, QStringLiteral("FullColor"));
    QCOMPARE(value.duplexOption, QStringLiteral("None"));
    QCOMPARE(value.geometry.landscape, false);
    QVERIFY(std::abs(value.geometry.driverPageSizeMm().width() - 101.6) < 0.05);
    QVERIFY(std::abs(value.geometry.driverPageSizeMm().height() - 152.4) < 0.05);
    QVERIFY(value.geometry.imageableKnown);
    QVERIFY(!value.geometry.offsetVerified);
}

void TestPrinterOptions::adapterMapsIppPhotoPaper()
{
    const auto ticket = PrinterAdapter::resolve(ippCaps(), photoSelection());
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    const PrintTicket &value = ticket.value();
    QCOMPARE(value.driverPageSizeOption, QStringLiteral("4x6"));
    QCOMPARE(value.mediaTypeOption, QStringLiteral("PhotographicGlossy"));
    QCOMPARE(value.qualityOption, QStringLiteral("High"));
    QCOMPARE(value.colorOption, QStringLiteral("RGB"));
    QCOMPARE(value.duplexOption, QStringLiteral("None"));
}

void TestPrinterOptions::unknownDriverGetsNoBrotherOptions()
{
    PrinterCapabilities capabilities = ippCaps();
    capabilities.driverIdentity = QStringLiteral("unknown");
    capabilities.mediaTypes.clear();
    capabilities.qualityOptions.clear();
    capabilities.colorOptions.clear();
    capabilities.duplexOptions.clear();
    capabilities.defaultMediaType.clear();
    capabilities.defaultQuality.clear();
    capabilities.defaultColor.clear();
    capabilities.defaultDuplex.clear();

    const auto ticket = PrinterAdapter::resolve(capabilities, photoSelection());
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    QCOMPARE(ticket.value().driverPageSizeOption, QStringLiteral("4x6"));
    QVERIFY(ticket.value().mediaTypeOption.isEmpty());
    QVERIFY(ticket.value().qualityOption.isEmpty());
    QVERIFY(ticket.value().colorOption.isEmpty());
    QVERIFY(!ticket.value().driverPageSizeOption.contains(QStringLiteral("Br")));
}

void TestPrinterOptions::unsupportedBorderlessIsRejected()
{
    PrinterCapabilities capabilities = ippCaps();
    for (qsizetype i = capabilities.pageSizes.size() - 1; i >= 0; --i) {
        if (capabilities.pageSizes.at(i).borderless)
            capabilities.pageSizes.removeAt(i);
    }
    PrintSelection selection = photoSelection();
    selection.borderless = true;
    const auto ticket = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(!ticket.ok());
    QCOMPARE(ticket.error().code, QStringLiteral("borderless-unsupported"));
}

void TestPrinterOptions::borderedChoiceIsRejectedWhenOnlyBorderlessIsAvailable()
{
    PrinterCapabilities capabilities = ippCaps();
    capabilities.pageSizes.removeIf(
        [](const PageSizeCapability &page) { return !page.borderless; });

    auto selection = photoSelection();
    QVERIFY(PrinterAdapter::supportsBorderless(capabilities, selection.paper, selection.landscape));
    const auto bordered = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(!bordered.ok());
    QCOMPARE(bordered.error().code, QStringLiteral("bordered-unsupported"));

    selection.borderless = true;
    const auto borderless = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(borderless.ok());
    QVERIFY(borderless.value().geometry.borderless);
}

void TestPrinterOptions::advertisedA4BorderlessIsUsable()
{
    PrinterCapabilities capabilities = ippCaps();
    PageSizeCapability borderless;
    borderless.option = QStringLiteral("A4.Borderless");
    borderless.displayName = QStringLiteral("A4 borderless");
    borderless.widthMm = 210.0;
    borderless.heightMm = 297.0;
    borderless.borderless = true;
    capabilities.pageSizes.append(borderless);
    PrintSelection selection = a4Selection();
    selection.borderless = true;
    const auto ticket = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY2(ticket.ok(), ticket ? "" : qPrintable(ticket.error().message));
    QCOMPARE(ticket.value().driverPageSizeOption, borderless.option);
    QVERIFY(ticket.value().geometry.borderless);
}

void TestPrinterOptions::roundedPpdSizeKeepsVerifiedBorderlessMedia()
{
    auto printer = PrinterCatalog::fromPpdText(QStringLiteral("Studio"), R"(
*PageSize A4.Borderless: ""
*PaperDimension A4.Borderless: "595 842"
*MediaType Stationery: ""
*MediaType PhotographicGlossy: ""
)");
    QVERIFY(printer);
    const auto device = borderlessDevice(21000, 29700, QStringLiteral("photographic-glossy"));
    restrictBorderlessMedia(printer.value(), device.get());
    auto selection = a4Selection();
    selection.borderless = true;
    selection.mediaTypeOption = QStringLiteral("PhotographicGlossy");
    QVERIFY(PrinterAdapter::resolve(printer.value(), selection));
    selection.mediaTypeOption = QStringLiteral("Stationery");
    QVERIFY(!PrinterAdapter::resolve(printer.value(), selection));
}

void TestPrinterOptions::brotherGlossyMatchesBorderlessPhotoPaper()
{
    auto printer = nativeCaps();
    const auto device = borderlessDevice(10160, 15240, QStringLiteral("photographic-glossy"));
    restrictBorderlessMedia(printer, device.get());
    auto selection = photoSelection();
    selection.borderless = true;
    QVERIFY(PrinterAdapter::supportsBorderless(printer, selection.paper, false));
    const auto ticket = PrinterAdapter::resolve(printer, selection);
    QVERIFY(ticket);
    QCOMPARE(ticket->mediaTypeOption, QStringLiteral("Glossy"));
    QCOMPARE(ticket->driverPageSizeOption, QStringLiteral("BrPostC4x6_B"));
    selection.mediaTypeOption = QStringLiteral("Plain");
    QVERIFY(!PrinterAdapter::resolve(printer, selection));
    const auto matte = borderlessDevice(10160, 15240, QStringLiteral("photographic-matte"));
    restrictBorderlessMedia(printer, matte.get());
    QVERIFY(!PrinterAdapter::supportsBorderless(printer, selection.paper, false));
}

void TestPrinterOptions::deviceLimitsBorderlessBySizeAndType()
{
    const auto parsed = PrinterCatalog::fromPpdText(QStringLiteral("Photo_USB"), R"(
*cupsStringsURI: "http://localhost:60000/strings/en.txt"
*PageSize A4: ""
*PaperDimension A4: "595 842"
*PageSize A4.Borderless: ""
*PaperDimension A4.Borderless: "595 842"
*PageSize 4x6: ""
*PaperDimension 4x6: "288 432"
*PageSize 4x6.Borderless: ""
*PaperDimension 4x6.Borderless: "288 432"
*MediaType Stationery: ""
*MediaType Com.canonMtglossy: ""
)");
    QVERIFY(parsed);
    QCOMPARE(parsed->localIppPort, 60000);
    auto printer = parsed.value();
    const auto device = borderlessDevice(10160, 15240, QStringLiteral("com.canon-mtglossy"));
    restrictBorderlessMedia(printer, device.get());
    printer = capabilitiesFromJson(capabilitiesToJson(printer));
    auto selection = a4Selection();
    selection.mediaTypeOption = QStringLiteral("Com.canonMtglossy");
    selection.borderless = true;
    QVERIFY(!PrinterAdapter::resolve(printer, selection));
    selection.borderless = false;
    QVERIFY(PrinterAdapter::resolve(printer, selection));
    selection = photoSelection();
    selection.borderless = true;
    QVERIFY(PrinterAdapter::resolve(printer, selection));
    selection.mediaTypeOption = QStringLiteral("Stationery");
    QVERIFY(!PrinterAdapter::supportsBorderless(printer, selection.paper, true,
                                                selection.mediaTypeOption));
    const auto plain = PrinterAdapter::resolve(printer, selection);
    QVERIFY(!plain);
    QCOMPARE(plain.error().code, QStringLiteral("borderless-unsupported"));
    selection.borderless = false;
    QVERIFY(PrinterAdapter::resolve(printer, selection));

    auto offline = parsed.value();
    restrictBorderlessMedia(offline, nullptr);
    QVERIFY(!offline.borderlessSupported());
    QVERIFY(offline.borderlessUnverified);
    QVERIFY(PrinterAdapter::resolve(offline, selection));
}

void TestPrinterOptions::canonPpdChecksLoadedPaperType()
{
    const auto printer = PrinterCatalog::fromPpdText(QStringLiteral("Photo_USB"), R"(
*PageSize 4x6: ""
*PaperDimension 4x6: "288 432"
*MediaType Stationery: ""
*MediaType Com.canonMtgr: ""
*MediaType Com.canonMtglossy: ""
)");
    QVERIFY(printer);
    const QSizeF size(101.6, 152.4);
    const LoadedPaper glossy{size, "com.canon-mtgr", "com.canon-mtglossy"};
    const LoadedPaper plain{size, "stationery"};
    auto selection = photoSelection();
    selection.mediaTypeOption = QStringLiteral("Stationery");
    const auto ticket = PrinterAdapter::resolve(printer.value(), selection);
    QVERIFY(ticket);
    const auto warning = paperMismatchWarning(ticket.value(), {glossy});
    QVERIFY(warning.contains("Plain paper"));
    QVERIFY(warning.contains("PP-201"));
    QVERIFY(paperMismatchWarning(ticket.value(), {plain}).isEmpty());

    for (const auto &option :
         {QStringLiteral("Com.canonMtgr"), QStringLiteral("Com.canonMtglossy")}) {
        selection.mediaTypeOption = option;
        const auto photo = PrinterAdapter::resolve(printer.value(), selection);
        QVERIFY(photo);
        QCOMPARE(photo->mediaTypeOption, option);
        QVERIFY(paperMismatchWarning(photo.value(), {glossy}).isEmpty());
        QVERIFY(!paperMismatchWarning(photo.value(), {plain}).isEmpty());
    }
}

void TestPrinterOptions::landscapePrintableAreaFollowsTheSheet()
{
    PrinterCapabilities printer;
    printer.queueName = QStringLiteral("USB");
    printer.pageSizes = {{QStringLiteral("A4"), QStringLiteral("A4"), 210, 297, false,
                          QRectF(3.4, 5, 203.2, 287), true, true}};
    auto selection = a4Selection();
    selection.landscape = true;
    const auto ticket = PrinterAdapter::resolve(printer, selection);
    QVERIFY(ticket);
    QCOMPARE(ticket->geometry.imageableMm, QRectF(5, 3.4, 287, 203.2));
    QVERIFY(ticket->mediaCollection.contains(
        QStringLiteral("media-left-margin=340 media-top-margin=500")));
}

void TestPrinterOptions::driverlessOptionsPreservePaperAndMargins()
{
    PrinterCapabilities capabilities;
    capabilities.driverIdentity = QStringLiteral("ipp");
    capabilities.queueName = QStringLiteral("driverless-printer");
    capabilities.ippQualities = {3, 4};
    capabilities.defaultIppQuality = 4;
    capabilities.colorOptions = {QStringLiteral("monochrome")};
    capabilities.pageSizes = {
        {QStringLiteral("iso_a4_210x297mm"), QStringLiteral("A4"), 210, 297, false,
         QRectF(4, 5, 203, 286), true, true},
        {QStringLiteral("iso_a4_210x297mm"), QStringLiteral("A4"), 210, 297, true,
         QRectF(0, 0, 210, 297), true, true},
    };
    capabilities.mediaTypes = {
        {QStringLiteral("stationery"), QStringLiteral("Plain paper"), false},
        {QStringLiteral("photographic-matte"), QStringLiteral("Matte photo paper"), true},
    };

    auto selection = a4Selection();
    selection.mediaTypeOption = QStringLiteral("photographic-matte");
    selection.color = false;
    auto ticket = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(!ticket.ok());
    QCOMPARE(ticket.error().code, QStringLiteral("quality-unsupported"));

    selection.fineQuality = false;
    ticket = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY2(ticket.ok(), ticket ? "" : qPrintable(ticket.error().message));
    QCOMPARE(ticket.value().geometry.driverPageSizeMm(), QSizeF(210, 297));
    QCOMPARE(ticket.value().quality, PrintQuality::Normal);
    QCOMPARE(ticket.value().colorOption, QStringLiteral("monochrome"));
    QCOMPARE(ticket.value().mediaCollection,
             QStringLiteral("{media-size={x-dimension=21000 y-dimension=29700} "
                            "media-left-margin=400 media-top-margin=500 media-right-margin=300 "
                            "media-bottom-margin=600 media-type=photographic-matte}"));

    selection.color = true;
    const auto colour = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(!colour.ok());
    QCOMPARE(colour.error().code, QStringLiteral("color-unsupported"));
    selection.color = false;

    selection.borderless = true;
    selection.draftQuality = true;
    ticket = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(ticket.ok());
    QCOMPARE(ticket.value().quality, PrintQuality::Draft);
    QVERIFY(ticket.value().geometry.borderless);
    QVERIFY(ticket.value().mediaCollection.contains(QStringLiteral("media-bottom-margin=0")));

    selection.mediaTypeOption = QStringLiteral("unavailable");
    ticket = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(!ticket.ok());
    QCOMPARE(ticket.error().code, QStringLiteral("media-unsupported"));
}

void TestPrinterOptions::unknownPaperIsRejected()
{
    PrintSelection selection = a4Selection();
    selection.paper.sheetWidthMm = 200.0;
    selection.paper.sheetHeightMm = 300.0;
    selection.paper.name = QStringLiteral("200 × 300 mm");
    const auto ticket = PrinterAdapter::resolve(nativeCaps(), selection);
    QVERIFY(!ticket.ok());
    QCOMPARE(ticket.error().code, QStringLiteral("paper-unsupported"));
}

void TestPrinterOptions::unknownImageableAreaStaysUnknown()
{
    PrinterCapabilities capabilities = nativeCaps();
    for (PageSizeCapability &page : capabilities.pageSizes) {
        if (page.option == QLatin1String("BrPostC4x6_S")) {
            page.imageableKnown = false;
            page.imageableMm = QRectF();
        }
    }
    const auto ticket = PrinterAdapter::resolve(capabilities, photoSelection());
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    QVERIFY(!ticket.value().geometry.imageableKnown);
}

void TestPrinterOptions::borderlessPhotoPaperUsesBorderlessMedia()
{
    PrintSelection selection = photoSelection();
    selection.borderless = true;

    const auto native = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!native)
        QFAIL(qPrintable(native.error().message));
    QCOMPARE(native.value().driverPageSizeOption, QStringLiteral("BrPostC4x6_B"));
    QVERIFY(native.value().geometry.borderless);
    QVERIFY(std::abs(native.value().geometry.driverPageSizeMm().width() - 101.6) < 0.05);

    const auto ipp = PrinterAdapter::resolve(ippCaps(), selection);
    if (!ipp)
        QFAIL(qPrintable(ipp.error().message));
    QCOMPARE(ipp.value().driverPageSizeOption, QStringLiteral("4x6.Borderless"));
    QVERIFY(ipp.value().geometry.borderless);
}

void TestPrinterOptions::smallerPhotoPapersMapToTheirOwnModes()
{
    PrintSelection nine = photoSelection();
    nine.paper.name = QStringLiteral("9 × 13 cm");
    nine.paper.sheetWidthMm = 88.9;
    nine.paper.sheetHeightMm = 127.0;
    nine.paper.driverPageWidthMm = 88.9;
    nine.paper.driverPageHeightMm = 127.0;
    nine.borderless = true;
    const auto nineNative = PrinterAdapter::resolve(nativeCaps(), nine);
    if (!nineNative)
        QFAIL(qPrintable(nineNative.error().message));
    QCOMPARE(nineNative.value().driverPageSizeOption, QStringLiteral("BrPhotoL_B"));
    const auto nineIpp = PrinterAdapter::resolve(ippCaps(), nine);
    if (!nineIpp)
        QFAIL(qPrintable(nineIpp.error().message));
    QCOMPARE(nineIpp.value().driverPageSizeOption, QStringLiteral("3.5x5.Borderless"));

    PrintSelection thirteen = nine;
    thirteen.paper.name = QStringLiteral("13 × 18 cm");
    thirteen.paper.sheetWidthMm = 127.0;
    thirteen.paper.sheetHeightMm = 177.8;
    thirteen.paper.driverPageWidthMm = 127.0;
    thirteen.paper.driverPageHeightMm = 177.8;
    const auto thirteenNative = PrinterAdapter::resolve(nativeCaps(), thirteen);
    if (!thirteenNative)
        QFAIL(qPrintable(thirteenNative.error().message));
    QCOMPARE(thirteenNative.value().driverPageSizeOption, QStringLiteral("BrPhoto2L_B"));
    const auto thirteenIpp = PrinterAdapter::resolve(ippCaps(), thirteen);
    if (!thirteenIpp)
        QFAIL(qPrintable(thirteenIpp.error().message));
    QCOMPARE(thirteenIpp.value().driverPageSizeOption, QStringLiteral("5x7.Borderless"));

    thirteen.borderless = false;
    const auto bordered = PrinterAdapter::resolve(nativeCaps(), thirteen);
    if (!bordered)
        QFAIL(qPrintable(bordered.error().message));
    QCOMPARE(bordered.value().driverPageSizeOption, QStringLiteral("BrPhoto2L_S"));
}

void TestPrinterOptions::paperTypesChooseTheirOwnMedia()
{
    const PrintSelection glossy = photoSelection();

    const auto glossyNative = PrinterAdapter::resolve(nativeCaps(), glossy);
    if (!glossyNative)
        QFAIL(qPrintable(glossyNative.error().message));
    QCOMPARE(glossyNative.value().mediaTypeOption, QStringLiteral("Glossy"));

    const auto glossyIpp = PrinterAdapter::resolve(ippCaps(), glossy);
    if (!glossyIpp)
        QFAIL(qPrintable(glossyIpp.error().message));
    QCOMPARE(glossyIpp.value().mediaTypeOption, QStringLiteral("PhotographicGlossy"));

    PrintSelection matte = glossy;
    matte.paper.type = PaperType::Matte;
    const auto matteNative = PrinterAdapter::resolve(nativeCaps(), matte);
    if (!matteNative)
        QFAIL(qPrintable(matteNative.error().message));
    QCOMPARE(matteNative.value().mediaTypeOption, QStringLiteral("Inkjet"));
    const auto matteIpp = PrinterAdapter::resolve(ippCaps(), matte);
    if (!matteIpp)
        QFAIL(qPrintable(matteIpp.error().message));
    QCOMPARE(matteIpp.value().mediaTypeOption, QStringLiteral("StationeryInkjet"));

    const PrintSelection plain = a4Selection();
    const auto plainNative = PrinterAdapter::resolve(nativeCaps(), plain);
    if (!plainNative)
        QFAIL(qPrintable(plainNative.error().message));
    QCOMPARE(plainNative.value().mediaTypeOption, QStringLiteral("Plain"));
    const auto plainIpp = PrinterAdapter::resolve(ippCaps(), plain);
    if (!plainIpp)
        QFAIL(qPrintable(plainIpp.error().message));
    QCOMPARE(plainIpp.value().mediaTypeOption, QStringLiteral("Stationery"));
}

void TestPrinterOptions::customSizeUsesTheCustomOption()
{
    const PrintSelection selection = customSelection({120.0, 180.0});

    const auto native = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!native)
        QFAIL(qPrintable(native.error().message));
    QCOMPARE(native.value().driverPageSizeOption, QStringLiteral("Custom.120x180mm"));
    QCOMPARE(native.value().mediaTypeOption, QStringLiteral("Glossy"));
    QVERIFY(!native.value().geometry.borderless);
    QVERIFY(std::abs(native.value().geometry.driverPageSizeMm().width() - 120.0) < 0.05);
    QVERIFY(std::abs(native.value().geometry.driverPageSizeMm().height() - 180.0) < 0.05);

    const auto ipp = PrinterAdapter::resolve(ippCaps(), selection);
    if (!ipp)
        QFAIL(qPrintable(ipp.error().message));
    QCOMPARE(ipp.value().driverPageSizeOption, QStringLiteral("Custom.120x180mm"));
    QVERIFY(std::abs(ipp.value().geometry.sheetSizeMm().width() - 120.0) < 0.05);

    QVERIFY(PrinterAdapter::customSizeInRange(120.0, 180.0));
    QVERIFY(PrinterAdapter::customSizeInRange(88.9, 127.0));
    QVERIFY(!PrinterAdapter::customSizeInRange(50.0, 180.0));
    QVERIFY(!PrinterAdapter::customSizeInRange(250.0, 250.0));
}

void TestPrinterOptions::customSizeOutsideTheRangeIsRejected()
{
    const auto tooNarrow = PrinterAdapter::resolve(nativeCaps(), customSelection({50.0, 400.0}));
    QVERIFY(!tooNarrow.ok());
    QCOMPARE(tooNarrow.error().code, QStringLiteral("custom-size-range"));

    const auto tooWide = PrinterAdapter::resolve(ippCaps(), customSelection({250.0, 250.0}));
    QVERIFY(!tooWide.ok());
    QCOMPARE(tooWide.error().code, QStringLiteral("custom-size-range"));
}

void TestPrinterOptions::customSizeUsesTheAdvertisedRange()
{
    PrinterCapabilities printer = genericCaps();
    printer.customMediaRangesMm.emplace();
    const PrintSelection custom = customSelection({70.0, 100.0});
    QVERIFY(!PrinterAdapter::supportsPaperSize(printer, custom.paper));
    QVERIFY(!PrinterAdapter::resolve(printer, custom));

    const QRectF advertised(QPointF(55.0, 89.0), QPointF(215.9, 676.0));
    printer.customMediaRangesMm->append(advertised);
    printer = capabilitiesFromJson(capabilitiesToJson(printer));
    QVERIFY(PrinterAdapter::supportsPaperSize(printer, custom.paper));
    const auto ticket = PrinterAdapter::resolve(printer, custom);
    QVERIFY(ticket);
    QCOMPARE(ticket->driverPageSizeOption, QStringLiteral("Custom.70x100mm"));
    QVERIFY(!PrinterAdapter::supportsPaperSize(printer, customSelection({220.0, 300.0}).paper));
    QVERIFY(!PrinterAdapter::resolve(printer, customSelection({220.0, 300.0})));
}

void TestPrinterOptions::customBorderlessIsRejected()
{
    PrintSelection selection = customSelection({120.0, 180.0});
    selection.borderless = true;
    const auto ticket = PrinterAdapter::resolve(nativeCaps(), selection);
    QVERIFY(!ticket.ok());
    QCOMPARE(ticket.error().code, QStringLiteral("borderless-unsupported"));

    PrintSelection matching = customSelection({100.0, 150.0});
    matching.borderless = true;
    const auto matchingTicket = PrinterAdapter::resolve(nativeCaps(), matching);
    if (!matchingTicket)
        QFAIL(qPrintable(matchingTicket.error().message));
    QCOMPARE(matchingTicket.value().driverPageSizeOption, QStringLiteral("BrPostC4x6_B"));
    QVERIFY(matchingTicket.value().geometry.borderless);
}

void TestPrinterOptions::qualityChoiceMapsToTheHighAndNormalOptions()
{
    PrintSelection selection = photoSelection();
    selection.fineQuality = true;

    const auto fineNative = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!fineNative)
        QFAIL(qPrintable(fineNative.error().message));
    QCOMPARE(fineNative.value().qualityOption, QStringLiteral("Fine"));

    const auto fineIpp = PrinterAdapter::resolve(ippCaps(), selection);
    if (!fineIpp)
        QFAIL(qPrintable(fineIpp.error().message));
    QCOMPARE(fineIpp.value().qualityOption, QStringLiteral("High"));
    QCOMPARE(fineIpp.value().quality, PrintQuality::Fine);

    selection.fineQuality = false;
    const auto normalNative = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!normalNative)
        QFAIL(qPrintable(normalNative.error().message));
    QCOMPARE(normalNative.value().qualityOption, QStringLiteral("Normal"));

    const auto normalIpp = PrinterAdapter::resolve(ippCaps(), selection);
    if (!normalIpp)
        QFAIL(qPrintable(normalIpp.error().message));
    QCOMPARE(normalIpp.value().qualityOption, QStringLiteral("Normal"));
    QCOMPARE(normalIpp.value().quality, PrintQuality::Normal);

    selection.draftQuality = true;
    const auto draft = PrinterAdapter::resolve(ippCaps(), selection);
    QVERIFY(draft.ok());
    QCOMPARE(draft.value().qualityOption, QStringLiteral("Draft"));
    QCOMPARE(draft.value().quality, PrintQuality::Draft);
}

void TestPrinterOptions::resolutionGroupIsRead()
{
    const PrinterCapabilities capabilities = genericCaps();
    QCOMPARE(capabilities.resolutionOptionName, QStringLiteral("Resolution"));
    const QStringList expected = {QStringLiteral("300dpi"), QStringLiteral("600dpi"),
                                  QStringLiteral("1200dpi")};
    QCOMPARE(capabilities.resolutionOptions, expected);
    QCOMPARE(capabilities.defaultResolution, QStringLiteral("600dpi"));
    QVERIFY(!capabilities.qualityOptions.contains(QStringLiteral("600dpi")));
}

void TestPrinterOptions::resolutionFollowsTheQualityLevel()
{
    const PrinterCapabilities capabilities = genericCaps();

    const auto fine = PrinterAdapter::resolve(capabilities, photoSelection());
    QVERIFY(fine.ok());
    QCOMPARE(fine.value().printResolutionDpi, 1200);
    QCOMPARE(fine.value().resolutionOption, QStringLiteral("Resolution"));
    QCOMPARE(fine.value().resolutionValue, QStringLiteral("1200dpi"));

    PrintSelection normal = photoSelection();
    normal.fineQuality = false;
    const auto everyday = PrinterAdapter::resolve(capabilities, normal);
    QVERIFY(everyday.ok());
    QCOMPARE(everyday.value().printResolutionDpi, 300);
    QCOMPARE(everyday.value().resolutionValue, QStringLiteral("300dpi"));
}

void TestPrinterOptions::midResolutionQueueStaysAtSixHundred()
{
    PrinterCapabilities capabilities = genericCaps();
    capabilities.resolutionOptions = {QStringLiteral("300dpi"), QStringLiteral("600dpi")};
    const auto ticket = PrinterAdapter::resolve(capabilities, photoSelection());
    QVERIFY(ticket.ok());
    QCOMPARE(ticket.value().printResolutionDpi, 600);
    QCOMPARE(ticket.value().resolutionValue, QStringLiteral("600dpi"));
}

void TestPrinterOptions::lowResolutionQueueIsRespected()
{
    PrinterCapabilities capabilities = genericCaps();
    capabilities.resolutionOptions = {QStringLiteral("300dpi")};
    const auto ticket = PrinterAdapter::resolve(capabilities, photoSelection());
    QVERIFY(ticket.ok());
    QCOMPARE(ticket.value().printResolutionDpi, 300);
    QCOMPARE(ticket.value().resolutionValue, QStringLiteral("300dpi"));
}

void TestPrinterOptions::highResolutionQueueKeepsItsOption()
{
    PrinterCapabilities capabilities = genericCaps();
    capabilities.resolutionOptions = {QStringLiteral("1200dpi")};
    PrintSelection normal = photoSelection();
    normal.fineQuality = false;
    const auto ticket = PrinterAdapter::resolve(capabilities, normal);
    QVERIFY(ticket.ok());
    QCOMPARE(ticket.value().printResolutionDpi, 1200);
    QCOMPARE(ticket.value().resolutionValue, QStringLiteral("1200dpi"));
}

void TestPrinterOptions::colourChoiceMapsToGrayAndMono()
{
    PrintSelection selection = photoSelection();
    selection.color = true;
    const auto colourNative = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!colourNative)
        QFAIL(qPrintable(colourNative.error().message));
    QCOMPARE(colourNative.value().colorOption, QStringLiteral("FullColor"));

    selection.color = false;
    const auto grayNative = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!grayNative)
        QFAIL(qPrintable(grayNative.error().message));
    QCOMPARE(grayNative.value().colorOption, QStringLiteral("Mono"));

    const auto grayIpp = PrinterAdapter::resolve(ippCaps(), selection);
    if (!grayIpp)
        QFAIL(qPrintable(grayIpp.error().message));
    QCOMPARE(grayIpp.value().colorOption, QStringLiteral("Gray"));
}

void TestPrinterOptions::copiesAndPageRangeAreChecked()
{
    PrintSelection selection = photoSelection();
    selection.copies = 0;
    QVERIFY(!PrinterAdapter::resolve(nativeCaps(), selection).ok());

    selection.copies = 2;
    selection.firstPage = 3;
    selection.lastPage = 1;
    const auto ticket = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    QCOMPARE(ticket.value().copies, 2);
    QCOMPARE(ticket.value().firstPage, 3);
    QCOMPARE(ticket.value().lastPage, -1);
}

void TestPrinterOptions::twoSidedDefaultDoesNotReplaceSingleSided()
{
    PrinterCapabilities capabilities = nativeCaps();
    capabilities.duplexOptions = {QStringLiteral("DuplexTumble"), QStringLiteral("DuplexNoTumble")};
    capabilities.defaultDuplex = QStringLiteral("DuplexTumble");

    const auto ticket = PrinterAdapter::resolve(capabilities, photoSelection());
    QVERIFY(!ticket.ok());
    QCOMPARE(ticket.error().code, QStringLiteral("single-sided-unsupported"));

    const auto everyday = PrinterAdapter::resolve(nativeCaps(), photoSelection());
    if (!everyday)
        QFAIL(qPrintable(everyday.error().message));
    QCOMPARE(everyday.value().duplexOption, QStringLiteral("None"));
}

void TestPrinterOptions::halfDeclaredLogicalSizeKeepsOneSheet()
{
    PrinterCapabilities capabilities;
    capabilities.queueName = QStringLiteral("Test");

    PageSizeCapability hybrid;
    hybrid.option = QStringLiteral("Hybrid");
    hybrid.displayName = hybrid.option;
    hybrid.widthMm = 101.6;
    hybrid.heightMm = 145.0;
    capabilities.pageSizes.append(hybrid);

    PageSizeCapability physical;
    physical.option = QStringLiteral("Physical");
    physical.displayName = physical.option;
    physical.widthMm = 95.0;
    physical.heightMm = 145.0;
    capabilities.pageSizes.append(physical);

    PrintSelection selection;
    selection.queueName = capabilities.queueName;
    selection.paper.name = QStringLiteral("Félig megadott");
    selection.paper.sheetWidthMm = 95.0;
    selection.paper.sheetHeightMm = 145.0;
    selection.paper.driverPageWidthMm = 101.6;
    selection.paper.driverPageHeightMm = 0.0;

    const auto ticket = PrinterAdapter::resolve(capabilities, selection);
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    QCOMPARE(ticket.value().driverPageSizeOption, QStringLiteral("Physical"));
    QCOMPARE(ticket.value().geometry.driverPageSizeMm(), QSizeF(95.0, 145.0));

    const PageSizeCapability *chosen =
        capabilities.findPageSize(ticket.value().driverPageSizeOption);
    QVERIFY(chosen);
    QCOMPARE(QSizeF(chosen->widthMm, chosen->heightMm), ticket.value().geometry.driverPageSizeMm());

    selection.paper.driverPageHeightMm = 145.0;
    const auto declared = PrinterAdapter::resolve(capabilities, selection);
    if (!declared)
        QFAIL(qPrintable(declared.error().message));
    QCOMPARE(declared.value().driverPageSizeOption, QStringLiteral("Hybrid"));
    QCOMPARE(declared.value().geometry.driverPageSizeMm(), QSizeF(101.6, 145.0));
}

void TestPrinterOptions::adapterPageDescribesTheSameSheetAsTheMediaBox()
{
    PrinterCapabilities physicalOnly;
    physicalOnly.queueName = QStringLiteral("Test");
    PageSizeCapability physical;
    physical.option = QStringLiteral("Physical");
    physical.displayName = physical.option;
    physical.widthMm = 100.0;
    physical.heightMm = 150.0;
    physicalOnly.pageSizes.append(physical);

    const PrintSelection selection = photoSelection();
    const auto rejected = PrinterAdapter::resolve(physicalOnly, selection);
    QVERIFY2(!rejected.ok(), "the driver option must match the PDF media box");
    QCOMPARE(rejected.error().code, QStringLiteral("paper-unsupported"));

    PrinterCapabilities matching = physicalOnly;
    PageSizeCapability logicalPage;
    logicalPage.option = QStringLiteral("4x6");
    logicalPage.displayName = logicalPage.option;
    logicalPage.widthMm = 101.6;
    logicalPage.heightMm = 152.4;
    matching.pageSizes.append(logicalPage);

    const auto ticket = PrinterAdapter::resolve(matching, selection);
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    QCOMPARE(ticket.value().driverPageSizeOption, QStringLiteral("4x6"));
    QCOMPARE(ticket.value().geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));
    const PageSizeCapability *chosen = matching.findPageSize(ticket.value().driverPageSizeOption);
    QVERIFY(chosen);
    QCOMPARE(QSizeF(chosen->widthMm, chosen->heightMm), ticket.value().geometry.driverPageSizeMm());

    PrinterCapabilities customQueue;
    customQueue.queueName = QStringLiteral("Test");
    PrintSelection custom = customSelection({120.0, 180.0});
    custom.paper.driverPageWidthMm = 130.0;
    custom.paper.driverPageHeightMm = 190.0;
    const auto customTicket = PrinterAdapter::resolve(customQueue, custom);
    if (!customTicket)
        QFAIL(qPrintable(customTicket.error().message));
    const QSizeF box = customTicket.value().geometry.driverPageSizeMm();
    QCOMPARE(box, QSizeF(130.0, 190.0));
    QCOMPARE(customTicket.value().driverPageSizeOption,
             PrinterAdapter::customPageSizeOption(box.width(), box.height()));
    QCOMPARE(customTicket.value().driverPageSizeOption, QStringLiteral("Custom.130x190mm"));
}

void TestPrinterOptions::landscapeCustomPageMatchesTheMediaBox()
{
    PrintSelection selection = customSelection({130.0, 190.0});
    selection.landscape = true;

    const auto ticket = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    QVERIFY(ticket.value().geometry.landscape);
    QCOMPARE(ticket.value().geometry.driverPageSizeMm(), QSizeF(190.0, 130.0));
    QCOMPARE(ticket.value().driverPageSizeOption, QStringLiteral("Custom.190x130mm"));
    QCOMPARE(ticket.value().driverPageSizeOption,
             PrinterAdapter::customPageSizeOption(190.0, 130.0));

    selection.landscape = false;
    const auto portrait = PrinterAdapter::resolve(nativeCaps(), selection);
    if (!portrait)
        QFAIL(qPrintable(portrait.error().message));
    QCOMPARE(portrait.value().geometry.driverPageSizeMm(), QSizeF(130.0, 190.0));
    QCOMPARE(portrait.value().driverPageSizeOption, QStringLiteral("Custom.130x190mm"));

    PrintSelection photo = photoSelection();
    photo.landscape = true;
    const auto landscapePhoto = PrinterAdapter::resolve(ippCaps(), photo);
    if (!landscapePhoto)
        QFAIL(qPrintable(landscapePhoto.error().message));
    QCOMPARE(landscapePhoto.value().driverPageSizeOption, QStringLiteral("4x6"));
    QCOMPARE(landscapePhoto.value().geometry.driverPageSizeMm(), QSizeF(152.4, 101.6));
    QVERIFY(landscapePhoto.value().geometry.landscape);
}

void TestPrinterOptions::namedModeIsReconciledWithTheMediaBox()
{
    PrintSelection contradictory = photoSelection();
    contradictory.paper.driverPageWidthMm = 130.0;
    contradictory.paper.driverPageHeightMm = 190.0;
    const auto rejected = PrinterAdapter::resolve(ippCaps(), contradictory);
    QVERIFY2(!rejected.ok(), "a 4x6 mode cannot carry a 130 x 190 media box");
    QCOMPARE(rejected.error().code, QStringLiteral("paper-unsupported"));

    PrintSelection half = photoSelection();
    half.paper.driverPageHeightMm = 0.0;
    const auto halfRejected = PrinterAdapter::resolve(ippCaps(), half);
    QVERIFY2(!halfRejected.ok(), "a 4x6 mode cannot carry a 100 x 150 media box");
    QCOMPARE(halfRejected.error().code, QStringLiteral("paper-unsupported"));

    const auto mapped = PrinterAdapter::resolve(ippCaps(), photoSelection());
    if (!mapped)
        QFAIL(qPrintable(mapped.error().message));
    QCOMPARE(mapped.value().driverPageSizeOption, QStringLiteral("4x6"));
    QCOMPARE(mapped.value().geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));

    PrintSelection undeclared = photoSelection();
    undeclared.paper.driverPageWidthMm = 0.0;
    undeclared.paper.driverPageHeightMm = 0.0;
    const auto byMode = PrinterAdapter::resolve(ippCaps(), undeclared);
    if (!byMode)
        QFAIL(qPrintable(byMode.error().message));
    QCOMPARE(byMode.value().driverPageSizeOption, QStringLiteral("4x6"));
    QCOMPARE(byMode.value().geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));

    PrintSelection nativeContradictory = photoSelection();
    nativeContradictory.paper.driverPageWidthMm = 130.0;
    nativeContradictory.paper.driverPageHeightMm = 190.0;
    const auto nativeRejected = PrinterAdapter::resolve(nativeCaps(), nativeContradictory);
    QVERIFY(!nativeRejected.ok());
    QCOMPARE(nativeRejected.error().code, QStringLiteral("paper-unsupported"));
}

void TestPrinterOptions::landscapeOrderedDriverPageIsNormalised()
{
    PrinterCapabilities capabilities;
    capabilities.queueName = QStringLiteral("Test");
    PageSizeCapability wide;
    wide.option = QStringLiteral("4x6");
    wide.displayName = wide.option;
    wide.widthMm = 152.4;
    wide.heightMm = 101.6;
    capabilities.pageSizes.append(wide);

    PrintSelection selection = photoSelection();
    selection.paper.driverPageWidthMm = 0.0;
    selection.paper.driverPageHeightMm = 0.0;

    const auto portrait = PrinterAdapter::resolve(capabilities, selection);
    if (!portrait)
        QFAIL(qPrintable(portrait.error().message));
    QCOMPARE(portrait.value().driverPageSizeOption, QStringLiteral("4x6"));
    QCOMPARE(portrait.value().geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));

    selection.landscape = true;
    const auto landscape = PrinterAdapter::resolve(capabilities, selection);
    if (!landscape)
        QFAIL(qPrintable(landscape.error().message));
    QVERIFY(landscape.value().geometry.landscape);
    QCOMPARE(landscape.value().geometry.driverPageSizeMm(), QSizeF(152.4, 101.6));
}

void TestPrinterOptions::wideCustomPaperUsesMatchingDriverOrientation()
{
    PrinterCapabilities capabilities;
    capabilities.queueName = QStringLiteral("Test");
    PageSizeCapability media;
    media.option = QStringLiteral("4x6.Borderless");
    media.widthMm = 101.6;
    media.heightMm = 152.4;
    media.borderless = true;
    media.imageableKnown = true;
    media.imageableMm = QRectF(0, 0, 101.6, 152.4);
    capabilities.pageSizes.append(media);

    PrintSelection selection;
    selection.paper = PaperSpec{QStringLiteral("Wide"), 150, 100};
    selection.paper.custom = true;
    selection.paper.type = PaperType::Glossy;
    selection.borderless = true;
    const auto wide = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(wide);
    QCOMPARE(wide->geometry.sheetSizeMm(), QSizeF(150, 100));
    QCOMPARE(wide->geometry.driverPageSizeMm(), QSizeF(152.4, 101.6));
    QCOMPARE(wide->geometry.imageableMm.size(), QSizeF(152.4, 101.6));
    selection.landscape = true;
    const auto tall = PrinterAdapter::resolve(capabilities, selection);
    QVERIFY(tall);
    QCOMPARE(tall->geometry.sheetSizeMm(), QSizeF(100, 150));
    QCOMPARE(tall->geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));
    QCOMPARE(tall->geometry.imageableMm.size(), QSizeF(101.6, 152.4));
}

void TestPrinterOptions::toleranceMatchedNamedPageKeepsTheDeclaredSheet()
{
    const PrinterCapabilities capabilities = nativeCaps();
    const PageSizeCapability *mode = capabilities.findPageSize(QStringLiteral("BrPhoto2L_S"));
    QVERIFY(mode);
    QVERIFY(std::abs(mode->widthMm - 127.0) < 0.45);

    PrintSelection thirteen = photoSelection();
    thirteen.paper.name = QStringLiteral("13 × 18 cm");
    thirteen.paper.sheetWidthMm = 127.0;
    thirteen.paper.sheetHeightMm = 177.8;
    thirteen.paper.driverPageWidthMm = 127.0;
    thirteen.paper.driverPageHeightMm = 177.8;

    const auto ticket = PrinterAdapter::resolve(capabilities, thirteen);
    if (!ticket)
        QFAIL(qPrintable(ticket.error().message));
    QCOMPARE(ticket.value().driverPageSizeOption, QStringLiteral("BrPhoto2L_S"));
    QCOMPARE(ticket.value().geometry.driverPageSizeMm(), QSizeF(127.0, 177.8));

    PrintSelection undeclared = photoSelection();
    undeclared.paper.driverPageWidthMm = 0.0;
    undeclared.paper.driverPageHeightMm = 0.0;
    const auto byMode = PrinterAdapter::resolve(capabilities, undeclared);
    if (!byMode)
        QFAIL(qPrintable(byMode.error().message));
    QCOMPARE(byMode.value().driverPageSizeOption, QStringLiteral("BrPostC4x6_S"));
    QCOMPARE(byMode.value().geometry.driverPageSizeMm(), QSizeF(101.6, 152.4));
}

void TestPrinterOptions::destinationLookupNeedsTheStatus()
{
    QCOMPARE(int(classifyDestinationLookup(2, int(IPP_STATUS_OK))), int(LookupAnswer::Printers));
    QCOMPARE(int(classifyDestinationLookup(2, int(IPP_STATUS_ERROR_INTERNAL))),
             int(LookupAnswer::Printers));
    QCOMPARE(int(classifyDestinationLookup(0, int(IPP_STATUS_OK))), int(LookupAnswer::NoPrinters));
    QCOMPARE(classifyDestinationLookup(0, IPP_STATUS_ERROR_NOT_FOUND), LookupAnswer::NoPrinters);
    QCOMPARE(int(classifyDestinationLookup(0, int(IPP_STATUS_ERROR_INTERNAL))),
             int(LookupAnswer::Unavailable));
    QCOMPARE(int(classifyDestinationLookup(0, int(IPP_STATUS_ERROR_SERVICE_UNAVAILABLE))),
             int(LookupAnswer::Unavailable));
    QCOMPARE(int(classifyDestinationLookup(-1, int(IPP_STATUS_OK))),
             int(LookupAnswer::Unavailable));
    QCOMPARE(int(classifyDestinationLookup(-1, int(IPP_STATUS_ERROR_INTERNAL))),
             int(LookupAnswer::Unavailable));
}

#if defined(Q_OS_LINUX)
void TestPrinterOptions::stickyCupsErrorIsClearedBeforeTheLookup()
{
    if (!_cupsSetError)
        QSKIP("this libcups does not export _cupsSetError");
    clearCupsError();
    QCOMPARE(int(cupsLastError()), int(IPP_STATUS_OK));
    QCOMPARE(int(classifyDestinationLookup(0, int(cupsLastError()))),
             int(LookupAnswer::NoPrinters));

    _cupsSetError(IPP_STATUS_ERROR_INTERNAL, "stale failure", 0);
    QVERIFY2(int(cupsLastError()) != int(IPP_STATUS_OK), "the error is meant to be sticky");
    QCOMPARE(int(classifyDestinationLookup(0, int(cupsLastError()))),
             int(LookupAnswer::Unavailable));

    clearCupsError();
    QCOMPARE(int(cupsLastError()), int(IPP_STATUS_OK));
    QCOMPARE(int(classifyDestinationLookup(0, int(cupsLastError()))),
             int(LookupAnswer::NoPrinters));
}

#endif

void TestPrinterOptions::usbConnectionTracksTheSelectedDevice()
{
    QTemporaryDir temporary;
    QVERIFY(temporary.isValid());
    QDir devices(temporary.path());
    QVERIFY(devices.mkdir(QStringLiteral("1-2")));
    QVERIFY(devices.mkdir(QStringLiteral("1-2:1.0")));
    const auto writeAttribute = [&devices](const QString &path, const QByteArray &value) {
        QFile file(devices.filePath(path));
        return file.open(QIODevice::WriteOnly) && file.write(value) == value.size();
    };
    QVERIFY(writeAttribute(QStringLiteral("1-2:1.0/bInterfaceClass"), "07\n"));
    QVERIFY(writeAttribute(QStringLiteral("1-2/manufacturer"), "Example Corp\n"));
    QVERIFY(writeAttribute(QStringLiteral("1-2/product"), "Photo Printer\n"));
    QVERIFY(writeAttribute(QStringLiteral("1-2/serial"), "ABC 123\n"));

    const QString uri = QStringLiteral("usb://Example%20Corp/Photo%20Printer");
    const auto check = [&devices](const QString &deviceUri, const QStringList &names = {}) {
        return PrinterCatalog::checkUsbConnection(deviceUri, names, devices.path());
    };
    QCOMPARE(check(uri), PrinterConnection::Connected);
    QCOMPARE(check(uri + QStringLiteral("?serial=ABC%20123")), PrinterConnection::Connected);
    QCOMPARE(check(uri + QStringLiteral("?serial=ABC124")), PrinterConnection::NotDetected);

    const QString discovered = QStringLiteral("implicitclass://Example_Corp_Photo_Printer_USB/");
    const QStringList driverlessName{QStringLiteral("Example Corp Photo Printer, driverless")};
    QCOMPARE(check(discovered, driverlessName), PrinterConnection::MatchingUsbPrinter);
    QCOMPARE(check(discovered, {QStringLiteral("Photo_Printer_USB")}),
             PrinterConnection::MatchingUsbPrinter);
    QCOMPARE(check(discovered, {QStringLiteral("Photo Printer Pro")}), PrinterConnection::Unknown);

    QVERIFY(devices.rename(QStringLiteral("1-2:1.0"), QStringLiteral("unplugged")));
    QCOMPARE(check(uri + QStringLiteral("?serial=ABC%20123")), PrinterConnection::NotDetected);
    QCOMPARE(check(discovered, driverlessName), PrinterConnection::Unknown);
    const QString missingDevices = devices.filePath(QStringLiteral("missing"));
    QCOMPARE(PrinterCatalog::checkUsbConnection(uri, {}, missingDevices),
             PrinterConnection::Unknown);
}

QTEST_GUILESS_MAIN(TestPrinterOptions)
#include "tst_printer_options.moc"
