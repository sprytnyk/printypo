#include "ProjectStore.h"

#include "ImageSource.h"
#include "PaperCatalog.h"
#include "SlotGeometry.h"
#include "SlotLayoutEngine.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLockFile>
#include <QMap>
#include <QPair>
#include <QSaveFile>
#include <QSet>
#include <QStandardPaths>
#include <QTemporaryFile>

#include <algorithm>
#include <cmath>
#include <optional>

namespace pp {

namespace {

const QString kProjectFormat = QStringLiteral("printypo-project");

double clampTrialPaperEv(double ev)
{
    if (!std::isfinite(ev))
        return 0.0;
    return std::clamp(ev, -kTrialPaperEv, kTrialPaperEv);
}

QJsonObject paperToJson(const PaperSpec &paper)
{
    QJsonObject object;
    object.insert(QStringLiteral("name"), paper.name);
    object.insert(QStringLiteral("physicalWidthMm"), paper.sheetWidthMm);
    object.insert(QStringLiteral("physicalHeightMm"), paper.sheetHeightMm);
    object.insert(QStringLiteral("logicalWidthMm"), paper.driverPageWidthMm);
    object.insert(QStringLiteral("logicalHeightMm"), paper.driverPageHeightMm);
    object.insert(QStringLiteral("borderlessSupported"), paper.borderlessSupported);
    object.insert(QStringLiteral("hasCheckedOffset"), paper.hasCheckedOffset);
    object.insert(QStringLiteral("offsetXMm"), paper.offsetXMm);
    object.insert(QStringLiteral("offsetYMm"), paper.offsetYMm);
    object.insert(QStringLiteral("type"), paperTypeKey(paper.type));
    object.insert(QStringLiteral("custom"), paper.custom);
    return object;
}

PaperSpec paperFromJson(const QJsonObject &object)
{
    PaperSpec paper;
    paper.name = object.value(QStringLiteral("name")).toString();
    paper.sheetWidthMm = object.value(QStringLiteral("physicalWidthMm")).toDouble(210.0);
    paper.sheetHeightMm = object.value(QStringLiteral("physicalHeightMm")).toDouble(297.0);
    paper.driverPageWidthMm = object.value(QStringLiteral("logicalWidthMm")).toDouble();
    paper.driverPageHeightMm = object.value(QStringLiteral("logicalHeightMm")).toDouble();
    paper.borderlessSupported = object.value(QStringLiteral("borderlessSupported")).toBool();
    paper.hasCheckedOffset = object.value(QStringLiteral("hasCheckedOffset")).toBool();
    paper.offsetXMm = object.value(QStringLiteral("offsetXMm")).toDouble();
    paper.offsetYMm = object.value(QStringLiteral("offsetYMm")).toDouble();
    const bool legacyPhoto = object.value(QStringLiteral("isPhotoPaper")).toBool();
    paper.type = paperTypeFromKey(object.value(QStringLiteral("type")).toString(), legacyPhoto);
    paper.custom = object.value(QStringLiteral("custom")).toBool();
    return paper;
}

QString lexicalPath(const QString &path)
{
    return QDir::cleanPath(QFileInfo(path).absoluteFilePath());
}

bool isInsideDirectory(const QString &directory, const QString &path)
{
    if (directory.isEmpty() || path.isEmpty())
        return false;
    const QString root = lexicalPath(directory);
    const QString candidate = lexicalPath(path);
    const QString prefix = root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/');
    return candidate.startsWith(prefix);
}

QString resolveProjectSource(const QString &projectDir, const QString &stored)
{
    if (projectDir.isEmpty() || stored.isEmpty() || QDir::isAbsolutePath(stored))
        return QString();

    QString joined = QDir::cleanPath(QDir(projectDir).absoluteFilePath(stored));
    if (!isInsideDirectory(projectDir, joined))
        return QString();

    const QFileInfo info(joined);
    if (info.exists()) {
        const QString canonical = info.canonicalFilePath();
        const QString root = QFileInfo(projectDir).canonicalFilePath();
        if (!canonical.isEmpty() && !root.isEmpty() && !isInsideDirectory(root, canonical))
            return QString();
    }
    return joined;
}

QString canonicalBundleRoot(const QString &portableDir)
{
    const QFileInfo info(portableDir);
    if (!info.exists() || !info.isDir())
        return QString();
    const QString canonical = info.canonicalFilePath();
    const QString parent = QFileInfo(info.absolutePath()).canonicalFilePath();
    if (canonical.isEmpty() || parent.isEmpty())
        return QString();
    const QString expected = QDir::cleanPath(QDir(parent).filePath(info.fileName()));
    return QDir::cleanPath(canonical) == expected ? canonical : QString();
}

QString resolveOriginalSource(const QString &projectDir, const QString &original,
                              const QByteArray &expectedSha256)
{
    if (original.isEmpty())
        return QString();
    if (!QDir::isAbsolutePath(original))
        return resolveProjectSource(projectDir, original);

    QString candidate = QDir::cleanPath(original);
    const QFileInfo info(candidate);
    if (!info.exists() || !info.isFile() || expectedSha256.isEmpty())
        return QString();
    if (fileSha256(candidate) != expectedSha256)
        return QString();
    return candidate;
}

struct ResolvedSource {
    QString path;
    bool blocked = false;
    QString refused;
    QString unresolvedOriginal;
};

ResolvedSource resolveStoredSource(const QString &projectDir, const QJsonObject &object,
                                   const QByteArray &expectedSha256)
{
    const QString stored = object.value(QStringLiteral("source")).toString();
    ResolvedSource resolved;
    QString contained;
    if (!stored.isEmpty()) {
        if (QDir::isAbsolutePath(stored)) {
            resolved.refused = QDir::cleanPath(stored);
            resolved.blocked = true;
        } else if (projectDir.isEmpty()) {
            resolved.blocked = true;
        } else {
            const QString joined = QDir::cleanPath(QDir(projectDir).absoluteFilePath(stored));
            contained = resolveProjectSource(projectDir, stored);
            resolved.blocked = contained.isEmpty();
            if (resolved.blocked)
                resolved.refused = joined;
        }
    }

    if (!contained.isEmpty() && QFileInfo::exists(contained)) {
        resolved.path = contained;
    } else {
        const QString original = object.value(QStringLiteral("original")).toString();
        const QString fallback = resolveOriginalSource(projectDir, original, expectedSha256);
        resolved.path = fallback.isEmpty() ? contained : fallback;
        if (resolved.path.isEmpty() && QDir::isAbsolutePath(original))
            resolved.unresolvedOriginal = original;
    }
    return resolved;
}

struct BundleSources {
    QList<PhotoSource> placed;
    QList<PhotoSource> unused;
};

BundleSources bundleSources(const DocumentSnapshot &document, SaveMode mode, const QString &target)
{
    BundleSources sources;
    if (mode == SaveMode::Recovery)
        return sources;
    const auto needsCopy = [&](const QString &path) {
        if (mode == SaveMode::Portable)
            return true;
        const QFileInfo file(path);
        const QDir dir = file.dir();
        return dir.dirName().endsWith(QLatin1String(".ppj.files"), Qt::CaseInsensitive) &&
               dir != QDir(target) && file.isFile();
    };
    for (const Page &page : document.pages) {
        for (const Frame &frame : page.frames) {
            if (needsCopy(frame.sourcePath))
                sources.placed.append({frame.sourcePath, frame.sourceSha256});
        }
        for (const PhotoSource &photo : page.unusedPhotos) {
            if (needsCopy(photo.path))
                sources.unused.append(photo);
        }
    }
    return sources;
}

QHash<QString, QString> portableFileNames(const BundleSources &sources, const QString &portableDir,
                                          QSet<QString> used)
{
    QHash<QString, QString> names;
    if (portableDir.isEmpty())
        return names;

    QMap<QString, QString> baseBySource;
    QMap<QString, QSet<QString>> sourcesByBase;
    QMap<QString, QSet<QString>> hashesByBase;
    QMap<QString, QString> hashBySource;

    const auto addSource = [&](const QString &path, const QByteArray &sha256) {
        if (path.isEmpty())
            return;
        const QString source = lexicalPath(path);
        if (baseBySource.contains(source))
            return;
        const QFileInfo file(source);
        const QString base = file.fileName();
        if (file.dir().canonicalPath() == portableDir) {
            names.insert(source, base);
            used.insert(base.toLower());
            return;
        }
        const QString hash = QString::fromLatin1(sha256.toHex());
        baseBySource.insert(source, base);
        hashBySource.insert(source, hash);
        sourcesByBase[base].insert(source);
        hashesByBase[base].insert(hash);
    };

    for (const PhotoSource &photo : sources.placed)
        addSource(photo.path, photo.sha256);
    for (const PhotoSource &photo : sources.unused)
        addSource(photo.path, photo.sha256);

    QSet<QString> pending;

    for (auto it = sourcesByBase.cbegin(); it != sourcesByBase.cend(); ++it) {
        const QString &base = it.key();
        const QSet<QString> hashes = hashesByBase.value(base);
        const bool sameContent =
            it.value().size() > 1 && !hashes.contains(QString()) && hashes.size() == 1;
        const QString folded = base.toLower();
        if ((it.value().size() <= 1 || sameContent) && !used.contains(folded)) {
            used.insert(folded);
            for (const QString &source : it.value())
                names.insert(source, base);
            continue;
        }
        for (const QString &source : it.value())
            pending.insert(source);
    }

    QHash<QString, int> anonymousNext;
    for (auto it = baseBySource.cbegin(); it != baseBySource.cend(); ++it) {
        if (!pending.contains(it.key()))
            continue;
        const QString &base = it.value();
        const QFileInfo info(it.key());
        QString stem = info.completeBaseName();
        if (stem.isEmpty())
            stem = base;
        const QString suffix = info.suffix();
        const QString hash = hashBySource.value(it.key());
        const auto withSuffix = [&suffix](const QString &core) {
            return suffix.isEmpty() ? core : core + QLatin1Char('.') + suffix;
        };

        QString name;
        if (hash.isEmpty()) {
            int &next = anonymousNext[stem];
            do {
                name = withSuffix(QStringLiteral("%1-%2").arg(stem).arg(next++));
            } while (!name.isEmpty() && used.contains(name.toLower()));
        } else {
            const QString hashed = QStringLiteral("%1-%2").arg(stem, hash.left(8));
            name = withSuffix(hashed);
            for (int bump = 2; !name.isEmpty() && used.contains(name.toLower()); ++bump)
                name = withSuffix(QStringLiteral("%1-%2").arg(hashed).arg(bump));
        }
        used.insert(name.toLower());
        names.insert(it.key(), name);
    }
    return names;
}

constexpr double kLegacyMaxBorderMm = 20.0;

SlotStyle migrateLegacyMat(SlotStyle style, double borderMm, const QSizeF &sheetMm)
{
    if (!(borderMm > 0.0) || !std::isfinite(borderMm))
        return style;
    const double border = std::clamp(borderMm, 0.0, kLegacyMaxBorderMm);
    const double marginBase = SlotGeometry::effectiveMarginMm(style, sheetMm);
    const double gutterBase = SlotGeometry::effectiveGutterMm(style, sheetMm);
    style.marginMm = std::clamp(marginBase + border, 0.0, SlotGeometry::kMaxMarginMm);
    style.gutterMm = std::clamp(gutterBase + 2.0 * border, 0.0, SlotGeometry::kMaxGutterMm);
    return style;
}

QJsonObject slotStyleToJson(const SlotStyle &stored)
{
    const SlotStyle style = SlotGeometry::sanitiseStyle(stored);
    QJsonObject object;
    if (style.marginMm)
        object.insert(QStringLiteral("marginMm"), *style.marginMm);
    if (style.gutterMm)
        object.insert(QStringLiteral("gutterMm"), *style.gutterMm);
    return object;
}

struct ParsedLayout {
    QList<Slot> slotList;
    SlotStyle style;
    QString layoutId;
};

ParsedLayout layoutFromJson(const QJsonValue &value, const QSizeF &sheetMm)
{
    ParsedLayout parsed;
    if (!value.isObject())
        return parsed;
    const QJsonObject object = value.toObject();

    QList<Slot> slotValues;
    QSet<QString> ids;
    const QJsonValue slotsValue = object.value(QStringLiteral("slots"));
    if (slotsValue.isArray()) {
        for (const QJsonValue slotValue : slotsValue.toArray()) {
            if (!slotValue.isObject())
                continue;
            const QJsonObject slotObject = slotValue.toObject();
            Slot slot;
            slot.id = slotObject.value(QStringLiteral("id")).toString();
            if (slot.id.isEmpty() || ids.contains(slot.id))
                continue;
            const QJsonArray unit = slotObject.value(QStringLiteral("unit")).toArray();
            if (unit.size() != 4)
                continue;
            bool numbers = true;
            for (int i = 0; i < 4; ++i) {
                if (!unit.at(i).isDouble())
                    numbers = false;
            }
            if (!numbers)
                continue;
            slot.unitRect = QRectF(unit.at(0).toDouble(), unit.at(1).toDouble(),
                                   unit.at(2).toDouble(), unit.at(3).toDouble());
            if (!SlotGeometry::sanitiseUnitRect(&slot.unitRect))
                continue;
            ids.insert(slot.id);
            slotValues.append(slot);
        }
    }
    if (slotValues.isEmpty())
        return parsed;

    parsed.slotList = slotValues;
    parsed.layoutId = object.value(QStringLiteral("template")).toString();
    const QJsonValue styleValue = object.value(QStringLiteral("style"));
    if (styleValue.isObject()) {
        const QJsonObject styleObject = styleValue.toObject();
        SlotStyle style;
        const QJsonValue marginValue = styleObject.value(QStringLiteral("marginMm"));
        if (marginValue.isDouble())
            style.marginMm = marginValue.toDouble();
        const QJsonValue gutterValue = styleObject.value(QStringLiteral("gutterMm"));
        if (gutterValue.isDouble())
            style.gutterMm = gutterValue.toDouble();
        const double borderMm = styleObject.value(QStringLiteral("borderMm")).toDouble(0.0);
        parsed.style = SlotGeometry::sanitiseStyle(migrateLegacyMat(style, borderMm, sheetMm));
    }
    return parsed;
}

QHash<QString, QString> bundlePaths(const QString &directory, QHash<QString, QString> names)
{
    const QDir bundle(directory);
    for (QString &name : names)
        name = bundle.filePath(name);
    return names;
}

QJsonObject photoSourceToJson(const PhotoSource &source, const QDir &projectDir, bool portable,
                              const QHash<QString, QString> &copies)
{
    QJsonObject object;
    const QString target = copies.value(lexicalPath(source.path));
    if (!target.isEmpty()) {
        object.insert(QStringLiteral("source"), projectDir.relativeFilePath(target));
    } else if (portable || source.path.isEmpty()) {
        object.insert(QStringLiteral("source"), QString());
    } else {
        const QString relative = projectDir.relativeFilePath(source.path);
        object.insert(QStringLiteral("source"), relative.isEmpty() ? source.path : relative);
        object.insert(QStringLiteral("original"), source.path);
    }
    object.insert(QStringLiteral("sha256"), QString::fromLatin1(source.sha256.toHex()));
    return object;
}

QJsonObject frameToJson(const Frame &frame, const QDir &projectDir, bool portable,
                        const QHash<QString, QString> &copies)
{
    QJsonObject object =
        photoSourceToJson({frame.sourcePath, frame.sourceSha256}, projectDir, portable, copies);
    if (!portable && frame.sourcePath.isEmpty() && !frame.unresolvedOriginal.isEmpty())
        object.insert(QStringLiteral("original"), frame.unresolvedOriginal);
    object.insert(QStringLiteral("id"), frame.id);
    object.insert(QStringLiteral("cx"), frame.cx);
    object.insert(QStringLiteral("cy"), frame.cy);
    object.insert(QStringLiteral("width"), frame.width);
    object.insert(QStringLiteral("height"), frame.height);
    object.insert(QStringLiteral("angleDeg"), frame.angleDeg);
    object.insert(QStringLiteral("imageRotationDeg"), frame.imageRotationDeg);
    object.insert(QStringLiteral("zoom"), frame.zoom);
    object.insert(QStringLiteral("cropCenter"),
                  QJsonArray{frame.cropCenter.x(), frame.cropCenter.y()});
    object.insert(QStringLiteral("fit"), fitModeName(frame.fit));
    if (frame.pageMarginMm)
        object.insert(QStringLiteral("pageMarginMm"), *frame.pageMarginMm);
    object.insert(QStringLiteral("autoPlaced"), frame.autoPlaced);
    if (!frame.slotId.isEmpty())
        object.insert(QStringLiteral("slotId"), frame.slotId);
    object.insert(QStringLiteral("autoTone"), frame.autoTone);
    object.insert(QStringLiteral("brightness"), frame.brightness);
    object.insert(QStringLiteral("label"), frame.label);
    object.insert(QStringLiteral("paperOverride"), frame.paperOverride);
    object.insert(QStringLiteral("paperEv"), frame.paperEv);
    object.insert(QStringLiteral("tone"),
                  QJsonObject{{QStringLiteral("exposureEv"), frame.tone.exposureEv},
                              {QStringLiteral("shadowLift"), frame.tone.shadowLift},
                              {QStringLiteral("highlightCompress"), frame.tone.highlightCompress}});
    return object;
}

Frame frameFromJson(const QJsonObject &object)
{
    Frame frame;
    frame.id = object.value(QStringLiteral("id")).toString();
    frame.sourceSha256 =
        QByteArray::fromHex(object.value(QStringLiteral("sha256")).toString().toLatin1());
    frame.cx = object.value(QStringLiteral("cx")).toDouble();
    frame.cy = object.value(QStringLiteral("cy")).toDouble();
    frame.width = object.value(QStringLiteral("width")).toDouble();
    frame.height = object.value(QStringLiteral("height")).toDouble();
    frame.angleDeg = object.value(QStringLiteral("angleDeg")).toDouble();
    const double storedRotation = object.value(QStringLiteral("imageRotationDeg")).toDouble();
    frame.imageRotationDeg =
        std::isfinite(storedRotation)
            ? std::clamp(storedRotation, kMinImageRotationDeg, kMaxImageRotationDeg)
            : 0.0;
    const double storedZoom = object.value(QStringLiteral("zoom")).toDouble(1.0);
    frame.zoom =
        std::isfinite(storedZoom) ? std::clamp(storedZoom, kMinFrameZoom, kMaxFrameZoom) : 1.0;
    const QJsonArray crop = object.value(QStringLiteral("cropCenter")).toArray();
    if (crop.size() == 2)
        frame.cropCenter = QPointF(crop.at(0).toDouble(), crop.at(1).toDouble());
    const QString fit = object.value(QStringLiteral("fit")).toString();
    if (fit == QLatin1String("fill"))
        frame.fit = FitMode::Fill;
    else if (fit == QLatin1String("crop"))
        frame.fit = FitMode::Crop;
    const double pageMarginMm = object.value(QStringLiteral("pageMarginMm")).toDouble(-1.0);
    if (std::isfinite(pageMarginMm) && pageMarginMm >= 0.0)
        frame.pageMarginMm = pageMarginMm;
    frame.autoPlaced = object.value(QStringLiteral("autoPlaced")).toBool(true);
    frame.slotId = object.value(QStringLiteral("slotId")).toString();
    frame.autoTone = object.value(QStringLiteral("autoTone")).toBool(true);
    frame.brightness = clampBrightnessEv(object.value(QStringLiteral("brightness")).toDouble());
    frame.label = object.value(QStringLiteral("label")).toString();
    frame.paperOverride = object.value(QStringLiteral("paperOverride")).toBool(false);
    frame.paperEv = clampTrialPaperEv(object.value(QStringLiteral("paperEv")).toDouble());
    const QJsonObject tone = object.value(QStringLiteral("tone")).toObject();
    frame.tone.exposureEv = tone.value(QStringLiteral("exposureEv")).toDouble();
    frame.tone.shadowLift = tone.value(QStringLiteral("shadowLift")).toDouble();
    frame.tone.highlightCompress = tone.value(QStringLiteral("highlightCompress")).toDouble();
    return frame;
}

std::optional<PhotoSource> unusedSourceFromJson(const QJsonObject &object,
                                                const QString &projectDir)
{
    PhotoSource source;
    source.sha256 =
        QByteArray::fromHex(object.value(QStringLiteral("sha256")).toString().toLatin1());
    const ResolvedSource resolved = resolveStoredSource(projectDir, object, source.sha256);
    if (resolved.path.isEmpty()) {
        const QString stored = object.value(QStringLiteral("source")).toString();
        if (stored.isEmpty() || QDir::isAbsolutePath(stored) || projectDir.isEmpty())
            return std::nullopt;
        source.path = QDir::cleanPath(QDir(projectDir).absoluteFilePath(stored));
        return source;
    }
    source.path = resolved.path;
    return source;
}

QString colourKey(QRgb colour)
{
    return QStringLiteral("#%1").arg(
        QString::number(colour & 0x00ffffffu, 16).rightJustified(6, QLatin1Char('0')));
}

QString textAlignKey(TextAlign align)
{
    switch (align) {
    case TextAlign::Left:
        return QStringLiteral("left");
    case TextAlign::Right:
        return QStringLiteral("right");
    case TextAlign::Center:
        break;
    }
    return QStringLiteral("center");
}

TextAlign textAlignFromKey(const QString &key)
{
    if (key == QLatin1String("left"))
        return TextAlign::Left;
    if (key == QLatin1String("right"))
        return TextAlign::Right;
    return TextAlign::Center;
}

QJsonObject textToJson(const TextItem &text)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), text.id);
    object.insert(QStringLiteral("text"), text.text);
    object.insert(QStringLiteral("font"), text.fontFamily);
    object.insert(QStringLiteral("fontPt"), text.fontPt);
    object.insert(QStringLiteral("color"), colourKey(text.color));
    object.insert(QStringLiteral("outline"),
                  text.outline == TextOutline::On ? QStringLiteral("on") : QStringLiteral("off"));
    object.insert(QStringLiteral("bold"), text.bold);
    object.insert(QStringLiteral("italic"), text.italic);
    object.insert(QStringLiteral("underline"), text.underline);
    object.insert(QStringLiteral("align"), textAlignKey(text.align));
    object.insert(QStringLiteral("lineSpacing"), text.lineSpacing);
    object.insert(QStringLiteral("cx"), text.cx);
    object.insert(QStringLiteral("cy"), text.cy);
    object.insert(QStringLiteral("angleDeg"), text.angleDeg);
    object.insert(QStringLiteral("opacity"), text.opacity);
    object.insert(QStringLiteral("z"), text.z);
    return object;
}

