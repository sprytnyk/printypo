#pragma once

#include <QByteArray>
#include <QColorSpace>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QString>
#include <QUuid>

#include <algorithm>
#include <cmath>
#include <optional>

namespace pp {

enum class FitMode { Full, Fill, Crop };

inline QString fitModeName(FitMode mode)
{
    if (mode == FitMode::Fill)
        return QStringLiteral("fill");
    if (mode == FitMode::Crop)
        return QStringLiteral("crop");
    return QStringLiteral("full");
}

struct PhotoTone {
    double exposureEv = 0.0;
    double shadowLift = 0.0;
    double highlightCompress = 0.0;
    bool operator==(const PhotoTone &) const = default;
};

struct PhotoSource {
    QString path;
    QByteArray sha256;
    bool operator==(const PhotoSource &) const = default;
};

struct Frame {
    QString id;
    QString sourcePath;
    QString unresolvedOriginal;
    QByteArray sourceSha256;
    double cx = 0.0;
    double cy = 0.0;
    double width = 0.0;
    double height = 0.0;
    double angleDeg = 0.0;
    double imageRotationDeg = 0.0;
    double zoom = 1.0;
    QPointF cropCenter{0.5, 0.5};
    FitMode fit = FitMode::Full;
    std::optional<double> pageMarginMm;
    bool autoPlaced = true;
    PhotoTone tone;
    bool autoTone = false;
    double brightness = 0.0;
    bool paperOverride = false;
    double paperEv = 0.0;
    QString label;
    QString slotId;

    bool operator==(const Frame &) const = default;
};

struct Slot {
    QString id;
    QRectF unitRect{0.0, 0.0, 1.0, 1.0};
    bool operator==(const Slot &) const = default;
};

struct SlotStyle {
    std::optional<double> marginMm;
    std::optional<double> gutterMm;
    bool operator==(const SlotStyle &) const = default;
};

constexpr double kMinFrameZoom = 0.2;
constexpr double kMaxFrameZoom = 8.0;

constexpr double kMinImageRotationDeg = -180.0;
constexpr double kMaxImageRotationDeg = 180.0;

inline double normalizedImageRotationDeg(double degrees)
{
    if (!std::isfinite(degrees))
        return 0.0;
    double value = std::fmod(degrees, 360.0);
    if (value > 180.0)
        value -= 360.0;
    if (value <= -180.0)
        value += 360.0;
    return value;
}

constexpr double kMinBrightnessEv = -0.5;
constexpr double kMaxBrightnessEv = 0.5;

inline double clampBrightnessEv(double ev)
{
    if (std::isnan(ev))
        return 0.0;
    return std::clamp(ev, kMinBrightnessEv, kMaxBrightnessEv);
}

constexpr double kMinToneExposureEv = -1.0;
constexpr double kMaxToneExposureEv = 1.0;
constexpr double kMaxToneShadowLift = 0.5;
constexpr double kMaxToneHighlightCompress = 0.35;

PhotoTone sanitiseTone(const PhotoTone &tone);

constexpr int kBrightnessSliderMin = 0;
constexpr int kBrightnessSliderNeutral = 50;
constexpr int kBrightnessSliderMax = 100;

inline double sliderToBrightnessEv(int slider)
{
    return (std::clamp(slider, kBrightnessSliderMin, kBrightnessSliderMax) -
            kBrightnessSliderNeutral) /
           100.0;
}

inline int brightnessEvToSlider(double ev)
{
    return std::clamp(int(std::lround(kBrightnessSliderNeutral + clampBrightnessEv(ev) * 100.0)),
                      kBrightnessSliderMin, kBrightnessSliderMax);
}

enum class PaperType { Plain, Glossy, Matte };

struct PaperSpec {
    QString name;
    double sheetWidthMm = 210.0;
    double sheetHeightMm = 297.0;
    double driverPageWidthMm = 0.0;
    double driverPageHeightMm = 0.0;
    bool borderlessSupported = false;
    bool hasCheckedOffset = false;
    double offsetXMm = 0.0;
    double offsetYMm = 0.0;
    PaperType type = PaperType::Plain;
    bool custom = false;

    bool isPhotoPaper() const { return type != PaperType::Plain; }

    bool landscapeForPhoto(const QSize &pixels, bool current) const
    {
        if (pixels.width() == pixels.height() || sheetWidthMm == sheetHeightMm)
            return current;
        return (pixels.width() > pixels.height()) != (sheetWidthMm > sheetHeightMm);
    }

