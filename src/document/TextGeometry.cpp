#include "TextGeometry.h"

#include <QtMath>

#include <algorithm>
#include <cmath>

namespace pp {
namespace TextGeometry {

namespace {

/// Rotates a page-space point back into an overlay's own frame.
QPointF toLocal(double cx, double cy, double angleDeg, const QPointF &pagePoint)
{
    const double radians = qDegreesToRadians(-angleDeg);
    const double dx = pagePoint.x() - cx;
    const double dy = pagePoint.y() - cy;
    return QPointF(dx * std::cos(radians) - dy * std::sin(radians),
                   dx * std::sin(radians) + dy * std::cos(radians));
}

/// Rotates a local half-extent box into the page quad.
QPolygonF rotatedQuad(double cx, double cy, double halfWidth, double halfHeight, double angleDeg)
{
    const double radians = qDegreesToRadians(angleDeg);
    const double cosine = std::cos(radians);
    const double sine = std::sin(radians);
    const auto corner = [&](double x, double y) {
        return QPointF(cx + x * cosine - y * sine, cy + x * sine + y * cosine);
    };
    return QPolygonF{corner(-halfWidth, -halfHeight), corner(halfWidth, -halfHeight),
                     corner(halfWidth, halfHeight), corner(-halfWidth, halfHeight)};
}

} // namespace

QFont fontFor(const TextItem &item, double ppi)
{
    QFont font;
    // An empty family is the application font: Qt resolves it at paint time, so
    // a project written on one machine does not pin a family the next may lack.
    if (!item.fontFamily.isEmpty())
        font.setFamily(item.fontFamily);
    const double pixels = item.fontPt * ppi / 72.0;
    font.setPixelSize(std::max(1, int(std::lround(std::isfinite(pixels) ? pixels : 1.0))));
    font.setBold(item.bold);
    font.setItalic(item.italic);
    font.setUnderline(item.underline);
    return font;
}

QFontMetricsF metricsFor(const TextItem &item, double ppi)
{
    return QFontMetricsF(fontFor(item, ppi));
}

QStringList lines(const QString &text)
{
    if (text.isEmpty())
        return {};
    return text.split(QLatin1Char('\n'));
}

QRgb outlineColor(const TextItem &item)
{
    const int lightness = qGray(item.color);
    if (item.outline == TextOutline::On)
        return lightness >= 140 ? qRgb(38, 38, 38) : qRgb(250, 250, 250);
    if (item.outline == TextOutline::Auto && lightness >= 196)
        return qRgb(38, 38, 38);
    return 0;
}

QRectF textBlockMm(const TextItem &item)
{
    const QStringList rows = lines(item.text);
    if (rows.isEmpty())
        return {};
    const QFontMetricsF metrics = metricsFor(item, kTextLayoutPpi);
    double width = 0.0;
    for (const QString &row : rows)
        width = std::max(width, metrics.horizontalAdvance(row));
    const double advance = metrics.height() * item.lineSpacing;
    const double blockHeight = (rows.size() - 1) * advance + metrics.height();
    const double pxToMm = 25.4 / kTextLayoutPpi;
    width *= pxToMm;
    const double height = blockHeight * pxToMm;
    if (!std::isfinite(width) || !std::isfinite(height))
        return {};
    return QRectF(item.cx - width / 2.0, item.cy - height / 2.0, width, height);
}

QPolygonF textQuadMm(const TextItem &item)
{
    const QRectF block = textBlockMm(item);
    if (block.isEmpty())
        return {};
    return rotatedQuad(item.cx, item.cy, block.width() / 2.0, block.height() / 2.0, item.angleDeg);
}

bool textContains(const TextItem &item, const QPointF &pageMm)
{
    const QRectF block = textBlockMm(item);
    if (block.isEmpty())
        return false;
    const QPointF local = toLocal(item.cx, item.cy, item.angleDeg, pageMm);
    return std::abs(local.x()) <= block.width() / 2.0 &&
           std::abs(local.y()) <= block.height() / 2.0;
}

double minimumFontPt(const TextItem &item)
{
    // The block is not exactly linear in the font size: Qt rounds the pixel size
    // and hints the glyphs, so one scale pass can land a fraction under the
    // minimum. The loop measures the real block and grows until it fits, which
    // converges in two or three passes and is idempotent afterwards.
    TextItem probe = item;
    double fontPt = kMinFontPt;
    for (int pass = 0; pass < 8; ++pass) {
        probe.fontPt = fontPt;
        const QRectF block = textBlockMm(probe);
        if (block.isEmpty() || !(block.width() > 0.0) || !(block.height() > 0.0))
            return kMinFontPt;
        const double scale =
            std::max(kMinTextBlockMm / block.width(), kMinTextBlockMm / block.height());
        if (!(scale > 1.0) || !std::isfinite(scale))
            return fontPt;
        const double next = std::min(kMaxFontPt, fontPt * scale * 1.01);
        if (!(next > fontPt))
            return fontPt;
        fontPt = next;
        if (fontPt >= kMaxFontPt)
            return kMaxFontPt;
    }
    return fontPt;
}

TextItem movedText(const TextItem &item, const QPointF &delta, const QSizeF &sheetMm)
{
    TextItem moved = item;
    if (std::isfinite(delta.x()))
        moved.cx = item.cx + delta.x();
    if (std::isfinite(delta.y()))
        moved.cy = item.cy + delta.y();
    if (sheetMm.width() > 0.0 && sheetMm.height() > 0.0) {
        moved.cx = std::clamp(moved.cx, 0.0, sheetMm.width());
        moved.cy = std::clamp(moved.cy, 0.0, sheetMm.height());
    }
    return moved;
}

QList<int> paintOrder(const QList<TextItem> &texts)
{
    QList<int> indices;
    indices.reserve(texts.size());
    for (int i = 0; i < texts.size(); ++i)
        indices.append(i);
    std::stable_sort(indices.begin(), indices.end(),
                     [&texts](int a, int b) { return texts.at(a).z < texts.at(b).z; });
    return indices;
}

const TextItem *hit(const Page &page, const QPointF &point)
{
    const QList<int> indices = paintOrder(page.texts);
    for (auto it = indices.crbegin(); it != indices.crend(); ++it) {
        const TextItem &item = page.texts.at(*it);
        if (textContains(item, point))
            return &item;
    }
    return nullptr;
}

} // namespace TextGeometry
} // namespace pp
