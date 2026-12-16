#pragma once

#include "Document.h"

#include <QHash>
#include <QList>
#include <QSize>
#include <QTransform>

namespace pp {

class LayoutEngine
{
public:
    static double baseScale(const Frame &frame, const QSize &orientedPixels);

    static QSizeF drawnSizeMm(const Frame &frame, const QSize &orientedPixels);

    static QSizeF imageSizeMm(const Frame &frame, const QSize &orientedPixels);

    static QTransform imageToPage(const Frame &frame, const QSize &orientedPixels);

    static QTransform pageToImage(const Frame &frame, const QSize &orientedPixels);

    static double effectivePpi(const Frame &frame, const QSize &orientedPixels);

    enum class ResolutionHint { Good, Soft, Low, Unknown };
    static ResolutionHint resolutionHint(const Frame &frame, const QSize &orientedPixels);

    static bool validFrame(const Frame &frame);

    static QList<Frame> arrangeGrid(const Page &page, const QList<Frame> &frames,
                                    const QHash<QString, QSize> &pixelSizes);

    static QList<Frame> appendPhoto(const Page &page, const QList<Frame> &frames,
                                    const Frame &newFrame, const QHash<QString, QSize> &pixelSizes);
};

}
