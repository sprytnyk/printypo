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

/// The fixed reference resolution the text block is measured at. A hit box must
/// not move when the view zooms or when the print ppi changes, so the geometry
/// is always measured here and only the glyphs are drawn at the output ppi.
/// 1200 ppi gives 1/47 mm precision at 12 pt.
constexpr double kTextLayoutPpi = 1200.0;

/// The font a text item is measured and drawn with. `ppi` is the resolution the
/// glyphs are rasterised at: the block geometry always uses kTextLayoutPpi, the
/// page raster uses the output ppi. The family is left empty for the
/// application font, so a project written on one machine does not pin a family
/// the next machine may lack.
QFont fontFor(const TextItem &item, double ppi);

/// Metrics of the same font, for the line layout.
QFontMetricsF metricsFor(const TextItem &item, double ppi);

/// The hard line breaks of a text: '\n' split, no wrapping. An empty text has
/// no lines at all, which is what makes its block empty.
QStringList lines(const QString &text);

/// An sRGB outline colour, or zero for a caption without an outline.
QRgb outlineColor(const TextItem &item);

/// The block in page millimetres before rotation, centred on cx/cy, measured at
/// kTextLayoutPpi. The width is the widest line, the height is
/// `(n - 1) * lineHeight * lineSpacing + lineHeight`.
QRectF textBlockMm(const TextItem &item);

/// The rotated block, corner order top-left, top-right, bottom-right,
/// bottom-left as seen before rotation. Used for the selection outline, the
/// handles and the hit test.
QPolygonF textQuadMm(const TextItem &item);

/// True when a page point falls inside the rotated block.
bool textContains(const TextItem &item, const QPointF &pageMm);

/// The smallest font size that still gives a block of at least
/// kMinTextBlockMm on both axes. The sanitiser and the resize gesture share it,
/// so a drag can never preview a size the commit would raise.
double minimumFontPt(const TextItem &item);

/// Moves a text by a page-space delta and pulls its centre back onto the paper.
TextItem movedText(const TextItem &item, const QPointF &delta, const QSizeF &sheetMm);

/// Text indices in their paint order, from the bottom layer to the top.
QList<int> paintOrder(const QList<TextItem> &texts);

/// The text block under the given page point, starting at the top layer.
const TextItem *hit(const Page &page, const QPointF &point);

} // namespace pp::TextGeometry