TextItem textFromJson(const QJsonObject &object)
{
    TextItem text;
    text.id = object.value(QStringLiteral("id")).toString();
    text.text = object.value(QStringLiteral("text")).toString();
    text.fontFamily = object.value(QStringLiteral("font")).toString();
    text.fontPt = object.value(QStringLiteral("fontPt")).toDouble(12.0);
    const QColor parsedColour(object.value(QStringLiteral("color")).toString());
    text.color =
        parsedColour.isValid() ? (0xff000000u | (parsedColour.rgb() & 0x00ffffffu)) : 0xff000000u;
    if (object.value(QStringLiteral("outline")).toString() == QLatin1String("on"))
        text.outline = TextOutline::On;
    text.bold = object.value(QStringLiteral("bold")).toBool();
    text.italic = object.value(QStringLiteral("italic")).toBool();
    text.underline = object.value(QStringLiteral("underline")).toBool();
    text.align = textAlignFromKey(object.value(QStringLiteral("align")).toString());
    text.lineSpacing = object.value(QStringLiteral("lineSpacing")).toDouble(1.0);
    text.cx = object.value(QStringLiteral("cx")).toDouble();
    text.cy = object.value(QStringLiteral("cy")).toDouble();
    text.angleDeg = object.value(QStringLiteral("angleDeg")).toDouble();
    text.opacity = object.value(QStringLiteral("opacity")).toInt(100);
    text.z = object.value(QStringLiteral("z")).toInt(0);
    return text;
}

