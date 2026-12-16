#pragma once

#include "Document.h"

#include <QPointF>
#include <QPolygonF>
#include <QSize>

namespace pp::PhotoItem {

QPolygonF frameQuadMm(const Frame &frame);

QPointF cornerMm(const Frame &frame, int corner);

QPointF toFrameLocalMm(const Frame &frame, const QPointF &pagePoint);

Frame resizedFromCorner(const Frame &frame, int corner, const QPointF &pagePoint, bool keepAspect,
                        double minimumMm = 8.0);

Frame clampCrop(Frame frame, const QSize &pixels);

Frame adjustCropAfterResize(Frame frame, const QSize &pixels);
Frame adjustCropAfterResize(Frame frame);

Frame fitInside(Frame frame, const QSize &pixels, const QRectF &target);

Frame panCrop(Frame frame, const QPointF &deltaMm, const QSize &pixels);

Frame zoomAt(Frame frame, const QPointF &pagePoint, double factor, const QSize &pixels);

Frame rotateImageTo(Frame frame, double degrees, const QSize &pixels);

Frame rotateImageBy(Frame frame, double delta, const QSize &pixels);

Frame resetInsideFrame(Frame frame);

}