    bool operator==(const PaperSpec &) const = default;
};

enum class CutGuides { None, Print };

enum class BorderlessOverride { Auto, Off, On };

constexpr int kMaxUnusedPhotos = 256;

enum class TextAlign { Left, Center, Right };
enum class TextOutline { Off, On };

struct TextItem {
    QString id;
    QString text;
    QString fontFamily;
    double fontPt = 12.0;
    QRgb color = 0xff000000u;
    TextOutline outline = TextOutline::Off;
    bool bold = false;
    bool italic = false;
    bool underline = false;
    TextAlign align = TextAlign::Center;
    double lineSpacing = 1.0;
    double cx = 0.0;
    double cy = 0.0;
    double angleDeg = 0.0;
    int opacity = 100;
    int z = 0;
    bool operator==(const TextItem &) const = default;
};

constexpr int kMaxTextsPerPage = 64;
constexpr double kMinFontPt = 4.0;
constexpr double kMaxFontPt = 400.0;
constexpr double kMinLineSpacing = 0.8;
constexpr double kMaxLineSpacing = 2.5;
constexpr double kMinTextBlockMm = 2.0;
constexpr int kMinTextZ = -10000;
constexpr int kMaxTextZ = 10000;

TextItem sanitiseText(TextItem text, const QSizeF &sheetMm);

QList<TextItem> sanitiseTexts(const QList<TextItem> &texts, const QSizeF &sheetMm);

struct Page {
    QString id;
    PaperSpec paper;
    bool landscape = false;
    QList<Frame> frames;
    CutGuides cutGuides = CutGuides::None;
    BorderlessOverride borderlessOverride = BorderlessOverride::Auto;
    QList<Slot> slotList;
    SlotStyle slotStyle;
    QString layoutId;
    QList<PhotoSource> unusedPhotos;
    QList<TextItem> texts;

    bool hasLayout() const { return !slotList.isEmpty(); }
    bool operator==(const Page &) const = default;
};

inline bool samePhotoSource(const PhotoSource &a, const PhotoSource &b)
{
    if (a.path != b.path)
        return false;
    return a.sha256.isEmpty() || b.sha256.isEmpty() || a.sha256 == b.sha256;
}

inline bool pageUsesSource(const Page &page, const PhotoSource &source)
{
    for (const Frame &frame : page.frames) {
        if (samePhotoSource(PhotoSource{frame.sourcePath, frame.sourceSha256}, source))
            return true;
    }
    return false;
}

QString cutGuidesKey(CutGuides value);
CutGuides cutGuidesFromKey(const QString &key);
QString borderlessOverrideKey(BorderlessOverride value);
BorderlessOverride borderlessOverrideFromKey(const QString &key);

struct ColorRecipe {
    int version = 1;
    bool autoEnhance = false;
    PhotoTone tone;
    double paperStrength = 0.0;
    bool grayscale = false;
    bool operator==(const ColorRecipe &) const = default;
    QByteArray digest() const;
};

constexpr double kMaxPaperEv = 0.5;

constexpr double kTrialPaperEv = 0.12;

inline ColorRecipe sanitiseRecipe(ColorRecipe recipe)
{
    recipe.tone = sanitiseTone(recipe.tone);
    recipe.paperStrength = std::isfinite(recipe.paperStrength)
                               ? std::clamp(recipe.paperStrength, -kMaxPaperEv, kMaxPaperEv)
                               : 0.0;
    return recipe;
}

struct ProjectPrintOptions {
    QString queueName;
    QString mediaType;
    int copies = 1;
    bool automaticOrientation = false;

    bool operator==(const ProjectPrintOptions &) const = default;
};

struct DocumentSnapshot {
    QList<Page> pages;
    int currentPage = 0;
    ColorRecipe recipe;
    bool fineQuality = true;
    bool draftQuality = false;
    std::optional<ProjectPrintOptions> printOptions;

    bool operator==(const DocumentSnapshot &) const = default;
};

inline QString makeId(const QString &prefix)
{
    return QStringLiteral("%1-%2").arg(prefix, QUuid::createUuid().toString(QUuid::WithoutBraces));
}

const Frame *findFrame(const DocumentSnapshot &snapshot, const QString &frameId,
                       int *pageIndex = nullptr);
Frame *findFrame(DocumentSnapshot &snapshot, const QString &frameId, int *pageIndex = nullptr);
const Page *findPage(const DocumentSnapshot &snapshot, const QString &pageId,
                     int *pageIndex = nullptr);
int pageIndexOf(const DocumentSnapshot &snapshot, const QString &pageId);
QSizeF sheetSizeMm(const Page &page);

PhotoTone effectiveTone(const Frame &frame);

ColorRecipe colorRecipeForFrame(const Frame &frame, ColorRecipe recipe);

}
