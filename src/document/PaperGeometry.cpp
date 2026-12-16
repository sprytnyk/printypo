#include "PaperGeometry.h"

#include <cmath>

namespace pp {

namespace {

/// Millimetres that can describe a real sheet. Anything else becomes zero, so
/// a bogus value yields an empty rectangle instead of an inverted one or one
/// with non-finite coordinates.
double usableMm(double value) { return std::isfinite(value) && value > 0.0 ? value : 0.0; }

} // namespace

QSizeF PaperGeometry::sheetSizeMm() const
{
    const double width = usableMm(paper.sheetWidthMm);
    const double height = usableMm(paper.sheetHeightMm);
    return landscape ? QSizeF(height, width) : QSizeF(width, height);
}

QSizeF PaperGeometry::driverPageSizeMm() const
{
    const double width = usableMm(paper.driverPageWidthMm);
    const double height = usableMm(paper.driverPageHeightMm);
    if (width == 0.0 || height == 0.0)
        return sheetSizeMm();
    return landscape ? QSizeF(height, width) : QSizeF(width, height);
}

QRectF PaperGeometry::sheetRectMm() const { return QRectF(QPointF(0, 0), sheetSizeMm()); }

QRectF PaperGeometry::printableArea(bool pageLandscape) const
{
    if (landscape == pageLandscape)
        return imageableMm;
    const QSizeF sheet = sheetSizeMm();
    if (pageLandscape)
        return {sheet.height() - imageableMm.bottom(), imageableMm.left(), imageableMm.height(),
                imageableMm.width()};
    return {imageableMm.top(), sheet.width() - imageableMm.right(), imageableMm.height(),
            imageableMm.width()};
}

PaperGeometry PaperGeometry::forPaper(const PaperSpec &paper, bool landscape)
{
    PaperGeometry geometry;
    geometry.paper = paper;
    geometry.landscape = landscape;
    geometry.imageableMm = geometry.sheetRectMm();
    geometry.imageableKnown = false;
    geometry.sheetOriginInDriverPageMm = QPointF(0, 0);
    geometry.offsetVerified = false;
    return geometry;
}

} // namespace pp