QJsonObject recipeToJson(const ColorRecipe &recipe)
{
    QJsonObject tone;
    tone.insert(QStringLiteral("exposureEv"), recipe.tone.exposureEv);
    tone.insert(QStringLiteral("shadowLift"), recipe.tone.shadowLift);
    tone.insert(QStringLiteral("highlightCompress"), recipe.tone.highlightCompress);
    QJsonObject object;
    object.insert(QStringLiteral("version"), recipe.version);
    object.insert(QStringLiteral("autoEnhance"), recipe.autoEnhance);
    object.insert(QStringLiteral("tone"), tone);
    object.insert(QStringLiteral("paperStrength"), recipe.paperStrength);
    object.insert(QStringLiteral("grayscale"), recipe.grayscale);
    return object;
}

ColorRecipe recipeFromJson(const QJsonObject &object)
{
    ColorRecipe recipe;
    recipe.version = object.value(QStringLiteral("version")).toInt(1);
    recipe.autoEnhance = object.value(QStringLiteral("autoEnhance")).toBool();
    const QJsonObject tone = object.value(QStringLiteral("tone")).toObject();
    recipe.tone.exposureEv = tone.value(QStringLiteral("exposureEv")).toDouble();
    recipe.tone.shadowLift = tone.value(QStringLiteral("shadowLift")).toDouble();
    recipe.tone.highlightCompress = tone.value(QStringLiteral("highlightCompress")).toDouble();
    recipe.paperStrength = object.value(QStringLiteral("paperStrength")).toDouble();
    recipe.grayscale = object.value(QStringLiteral("grayscale")).toBool();
    return sanitiseRecipe(recipe);
}

