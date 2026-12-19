#pragma once

#include <QColor>
#include <QRectF>
#include <QWidget>

namespace pp {

inline const QColor driverPageColor(255, 194, 128);

class PaperLegend final : public QWidget
{
public:
    explicit PaperLegend(QWidget *parent);
    void setPaper(QSizeF sheet, QRectF page, QRectF printable);

private:
    QWidget *m_unprintable = nullptr;
    QSizeF m_sheet;
    QRectF m_page;
};

}
