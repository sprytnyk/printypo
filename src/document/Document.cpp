#include "Document.h"
#include "TextGeometry.h"

#include <QCryptographicHash>
#include <QDataStream>
#include <QIODevice>
#include <QSet>

namespace pp {

namespace {

void writeDouble(QDataStream &stream, double value)
{
    // Fixed textual precision keeps the digest stable across platforms while
    // still covering the 0.01 mm model precision.
    QString text = QString::number(value, 'f', 6);
    // A negative value that rounds to zero formats as "-0.000000", which is the
    // same number as "0.000000". Normalise the text, not the double: the double
    // check alone misses values such as -1e-9.
    if (text.startsWith(QLatin1Char('-'))) {
        QString digits = text.mid(1);
        digits.remove(QLatin1Char('.'));
        digits.remove(QLatin1Char('0'));
        if (digits.isEmpty())
            text.remove(0, 1);
    }
    stream << text;
}

} // namespace

QByteArray ColorRecipe::digest() const
{
    QByteArray raw;
    QDataStream stream(&raw, QIODevice::WriteOnly);
    // Pinned so a Qt upgrade cannot silently change the stream layout and
    // therefore every cache key and recipe digest. Qt_6_0 is the version the
    // unpinned stream used in 1.0.0, so existing digests stay unchanged.
    stream.setVersion(QDataStream::Qt_6_0);
    stream.setByteOrder(QDataStream::BigEndian);
    stream << qint32(version);
    stream << qint8(autoEnhance ? 1 : 0);
    writeDouble(stream, tone.exposureEv);
    writeDouble(stream, tone.shadowLift);
    writeDouble(stream, tone.highlightCompress);
    writeDouble(stream, paperStrength);
    stream << qint8(grayscale ? 1 : 0);
    return QCryptographicHash::hash(raw, QCryptographicHash::Sha256);
}

const Frame *findFrame(const DocumentSnapshot &snapshot, const QString &frameId, int *pageIndex)
{
    for (int i = 0; i < snapshot.pages.size(); ++i) {
        const Page &page = snapshot.pages.at(i);
        for (const Frame &frame : page.frames) {
            if (frame.id == frameId) {
                if (pageIndex)
                    *pageIndex = i;
                return &frame;
            }
        }
    }
    return nullptr;
}

Frame *findFrame(DocumentSnapshot &snapshot, const QString &frameId, int *pageIndex)
{
    for (int i = 0; i < snapshot.pages.size(); ++i) {
        Page &page = snapshot.pages[i];
        for (Frame &frame : page.frames) {
            if (frame.id == frameId) {
                if (pageIndex)
                    *pageIndex = i;
                return &frame;
            }
        }
    }
    return nullptr;
}

const Page *findPage(const DocumentSnapshot &snapshot, const QString &pageId, int *pageIndex)
{
    for (int i = 0; i < snapshot.pages.size(); ++i) {
        if (snapshot.pages.at(i).id == pageId) {
            if (pageIndex)
                *pageIndex = i;
            return &snapshot.pages.at(i);
        }
    }
    return nullptr;
}

int pageIndexOf(const DocumentSnapshot &snapshot, const QString &pageId)
{
    int index = -1;
    findPage(snapshot, pageId, &index);
    return index;
}

PhotoTone sanitiseTone(const PhotoTone &tone)
{
    PhotoTone sane;
    sane.exposureEv = std::isfinite(tone.exposureEv)
                          ? std::clamp(tone.exposureEv, kMinToneExposureEv, kMaxToneExposureEv)
                          : 0.0;
    sane.shadowLift =
        std::isfinite(tone.shadowLift) ? std::clamp(tone.shadowLift, 0.0, kMaxToneShadowLift) : 0.0;
    sane.highlightCompress =
        std::isfinite(tone.highlightCompress)
            ? std::clamp(tone.highlightCompress, 0.0, kMaxToneHighlightCompress)
            : 0.0;
    return sane;
}

PhotoTone effectiveTone(const Frame &frame)
{
    PhotoTone tone = frame.autoTone ? frame.tone : PhotoTone{};
    // A project file can name any number, so the frame's own tone is sanitised
    // here, at the boundary where it becomes a recipe: an unclamped exposure
    // would drive the frame to solid black or white in the renderer.
    tone = sanitiseTone(tone);
    // The manual offset is clamped on its own, then added: a project file can
    // name any brightness too, and the sum still has to stay in the range the
    // renderer was promised.
    tone.exposureEv += clampBrightnessEv(frame.brightness);
    tone.exposureEv = std::clamp(tone.exposureEv, kMinToneExposureEv, kMaxToneExposureEv);
    return tone;
}

ColorRecipe colorRecipeForFrame(const Frame &frame, ColorRecipe recipe)
{
    recipe.tone = effectiveTone(frame);
    if (frame.paperOverride)
        recipe.paperStrength = frame.paperEv;
    return sanitiseRecipe(recipe);
}

QSizeF pageSizeMm(const Page &page)
{
    return page.landscape ? QSizeF(page.paper.physicalHeightMm, page.paper.physicalWidthMm)
                          : QSizeF(page.paper.physicalWidthMm, page.paper.physicalHeightMm);
}

QString cutGuidesKey(CutGuides value)
{
    switch (value) {
    case CutGuides::Screen:
        return QStringLiteral("screen");
    case CutGuides::Print:
        return QStringLiteral("print");
    case CutGuides::None:
        break;
    }
    return QStringLiteral("none");
}

CutGuides cutGuidesFromKey(const QString &key)
{
    // A strict whitelist: any other spelling, including an empty missing key,
    // is the safe default rather than a guess at what the author meant.
    if (key == QLatin1String("screen"))
        return CutGuides::Screen;
    if (key == QLatin1String("print"))
        return CutGuides::Print;
    return CutGuides::None;
}

QString borderlessOverrideKey(BorderlessOverride value)
{
    switch (value) {
    case BorderlessOverride::Off:
        return QStringLiteral("off");
    case BorderlessOverride::On:
        return QStringLiteral("on");
    case BorderlessOverride::Auto:
        break;
    }
    return QStringLiteral("auto");
}

TextItem sanitiseText(TextItem text, const QSizeF &sheetMm)
{
    // A project file can carry any line ending. The model has exactly one, so
    // the block measurement, the editor and the renderer all split the same way.
    text.text.replace(QLatin1String("\r\n"), QLatin1String("\n"));
    text.text.replace(QLatin1Char('\r'), QLatin1Char('\n'));

    // A non-finite size is corruption, not a direction to saturate towards, so
    // it becomes the default rather than the largest font the model allows.
    text.fontPt =
        std::isfinite(text.fontPt) ? std::clamp(text.fontPt, kMinFontPt, kMaxFontPt) : 12.0;
    text.lineSpacing = std::isfinite(text.lineSpacing)
                           ? std::clamp(text.lineSpacing, kMinLineSpacing, kMaxLineSpacing)
                           : 1.0;

    // The model has no per-colour alpha: transparency is the item's opacity.
    text.color = 0xff000000u | (text.color & 0x00ffffffu);

    switch (text.align) {
    case TextAlign::Left:
    case TextAlign::Center:
    case TextAlign::Right:
        break;
    default:
        text.align = TextAlign::Center;
        break;
    }

    const bool validSheet = sheetMm.width() > 0.0 && sheetMm.height() > 0.0 &&
                            std::isfinite(sheetMm.width()) && std::isfinite(sheetMm.height());
    const double sheetWidth = validSheet ? sheetMm.width() : 2000.0;
    const double sheetHeight = validSheet ? sheetMm.height() : 2000.0;

    // Keep the centre within the sheet so the text can still be selected.
    text.cx = std::isfinite(text.cx) ? std::clamp(text.cx, 0.0, sheetWidth) : sheetWidth / 2.0;
    text.cy = std::isfinite(text.cy) ? std::clamp(text.cy, 0.0, sheetHeight) : sheetHeight / 2.0;

    text.angleDeg = normalizedImageRotationDeg(text.angleDeg);
    text.opacity = std::clamp(text.opacity, 0, 100);
    text.z = std::clamp(text.z, kMinTextZ, kMaxTextZ);

    // A block smaller than kMinTextBlockMm could not be clicked again. The font
    // is raised until it reaches the minimum, which is the only lever the model
    // has: the block size is derived, never stored. The check is cheap in the
    // common case, and the helper is idempotent, so a second repair pass changes
    // nothing.
    if (!text.text.trimmed().isEmpty()) {
        const QRectF block = TextGeometry::textBlockMm(text);
        if (block.isEmpty() || block.width() < kMinTextBlockMm ||
            block.height() < kMinTextBlockMm) {
            text.fontPt = std::max(text.fontPt, TextGeometry::minimumFontPt(text));
        }
    }
    return text;
}

QList<TextItem> sanitiseTexts(const QList<TextItem> &texts, const QSizeF &sheetMm)
{
    QList<TextItem> kept;
    QSet<QString> ids;
    kept.reserve(std::min<int>(texts.size(), kMaxTextsPerPage));
    for (const TextItem &stored : texts) {
        if (kept.size() >= kMaxTextsPerPage)
            break;
        // An empty id gets a fresh one, as the model rule says: a hand-edited or
        // partially written file must not silently lose a caption. A repeated id
        // is still dropped, because two layers cannot share an identity.
        TextItem text = stored;
        if (text.id.isEmpty())
            text.id = makeId(QStringLiteral("text"));
        if (ids.contains(text.id))
            continue;
        // Empty and whitespace-only text is not a layer: it would be invisible
        // and unclickable, and only undo could remove it. Committing an emptied
        // editor therefore deletes the item in the same undo step.
        if (text.text.trimmed().isEmpty())
            continue;
        ids.insert(text.id);
        kept.append(sanitiseText(text, sheetMm));
    }
    return kept;
}

BorderlessOverride borderlessOverrideFromKey(const QString &key)
{
    if (key == QLatin1String("off"))
        return BorderlessOverride::Off;
    if (key == QLatin1String("on"))
        return BorderlessOverride::On;
    return BorderlessOverride::Auto;
}

} // namespace pp