Result<LoadedProject> parseDocument(const QByteArray &json, const QString &path)
{
    QJsonParseError parseError;
    const QJsonDocument jsonDocument = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !jsonDocument.isObject())
        return error(
            QStringLiteral("project-corrupt"),
            QCoreApplication::translate("Printypo", "We cannot open this project right now."));

    const QJsonObject root = jsonDocument.object();
    if (root.value(QStringLiteral("format")).toString() != kProjectFormat)
        return error(
            QStringLiteral("project-format"),
            QCoreApplication::translate("Printypo", "We cannot open this project right now."));
    const int version = root.value(QStringLiteral("version")).toInt(-1);
    if (version < 1 || version > ProjectStore::kFormatVersion) {
        return error(QStringLiteral("project-version"),
                     QCoreApplication::translate("Printypo",
                                                 "A newer version of the app made this project."));
    }

    const QString projectDir = path.isEmpty() ? QString() : QFileInfo(path).absolutePath();
    LoadedProject parsed;
    parsed.path = path;
    parsed.document.recipe = recipeFromJson(root.value(QStringLiteral("recipe")).toObject());
    parsed.document.currentPage = root.value(QStringLiteral("currentPage")).toInt(0);
    parsed.document.fineQuality = root.value(QStringLiteral("fineQuality")).toBool(true);
    parsed.document.draftQuality = root.value(QStringLiteral("draftQuality")).toBool(false);
    if (parsed.document.draftQuality)
        parsed.document.fineQuality = false;
    if (root.value(QStringLiteral("printOptions")).isObject()) {
        const auto options = root.value(QStringLiteral("printOptions")).toObject();
        parsed.document.printOptions =
            ProjectPrintOptions{options.value(QStringLiteral("queue")).toString(),
                                options.value(QStringLiteral("media")).toString(),
                                std::clamp(options.value(QStringLiteral("copies")).toInt(1), 1, 99),
                                options.value(QStringLiteral("automaticOrientation")).toBool()};
    }

    for (const QJsonValue pageValue : root.value(QStringLiteral("pages")).toArray()) {
        const QJsonObject pageObject = pageValue.toObject();
        Page page;
        page.id = pageObject.value(QStringLiteral("id")).toString();
        page.paper = paperFromJson(pageObject.value(QStringLiteral("paper")).toObject());
        page.landscape = pageObject.value(QStringLiteral("landscape")).toBool();
        page.cutGuides = cutGuidesFromKey(pageObject.value(QStringLiteral("cutGuides")).toString());
        page.borderlessOverride = borderlessOverrideFromKey(
            pageObject.value(QStringLiteral("borderlessOverride")).toString());
        const ParsedLayout layout =
            layoutFromJson(pageObject.value(QStringLiteral("layout")), sheetSizeMm(page));
        page.slotList = layout.slotList;
        page.slotStyle = layout.style;
        page.layoutId = layout.layoutId;
        const QJsonValue textsValue = pageObject.value(QStringLiteral("texts"));
        if (textsValue.isArray()) {
            for (const QJsonValue textValue : textsValue.toArray()) {
                if (page.texts.size() >= kMaxTextsPerPage)
                    break;
                if (!textValue.isObject())
                    continue;
                page.texts.append(textFromJson(textValue.toObject()));
            }
        }
        const QJsonValue unusedValue = pageObject.value(QStringLiteral("unused"));
        if (unusedValue.isArray()) {
            for (const QJsonValue sourceValue : unusedValue.toArray()) {
                if (page.unusedPhotos.size() >= kMaxUnusedPhotos)
                    break;
                if (!sourceValue.isObject())
                    continue;
                if (const std::optional<PhotoSource> source =
                        unusedSourceFromJson(sourceValue.toObject(), projectDir)) {
                    page.unusedPhotos.append(*source);
                }
            }
        }
        for (const QJsonValue frameValue : pageObject.value(QStringLiteral("frames")).toArray()) {
            const QJsonObject frameObject = frameValue.toObject();
            Frame frame = frameFromJson(frameObject);
            const ResolvedSource resolved =
                resolveStoredSource(projectDir, frameObject, frame.sourceSha256);
            frame.sourcePath = resolved.path;
            frame.unresolvedOriginal = resolved.unresolvedOriginal;

            SourceIssue issue;
            issue.frameId = frame.id;
            issue.path = frame.sourcePath;
            issue.refusedPath =
                resolved.refused.isEmpty() ? frame.unresolvedOriginal : resolved.refused;
            issue.expectedSha256 = frame.sourceSha256;
            if (!frame.sourcePath.isEmpty() && QFileInfo::exists(frame.sourcePath)) {
                const QByteArray current = fileSha256(frame.sourcePath);
                if (!issue.expectedSha256.isEmpty() && current != issue.expectedSha256) {
                    issue.changed = true;
                    parsed.issues.append(issue);
                }
            } else {
                issue.missing = true;
                issue.blocked = resolved.blocked;
                parsed.issues.append(issue);
            }
            page.frames.append(frame);
        }
        parsed.document.pages.append(page);
    }

    if (parsed.document.pages.isEmpty()) {
        return error(
            QStringLiteral("project-empty"),
            QCoreApplication::translate("Printypo", "We cannot open this project right now."));
    }
    parsed.document.currentPage =
        std::clamp(parsed.document.currentPage, 0, int(parsed.document.pages.size()) - 1);
    auto repaired = SlotLayoutEngine::repair(parsed.document);
    if (!repaired)
        return repaired.error();
    parsed.document = repaired.value();
    return parsed;
}

