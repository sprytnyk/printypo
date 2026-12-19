#include "PaperLegend.h"

#include "ActionIcons.h"
#include "PaperCatalog.h"

#include <QAbstractButton>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

#include <algorithm>

namespace pp {

namespace {

QString dimensions(QSizeF size)
{
    return QStringLiteral("%1 × %2 mm")
        .arg(QLocale().toString(size.width()), QLocale().toString(size.height()));
}

QString paperDimensions(QSizeF size)
{
    const QSizeF portrait = size.width() > size.height() ? size.transposed() : size;
    for (const PaperSpec &paper : defaultPapers()) {
        if (paper.isPhotoPaper() && portrait == QSizeF(paper.sheetWidthMm, paper.sheetHeightMm))
            return paperLabel(paper) + QStringLiteral("  ·  ") + dimensions(size);
    }
    return dimensions(size);
}

QString edgeDistances(const QRectF &photo, const QRectF &page)
{
    const QLocale locale;
    const auto topLeft = QCoreApplication::translate("Printypo", "Left %1 mm · Top %2 mm")
                             .arg(locale.toString(photo.left() - page.left()),
                                  locale.toString(photo.top() - page.top()));
    const auto bottomRight = QCoreApplication::translate("Printypo", "Right %1 mm · Bottom %2 mm")
                                 .arg(locale.toString(page.right() - photo.right()),
                                      locale.toString(page.bottom() - photo.bottom()));
    return topLeft + QLatin1Char('\n') + bottomRight;
}

void drawPhoto(QPainter &painter, const QRectF &photo)
{
    painter.save();
    painter.setClipRect(photo, Qt::IntersectClip);
    painter.translate(photo.center());
    const double scale = std::max(photo.width(), photo.height()) / 140;
    painter.scale(scale, scale);
    painter.translate(-70, -70);
    QLinearGradient sky(0, 0, 0, 95);
    sky.setColorAt(0, QColor(121, 190, 218));
    sky.setColorAt(1, QColor(255, 232, 179));
    painter.fillRect(QRectF(0, 0, 140, 140), sky);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(255, 244, 191));
    painter.drawEllipse(QPointF(88, 52), 12, 12);
    painter.setBrush(QColor(71, 132, 150));
    painter.drawPolygon(QPolygonF{{0, 90}, {49, 48}, {99, 90}, {140, 65}, {140, 140}, {0, 140}});
    painter.setBrush(QColor(36, 104, 111));
    painter.drawPolygon(QPolygonF{{0, 57}, {140, 113}, {140, 140}, {0, 140}});
    painter.setBrush(QColor(22, 65, 87));
    painter.drawPolygon(QPolygonF{{0, 127}, {140, 67}, {140, 140}, {0, 140}});
    painter.restore();
}

class PaperComparison final : public QAbstractButton
{
public:
    PaperComparison(QSizeF sheet, QRectF page, QWidget *parent)
        : QAbstractButton(parent), m_sheet(QPointF(), sheet), m_page(page)
    {
        setObjectName(QStringLiteral("paperComparison"));
        setMinimumSize(320, 140);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setFocusPolicy(Qt::NoFocus);
        setCursor(Qt::PointingHandCursor);
    }

    void setExample(QRectF photo, bool zoom)
    {
        m_photo = photo;
        m_zoom = zoom;
        update();
    }

private:
    void paintEvent(QPaintEvent *) override
    {
        const QRectF bounds = m_sheet.united(m_page);
        QRectF view = bounds;
        if (m_zoom) {
            view.setSize(bounds.size().boundedTo(QSizeF(22, 22)));
            if (m_page.left() >= 0)
                view.moveRight(bounds.right());
            if (m_page.top() >= 0)
                view.moveBottom(bounds.bottom());
        }
        const double scale =
            std::min((width() / 2.0 - 20) / view.width(), (height() - 8) / view.height());
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        for (int i = 0; i < 2; ++i) {
            painter.save();
            painter.translate(width() * (i == 0 ? 0.25 : 0.75), height() / 2.0);
            painter.scale(scale, scale);
            painter.translate(-view.center());
            const QRectF edge = i == 0 ? m_sheet : m_page;
            painter.setClipRect(view.intersected(edge));
            painter.fillRect(edge, driverPageColor);
            painter.fillRect(m_sheet.intersected(m_page), Qt::white);
            drawPhoto(painter, m_photo);
            painter.setPen(QPen(QColor(25, 117, 106), 2 / scale));
            painter.drawRect(m_sheet);
            if (i == 1) {
                painter.setPen(QPen(QColor(185, 87, 11), 2 / scale));
                painter.drawRect(m_page);
            }
            painter.restore();
        }
    }

