#pragma once

#include "Document.h"
#include "Result.h"

#include <QByteArray>
#include <QColorSpace>
#include <QImage>
#include <QString>

#include <memory>
#include <optional>
#include <stop_token>

namespace pp {

struct ImportPolicy {
    bool allowSrgbFallback = true;
    bool allowEmbeddedProfile = true;
};

struct SourceImage {
    QString path;
    QByteArray sha256;
    QImage pixels;
    QColorSpace sourceSpace;
    bool hasEmbeddedProfile = false;
    bool profileValid = true;
    bool displayP3 = false;
    bool srgbFallback = false;
    bool sdrAssumed = true;
    qint64 fileSize = 0;
    qint64 fileMtimeMs = 0;

    QSize size() const { return pixels.size(); }
};

class ImageStore
{
public:
    ImageStore();
    ~ImageStore();
    ImageStore(const ImageStore &) = delete;
    ImageStore &operator=(const ImageStore &) = delete;

    Result<SourceImage> load(const QString &path, const ImportPolicy &policy,
                             const std::stop_token &token = {});
    std::optional<SourceImage> cached(const QString &path) const;

    Result<SourceImage> reloadVerified(const QString &path, const QByteArray &sha256,
                                       const std::stop_token &token = {});

    Result<QImage> srgb(const SourceImage &source, const ColorRecipe &recipe, int maxDimension,
                        const std::stop_token &token = {});

    Result<QImage> linear(const SourceImage &source, const ColorRecipe &recipe, int maxDimension,
                          const std::stop_token &token = {});

    void clear();

private:
    struct Private;
    std::unique_ptr<Private> d;
};

QByteArray fileSha256(const QString &path);

}