struct PortableChanges {
    QList<QString> added;
    QList<QPair<QString, QString>> replaced;

    Result<void> backUp(const QString &target);
};

QString unusedBackupPath(const QString &directory)
{
    QTemporaryFile probe(QDir(directory).filePath(QStringLiteral(".ppj-previous-XXXXXX")));
    if (!probe.open())
        return QString();
    const QString path = probe.fileName();
    return probe.remove() ? path : QString();
}

Result<void> PortableChanges::backUp(const QString &target)
{
    const QString backup = unusedBackupPath(QFileInfo(target).absolutePath());
    if (backup.isEmpty() || !QFile::rename(target, backup)) {
        return error(
            QStringLiteral("portable-write"),
            QCoreApplication::translate("Printypo", "The photo could not be put into the copy."));
    }
    replaced.append(qMakePair(backup, target));
    return Result<void>();
}

QList<QJsonObject> storedPhotos(const QFileInfo &projectFile)
{
    QFile previous(projectFile.absoluteFilePath());
    if (!projectFile.isFile() || !previous.open(QIODevice::ReadOnly))
        return {};
    const auto root = QJsonDocument::fromJson(previous.readAll()).object();
    if (root.value(QStringLiteral("format")).toString() != kProjectFormat)
        return {};

    QList<QJsonObject> photos;
    for (const auto &page : root.value(QStringLiteral("pages")).toArray()) {
        const auto object = page.toObject();
        for (const auto &key : {QStringLiteral("frames"), QStringLiteral("unused")}) {
            for (const auto &entry : object.value(key).toArray())
                photos.append(entry.toObject());
        }
    }
    return photos;
}