    QRectF m_sheet;
    QRectF m_page;
    QRectF m_photo;
    bool m_zoom = false;
};

void showExample(QWidget *parent, const QString &title, QSizeF sheet, QRectF page)
{
    auto *dialog = new QDialog(parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setObjectName(QStringLiteral("paperSizeExample"));
    dialog->setWindowTitle(title);
    auto *layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(18, 16, 18, 16);
    layout->setSpacing(12);
    auto *intro = new QLabel(QCoreApplication::translate(
        "Printypo",
        "The printer driver uses a different page size for this paper. Orange shows the "
        "difference. Try a margin for bordered printing without changing your settings."));
    intro->setObjectName(QStringLiteral("paperSizeHelp"));
    intro->setWordWrap(true);
    auto font = intro->font();
    font.setPointSizeF(font.pointSizeF() * 1.2);
    intro->setFont(font);
    layout->addWidget(intro);

    auto *controls = new QHBoxLayout;
    auto *margin = new QSlider(Qt::Horizontal);
    margin->setMinimumSize(120, 28);
    margin->setCursor(Qt::PointingHandCursor);
    margin->setPageStep(1);
    const int limit = std::min(15, int(std::min(sheet.width(), sheet.height()) / 3));
    margin->setRange(std::min(4, limit), limit);
    margin->setValue(5);
    margin->setAccessibleName(QCoreApplication::translate("Printypo", "Page margin"));
    auto *amount = new QLabel;
    amount->setBuddy(margin);
    auto *photo = new QLabel;
    photo->setObjectName(QStringLiteral("examplePhotoSize"));
    controls->addWidget(amount);
    controls->addWidget(margin, 1);
    controls->addWidget(photo);
    layout->addLayout(controls);

    auto *grid = new QGridLayout;
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    grid->setRowStretch(1, 1);
    const auto addColumn = [grid](int column, const QString &title, QSizeF size) {
        auto *label = new QLabel(title + QLatin1Char('\n') + paperDimensions(size));
        label->setAlignment(Qt::AlignCenter);
        grid->addWidget(label, 0, column);
        auto *gaps = new QLabel;
        gaps->setAlignment(Qt::AlignCenter);
        grid->addWidget(gaps, 2, column);
        return gaps;
    };
    auto *paperGaps =
        addColumn(0, QCoreApplication::translate("Printypo", "Selected paper"), sheet);
    auto *pageGaps =
        addColumn(1, QCoreApplication::translate("Printypo", "Driver page"), page.size());
    pageGaps->setObjectName(QStringLiteral("driverPageGaps"));
    auto *preview = new PaperComparison(sheet, page, dialog);
    grid->addWidget(preview, 1, 0, 1, 2);
    layout->addLayout(grid, 1);

    auto *zoom = new QPushButton(dialog);
    zoom->setObjectName(QStringLiteral("paperSizeZoom"));
    zoom->setCheckable(true);
    zoom->setAutoDefault(false);
    setButtonIcon(zoom, QStringLiteral("search"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    buttons->button(QDialogButtonBox::Close)
        ->setText(QCoreApplication::translate("Printypo", "Close"));
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(zoom);
    bottom->addStretch();
    bottom->addWidget(buttons);
    layout->addLayout(bottom);
    const auto refresh = [=] {
        const int m = margin->value();
        const QRectF paper(QPointF(), sheet);
        const QRectF frame = paper.adjusted(m, m, -m, -m);
        amount->setText(QStringLiteral("%1  %2 mm").arg(margin->accessibleName()).arg(m));
        photo->setText(
            QCoreApplication::translate("Printypo", "Photo: %1").arg(dimensions(frame.size())));
        paperGaps->setText(edgeDistances(frame, paper));
        pageGaps->setText(edgeDistances(frame, page));
        zoom->setText(zoom->isChecked() ? QCoreApplication::translate("Printypo", "Zoom out")
                                        : QCoreApplication::translate("Printypo", "Zoom in"));
        preview->setAccessibleName(zoom->text());
        preview->setExample(frame, zoom->isChecked());
    };
    QObject::connect(margin, &QSlider::valueChanged, dialog, refresh);
    QObject::connect(zoom, &QPushButton::toggled, dialog, refresh);
    QObject::connect(preview, &QAbstractButton::clicked, zoom, &QPushButton::click);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    refresh();
    dialog->resize(580, 500);
    dialog->open();
}

}

PaperLegend::PaperLegend(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("paperLegend"));
    setAttribute(Qt::WA_StyledBackground);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 12, 0, 0);
    layout->setSpacing(8);
    const auto addEntry = [layout](QColor colour, const QString &text, bool dashed = false) {
        auto *row = new QWidget;
        auto *line = new QHBoxLayout(row);
        line->setContentsMargins(0, 0, 0, 0);
        line->setSpacing(8);
        auto *swatch = new QWidget(row);
        swatch->setFixedSize(14, 14);
        swatch->setStyleSheet(
            QStringLiteral("background: %1; border: 1px %2 #8794a8; border-radius: 2px;")
                .arg(colour.name(), dashed ? QStringLiteral("dashed") : QStringLiteral("solid")));
        auto *label = new QLabel(text, row);
        label->setWordWrap(true);
        line->addWidget(swatch);
        line->addWidget(label, 1);
        layout->addWidget(row);
        return row;
    };
    addEntry(Qt::white, QCoreApplication::translate("Printypo", "Blank paper"));
    m_unprintable =
        addEntry(QColor(226, 226, 226),
                 QCoreApplication::translate("Printypo", "Printer can’t print here"), true);
    addEntry(driverPageColor, QCoreApplication::translate("Printypo", "Outside the sheet"));
    auto *why = new QPushButton(QCoreApplication::translate("Printypo", "Why two sizes?"), this);
    why->setObjectName(QStringLiteral("whyTwoSizes"));
    layout->addWidget(why, 0, Qt::AlignLeft);
    connect(why, &QPushButton::clicked, this,
            [this, why] { showExample(window(), why->text(), m_sheet, m_page); });
    hide();
}

void PaperLegend::setPaper(QSizeF sheet, QRectF page, QRectF printable)
{
    m_sheet = sheet;
    m_page = page;
    m_unprintable->setVisible(printable.isValid() && !printable.contains(QRectF(QPointF(), sheet)));
    setVisible(page.isValid());
}

}
