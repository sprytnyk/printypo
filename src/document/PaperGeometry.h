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
    bool rotateToPortraitFeed = false;
    QString driverPageSizeOption;

    QRectF imageableMm;
    bool imageableKnown = false;

    QPointF sheetOriginInDriverPageMm;
    bool offsetVerified = false;

    QSizeF sheetSizeMm() const;

    QSizeF driverPageSizeMm() const;

    QRectF sheetRectMm() const;
    QRectF printableArea(bool pageLandscape) const;

    static PaperGeometry forPaper(const PaperSpec &paper, bool landscape);
};

}