QHash<QString, QByteArray> previousPortablePhotos(const QFileInfo &projectFile)
{
    QHash<QString, QByteArray> photos;
    const QString prefix = projectFile.fileName() + QStringLiteral(".files/");
    for (const auto &photo : storedPhotos(projectFile)) {
        const QString path = photo.value(QStringLiteral("source")).toString();
        const QString name = QFileInfo(path).fileName();
        const auto hash = photo.value(QStringLiteral("sha256")).toString().toLatin1();
        if (!photo.contains(QStringLiteral("original")) && path == prefix + name && !hash.isEmpty())
            photos.insert(name, hash);
    }
    return photos;
}

Result<void> copyPortableSources(const BundleSources &sources, const QString &portableDir,
                                 const QFileInfo &projectFile, const QHash<QString, QString> &names,
                                 PortableChanges *changes)
{
    const QString projectPath = lexicalPath(projectFile.absoluteFilePath());
    const auto hashMismatch = [] {
        return error(
            QStringLiteral("portable-hash"),
            QCoreApplication::translate("Printypo", "The photo copy does not match the original."));
    };

    QHash<QString, QByteArray> requiredHashes;
    for (const PhotoSource &photo : sources.placed) {
        if (photo.sha256.isEmpty())
            continue;
        auto &expected = requiredHashes[lexicalPath(photo.path)];
        if (!expected.isEmpty() && expected != photo.sha256)
            return hashMismatch();
        expected = photo.sha256;
    }

    QSet<QString> handled;
    const auto copySource = [&](const QString &path, const QByteArray &unusedHash,
                                bool required) -> Result<void> {
        if (path.isEmpty()) {
            if (!required)
                return Result<void>();
            return error(QStringLiteral("source-missing"),
                         QCoreApplication::translate("Printypo", "We cannot find this photo."));
        }
        const QString source = lexicalPath(path);
        if (handled.contains(source))
            return Result<void>();
        handled.insert(source);
        const QByteArray sha256 = required ? requiredHashes.value(source) : unusedHash;

        const QFileInfo info(source);
        if (!info.exists() || !info.isFile()) {
            if (!required)
                return Result<void>();
            return error(QStringLiteral("source-missing"),
                         QCoreApplication::translate("Printypo", "We cannot find this photo."));
        }
        if (source == projectPath) {
            return error(QStringLiteral("portable-source"),
                         QCoreApplication::translate(
                             "Printypo", "The project file cannot be copied in with the photos."));
        }

        const QString name = names.value(source);
        const QString target = QDir::cleanPath(QDir(portableDir).filePath(name));
        if (name.isEmpty() || !isInsideDirectory(portableDir, target) || target == projectPath) {
            return error(QStringLiteral("portable-path"),
                         QCoreApplication::translate("Printypo",
                                                     "The photo could not be put into the copy."));
        }

        if (source == target)
            return Result<void>();

        if (QFileInfo::exists(target)) {
            if (fileSha256(target) == sha256)
                return Result<void>();
            const auto saved = changes->backUp(target);
            if (!saved)
                return saved;
        }
        if (!QFile::copy(source, target)) {
            return error(QStringLiteral("portable-copy"),
                         QCoreApplication::translate("Printypo",
                                                     "The photo could not be put into the copy."));
        }
        changes->added.append(target);
        if (required && !sha256.isEmpty() && fileSha256(target) != sha256)
            return hashMismatch();
        return Result<void>();
    };

    for (const PhotoSource &photo : sources.placed) {
        const auto copied = copySource(photo.path, {}, true);
        if (!copied)
            return copied;
    }
    for (const PhotoSource &photo : sources.unused) {
        const auto copied = copySource(photo.path, photo.sha256, false);
        if (!copied)
            return copied;
    }

    return {};
}

