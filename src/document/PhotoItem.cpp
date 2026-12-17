#include "PhotoItem.h"

#include "LayoutEngine.h"

#include <QImageReader>
#include <QTransform>
#include <QtMath>

#include <algorithm>
#include <cmath>

namespace pp::PhotoItem {

namespace {

QPointF rotatePoint(const QPointF &point, double degrees)
{
    const double rad = qDegreesToRadians(degrees);
    const double c = std::cos(rad);
    const double s = std::sin(rad);
    return QPointF(c * point.x() - s * point.y(), s * point.x() + c * point.y());
}

void cornerSigns(int corner, double *sx, double *sy)
{
    static const double xs[4] = {-1.0, 1.0, 1.0, -1.0};
    static const double ys[4] = {-1.0, -1.0, 1.0, 1.0};
    const int index = ((corner % 4) + 4) % 4;
    *sx = xs[index];
    *sy = ys[index];
}

QSizeF cropSpanInImageAxes(const Frame &frame)
{
    const double radians = qDegreesToRadians(frame.imageRotationDeg);
    const double cosine = std::abs(std::cos(radians));
    const double sine = std::abs(std::sin(radians));
    return QSizeF(frame.width * cosine + frame.height * sine,
                  frame.width * sine + frame.height * cosine);
}

}

QPolygonF frameQuadMm(const Frame &frame)
{
    QPolygonF quad;
    for (int i = 0; i < 4; ++i) {
        double sx = 0.0;
        double sy = 0.0;
        cornerSigns(i, &sx, &sy);
        const QPointF local(sx * frame.width / 2.0, sy * frame.height / 2.0);
        const QPointF rotated = rotatePoint(local, frame.angleDeg);
        quad << QPointF(frame.cx + rotated.x(), frame.cy + rotated.y());
    }
    return quad;
}

QPointF cornerMm(const Frame &frame, int corner)
{
    double sx = 0.0;
    double sy = 0.0;
    cornerSigns(corner, &sx, &sy);
    const QPointF rotated =
        rotatePoint(QPointF(sx * frame.width / 2.0, sy * frame.height / 2.0), frame.angleDeg);
    return QPointF(frame.cx + rotated.x(), frame.cy + rotated.y());
}

QPointF toFrameLocalMm(const Frame &frame, const QPointF &pagePoint)
{
    return rotatePoint(pagePoint - QPointF(frame.cx, frame.cy), -frame.angleDeg);
}

Frame resizedFromCorner(const Frame &frame, int corner, const QPointF &pagePoint, bool keepAspect,
                        double minimumMm)
{
    double sx = 0.0;
    double sy = 0.0;
    cornerSigns(corner, &sx, &sy);

    const QPointF fixed = cornerMm(frame, (corner + 2) % 4);
    const QPointF delta = pagePoint - fixed;
    const QPointF local = rotatePoint(delta, -frame.angleDeg);
    double width = std::max(minimumMm, std::abs(local.x()));
    double height = std::max(minimumMm, std::abs(local.y()));

    if (keepAspect && frame.width > 0.0 && frame.height > 0.0) {
        const double scale = std::max(width / frame.width, height / frame.height);
        width = std::max(minimumMm, frame.width * scale);
        height = std::max(minimumMm, frame.height * scale);
    }

    const QPointF centreOffset =
        rotatePoint(QPointF(sx * width / 2.0, sy * height / 2.0), frame.angleDeg);
    Frame result = frame;
    result.cx = fixed.x() + centreOffset.x();
    result.cy = fixed.y() + centreOffset.y();
    result.width = width;
    result.height = height;
    return result;
}

Frame clampCrop(Frame frame, const QSize &pixels)
{
    if (!std::isfinite(frame.cropCenter.x()) || !std::isfinite(frame.cropCenter.y()))
        frame.cropCenter = QPointF(0.5, 0.5);

    const QSizeF image = LayoutEngine::imageSizeMm(frame, pixels);
    if (image.width() <= 0.0 || image.height() <= 0.0)
        return frame;
    const QSizeF span = cropSpanInImageAxes(frame);
    if (!std::isfinite(span.width()) || !std::isfinite(span.height()))
        return frame;

    const double halfX = span.width() / (2.0 * image.width());
    const double halfY = span.height() / (2.0 * image.height());
    frame.cropCenter.setX(halfX >= 0.5 ? 0.5
                                       : std::clamp(frame.cropCenter.x(), halfX, 1.0 - halfX));
    frame.cropCenter.setY(halfY >= 0.5 ? 0.5
                                       : std::clamp(frame.cropCenter.y(), halfY, 1.0 - halfY));
    return frame;
}

Frame adjustCropAfterResize(Frame frame, const QSize &pixels)
{
    const QSizeF image = LayoutEngine::imageSizeMm(frame, pixels);
    if (frame.fit == FitMode::Fill && !image.isEmpty()) {
        const QSizeF span = cropSpanInImageAxes(frame);
        const double factor =
            std::max(span.width() / image.width(), span.height() / image.height());
        if (factor > 1.0)
            frame.zoom = std::min(kMaxFrameZoom, frame.zoom * factor);
    }
    return clampCrop(frame, pixels);
}

Frame adjustCropAfterResize(Frame frame)
{
    if (frame.fit != FitMode::Fill || frame.sourcePath.isEmpty() ||
        (frame.cropCenter == QPointF(0.5, 0.5) && frame.imageRotationDeg == 0.0))
        return frame;

    QImageReader reader(frame.sourcePath);
    QSize pixels = reader.size();
    if (pixels.isEmpty())
        return frame;
    if (reader.transformation().testFlag(QImageIOHandler::TransformationRotate90))
        pixels.transpose();
    return adjustCropAfterResize(frame, pixels);
}

Frame fitInside(Frame frame, const QSize &pixels, const QRectF &target)
{
    frame.cx = target.center().x();
    frame.cy = target.center().y();
    frame.fit = FitMode::Full;
    frame.zoom = 1.0;
    frame.cropCenter = QPointF(0.5, 0.5);
    frame.autoPlaced = false;

    const double angle = normalizedImageRotationDeg(frame.angleDeg + frame.imageRotationDeg);
    const QRectF rotated = QTransform().rotate(angle).mapRect(QRectF(QPointF(), pixels));
    const double scale =
        std::min(target.width() / rotated.width(), target.height() / rotated.height());
    const bool inCell = !frame.slotId.isEmpty();
    frame.angleDeg = inCell ? 0.0 : angle;
    frame.imageRotationDeg = inCell ? angle : 0.0;
    const QSizeF size = inCell ? rotated.size() : QSizeF(pixels);
    frame.width = size.width() * scale;
    frame.height = size.height() * scale;
    return frame;
}

Frame panCrop(Frame frame, const QPointF &deltaMm, const QSize &pixels)
{
    const QSizeF image = LayoutEngine::imageSizeMm(frame, pixels);
    if (image.isEmpty())
        return frame;
    const QPointF delta = rotatePoint(deltaMm, -frame.angleDeg - frame.imageRotationDeg);
    frame.cropCenter -= QPointF(delta.x() / image.width(), delta.y() / image.height());
    return clampCrop(frame, pixels);
}

Frame zoomAt(Frame frame, const QPointF &pagePoint, double factor, const QSize &pixels)
{
    if (!(factor > 0.0) || !std::isfinite(factor))
        return frame;
    if (!std::isfinite(pagePoint.x()) || !std::isfinite(pagePoint.y()))
        return frame;
    if (!std::isfinite(frame.zoom) || frame.zoom <= 0.0)
        frame.zoom = 1.0;
    const QSizeF before = LayoutEngine::imageSizeMm(frame, pixels);
    if (before.width() <= 0.0 || before.height() <= 0.0)
        return frame;
    double targetZoom = std::clamp(frame.zoom * factor, kMinFrameZoom, kMaxFrameZoom);
    if (qFuzzyCompare(targetZoom, frame.zoom))
        return frame;

    const QPointF local = toFrameLocalMm(frame, pagePoint);
    const QPointF inImageManifold = rotatePoint(local, -frame.imageRotationDeg);
    const QPointF normalized =
        QPointF(frame.cropCenter.x() + inImageManifold.x() / before.width(),
                frame.cropCenter.y() + inImageManifold.y() / before.height());

    Frame result = frame;
    result.zoom = targetZoom;
    result.autoPlaced = false;
    const QSizeF after = LayoutEngine::imageSizeMm(result, pixels);
    if (after.width() <= 0.0 || after.height() <= 0.0)
        return frame;
    result.cropCenter = QPointF(normalized.x() - inImageManifold.x() / after.width(),
                                normalized.y() - inImageManifold.y() / after.height());
    return clampCrop(result, pixels);
}

Frame rotateImageTo(Frame frame, double degrees, const QSize &pixels)
{
    if (!std::isfinite(degrees))
        return frame;
    const double target = std::clamp(degrees, kMinImageRotationDeg, kMaxImageRotationDeg);
    const bool sameRotation = qFuzzyCompare(target + 360.0, frame.imageRotationDeg + 360.0);
    if (!sameRotation) {
        frame.imageRotationDeg = target;
        frame.autoPlaced = false;
    }
    return clampCrop(frame, pixels);
}

Frame rotateImageBy(Frame frame, double delta, const QSize &pixels)
{
    if (!std::isfinite(delta))
        return frame;
    return rotateImageTo(frame, normalizedImageRotationDeg(frame.imageRotationDeg + delta), pixels);
}

Frame resetInsideFrame(Frame frame)
{
    frame.zoom = 1.0;
    frame.cropCenter = QPointF(0.5, 0.5);
    frame.imageRotationDeg = 0.0;
    frame.brightness = 0.0;
    return frame;
}

}
