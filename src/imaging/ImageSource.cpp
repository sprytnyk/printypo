#include "ImageSource.h"

#include "ColorPipeline.h"

#include <QCache>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMutex>
#include <QMutexLocker>

#include <utility>

namespace pp {

namespace {

constexpr qsizetype kKiB = 1024;

QByteArray markerScan(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    const QByteArray head = file.read(1024 * kKiB);
    return head;
}

QString cacheKey(const QString &mode, const QString &path, const QByteArray &sha,
                 const ColorRecipe &recipe, int maxDimension)
{
    return QStringLiteral("%1|%2|%3|%4|%5")
        .arg(mode, path, QString::fromLatin1(sha.toHex()),
             QString::fromLatin1(recipe.digest().toHex()))
        .arg(maxDimension);
}

} // namespace

QByteArray fileSha256(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file))
        return {};
    return hash.result();
}

struct ImageStore::Private {
    QCache<QString, SourceImage> originals;
    QCache<QString, QImage> previews;
    QMutex mutex;

    Private() : originals(256 * kKiB), previews(320 * kKiB) {} // cost unit is 1 KiB
};

ImageStore::ImageStore() : d(std::make_unique<Private>()) {}

ImageStore::~ImageStore() = default;

Result<SourceImage> ImageStore::load(const QString &path, const ImportPolicy &policy,
                                     const std::stop_token &token)
{
    const QFileInfo info(path);
    const QString canonical =
        info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
    {
        QMutexLocker locker(&d->mutex);
        if (const SourceImage *cached = d->originals.object(canonical)) {
            const QFileInfo current(canonical);
            if (current.exists() &&
                current.lastModified().toMSecsSinceEpoch() == cached->fileMtimeMs &&
                current.size() == cached->fileSize)
                return *cached;
            d->originals.remove(canonical);
        }
    }
    if (token.stop_requested())
        return error(QStringLiteral("cancelled"),
                     QCoreApplication::translate("Printypo", "The operation was cancelled."));

    QFile file(canonical);
    if (!file.exists())
        return error(QStringLiteral("source-missing"),
                     QCoreApplication::translate("Printypo", "We cannot find this photo."));

    const QByteArray sha = fileSha256(canonical);
    if (sha.isEmpty())
        return error(QStringLiteral("source-unreadable"),
                     QCoreApplication::translate("Printypo", "We cannot find this photo."));

    const QByteArray head = markerScan(canonical);
    const bool claimsProfile = head.contains("ICC_PROFILE") || head.contains("iCCP");

    QImageReader reader(canonical);
    reader.setAutoTransform(true);
    QImage pixels = reader.read();
    if (pixels.isNull()) {
        return error(
            QStringLiteral("unsupported-image"),
            QCoreApplication::translate(
                "Printypo", "We cannot open this image right now. Try a JPG or PNG copy."));
    }

    SourceImage source;
    source.path = canonical;
    source.sha256 = sha;
    source.hasEmbeddedProfile = claimsProfile || pixels.colorSpace().isValid();
    const QColorSpace embedded = pixels.colorSpace();
    if (embedded.isValid()) {
        source.sourceSpace = embedded;
        source.profileValid = true;
    } else {
        source.profileValid = false;
        source.srgbFallback = true;
        source.sourceSpace = QColorSpace(QColorSpace::SRgb);
        if (!policy.allowSrgbFallback && claimsProfile) {
            return error(
                QStringLiteral("profile-unreadable"),
                QCoreApplication::translate(
                    "Printypo", "We cannot open this image right now. Try a JPG or PNG copy."));
        }
    }
    if (!policy.allowEmbeddedProfile && source.hasEmbeddedProfile) {
        source.profileValid = false;
        source.srgbFallback = true;
        source.sourceSpace = QColorSpace(QColorSpace::SRgb);
    }
    const QFileInfo stamp(canonical);
    source.fileSize = stamp.size();
    source.fileMtimeMs = stamp.lastModified().toMSecsSinceEpoch();
    source.displayP3 =
        source.profileValid && source.sourceSpace.primaries() == QColorSpace::Primaries::DciP3D65;
    source.pixels = pixels;

    {
        QMutexLocker locker(&d->mutex);
        d->originals.insert(canonical, new SourceImage(source),
                            std::max(qsizetype{1}, pixels.sizeInBytes() / 1024));
    }
    return source;
}

std::optional<SourceImage> ImageStore::cached(const QString &path) const
{
    const QFileInfo info(path);
    const QString canonical =
        info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
    QMutexLocker locker(&d->mutex);
    if (const SourceImage *source = d->originals.object(canonical))
        return *source;
    return std::nullopt;
}

Result<SourceImage> ImageStore::reloadVerified(const QString &path, const QByteArray &sha256,
                                               const std::stop_token &token)
{
    const QFileInfo info(path);
    const QString canonical =
        info.canonicalFilePath().isEmpty() ? info.absoluteFilePath() : info.canonicalFilePath();
    if (!QFileInfo::exists(canonical))
        return error(QStringLiteral("source-missing"),
                     QCoreApplication::translate("Printypo", "We cannot find this photo."));
    const QByteArray current = fileSha256(canonical);
    if (current.isEmpty())
        return error(QStringLiteral("source-unreadable"),
                     QCoreApplication::translate("Printypo", "We cannot find this photo."));
    if (current != sha256) {
        return error(
            QStringLiteral("source-changed"),
            QCoreApplication::translate(
                "Printypo", "This photo has changed. Add it again if you want to print it."));
    }
    ImportPolicy policy;
    return load(canonical, policy, token);
}

Result<QImage> ImageStore::srgb(const SourceImage &source, const ColorRecipe &recipe,
                                int maxDimension, const std::stop_token &token)
{
    const QString key =
        cacheKey(QStringLiteral("s"), source.path, source.sha256, recipe, maxDimension);
    {
        QMutexLocker locker(&d->mutex);
        if (QImage *hit = d->previews.object(key)) {
            QImage copy = *hit;
            return copy;
        }
    }
    QImage converted = ColorPipeline::toSrgb(source, recipe, maxDimension, token);
    if (converted.isNull())
        return error(QStringLiteral("colour-conversion"),
                     QCoreApplication::translate(
                         "Printypo", "We cannot process this image right now. Try again."));
    {
        QMutexLocker locker(&d->mutex);
        d->previews.insert(key, new QImage(converted),
                           std::max(1, static_cast<int>(converted.sizeInBytes() / 1024)));
    }
    return converted;
}

Result<QImage> ImageStore::linear(const SourceImage &source, const ColorRecipe &recipe,
                                  int maxDimension, const std::stop_token &token)
{
    const QString key =
        cacheKey(QStringLiteral("l"), source.path, source.sha256, recipe, maxDimension);
    {
        QMutexLocker locker(&d->mutex);
        if (QImage *hit = d->previews.object(key)) {
            QImage copy = *hit;
            return copy;
        }
    }
    QImage converted = ColorPipeline::toLinear(source, recipe, maxDimension, token);
    if (converted.isNull())
        return error(QStringLiteral("colour-conversion"),
                     QCoreApplication::translate(
                         "Printypo", "We cannot process this image right now. Try again."));
    {
        QMutexLocker locker(&d->mutex);
        d->previews.insert(key, new QImage(converted),
                           std::max(1, static_cast<int>(converted.sizeInBytes() / 1024)));
    }
    return converted;
}

void ImageStore::clear()
{
    QMutexLocker locker(&d->mutex);
    d->originals.clear();
    d->previews.clear();
}

} // namespace pp
