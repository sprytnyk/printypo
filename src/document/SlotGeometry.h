#pragma once

#include "Document.h"

#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>

namespace pp {

namespace SlotGeometry {

constexpr double kAutoMarginFraction = 0.05;
constexpr double kMinAutoMarginMm = 4.0;
constexpr double kMaxAutoMarginMm = 10.0;
constexpr double kMaxMarginMm = 50.0;
constexpr double kMaxGutterMm = 50.0;
constexpr double kMinSlotSideMm = 1.0;
constexpr double kGeometryEpsilonMm = 0.01;
constexpr double kMinVisibleMm = 10.0;
constexpr double kMinVisibleFraction = 0.15;

double automaticMarginMm(const QSizeF &sheetMm);

SlotStyle sanitiseStyle(SlotStyle style);

bool sanitiseUnitRect(QRectF *rect);

bool unitRectIsValid(const QRectF &rect);

double effectiveMarginMm(const SlotStyle &style, const QSizeF &sheetMm);

double effectiveGutterMm(const SlotStyle &style, const QSizeF &sheetMm);

QRectF cellFromUnitRect(const QRectF &unitRect, const QSizeF &sheetMm, double marginMm,
                        double gutterMm);

QRectF slotCellMm(const Page &page, const Slot &slot);
QList<QRectF> cellsMm(const Page &page);

bool keepCropAcrossAspect(const Frame &from, const QSizeF &to);

const Slot *slotById(const Page &page, const QString &slotId);
int slotIndexOf(const Page &page, const QString &slotId);
const Slot *firstEmptySlot(const Page &page);
const Frame *frameInSlot(const Page &page, const QString &slotId);
const Slot *slotAt(const Page &page, const QPointF &pagePointMm);

bool slotGeometryMatches(const Page &page, const Frame &frame);

bool layoutConsistent(const Page &page);

double minimumVisibleMm(const QRectF &cellMm);

QRectF visibleRectMm(const Page &page, const Frame &frame);

bool frameIsClipped(const Page &page, const Frame &frame);

Frame clampFrameToCell(const Page &page, const Frame &frame);

void initialiseFrameInSlot(const Page &page, const Slot &slot, Frame &frame);

Page remapToPaper(const Page &before, Page after);

}
}