Result<void> removeObsoletePhotos(const QString &portableDir, const QFileInfo &projectFile,
                                  const QHash<QString, QString> &names,
                                  const QSet<QString> &retained, PortableChanges *changes)
{
    auto obsolete = previousPortablePhotos(projectFile);
    for (const QString &name : names)
        obsolete.remove(name);
    for (auto it = obsolete.cbegin(); it != obsolete.cend(); ++it) {
        if (retained.contains(it.key().toLower()))
            continue;
        const QFileInfo file(QDir(portableDir), it.key());
        if (file.isSymLink() || !file.isFile() || fileSha256(file.filePath()).toHex() != it.value())
            continue;
        const auto saved = changes->backUp(file.filePath());
        if (!saved)
            return saved;
    }
    return Result<void>();
}

QByteArray serializeProject(const DocumentSnapshot &document, const QDir &projectDir, bool portable,
                            const QHash<QString, QString> &copies)
{
    QJsonObject root;
    root.insert(QStringLiteral("format"), kProjectFormat);
    const bool needsVersion2 =
        std::any_of(document.pages.cbegin(), document.pages.cend(),
                    [](const Page &page) { return page.slotList.size() > 12; });
    root.insert(QStringLiteral("version"), needsVersion2 ? 2 : 1);
    root.insert(QStringLiteral("recipe"), recipeToJson(document.recipe));
    root.insert(QStringLiteral("currentPage"), document.currentPage);
    root.insert(QStringLiteral("fineQuality"), document.fineQuality);
    root.insert(QStringLiteral("draftQuality"), document.draftQuality);
    if (document.printOptions) {
        const auto &options = *document.printOptions;
        root.insert(
            QStringLiteral("printOptions"),
            QJsonObject{{QStringLiteral("queue"), options.queueName},
                        {QStringLiteral("media"), options.mediaType},
                        {QStringLiteral("copies"), options.copies},
                        {QStringLiteral("automaticOrientation"), options.automaticOrientation}});
    }

    QJsonArray pages;
    for (const Page &page : document.pages) {
        QJsonObject pageObject;
        pageObject.insert(QStringLiteral("id"), page.id);
        pageObject.insert(QStringLiteral("paper"), paperToJson(page.paper));
        pageObject.insert(QStringLiteral("landscape"), page.landscape);
        if (page.cutGuides != CutGuides::None)
            pageObject.insert(QStringLiteral("cutGuides"), cutGuidesKey(page.cutGuides));
        if (page.borderlessOverride != BorderlessOverride::Auto) {
            pageObject.insert(QStringLiteral("borderlessOverride"),
                              borderlessOverrideKey(page.borderlessOverride));
        }
        if (page.hasLayout()) {
            QJsonObject layout;
            if (!page.layoutId.isEmpty())
                layout.insert(QStringLiteral("template"), page.layoutId);
            if (!(page.slotStyle == SlotStyle{}))
                layout.insert(QStringLiteral("style"), slotStyleToJson(page.slotStyle));
            QJsonArray slotArray;
            for (const Slot &slot : page.slotList) {
                slotArray.append(
                    QJsonObject{{QStringLiteral("id"), slot.id},
                                {QStringLiteral("unit"),
                                 QJsonArray{slot.unitRect.x(), slot.unitRect.y(),
                                            slot.unitRect.width(), slot.unitRect.height()}}});
            }
            layout.insert(QStringLiteral("slots"), slotArray);
            pageObject.insert(QStringLiteral("layout"), layout);
        }
        if (!page.texts.isEmpty()) {
            QJsonArray textArray;
            for (const TextItem &text : page.texts)
                textArray.append(textToJson(text));
            pageObject.insert(QStringLiteral("texts"), textArray);
        }
        if (!page.unusedPhotos.isEmpty()) {
            QJsonArray unusedArray;
            for (const PhotoSource &source : page.unusedPhotos)
                unusedArray.append(photoSourceToJson(source, projectDir, portable, copies));
            pageObject.insert(QStringLiteral("unused"), unusedArray);
        }
        QJsonArray frames;
        for (const Frame &frame : page.frames)
            frames.append(frameToJson(frame, projectDir, portable, copies));
        pageObject.insert(QStringLiteral("frames"), frames);
        pages.append(pageObject);
    }
    root.insert(QStringLiteral("pages"), pages);
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

}

std::shared_ptr<ProjectRepository> createProjectRepository()
{
    return std::make_shared<ProjectStore>();
}

