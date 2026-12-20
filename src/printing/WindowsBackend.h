#pragma once

#include "PrintBackend.h"

#include <QImage>
#include <qt_windows.h>

namespace pp::win {

Result<PrinterCapabilities> inspectPrinter(const QString &queue);
bool drawPage(HDC dc, const QImage &page, const QRectF &placementMm, QSize dpi, QPoint offset);

}
