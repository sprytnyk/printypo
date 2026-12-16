#pragma once

#include "Document.h"

#include <QPointF>
#include <QRectF>
#include <QSizeF>
#include <QString>

namespace pp {

struct PaperGeometry {
    PaperSpec paper;
    bool landscape = false;
    bool borderless = false;
    QString driverPageSizeOption; ///< PPD or IPP media key.

    QRectF imageableMm; ///< Millimetres from the sheet's top-left corner.
    bool imageableKnown = false;

    QPointF sheetOriginInDriverPageMm;
    bool offsetVerified = false;

    /// Invalid dimensions become zero so the sheet rectangle stays empty.
    QSizeF sheetSizeMm() const;

    /// Falls back to the sheet size if either driver page dimension is missing or invalid.
    QSizeF driverPageSizeMm() const;

    QRectF sheetRectMm() const;
    QRectF printableArea(bool pageLandscape) const;

    static PaperGeometry forPaper(const PaperSpec &paper, bool landscape);
};

} // namespace pp
