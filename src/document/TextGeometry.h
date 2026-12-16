#pragma once

#include "Document.h"

#include <QFont>
#include <QFontMetricsF>
#include <QList>
#include <QPointF>
#include <QPolygonF>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>

namespace pp::TextGeometry {

constexpr double kTextLayoutPpi = 1200.0;

QFont fontFor(const TextItem &item, double ppi);

QFontMetricsF metricsFor(const TextItem &item, double ppi);

QStringList lines(const QString &text);

QRgb outlineColor(const TextItem &item);

QRectF textBlockMm(const TextItem &item);

QPolygonF textQuadMm(const TextItem &item);

bool textContains(const TextItem &item, const QPointF &pageMm);

double minimumFontPt(const TextItem &item);

TextItem movedText(const TextItem &item, const QPointF &delta, const QSizeF &sheetMm);

QList<int> paintOrder(const QList<TextItem> &texts);

const TextItem *hit(const Page &page, const QPointF &point);

}
