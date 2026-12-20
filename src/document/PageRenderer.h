#pragma once

#include "Document.h"
#include "ImageSource.h"
#include "Result.h"

#include <QByteArray>
#include <QHash>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSet>
#include <QSizeF>
#include <QString>
#include <QTransform>

#include <atomic>
#include <functional>
#include <optional>
#include <stop_token>

class QIODevice;
class QPainter;

namespace pp {

struct RenderOptions {
    int sourceMaxDimension = 0;
    double printPpi = 300.0;
    std::optional<bool> printLandscape;
    bool rotateLandscapeClockwise = false;
    QSizeF mediaSizeMm;
    QPointF contentOffsetMm;
    double contentScale = 1.0;
    bool developerMarks = false;
    bool verifySources = false;
};

struct PageRaster {
    qint64 offset;
    qsizetype length;
    QSize pixels;
    QRectF placementMm;

    QImage read(QIODevice &file) const;
};

struct ExportArtifact {
    QString path;
    QByteArray sha256;
    int pageCount = 0;
    QSizeF firstPageSizeMm;
    QList<PageRaster> rasters;
};

struct PageImages {
    QHash<QString, QImage> frames;
    bool operator==(const PageImages &) const = default;
};

void paintFramePhoto(QPainter &painter, const Frame &frame, const QImage &image,
                     const QTransform &pageTransform);

void paintPageContent(QPainter &painter, const DocumentSnapshot &snapshot, int pageIndex,
                      const PageImages &images);

void paintTextBlock(QPainter &painter, const TextItem &item, double ppi, const QColor &outline);

void paintFrameLabels(QPainter &painter, const DocumentSnapshot &snapshot, int pageIndex,
                      const QTransform &pageTransform, double ppi);

bool requiresCutGuideConfirmation(const DocumentSnapshot &document);

QList<int> pagesPrintingCutGuides(const DocumentSnapshot &document);

void paintCutGuideInk(QImage &srgbPage, const Page &page, double ppi);

class PageRenderer
{
public:
    explicit PageRenderer(ImageStore &store);

    Result<QImage> renderPage(const DocumentSnapshot &snapshot, int pageIndex, double ppi,
                              const std::stop_token &token = {},
                              const RenderOptions &options = {}) const;

    Result<ExportArtifact> writePdf(const DocumentSnapshot &snapshot, const QString &path,
                                    const std::stop_token &token = {},
                                    const RenderOptions &options = {}) const;

    int verificationCount() const { return m_verificationCount.load(std::memory_order_relaxed); }
    void resetVerificationCount() { m_verificationCount.store(0, std::memory_order_relaxed); }

    void setAfterPageHookForTest(std::function<void(int)> hook) { m_afterPage = std::move(hook); }

private:
    Result<QImage> renderPageUsing(const DocumentSnapshot &snapshot, int pageIndex, double ppi,
                                   const std::stop_token &token, const RenderOptions &options,
                                   QHash<QString, SourceImage> *verified) const;

    ImageStore &m_store;
    mutable std::atomic<int> m_verificationCount{0};
    std::function<void(int)> m_afterPage;
};

}