Result<std::shared_ptr<QLockFile>> ProjectStore::lock(const QString &path, ProjectAccess access)
{
    const QFileInfo file(path);
    QString key = file.canonicalFilePath();
    if (key.isEmpty()) {
        const QString parent = file.dir().canonicalPath();
        key = parent.isEmpty() ? file.absoluteFilePath() : QDir(parent).filePath(file.fileName());
    }
#ifdef Q_OS_WIN
    key = key.toCaseFolded();
#endif
    const auto name = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex();
    const QDir data(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    const QDir locks(data.filePath(QStringLiteral("project-locks")));
    auto lock = std::make_shared<QLockFile>(locks.filePath(QString::fromLatin1(name)));
    lock->setStaleLockTime(0);
    if (locks.mkpath(QStringLiteral(".")) && lock->tryLock())
        return lock;

    if (lock->error() == QLockFile::LockFailedError) {
        return error(
            "project-locked",
            access == ProjectAccess::Open
                ? QCoreApplication::translate("Printypo", "This project is open in another window.")
                : QCoreApplication::translate(
                      "Printypo",
                      "This project is open in another window. Choose a different name."));
    }
    return error(
        "project-lock",
        access == ProjectAccess::Open
            ? QCoreApplication::translate("Printypo", "We cannot open this project right now.")
            : QCoreApplication::translate("Printypo", "The project could not be saved."));
}

QSet<QString> ProjectStore::originalPhotoPaths(const QString &path) const
{
    QSet<QString> paths;
    for (const auto &photo : storedPhotos(QFileInfo(path))) {
        const QString original = photo.value(QStringLiteral("original")).toString();
        if (QDir::isAbsolutePath(original))
            paths.insert(original);
    }
    return paths;
}

QByteArray ProjectStore::serialize(const DocumentSnapshot &document, const QDir &projectDir,
                                   const QString &portableDir)
{
    if (portableDir.isEmpty())
        return serializeProject(document, projectDir, false, {});
    const auto sources = bundleSources(document, SaveMode::Portable, portableDir);
    const auto copies = bundlePaths(portableDir, portableFileNames(sources, portableDir, {}));
    return serializeProject(document, projectDir, true, copies);
}

Result<DocumentSnapshot> ProjectStore::deserialize(const QByteArray &json)
{
    auto document = parseDocument(json, QString());
    if (!document)
        return document.error();
    return std::move(document.value().document);
}

Result<QHash<QString, QString>> ProjectStore::save(const QString &path,
                                                   const DocumentSnapshot &document, SaveMode mode,
                                                   const QSet<QString> &retainedPaths)
{
    if (document.pages.isEmpty()) {
        return error(QStringLiteral("project-empty"),
                     QCoreApplication::translate("Printypo", "There is nothing to save."));
    }
    if (path.isEmpty() || QFileInfo(path).fileName().isEmpty()) {
        return error(QStringLiteral("project-path"),
                     QCoreApplication::translate("Printypo", "The project could not be saved."));
    }

    const QFileInfo info(path);
    const QDir projectDir(info.absolutePath());
    if (!projectDir.exists() && !QDir().mkpath(projectDir.absolutePath())) {
        return error(QStringLiteral("project-dir"),
                     QCoreApplication::translate("Printypo", "The directory cannot be created."));
    }

    const QString portableDir = info.absoluteFilePath() + QStringLiteral(".files");
    QHash<QString, QString> names;
    bool createdPortableDir = false;
    PortableChanges changes;
    auto rollback = [&] {
        for (const QString &file : changes.added)
            QFile::remove(file);
        for (const auto &entry : changes.replaced) {
            QFile::remove(entry.second);
            QFile::rename(entry.first, entry.second);
        }
        if (createdPortableDir) {
            QDir dir(portableDir);
            if (dir.exists() && dir.isEmpty())
                QDir().rmdir(portableDir);
        }
    };
    auto discardBackups = [&] {
        for (const auto &entry : changes.replaced)
            QFile::remove(entry.first);
    };

    const auto sources = bundleSources(document, mode, portableDir);
    if (mode == SaveMode::Portable || !sources.placed.isEmpty() || !sources.unused.isEmpty()) {
        createdPortableDir = !QDir(portableDir).exists();
        if (!QDir().mkpath(portableDir)) {
            return error(QStringLiteral("portable-dir"),
                         QCoreApplication::translate(
                             "Printypo", "The directory for the portable copy cannot be created."));
        }
        const QString bundleRoot = canonicalBundleRoot(portableDir);
        if (bundleRoot.isEmpty()) {
            return error(QStringLiteral("portable-dir"),
                         QCoreApplication::translate(
                             "Printypo", "The directory for the portable copy cannot be created."));
        }
        QSet<QString> retained;
        for (const QString &source : retainedPaths) {
            const QFileInfo file(source);
            if (file.dir().canonicalPath() == bundleRoot)
                retained.insert(file.fileName().toLower());
        }
        if (mode == SaveMode::Normal) {
            const auto entries = QDir(bundleRoot)
                                     .entryList(QDir::AllEntries | QDir::Hidden | QDir::System |
                                                QDir::NoDotAndDotDot);
            for (const QString &entry : entries)
                retained.insert(entry.toLower());
        }
        names = portableFileNames(sources, bundleRoot, retained);
        auto copied = copyPortableSources(sources, bundleRoot, info, names, &changes);
        if (copied && mode == SaveMode::Portable)
            copied = removeObsoletePhotos(bundleRoot, info, names, retained, &changes);
        if (!copied) {
            rollback();
            return copied.error();
        }
    }

    auto copies = bundlePaths(portableDir, std::move(names));
    const QByteArray json =
        serializeProject(document, projectDir, mode == SaveMode::Portable, copies);
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        rollback();
        return error(QStringLiteral("project-write"),
                     QCoreApplication::translate("Printypo", "The project could not be saved."));
    }
    if (file.write(json) != json.size()) {
        file.cancelWriting();
        rollback();
        return error(QStringLiteral("project-write"),
                     QCoreApplication::translate("Printypo", "The project could not be saved."));
    }
    if (!file.commit()) {
        rollback();
        return error(QStringLiteral("project-write"),
                     QCoreApplication::translate("Printypo", "The project could not be saved."));
    }
    discardBackups();
    if (mode != SaveMode::Normal)
        return QHash<QString, QString>{};
    return copies;
}

Result<LoadedProject> ProjectStore::load(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return error(
            QStringLiteral("project-open"),
            QCoreApplication::translate("Printypo", "We cannot open this project right now."));
    const QByteArray json = file.readAll();
    file.close();

    return parseDocument(json, QFileInfo(path).absoluteFilePath());
}

}
