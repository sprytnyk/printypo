#include "MainWindow.h"

#include "AboutDialog.h"
#include "ActionIcons.h"
#include "AppSettings.h"
#include "CollageTemplates.h"
#include "ColorPipeline.h"
#include "JobJournal.h"
#include "LayoutEngine.h"
#include "PhotoItem.h"
#include "SheetLayout.h"
#include "SheetToolsDialog.h"
#include "ShortcutsDialog.h"
#include "SlotGeometry.h"
#include "SlotLayoutEngine.h"
#include "TemplateBrowserDialog.h"
#include "TextDialog.h"
#include "TextGeometry.h"
#include "ToneEngine.h"
#include "Translation.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QCoreApplication>
#include <QDebug>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFocusEvent>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QIcon>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLineF>
#include <QListWidget>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QProxyStyle>
#include <QPushButton>
#include <QRegion>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QShortcut>
#include <QSlider>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyleHints>
#include <QStyledItemDelegate>
#include <QSyntaxHighlighter>
#include <QTabBar>
#include <QTabWidget>
#include <QTextCursor>
#include <QThread>
#include <QThreadPool>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtConcurrent>
#include <QtMath>

#include <algorithm>
#include <cmath>
#include <utility>

namespace pp {

namespace {

constexpr auto kRefreshPrintersKey = Qt::CTRL | Qt::Key_R;

void rememberPreference(const QString &key, const QVariant &value)
{
    if (!qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS"))
        appSettings().setValue(key, value);
}

bool automaticBorderless(const PrinterCapabilities *printer, const PaperSpec &paper, bool landscape,
                         const QString &mediaType)
{
    return printer && paper.isPhotoPaper() && isFixedPhotoSize(paper) &&
           (!paper.custom || paper.borderlessSupported) &&
           PrinterAdapter::supportsBorderless(*printer, paper, landscape, mediaType);
}

QString printerMargins(const PaperGeometry &geometry)
{
    const QRectF area = geometry.imageableMm;
    const QSizeF sheet = geometry.logicalSizeMm();
    const auto mm = [](double value) { return QLocale().toString(value, 'f', 1); };
    return QCoreApplication::translate(
               "Printypo", "Printer margins in mm (left, top, right, bottom)  %1 / %2 / %3 / %4")
        .arg(mm(area.left()), mm(area.top()), mm(sheet.width() - area.right()),
             mm(sheet.height() - area.bottom()));
}

QThreadPool *previewThreadPool()
{
    static QThreadPool pool;
    static const bool configured = [] {
        pool.setMaxThreadCount(2);
        return true;
    }();
    Q_UNUSED(configured);
    return &pool;
}

constexpr double kHandleHalfPx = 6.0;
constexpr double kRotateOffsetPx = 30.0;
constexpr double kRotateHitRadiusPx = 8.0;
constexpr double kMinPhotoSizeCm = 0.5;
// Canvas raster policy. The composed page is a page-local bitmap: the view
// transform (pan) never touches it; only the page content and the resolution
// do. A zoom or a resize paints the existing bitmap scaled and sharpens once
// the view stops moving, on a worker thread.
constexpr int kSettleDelayMs = 120;
constexpr qint64 kMaxRasterPixels = 8000000; // retained raster ceiling (8 MP)
constexpr int kEditPulseMs = 200;            // crop zoom or arrow nudge burst
// A layout style edit follows the spin live and lands as one edit once the user
// stops: short enough to feel immediate, long enough that a held arrow is one
// undo step.
constexpr int kStyleDebounceMs = 180;
// A raster is kept while it is between 0.98x and 2x the view target: a slightly
// larger raster is free and sharper than rebuilding a smaller one, and a 2x
// surplus is still worth keeping. Outside that band the settle rebuilds.
constexpr double kRasterMinFactor = 0.98;
constexpr double kRasterMaxFactor = 2.0;

double wheelZoomFactor(int angleDelta) { return std::pow(1.0015, angleDelta); }

QPointF rotationHandle(const QPolygonF &frameCorners, const QRect &canvas)
{
    const QPointF topMidpoint = (frameCorners.at(0) + frameCorners.at(1)) / 2.0;
    const QPointF bottomMidpoint = (frameCorners.at(2) + frameCorners.at(3)) / 2.0;
    const QLineF axis(bottomMidpoint, topMidpoint);
    if (axis.isNull())
        return topMidpoint;
    const QPointF outward = (topMidpoint - bottomMidpoint) / axis.length();
    const QRectF handleBounds = QRectF(canvas).adjusted(kRotateHitRadiusPx, kRotateHitRadiusPx,
                                                        -kRotateHitRadiusPx, -kRotateHitRadiusPx);
    if (!handleBounds.contains(topMidpoint))
        return topMidpoint + outward * kRotateOffsetPx;

    // Shorten the stem along the frame's axis to preserve the drag angle.
    const auto distanceToEdge = [](double start, double direction,
                                   std::pair<double, double> edges) {
        const auto [minEdge, maxEdge] = edges;
        if (direction > 0)
            return (maxEdge - start) / direction;
        if (direction < 0)
            return (minEdge - start) / direction;
        return kRotateOffsetPx;
    };
    const double horizontalSpace =
        distanceToEdge(topMidpoint.x(), outward.x(), {handleBounds.left(), handleBounds.right()});
    const double verticalSpace =
        distanceToEdge(topMidpoint.y(), outward.y(), {handleBounds.top(), handleBounds.bottom()});
    const double offset = std::min({kRotateOffsetPx, horizontalSpace, verticalSpace});
    return topMidpoint + outward * offset;
}

double rulerStepMm(double minimumMm)
{
    // Round up to 1, 2, or 5 times a power of ten so the ruler has round labels.
    const double decade = std::pow(10.0, std::floor(std::log10(minimumMm)));
    if (minimumMm <= decade)
        return decade;
    if (minimumMm <= 2.0 * decade)
        return 2.0 * decade;
    if (minimumMm <= 5.0 * decade)
        return 5.0 * decade;
    return 10.0 * decade;
}

QPointF rulerPoint(Qt::Orientation orientation, double along, double across)
{
    return orientation == Qt::Horizontal ? QPointF(along, across) : QPointF(across, along);
}

void paintRulerScale(QPainter &painter, Qt::Orientation orientation, const QRectF &strip,
                     const QRectF &page, double paperLengthMm, const QPalette &colors,
                     const QLocale &locale)
{
    const bool horizontal = orientation == Qt::Horizontal;
    const double stripStart = horizontal ? strip.left() : strip.top();
    const double stripEnd = horizontal ? strip.right() : strip.bottom();
    const double thickness = horizontal ? strip.height() : strip.width();
    const double baseline = thickness - 0.5;
    const double pageStart = horizontal ? page.left() : page.top();
    const double pageLengthPx = horizontal ? page.width() : page.height();
    const double visibleStart = std::max(stripStart, pageStart);
    const double visibleEnd = std::min(stripEnd, pageStart + pageLengthPx);
    const double pixelsPerMm = pageLengthPx / paperLengthMm;
    if (!(visibleStart < visibleEnd) || !(pixelsPerMm > 0.0) || !std::isfinite(pixelsPerMm))
        return;

    const double visibleLength = visibleEnd - visibleStart;
    const QRectF paperSpan = horizontal ? QRectF(visibleStart, 0, visibleLength, thickness)
                                        : QRectF(0, visibleStart, thickness, visibleLength);
    painter.fillRect(paperSpan, colors.color(QPalette::Base));

    const QFontMetrics metrics = painter.fontMetrics();
    const QString paperEndLabel = locale.toString(std::ceil(paperLengthMm), 'f', 0);
    const int labelSpacingPx = std::max(32, metrics.horizontalAdvance(paperEndLabel) + 10);
    const double labeledStepMm = rulerStepMm(std::max(1.0, labelSpacingPx / pixelsPerMm));
    const double tickStepMm = rulerStepMm(std::max(1.0, 4.0 / pixelsPerMm));
    const int ticksPerLabel = qRound(labeledStepMm / tickStepMm);
    const double tickSpacingPx = tickStepMm * pixelsPerMm;
    const int firstTick = qCeil((visibleStart - pageStart) / tickSpacingPx);
    const int lastTick = qFloor((visibleEnd - pageStart) / tickSpacingPx + 1e-6);
    const QColor labelColor = colors.color(QPalette::WindowText);
    const QColor tickColor = colors.color(QPalette::PlaceholderText);
    constexpr int labeledTickLength = 8;

    for (int tick = firstTick; tick <= lastTick; ++tick) {
        const double position = pageStart + tick * tickSpacingPx;
        const int tickInInterval = tick % ticksPerLabel;
        const bool labeled = tickInInterval == 0;
        int tickLength = 4;
        if (labeled)
            tickLength = labeledTickLength;
        else if (2 * tickInInterval == ticksPerLabel)
            tickLength = 6;

        const double tickPosition = std::floor(position) + 0.5;
        painter.setPen(labeled ? labelColor : tickColor);
        painter.drawLine(rulerPoint(orientation, tickPosition, baseline),
                         rulerPoint(orientation, tickPosition, baseline - tickLength));
        if (!labeled)
            continue;

        const QString label = locale.toString(tick * tickStepMm, 'f', 0);
        const double halfLabelWidth = metrics.horizontalAdvance(label) / 2.0;
        if (position - halfLabelWidth < stripStart || position + halfLabelWidth > stripEnd)
            continue;

        painter.save();
        painter.translate(rulerPoint(orientation, position, baseline - labeledTickLength));
        if (!horizontal)
            painter.rotate(-90);
        painter.drawText(QPointF(-halfLabelWidth, -metrics.descent() - 1), label);
        painter.restore();
    }
}

class CopiedPhoto final : public QMimeData
{
public:
    CopiedPhoto(const Frame &photo, const QPointF &offset) : frame(photo), sourceCellOffset(offset)
    {
        // The format advertises the copy. The frame stays in this object.
        setData(QStringLiteral("application/x-printypo-copied-photo"), QByteArrayLiteral("1"));
    }

    const Frame frame;
    const QPointF sourceCellOffset;
};

class CopiedText final : public QMimeData
{
public:
    explicit CopiedText(const TextItem &text) : item(text)
    {
        setData(QStringLiteral("application/x-printypo-copied-text"), QByteArrayLiteral("1"));
    }

    const TextItem item;
};

// Check the centres on the page so moving or undoing a paste frees its spot.
template <typename Item>
void offsetPastedItem(Item &copy, const QList<Item> &items, const QSizeF &sheet)
{
    const auto centreIsUsed = [&items](const QPointF &centre) {
        for (const Item &item : items) {
            if (QPointF(item.cx, item.cy) == centre)
                return true;
        }
        return false;
    };

    constexpr double stepMm = 6.0;
    const QPointF step(stepMm, stepMm);
    const QRectF paper(QPointF(), sheet);
    QPointF centre = QPointF(copy.cx, copy.cy) + step;
    while (paper.contains(centre) && centreIsUsed(centre))
        centre += step;

    // At the edge, start again at the top left. Use a finer grid if it fills up.
    if (!paper.contains(centre)) {
        double spacing = stepMm;
        centre = step;
        while (centreIsUsed(centre)) {
            centre.rx() += spacing;
            if (centre.x() >= sheet.width()) {
                centre.setX(spacing);
                centre.ry() += spacing;
            }
            if (centre.y() >= sheet.height()) {
                spacing /= 2;
                centre = QPointF(spacing, spacing);
            }
        }
    }
    copy.cx = centre.x();
    copy.cy = centre.y();
}

/// A light outline behind the ring gives it contrast on dark photos.
void drawTwoToneRing(QPainter &painter, const QRectF &rect, const QPen &pen, double radius)
{
    QPen underlay = pen;
    underlay.setColor(QColor(255, 255, 255, 220));
    underlay.setWidthF(pen.widthF() + 2.0);
    painter.setPen(underlay);
    painter.setBrush(Qt::NoBrush);
    painter.drawRoundedRect(rect, radius, radius);

    painter.setPen(pen);
    painter.drawRoundedRect(rect, radius, radius);
}

/// Marks a label as secondary text. The theme stylesheet owns the colour, so
/// the label follows light and dark mode and keeps the normal label size
/// instead of a hardcoded grey at the smallest size.
void markSecondaryText(QLabel *label)
{
    if (label)
        label->setProperty("secondary", true);
}

bool canAutoArrange(const Frame &frame)
{
    // Older projects may still mark cropped or rotated photos as automatic.
    return frame.autoPlaced && frame.zoom == 1.0 && frame.cropCenter == QPointF(0.5, 0.5) &&
           frame.imageRotationDeg == 0.0;
}

bool appendToGrid(Page &page, const Frame &photo, const ImageStore &store)
{
    if (page.frames.isEmpty()) {
        page.frames.append(photo);
        return true;
    }

    QHash<QString, QSize> pixelSizes;
    for (const Frame &frame : std::as_const(page.frames)) {
        if (const auto source = store.cached(frame.sourcePath))
            pixelSizes.insert(frame.id, source->size());
    }
    if (const auto source = store.cached(photo.sourcePath))
        pixelSizes.insert(photo.id, source->size());
    QList<Frame> arranged = LayoutEngine::appendPhoto(page, page.frames, photo, pixelSizes);
    for (const Frame &frame : std::as_const(arranged)) {
        if (!LayoutEngine::validFrame(frame) ||
            std::max(frame.width, frame.height) < kMinPhotoSizeCm * 10.0)
            return false;
    }
    page.frames = std::move(arranged);
    return true;
}

Page emptyPage(const PaperSpec &paper)
{
    Page page;
    page.id = makeId(QStringLiteral("page"));
    page.paper = paper;
    page.landscape = false;
    return page;
}

std::optional<double> placedPageMargin(const Page &page, const Frame &frame)
{
    if (frame.pageMarginMm)
        return frame.pageMarginMm;
    // Read the border from the crop in batches saved before margins were stored.
    if (page.frames.size() != 1 || frame.fit != FitMode::Fill || !frame.slotId.isEmpty() ||
        !LayoutEngine::validFrame(frame))
        return std::nullopt;
    const QSizeF size = pageSizeMm(page);
    const QRectF bounds = PhotoItem::frameQuadMm(frame).boundingRect();
    const auto [smallestInset, largestInset] =
        std::minmax({bounds.left(), bounds.top(), size.width() - bounds.right(),
                     size.height() - bounds.bottom()});
    constexpr double toleranceMm = 0.01;
    if (smallestInset >= -toleranceMm && largestInset - smallestInset <= toleranceMm)
        return std::max(0.0, (smallestInset + largestInset) / 2.0);
    return std::nullopt;
}

double maxPhotoPageMargin(const QSizeF &sheet)
{
    const double shortestSide = std::min(sheet.width(), sheet.height());
    return std::max(0.0, (shortestSide - 1.0) / 2.0);
}

struct ThemeColors {
    bool dark = false;
    QColor window;
    QColor panel;
    QColor canvas;
    QColor text;
    QColor secondary;
    QColor disabledText;
    QColor border;
    QColor input;
    QColor hover;
    QColor accent;
    QColor primary;
    QColor primaryHover;
    QColor primaryPressed;
    QColor selected;
    QColor warning;
    QColor pageBorder;
    QColor shadow;
};

class ButtonFocusStyle final : public QProxyStyle
{
public:
    using QProxyStyle::QProxyStyle;

    void drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter,
                       const QWidget *widget) const override
    {
        // The themed button border already shows keyboard focus.
        if (element == PE_FrameFocusRect && (qobject_cast<const QPushButton *>(widget) ||
                                             qobject_cast<const QToolButton *>(widget)))
            return;
        QProxyStyle::drawPrimitive(element, option, painter, widget);
    }
};

ThemeColors themeColors()
{
    ThemeColors colors;
    const QString override = qEnvironmentVariable("PRINTYPO_THEME");
    colors.dark = override == QLatin1String("dark");
    if (override.isEmpty()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        colors.dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
        colors.dark = QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
#endif
    }

    if (colors.dark) {
        colors.window = QColor(0x0f, 0x17, 0x2a);
        colors.panel = QColor(0x1e, 0x29, 0x3b);
        colors.canvas = QColor(0x0f, 0x17, 0x2a);
        colors.text = QColor(0xe2, 0xe8, 0xf0);
        colors.secondary = QColor(0xae, 0xba, 0xcc);
        colors.disabledText = QColor(0x88, 0x99, 0xb1);
        colors.border = QColor(0x3d, 0x4c, 0x62);
        colors.input = QColor(0x28, 0x35, 0x48);
        colors.hover = QColor(0x33, 0x41, 0x55);
        colors.accent = QColor(0x60, 0xa5, 0xfa);
        colors.primary = QColor(0x1d, 0x4e, 0xd8);
        colors.primaryHover = QColor(0x25, 0x63, 0xeb);
        colors.primaryPressed = QColor(0x1e, 0x40, 0xaf);
        colors.selected = QColor(0x1c, 0x37, 0x67);
        colors.warning = QColor(0xfb, 0xbf, 0x24);
        colors.pageBorder = QColor(0x47, 0x55, 0x69);
        colors.shadow = QColor(0, 0, 0, 150);
    } else {
        colors.window = QColor(0xf8, 0xfa, 0xfc);
        colors.panel = QColor(0xff, 0xff, 0xff);
        colors.canvas = QColor(0xe2, 0xe8, 0xf0);
        colors.text = QColor(0x1e, 0x29, 0x3b);
        colors.secondary = QColor(0x47, 0x55, 0x69);
        colors.disabledText = QColor(0x64, 0x74, 0x8b);
        colors.border = QColor(0xcb, 0xd5, 0xe1);
        colors.input = QColor(0xff, 0xff, 0xff);
        colors.hover = QColor(0xf1, 0xf5, 0xf9);
        colors.accent = QColor(0x25, 0x63, 0xeb);
        colors.primary = QColor(0x1d, 0x4e, 0xd8);
        colors.primaryHover = QColor(0x25, 0x63, 0xeb);
        colors.primaryPressed = QColor(0x1e, 0x40, 0xaf);
        colors.selected = QColor(0xdb, 0xea, 0xfe);
        colors.warning = QColor(0x92, 0x40, 0x0e);
        colors.pageBorder = QColor(0x94, 0xa3, 0xb8);
        colors.shadow = QColor(0, 0, 0, 38);
    }
    return colors;
}

QPalette themePalette(const ThemeColors &colors)
{
    QPalette palette;
    palette.setColor(QPalette::Window, colors.window);
    palette.setColor(QPalette::WindowText, colors.text);
    palette.setColor(QPalette::Base, colors.input);
    palette.setColor(QPalette::AlternateBase, colors.hover);
    palette.setColor(QPalette::ToolTipBase, colors.panel);
    palette.setColor(QPalette::ToolTipText, colors.text);
    palette.setColor(QPalette::Text, colors.text);
    palette.setColor(QPalette::Button, colors.input);
    palette.setColor(QPalette::ButtonText, colors.text);
    palette.setColor(QPalette::BrightText, Qt::white);
    palette.setColor(QPalette::Link, colors.accent);
    palette.setColor(QPalette::Highlight, colors.primary);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    palette.setColor(QPalette::PlaceholderText, colors.secondary);
    palette.setColor(QPalette::Mid, colors.border);
    palette.setColor(QPalette::Disabled, QPalette::Text, colors.secondary);
    palette.setColor(QPalette::Disabled, QPalette::ButtonText, colors.secondary);
    palette.setColor(QPalette::Disabled, QPalette::WindowText, colors.secondary);
    return palette;
}

QString themedStyleSheet(const ThemeColors &c)
{
    QString qss = QStringLiteral(R"(
QMainWindow { background: @window; }
QWidget#printBar { background: @hover; border-top: 1px solid @border; }
QWidget#library { background: @hover; border-right: 1px solid @border; }
QWidget#inspector { background: @panel; border-left: 1px solid @border; }
QTabWidget#inspectorTabs::pane { border: none; }
QTabWidget#inspectorTabs QScrollArea, QWidget#photoPanel, QWidget#slotPanel, QWidget#pagePanel, QWidget#elemPanel { background: @panel; border: none; }
QScrollArea#sheetToolsScroll, QWidget#sheetToolsPanel { background: @panel; border: none; }
QWidget#sheetPreview { background: @window; selection-background-color: @primary; }
QTabWidget#inspectorTabs QTabBar::tab { background: transparent; color: @secondary; padding: 5px 9px; margin-right: 2px; border: none; border-bottom: 2px solid transparent; }
QTabWidget#inspectorTabs QTabBar::tab:selected { color: @accent; border-bottom: 2px solid @accent; font-weight: 600; }
QTabWidget#inspectorTabs QTabBar::tab:hover:!selected { color: @text; }
QTabWidget#inspectorTabs QTabBar::tab:disabled { color: @disabled; }
QToolBar { background: @window; border: none; border-bottom: 1px solid @border; spacing: 7px; padding: 3px 10px; }
QToolBar QLabel { color: @secondary; font-size: 11px; }
QMenuBar { background: @window; color: @text; padding: 2px 4px; }
QMenuBar::item { background: transparent; padding: 4px 10px; margin: 1px; border-radius: 7px; }
QMenuBar::item:selected { background: @hover; }
QMenuBar::item:pressed { background: @selected; }
QMenu { background: @panel; color: @text; border: 1px solid @border; padding: 5px; }
QMenu::item { padding: 6px 28px 6px 8px; border-radius: 6px; }
QMenu::item:selected:enabled { background: @selected; color: @text; }
QMenu::item:disabled { color: @disabled; }
QMenu::icon { padding-left: 6px; }
QMenu::indicator { width: 8px; height: 8px; margin-left: 8px; }
QMenu::indicator:checked { background: @accent; border-radius: 4px; }
QMenu::separator { height: 1px; background: @border; margin: 4px 8px; }
QTreeWidget#keyboardShortcutsList { background: @panel; color: @text; border: 1px solid @border; border-radius: 6px; padding: 4px 6px; }
QTreeWidget#keyboardShortcutsList::item { padding: 4px 0; }
QTreeWidget#keyboardShortcutsList QHeaderView::section { background: @window; color: @text; padding: 7px 16px; border: none; border-bottom: 1px solid @border; }
QTreeWidget#keyboardShortcutsList QScrollBar::handle:focus { background: @accent; }
QLineEdit, QPlainTextEdit, QComboBox, QSpinBox, QDoubleSpinBox, QPushButton, QToolButton { background: @input; border: 1px solid @border; border-radius: 6px; padding: 3px 8px; min-height: 22px; color: @text; }
QLineEdit, QPlainTextEdit, QComboBox, QSpinBox, QDoubleSpinBox { selection-background-color: @selected; selection-color: @text; }
QComboBox, QSpinBox, QDoubleSpinBox { padding-right: 20px; }
QComboBox QLineEdit, QSpinBox QLineEdit, QDoubleSpinBox QLineEdit { background: transparent; border: none; padding: 0; min-height: 0; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: top right; border: none; width: 19px; }
QSpinBox::up-button, QDoubleSpinBox::up-button { subcontrol-origin: border; subcontrol-position: top right; border: none; width: 17px; }
QSpinBox::down-button, QDoubleSpinBox::down-button { subcontrol-origin: border; subcontrol-position: bottom right; border: none; width: 17px; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow { image: url(:/menu-icons/caret-up-@scheme.png); width: 10px; height: 10px; }
QComboBox::down-arrow, QSpinBox::down-arrow, QDoubleSpinBox::down-arrow { image: url(:/menu-icons/caret-down-@scheme.png); width: 10px; height: 10px; }
QComboBox QAbstractItemView { border: 1px solid @border; background: @panel; color: @text; selection-background-color: @selected; selection-color: @text; }
QComboBox QAbstractItemView::item { color: @text; min-height: 24px; padding: 3px 8px; }
QComboBox QAbstractItemView::item:selected { background: @selected; color: @text; }
QPushButton, QToolButton { padding-left: 12px; padding-right: 12px; }
QToolBar QComboBox, QToolBar QPushButton { min-height: 24px; }
QPushButton#recheckPrinterButton, QPushButton#customPaperButton { min-width: 22px; padding: 3px; }
QPushButton:hover, QToolButton:hover { background: @hover; border-color: @secondary; }
QPushButton:pressed, QToolButton:pressed { background: @selected; border-color: @accent; }
QPushButton:checked, QToolButton:checked { background: @selected; border-color: @accent; color: @text; }
QPushButton:focus, QToolButton:focus, QComboBox:focus, QLineEdit:focus, QPlainTextEdit:focus { border-color: @accent; }
QPushButton#addButton, QPushButton#templatesButton, QPushButton#printButton, QPushButton#batchPhotosCreate,
QDialogButtonBox QPushButton:default { background: @primary; color: #ffffff; border: 1px solid @primary; font-weight: 600; }
QPushButton#addButton:hover, QPushButton#templatesButton:hover, QPushButton#printButton:hover,
QPushButton#batchPhotosCreate:hover,
QDialogButtonBox QPushButton:default:hover { background: @primaryHover; color: #ffffff; border-color: @primaryHover; }
QPushButton#addButton:pressed, QPushButton#templatesButton:pressed, QPushButton#printButton:pressed,
QPushButton#batchPhotosCreate:pressed,
QDialogButtonBox QPushButton:default:pressed { background: @primaryPressed; color: #ffffff; border-color: @primaryPressed; }
QPushButton#addButton:focus, QPushButton#templatesButton:focus, QPushButton#printButton:focus,
QPushButton#batchPhotosCreate:focus,
QDialogButtonBox QPushButton:default:focus { border-color: #93c5fd; }
QPushButton#addButton:disabled, QPushButton#templatesButton:disabled, QPushButton#printButton:disabled,
QPushButton#batchPhotosCreate:disabled,
QDialogButtonBox QPushButton:default:disabled { background: @hover; color: @secondary; border-color: @border; }
QLabel#sectionHeader, QLabel#brightnessValue, QLabel#imageRotationValue { color: @secondary; font-size: 11px; font-weight: 600; margin-top: 10px; }
QListWidget { border: none; background: transparent; outline: none; color: @text; }
QListWidget::item { border-radius: 9px; padding: 4px; color: @text; }
QWidget#library QListWidget::item { border-radius: 4px; padding: 2px; }
QListWidget::item:selected { background: @selected; color: @text; }
QListWidget#pageList { background: transparent; color: @secondary; }
QListWidget#pageList::item { color: @secondary; border-radius: 8px; }
QListWidget#pageList::item:selected { background: @selected; color: @accent; font-weight: 600; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar { margin: 0; background: @border; border-radius: 4px; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar:horizontal { height: 8px; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar:vertical { width: 8px; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar::handle { background: @secondary; border-radius: 4px; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar::handle:horizontal { min-width: 24px; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar::handle:vertical { min-height: 24px; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar::handle:hover { background: @accent; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar::add-line, QAbstractScrollArea[compactScrollBars="true"] QScrollBar::sub-line { width: 0; height: 0; }
QAbstractScrollArea[compactScrollBars="true"] QScrollBar::add-page, QAbstractScrollArea[compactScrollBars="true"] QScrollBar::sub-page { background: transparent; }
QSlider::groove:horizontal { height: 4px; background: @border; border-radius: 2px; }
QSlider::handle:horizontal { width: 16px; height: 16px; margin: -6px 0; border-radius: 8px; background: #ffffff; border: 1px solid @border; }
QSlider::groove:horizontal:disabled { background: @border; }
QSlider::sub-page:horizontal:disabled { background: @border; }
QSlider::handle:horizontal:disabled { background: @hover; border-color: @border; }
QLabel:disabled { color: @secondary; }
QPushButton:disabled, QToolButton:disabled { color: @secondary; background: @window; border-color: @border; }
QCheckBox:disabled { color: @secondary; }
QComboBox:disabled, QSpinBox:disabled, QDoubleSpinBox:disabled { color: @secondary; background: @window; }
QWidget#previewBusyOverlay { background: @panel; border: 1px solid @border; border-radius: 8px; }
QWidget#previewBusyOverlay QLabel { color: @text; }
QWidget#previewBusyOverlay QPushButton { padding: 1px 7px; color: @accent; background: transparent; }
QWidget#previewBusyOverlay QPushButton:!focus { border-color: transparent; }
QCheckBox { spacing: 7px; color: @text; }
QStatusBar { background: @window; color: @secondary; }
QDialog, QMessageBox { background: @panel; color: @text; }
QDialogButtonBox { dialogbuttonbox-buttons-have-icons: 0; }
QToolTip { background: @panel; color: @text; border: 1px solid @border; padding: 4px 6px; border-radius: 5px; }
QLabel { color: @text; }
QLabel[secondary="true"] { color: @secondary; }
QLabel[warning="true"] { color: @warning; }
)");

    auto replace = [&qss](const char *token, const QColor &color) {
        qss.replace(QLatin1String(token), color.name(QColor::HexArgb));
    };
    replace("@window", c.window);
    replace("@panel", c.panel);
    replace("@text", c.text);
    replace("@secondary", c.secondary);
    replace("@disabled", c.disabledText);
    replace("@border", c.border);
    replace("@input", c.input);
    replace("@hover", c.hover);
    replace("@accent", c.accent);
    replace("@primaryHover", c.primaryHover);
    replace("@primaryPressed", c.primaryPressed);
    replace("@primary", c.primary);
    replace("@selected", c.selected);
    replace("@warning", c.warning);
    qss.replace(QLatin1String("@scheme"),
                c.dark ? QStringLiteral("dark") : QStringLiteral("light"));
    return qss;
}

void setMenuIcon(QAction *action, const QString &name, const QColor &color)
{
    action->setProperty("menuIcon", name);
    action->setIcon(menuIcon(name, color));
    action->setIconVisibleInMenu(true);
}

QString printerConnectionText(PrinterConnection connection)
{
    switch (connection) {
    case PrinterConnection::Connected:
        return QStringLiteral("connected");
    case PrinterConnection::MatchingUsbPrinter:
        return QStringLiteral("matching USB printer detected");
    case PrinterConnection::NotDetected:
        return QStringLiteral("not detected");
    case PrinterConnection::Unknown:
        return QStringLiteral("unable to check");
    }
    return {};
}

class DiagnosticsHighlighter final : public QSyntaxHighlighter
{
public:
    DiagnosticsHighlighter(QTextDocument *document, const ThemeColors &colors)
        : QSyntaxHighlighter(document)
    {
        m_heading.setForeground(colors.accent);
        m_heading.setFontWeight(QFont::DemiBold);
        m_label.setForeground(colors.secondary);
        m_value.setForeground(colors.accent);
    }

protected:
    void highlightBlock(const QString &text) override
    {
        if (text.isEmpty())
            return;
        if (!text.startsWith(QLatin1String("  "))) {
            const qsizetype boundary = text.indexOf(QLatin1Char(' '));
            setFormat(0, int(boundary < 0 ? text.size() : boundary), m_heading);
            return;
        }
        qsizetype labelStart = 2;
        while (labelStart < text.size()) {
            const qsizetype separator = text.indexOf(QLatin1String("  "), labelStart);
            if (separator < 0)
                break;
            setFormat(int(labelStart), int(separator - labelStart), m_label);
            qsizetype valueStart = separator;
            while (valueStart < text.size() && text.at(valueStart) == QLatin1Char(' '))
                ++valueStart;
            const QString label = text.mid(labelStart, separator - labelStart);
            if (label == QLatin1String("sha256"))
                break;
            const qsizetype nextLabel = text.indexOf(QLatin1String("  "), valueStart);
            const qsizetype valueEnd = nextLabel < 0 ? text.size() : nextLabel;
            setFormat(int(valueStart), int(valueEnd - valueStart), m_value);
            if (nextLabel < 0)
                break;
            labelStart = nextLabel + 2;
        }
    }

private:
    QTextCharFormat m_heading;
    QTextCharFormat m_label;
    QTextCharFormat m_value;
};

class NoticeLabel final : public QLabel
{
public:
    explicit NoticeLabel(QWidget *parent, const QString &shortText = {})
        : QLabel(parent), m_shortText(shortText)
    {
        setTextFormat(Qt::PlainText);
    }

    void setNoticeText(const QString &message)
    {
        setText(message);
        QString tooltip = message.toHtmlEscaped();
        tooltip.replace(QLatin1Char('\n'), QStringLiteral("<br>"));
        setToolTip(tooltip.isEmpty() ? QString() : QStringLiteral("<qt>%1</qt>").arg(tooltip));
    }

    QSize sizeHint() const override
    {
        const QFontMetrics metrics = fontMetrics();
        return {metrics.horizontalAdvance(singleLineText()), metrics.height()};
    }

    QSize minimumSizeHint() const override
    {
        const int lineHeight = fontMetrics().height();
        return {m_shortText.isEmpty() ? 0 : lineHeight, lineHeight};
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        const QRect area = contentsRect();
        const QFontMetrics metrics = fontMetrics();
        QString message = singleLineText();
        const bool isWarning = !m_shortText.isEmpty();
        if (isWarning && metrics.horizontalAdvance(message) > area.width())
            message = m_shortText;

        QPainter painter(this);
        if (isWarning && metrics.horizontalAdvance(message) > area.width()) {
            const QSize iconSize(metrics.height(), metrics.height());
            const QRect iconRect =
                QStyle::alignedRect(layoutDirection(), alignment(), iconSize, area);
            style()->standardIcon(QStyle::SP_MessageBoxWarning).paint(&painter, iconRect);
            return;
        }

        const QString elided = metrics.elidedText(message, Qt::ElideRight, area.width());
        style()->drawItemText(&painter, area, int(alignment()), palette(), isEnabled(), elided,
                              foregroundRole());
    }

private:
    QString singleLineText() const
    {
        QString message = text();
        message.replace(QLatin1Char('\n'), QLatin1Char(' '));
        return message;
    }

    const QString m_shortText;
};

/// The tab bar draws its own keyboard-focus outline over the stylesheet.
class InspectorTabBar : public QTabBar
{
public:
    explicit InspectorTabBar(QWidget *parent = nullptr) : QTabBar(parent) {}

protected:
    void focusInEvent(QFocusEvent *event) override
    {
        m_showFocus = event->reason() != Qt::MouseFocusReason;
        QTabBar::focusInEvent(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        QTabBar::paintEvent(event);
        if (!hasFocus() || !m_showFocus || currentIndex() < 0)
            return;
        const QRect tab = tabRect(currentIndex());
        if (tab.isEmpty())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPen pen(palette().color(QPalette::Highlight));
        pen.setWidth(2);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(tab).adjusted(2.5, 2.5, -2.5, -2.5), 4.0, 4.0);
    }

private:
    bool m_showFocus = true;
};

/// A tab widget that installs the painting tab bar. QTabWidget::setTabBar is
/// protected, so the strip is installed from a subclass instead of from the
/// window.
class InspectorTabs : public QTabWidget
{
public:
    explicit InspectorTabs(QWidget *parent = nullptr) : QTabWidget(parent)
    {
        setTabBar(new InspectorTabBar(this));
    }
};

constexpr int libraryThumbnailSize = 192;

class PhotoThumbnailDelegate : public QStyledItemDelegate
{
public:
    explicit PhotoThumbnailDelegate(QListView &view) : QStyledItemDelegate(&view), m_view(view) {}

    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
    {
        // Missing and still-loading thumbnails take the same space as loaded ones.
        return m_view.gridSize();
    }

private:
    const QListView &m_view;
};

QPixmap libraryThumbnail(const QImage &image, bool dimmed = false)
{
    const int size = libraryThumbnailSize;
    QPixmap tile(size, size);
    tile.fill(Qt::transparent);
    const QImage scaled = image.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter painter(&tile);
    painter.setOpacity(dimmed ? 0.45 : 1.0);
    painter.drawImage(QPoint((size - scaled.width()) / 2, (size - scaled.height()) / 2), scaled);
    return tile;
}

} // namespace

class ToggleSwitch : public QAbstractButton
{
public:
    explicit ToggleSwitch(QWidget *parent = nullptr) : QAbstractButton(parent)
    {
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
    }

    QSize sizeHint() const override { return QSize(42, 24); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF track = QRectF(rect()).adjusted(1, 3, -1, -3);
        painter.setPen(Qt::NoPen);
        painter.setBrush(isChecked() ? palette().color(QPalette::Highlight)
                                     : palette().color(QPalette::Mid));
        painter.drawRoundedRect(track, track.height() / 2.0, track.height() / 2.0);
        const double diameter = track.height() - 4.0;
        const QRectF knob(isChecked() ? track.right() - diameter - 2.0 : track.left() + 2.0,
                          track.top() + 2.0, diameter, diameter);
        painter.setBrush(Qt::white);
        painter.setPen(QPen(QColor(0, 0, 0, 35), 0.5));
        painter.drawEllipse(knob);
        if (hasFocus()) {
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(palette().color(QPalette::Highlight), 1.5));
            painter.drawRoundedRect(QRectF(rect()).adjusted(0.75, 0.75, -0.75, -0.75), 7, 7);
        }
    }
};

PhotoListWidget::PhotoListWidget(QWidget *parent) : QListWidget(parent)
{
    setProperty("compactScrollBars", true);
    setViewMode(QListView::IconMode);
    setFlow(QListView::LeftToRight);
    setWrapping(true);
    setResizeMode(QListView::Adjust);
    setMovement(QListView::Static);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setUniformItemSizes(true);
    setItemDelegate(new PhotoThumbnailDelegate(*this));

    // The list is a library, so a drag out of it is a move for a photo that is
    // on the page and a put-back for one that is not. The canvas is the only
    // drop target; the list itself never reorders by dragging. The drag is
    // started by hand in mouseMoveEvent: the model's own drag flags never began
    // reliably in an icon grid, which is why a thumbnail could not be dragged.
    setDragEnabled(false);
    setDragDropMode(QAbstractItemView::NoDragDrop);
    setDefaultDropAction(Qt::MoveAction);
    setContextMenuPolicy(Qt::CustomContextMenu);
    setSelectionMode(QAbstractItemView::ExtendedSelection);
}

void PhotoListWidget::resizeEvent(QResizeEvent *event)
{
    QListWidget::resizeEvent(event);
    const int fullWidth = maximumViewportSize().width();
    // Reserve the scrollbar gutter up front and leave two extra pixels so both columns fit.
    const int gridWidth = fullWidth - verticalScrollBar()->sizeHint().width() - 2;
    const QSize cellSize(std::max(1, gridWidth / 2), std::max(1, fullWidth / 2));
    if (cellSize == gridSize())
        return;

    const int thumbnailSize = std::max(1, cellSize.width() - 6);
    setGridSize(cellSize);
    setIconSize(QSize(thumbnailSize, thumbnailSize));
}

QByteArray encodePhotoSourcePayload(const PhotoSource &source)
{
    QJsonObject object;
    object.insert(QStringLiteral("path"), source.path);
    object.insert(QStringLiteral("sha256"), QString::fromLatin1(source.sha256.toHex()));
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

std::optional<PhotoSource> decodePhotoSourcePayload(const QByteArray &payload)
{
    const QJsonDocument document = QJsonDocument::fromJson(payload);
    if (!document.isObject())
        return std::nullopt;
    const QJsonObject object = document.object();
    PhotoSource source;
    source.path = object.value(QStringLiteral("path")).toString();
    source.sha256 =
        QByteArray::fromHex(object.value(QStringLiteral("sha256")).toString().toLatin1());
    if (source.path.isEmpty())
        return std::nullopt;
    return source;
}

static PhotoSource unusedPhotoSource(const QListWidgetItem &item)
{
    return {item.data(UnusedPathRole).toString(),
            QByteArray::fromHex(item.data(UnusedShaRole).toString().toLatin1())};
}

QMimeData *PhotoListWidget::dragDataForItem(const QListWidgetItem *item) const
{
    if (!item)
        return nullptr;
    const QString frameId = item->data(FrameIdRole).toString();
    if (!frameId.isEmpty()) {
        auto *data = new QMimeData;
        data->setData(QString::fromLatin1(kFrameMimeType), frameId.toUtf8());
        return data;
    }
    const PhotoSource source = unusedPhotoSource(*item);
    if (source.path.isEmpty())
        return nullptr;
    auto *data = new QMimeData;
    data->setData(QString::fromLatin1(kSourceMimeType), encodePhotoSourcePayload(source));
    return data;
}

void PhotoListWidget::keyPressEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        event->accept();
        emit addSelectedRequested();
        return;
    }
    QListWidget::keyPressEvent(event);
}

void PhotoListWidget::mousePressEvent(QMouseEvent *event)
{
    m_dragStart = event->button() == Qt::LeftButton ? event->position().toPoint() : QPoint();
    QListWidget::mousePressEvent(event);
}

void PhotoListWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (m_dragStart.isNull() || !(event->buttons() & Qt::LeftButton)) {
        QListWidget::mouseMoveEvent(event);
        return;
    }
    if ((event->position().toPoint() - m_dragStart).manhattanLength() <
        QApplication::startDragDistance()) {
        QListWidget::mouseMoveEvent(event);
        return;
    }
    QListWidgetItem *item = itemAt(m_dragStart);
    QMimeData *data = dragDataForItem(item);
    if (!item || !data) {
        m_dragStart = QPoint();
        QListWidget::mouseMoveEvent(event);
        return;
    }
    m_dragStart = QPoint();

    // The thumbnail is the drag image, so the pointer carries the photograph it
    // picked up. The default action is the fallback when no runner replaces the
    // blocking platform drag.
    const bool unused = item->data(FrameIdRole).toString().isEmpty();
    QDrag drag(this);
    drag.setMimeData(data);
    const QPixmap pixmap = item->icon().pixmap(48, 48);
    if (!pixmap.isNull()) {
        drag.setPixmap(pixmap);
        drag.setHotSpot(QPoint(pixmap.width() / 2, pixmap.height() / 2));
    }
    if (dragRunner)
        dragRunner(&drag);
    else
        drag.exec(unused ? Qt::CopyAction : Qt::MoveAction);
}

PageView::PageView(QWidget *parent) : QWidget(parent)
{
    setAcceptDrops(true);
    // Take focus on left click so a middle-button pan won't commit a pending edit.
    setFocusPolicy(Qt::TabFocus);
    setMouseTracking(true);
    setMinimumSize(180, 140);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    // paintEvent() fills the whole viewport, so Qt must not clear it first.
    setAttribute(Qt::WA_OpaquePaintEvent);

    constexpr int wheelNotch = QWheelEvent::DefaultDeltasPerStep;
    auto *zoomIn = new QShortcut(this);
    zoomIn->setKeys(
        {Qt::CTRL | Qt::Key_Plus, Qt::CTRL | Qt::SHIFT | Qt::Key_Plus, Qt::CTRL | Qt::Key_Equal});
    zoomIn->setWhatsThis(QCoreApplication::translate("Printypo", "Zoom in"));
    connect(zoomIn, &QShortcut::activated, this,
            [this] { setViewZoom(m_viewZoom * wheelZoomFactor(wheelNotch)); });
    auto *zoomOut = new QShortcut(Qt::CTRL | Qt::Key_Minus, this, [this] {
        setViewZoom(m_viewZoom * wheelZoomFactor(-wheelNotch));
    });
    zoomOut->setWhatsThis(QCoreApplication::translate("Printypo", "Zoom out"));
    auto *zoomReset = new QShortcut(Qt::CTRL | Qt::Key_0, this, [this] { setViewZoom(1.0); });
    zoomReset->setWhatsThis(QCoreApplication::translate("Printypo", "Reset zoom"));

    // Zoom and resize draw the existing raster immediately and rebuild it once
    // the view has been still for a moment.
    m_settleTimer = new QTimer(this);
    m_settleTimer->setSingleShot(true);
    m_settleTimer->setInterval(kSettleDelayMs);
    connect(m_settleTimer, &QTimer::timeout, this, [this] { settleRaster(); });

    // A wheel burst on a photograph is one gesture: the picture follows every
    // notch live, and a single edit lands once the wheel has stopped.
    m_zoomTimer = new QTimer(this);
    m_zoomTimer->setSingleShot(true);
    m_zoomTimer->setInterval(kEditPulseMs);
    connect(m_zoomTimer, &QTimer::timeout, this, [this] { flushWheelZoom(); });

    // Page rasters are built off the GUI thread. The watcher lives on this
    // object, so a result arriving after destruction is simply dropped.
    m_composeWatcher = new QFutureWatcher<ComposeResult>(this);
    connect(m_composeWatcher, &QFutureWatcher<ComposeResult>::finished, this,
            [this] { handleComposeFinished(); });

    // Preview generation can take a moment on pages with several photos. The overlay
    // is a small child in the corner: it never covers the canvas and it is the
    // only thing that catches the pointer while it is visible.
    m_busyOverlay = new QWidget(this);
    m_busyOverlay->setObjectName(QStringLiteral("previewBusyOverlay"));
    m_busyOverlay->setAttribute(Qt::WA_StyledBackground, true);
    auto *busyLayout = new QHBoxLayout(m_busyOverlay);
    busyLayout->setContentsMargins(10, 5, 6, 5);
    busyLayout->setSpacing(8);
    m_busyLabel = new QLabel(QCoreApplication::translate("Printypo", "Processing…"), m_busyOverlay);
    m_busyLabel->setObjectName(QStringLiteral("previewBusyLabel"));
    m_busyCancel =
        new QPushButton(QCoreApplication::translate("Printypo", "Cancel"), m_busyOverlay);
    m_busyCancel->setObjectName(QStringLiteral("busyCancelButton"));
    m_busyCancel->setAutoDefault(false);
    m_busyCancel->setFlat(true);
    busyLayout->addWidget(m_busyLabel);
    busyLayout->addWidget(m_busyCancel);
    connect(m_busyCancel, &QPushButton::clicked, this, [this] {
        if (onCancelBusy)
            onCancelBusy();
    });
    m_busyOverlay->hide();
}

PageView::~PageView()
{
    // The worker owns copies of everything it needs, so it must not keep
    // rendering a page whose view is gone: stop it and let it unwind.
    if (m_activeStop)
        m_activeStop->request_stop();
}

void PageView::setDocument(const DocumentSnapshot &document)
{
    const auto pruneSelection = [this] {
        // A selection survives a document change for as long as the thing it
        // names still exists. A removed frame clears the frame selection; a
        // removed slot clears the cell selection; a selected photo keeps its
        // cell selected.
        if (!m_selectedId.isEmpty() && !findFrame(m_document, m_selectedId))
            m_selectedId.clear();
        const Page *page = currentPage();
        if (!m_selectedSlotId.isEmpty() &&
            (!page || !SlotGeometry::slotById(*page, m_selectedSlotId)))
            m_selectedSlotId.clear();
        m_selectedCellIds.removeIf(
            [page](const QString &id) { return !page || !SlotGeometry::slotById(*page, id); });
        if (!selectedTextPtr())
            setSelectedText(QString());
        if (const Frame *frame = selectedFramePtr()) {
            m_selectedSlotId = frame->slotId;
        } else if (!m_selectedSlotId.isEmpty() && page) {
            // The selected cell gained a photograph (an undo, a drop, a top-up):
            // the photo is what the user wants to act on now.
            if (const Frame *occupant = SlotGeometry::frameInSlot(*page, m_selectedSlotId))
                m_selectedId = occupant->id;
        }
    };

    if (document == m_document) {
        // Same document: no page pixel changed, so the composed raster stays.
        // The only visible state that can still be stale is a selection that
        // points at a frame or a slot which no longer exists.
        const QString frameBefore = m_selectedId;
        const QString slotBefore = m_selectedSlotId;
        pruneSelection();
        updateAccessibleDescription();
        if (frameBefore != m_selectedId || slotBefore != m_selectedSlotId)
            update();
        return;
    }
    const Page *previousPage = currentPage();
    const QString previousPageId = previousPage ? previousPage->id : QString();
    const bool pageIndexChanged = document.currentPage != m_document.currentPage;
    m_document = document;

    const Page *page = currentPage();
    const bool pageChanged = !page || page->id != previousPageId;
    if (pageIndexChanged || pageChanged) {
        // A page of the same size can still belong to a different sheet.
        m_composed = QImage();
        m_composedPageMm = QSizeF();
        m_allSelected = false;
        m_selectedCellIds.clear();
    }
    if (pageChanged) {
        m_selectedId.clear();
        m_selectedSlotId.clear();
        m_cropMode = false;
    }
    if (page && page->frames.isEmpty() && page->texts.isEmpty())
        m_allSelected = false;

    // A document replaced from outside (an undo, a project load, another edit)
    // makes a pending wheel burst stale: committing it would re-apply a zoom the
    // new document no longer has. Drop the burst instead of landing it.
    if (!m_zoomFrameId.isEmpty()) {
        m_zoomFrameId.clear();
        if (m_zoomTimer)
            m_zoomTimer->stop();
        m_cropZoomPulse.invalidate();
    }

    pruneSelection();
    updateAccessibleDescription();
    contentChanged(true);
}

void PageView::contentChanged(bool supersede)
{
    m_contentDirty = true;
    ++m_contentRevision;
    m_composeFailed = false; // a real change earns one more attempt
    m_blankRetries = 0;
    if (supersede && m_activeStop && m_composeInFlight)
        m_activeStop->request_stop();
    update();
}

void PageView::setPageImages(const PageImages &images)
{
    // ImageStore hands out shared copies, so an unchanged set compares cheaply
    // and must not throw the composed page away.
    if (images == m_images)
        return;
    m_images = images;
    contentChanged(true);
}

void PageView::setFrameImages(const QHash<QString, QImage> &images)
{
    PageImages next = m_images;
    next.frames = images;
    setPageImages(next);
}

QSize PageView::capRasterSize(QSize pixels, qint64 maxPixels)
{
    if (pixels.isEmpty() || maxPixels <= 0)
        return pixels;
    const qint64 area = static_cast<qint64>(pixels.width()) * pixels.height();
    if (area <= maxPixels)
        return pixels;
    const double factor = std::sqrt(static_cast<double>(maxPixels) / static_cast<double>(area));
    return QSize(std::max(1, static_cast<int>(pixels.width() * factor)),
                 std::max(1, static_cast<int>(pixels.height() * factor)));
}

QSize PageView::targetRasterSize() const
{
    const QRectF page = pageRect();
    if (page.isEmpty())
        return {};
    const double dpr = devicePixelRatioF();
    const QSize pixels(std::max(1, qRound(page.width() * dpr)),
                       std::max(1, qRound(page.height() * dpr)));
    // A 300% viewport on a 200% display would be 23 MP; the cap keeps the
    // retained raster bounded and lets the painter stretch it instead.
    return capRasterSize(pixels, kMaxRasterPixels);
}

QSize PageView::gestureRasterSize() const
{
    const QSize target = targetRasterSize();
    if (target.isEmpty())
        return target;
    // A drag composes the page at the fitted scale: the painter stretches it for
    // the duration of the gesture and the release rebuilds at full scale. That
    // is the documented "1x coarse raster", so it follows the display scale
    // instead of hiding an extra cap.
    if (m_viewZoom <= 1.0)
        return target;
    const double factor = 1.0 / m_viewZoom;
    return QSize(std::max(1, qRound(target.width() * factor)),
                 std::max(1, qRound(target.height() * factor)));
}

bool PageView::dragActive() const { return m_drag.kind != DragKind::None; }

bool PageView::cropZoomPulseActive() const
{
    return m_cropZoomPulse.isValid() && m_cropZoomPulse.elapsed() < kEditPulseMs;
}

bool PageView::nudgePulseActive() const
{
    return m_nudgePulse.isValid() && m_nudgePulse.elapsed() < kEditPulseMs;
}

bool PageView::interactionPulseActive() const
{
    return cropZoomPulseActive() || nudgePulseActive();
}

bool PageView::interactionActive() const
{
    return isPanning() || dragActive() || interactionPulseActive();
}

bool PageView::buildAllowed() const
{
    // A held pan never builds while the button is down. A crop zoom is a
    // gesture, so it builds at the fitted scale like a drag; an arrow-nudge
    // burst only lets the frame outline move and composes once it ends.
    return !isPanning() && !nudgePulseActive();
}

bool PageView::rasterMatchesTarget() const
{
    if (m_composed.isNull() || m_composedPageMm != pageMm())
        return false;
    const QSize target = targetRasterSize();
    if (target.isEmpty())
        return true;
    const double width = m_composed.width();
    const double height = m_composed.height();
    return width >= target.width() * kRasterMinFactor &&
           width <= target.width() * kRasterMaxFactor &&
           height >= target.height() * kRasterMinFactor &&
           height <= target.height() * kRasterMaxFactor;
}

void PageView::scheduleSettle()
{
    if (!m_settleTimer || m_document.pages.isEmpty() || pageMm().isEmpty())
        return;
    m_settleTimer->start();
}

void PageView::settleRaster()
{
    if (!isVisible() || m_document.pages.isEmpty() || pageMm().isEmpty())
        return;
    if (isPanning() || dragActive())
        return; // the release settles: never compose under a held button
    if (interactionPulseActive()) {
        scheduleSettle();
        return;
    }
    if (!m_composeWatcher || m_composeInFlight) {
        scheduleSettle(); // try again once the running build has landed
        return;
    }
    if (m_composeFailed)
        return; // a failed build waits for a real change or an explicit retry
    if (!m_contentDirty && rasterMatchesTarget())
        return;

    // A zoom-out leaves a raster with more pixels than the view needs. The
    // painter would scale it down anyway, so replace it with the scaled copy
    // here: that releases the surplus (32 MiB at the cap) before the worker
    // allocates the replacement, and the interim picture is unchanged.
    const QSize target = targetRasterSize();
    if (!m_composed.isNull() && !m_contentDirty && target.width() > 0 &&
        m_composed.width() > target.width() * 1.02) {
        m_composed = m_composed.scaled(target, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        update();
    }
    startCompose();
}

void PageView::startCompose() const
{
    if (!m_composeWatcher || m_composeInFlight)
        return;
    const QSizeF page = pageMm();
    if (page.isEmpty() || m_document.pages.isEmpty())
        return;
    // A drag and a crop zoom change the picture under the pointer: both compose
    // the fitted page and let the release (or the burst end) sharpen it.
    const bool coarse = dragActive() || cropZoomPulseActive();
    const QSize pixels = coarse ? gestureRasterSize() : targetRasterSize();
    if (pixels.isEmpty())
        return;

    ComposeJob job;
    job.generation = ++m_composeGeneration;
    job.revision = m_contentRevision;
    job.document = m_document;
    job.images = m_images;
    job.pageMm = page;
    job.pixels = pixels;
    job.delayMs = m_composeDelayMs;
    job.forceFailure = m_failCompositions;
    job.stop = std::make_shared<std::stop_source>();
    m_activeStop = job.stop;
    m_composeInFlight = true;
    ++m_composeRequests;
    m_composeWatcher->setFuture(QtConcurrent::run([job] { return composePage(job); }));
}

PageView::ComposeResult PageView::composePage(const ComposeJob &job)
{
    ComposeResult result;
    result.generation = job.generation;
    result.revision = job.revision;
    result.pageMm = job.pageMm;
    if (job.delayMs > 0)
        QThread::msleep(static_cast<unsigned long>(job.delayMs));
    if (job.stop->stop_requested()) {
        result.cancelled = true;
        return result;
    }
    if (job.forceFailure)
        return result; // an empty raster, the way a failed allocation looks

    QImage linear(job.pixels, QImage::Format_RGBA64_Premultiplied);
    if (linear.isNull())
        return result;
    linear.fill(Qt::white);
    QPainter painter(&linear);
    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    QTransform scale;
    scale.scale(static_cast<double>(job.pixels.width()) / job.pageMm.width(),
                static_cast<double>(job.pixels.height()) / job.pageMm.height());
    painter.setTransform(scale);
    paintPageContent(painter, job.document, job.document.currentPage, job.images);
    painter.end();

    if (job.stop->stop_requested()) {
        result.cancelled = true;
        return result;
    }
    result.image =
        ColorPipeline::linearToSrgb(linear, job.document.recipe.grayscale, job.stop->get_token());
    if (result.image.isNull() && job.stop->stop_requested())
        result.cancelled = true;
    return result;
}

void PageView::handleComposeFinished()
{
    if (!m_composeWatcher || !m_composeWatcher->isFinished())
        return;
    const ComposeResult result = m_composeWatcher->result();
    if (result.generation == 0 || result.generation == m_handledGeneration)
        return; // the queued signal and a direct wait can both land here
    const bool superseded = m_activeStop && m_activeStop->stop_requested();
    m_handledGeneration = result.generation;
    m_composeInFlight = false;
    m_activeStop.reset();

    if (result.cancelled || superseded) {
        // A newer request can arrive after the worker finishes, before its result lands.
    } else if (result.pageMm != pageMm()) {
        // The paper changed while the worker ran: those pixels belong to another
        // page and must not be stretched over this one.
        m_contentDirty = true;
    } else if (result.image.isNull()) {
        // Keep the current raster and the dirty flag. Retrying on every paint
        // would spin on a permanent failure, so the guard waits for a change.
        m_composeFailed = true;
        if (m_composed.isNull() && m_blankRetries == 0) {
            // Nothing to fall back on: a blank canvas gets exactly one retry,
            // then the guard applies like anywhere else.
            ++m_blankRetries;
            m_composeFailed = false;
        }
    } else {
        installCompose(result);
    }

    if (m_composeFailed || !isVisible())
        return;
    if (m_contentDirty && buildAllowed())
        startCompose(); // a newer document arrived while this one was building
    else if (!rasterMatchesTarget() && !interactionActive())
        scheduleSettle(); // the settle that armed this build was consumed
}

void PageView::installCompose(const ComposeResult &result)
{
    m_composed = result.image;
    m_composedPageMm = result.pageMm;
    m_contentDirty = result.revision != m_contentRevision;
    m_composeFailed = false;
    ++m_compositions;
    update();
}

void PageView::ensureComposed() const
{
    const QSizeF page = pageMm();
    if (page.isEmpty() || pageRect().isEmpty() || m_document.pages.isEmpty()) {
        m_composed = QImage();
        m_composedPageMm = QSizeF();
        m_contentDirty = true;
        return;
    }
    if (!m_composed.isNull() && m_composedPageMm != page) {
        // Another paper or orientation: the old raster has the wrong aspect and
        // cannot stand in for the new page.
        m_composed = QImage();
        m_composedPageMm = QSizeF();
        m_contentDirty = true;
    }
    if (!m_contentDirty || m_composeFailed || !buildAllowed())
        return;
    startCompose(); // no-op while a build is already in flight
}

bool PageView::compositionPending() const { return m_composeInFlight; }

void PageView::retryComposition()
{
    m_composeFailed = false;
    m_blankRetries = 0;
    if (m_contentDirty || !rasterMatchesTarget()) {
        if (!m_composeInFlight)
            startCompose();
        scheduleSettle();
    }
}

void PageView::cancelInteraction(bool commitEdit)
{
    const DragState drag = m_drag;
    const bool wasActive = interactionActive();
    m_spaceHeld = false;
    m_panButton = Qt::NoButton;
    m_drag = DragState{};
    m_cropZoomPulse.invalidate();
    m_nudgePulse.invalidate();
    setCursor(Qt::ArrowCursor);
    if (drag.kind != DragKind::None && drag.changed) {
        if (drag.kind == DragKind::MoveText) {
            if (!commitEdit) {
                moveText(drag.startText);
            } else if (const TextItem *item = selectedTextPtr(); item && onTextMoved) {
                onTextMoved(*item);
            }
            scheduleSettle();
            return;
        }
        if (commitEdit) {
            // Losing the mouse-up is not an undo request: keep the edit.
            if (const Frame *frame = selectedFramePtr(); frame && onFrameCommitted) {
                onFrameCommitted(*frame);
            }
        } else if (Frame *frame = findFrame(m_document, drag.startFrame.id)) {
            *frame = drag.startFrame;
            ++m_contentRevision;
            m_contentDirty = true;
        }
    }
    if (wasActive)
        scheduleSettle();
}

void PageView::setViewZoom(double zoom)
{
    m_viewZoom = std::clamp(zoom, 0.25, 3.0);
    if (m_viewZoom <= 1.0)
        m_viewPan = QPointF();
    // The raster is page-local: the new zoom only changes how it is drawn. The
    // higher resolution arrives once the zooming stops.
    m_composeFailed = false;
    scheduleSettle();
    update();
    if (onViewZoomChanged)
        onViewZoomChanged(m_viewZoom);
}

const TextItem *PageView::selectedTextPtr() const
{
    const Page *page = currentPage();
    if (!page || m_selectedTextId.isEmpty())
        return nullptr;
    for (const TextItem &item : page->texts) {
        if (item.id == m_selectedTextId)
            return &item;
    }
    return nullptr;
}

void PageView::setSelectedText(const QString &textId)
{
    if (m_selectedTextId == textId)
        return;
    if (!textId.isEmpty()) {
        m_allSelected = false;
        setCellSelection({});
    }
    m_selectedTextId = textId;
    if (onTextSelectionChanged)
        onTextSelectionChanged();
    update();
}

void PageView::selectTextOnCanvas(const QString &id)
{
    clearSelection();
    setSelectedText(id);
}

void PageView::moveText(const TextItem &item)
{
    if (!currentPage())
        return;
    for (TextItem &target : m_document.pages[m_document.currentPage].texts) {
        if (target.id == item.id && target != item) {
            target = item;
            if (m_drag.kind == DragKind::MoveText)
                m_drag.changed = true;
            contentChanged(false);
            scheduleSettle();
            return;
        }
    }
}

void PageView::setSelectedFrame(const QString &frameId)
{
    if (!frameId.isEmpty()) {
        m_allSelected = false;
        setCellSelection({});
        setSelectedText(QString());
    }
    if (m_selectedId == frameId)
        return;
    m_selectedId = frameId;
    if (const Frame *frame = selectedFramePtr())
        m_selectedSlotId = frame->slotId;
    updateAccessibleDescription();
    update();
}

void PageView::setSelectedSlot(const QString &slotId)
{
    if (!slotId.isEmpty()) {
        m_allSelected = false;
        setCellSelection({});
        setSelectedText(QString());
    }
    if (m_selectedSlotId == slotId)
        return;
    m_selectedSlotId = slotId;
    updateAccessibleDescription();
    update();
}

void PageView::setCellSelection(QSet<QString> cellIds)
{
    if (cellIds == m_selectedCellIds)
        return;
    m_selectedCellIds = std::move(cellIds);
    if (onCellSelectionChanged)
        onCellSelectionChanged();
    update();
}

void PageView::toggleCellSelection(const QString &slotId)
{
    QSet<QString> cellIds = m_selectedCellIds;
    if (cellIds.isEmpty()) {
        if (!m_selectedSlotId.isEmpty())
            cellIds.insert(m_selectedSlotId);
        clearSelection();
    }
    if (!cellIds.remove(slotId))
        cellIds.insert(slotId);
    setCellSelection(std::move(cellIds));
}

void PageView::selectAllOnCanvas()
{
    flushWheelZoom();
    const Page *page = currentPage();
    if (page && page->hasLayout()) {
        QSet<QString> cellIds;
        for (const Slot &slot : page->slotList)
            cellIds.insert(slot.id);
        if (m_selectedCellIds.isEmpty())
            clearSelection();
        setCellSelection(std::move(cellIds));
        return;
    }

    clearSelection();
    if (page && (!page->frames.isEmpty() || !page->texts.isEmpty())) {
        m_allSelected = true;
        update();
    }
}

const Page *PageView::currentPage() const
{
    if (m_document.pages.isEmpty() || m_document.currentPage < 0 ||
        m_document.currentPage >= m_document.pages.size())
        return nullptr;
    return &m_document.pages.at(m_document.currentPage);
}

void PageView::setUnavailableFrames(const QSet<QString> &frameIds)
{
    if (frameIds == m_unavailable)
        return;
    m_unavailable = frameIds;
    update();
}

PageView::SlotState PageView::slotStateFor(const Slot &slot) const
{
    const Page *page = currentPage();
    if (!page)
        return SlotState::Empty;
    const Frame *frame = SlotGeometry::frameInSlot(*page, slot.id);
    if (!frame)
        return SlotState::Empty;
    if (m_images.frames.contains(frame->id) && !m_images.frames.value(frame->id).isNull())
        return SlotState::Filled;
    // Not decoded yet is "loading", never "missing": a fresh drop goes through
    // the asynchronous preview and must not flash "not found" on the way.
    if (m_unavailable.contains(frame->id) || frame->sourcePath.isEmpty())
        return SlotState::Missing;
    return SlotState::Loading;
}

PageView::SlotState PageView::slotState(const QString &slotId) const
{
    const Page *page = currentPage();
    if (!page)
        return SlotState::Empty;
    const Slot *slot = SlotGeometry::slotById(*page, slotId);
    if (!slot)
        return SlotState::Empty;
    return slotStateFor(*slot);
}

QRectF PageView::slotRect(const QString &slotId) const
{
    const Page *page = currentPage();
    if (!page)
        return {};
    const Slot *slot = SlotGeometry::slotById(*page, slotId);
    if (!slot)
        return {};
    const QRectF cell = SlotGeometry::slotCellMm(*page, *slot);
    if (cell.isEmpty())
        return {};
    return pageToWidget().mapRect(cell);
}

QString PageView::slotAtWidget(const QPointF &widgetPoint) const
{
    const int index = hitSlot(widgetPoint);
    const Page *page = currentPage();
    if (index < 0 || !page)
        return {};
    return page->slotList.at(index).id;
}

void PageView::setCropMode(bool enabled)
{
    m_cropMode = enabled && !m_selectedId.isEmpty();
    update();
}

void PageView::setPrintableArea(const QRectF &areaMm)
{
    if (m_printableAreaMm == areaMm)
        return;
    m_printableAreaMm = areaMm;
    update();
}

void PageView::setEmptyHint(const QString &text)
{
    m_emptyHint = text;
    update();
}

void PageView::setThemeColors(const QColor &canvas, const QColor &border, const QColor &shadow)
{
    m_canvasColor = canvas;
    m_pageBorderColor = border;
    m_pageShadowColor = shadow;
    update();
}

void PageView::setBusyOverlay(bool busy)
{
    if (!m_busyOverlay)
        return;
    m_busyOverlay->setVisible(busy);
    if (busy) {
        m_busyOverlay->adjustSize();
        positionBusyOverlay();
        m_busyOverlay->raise();
    }
}

void PageView::positionBusyOverlay()
{
    if (!m_busyOverlay)
        return;
    const QSize hint = m_busyOverlay->sizeHint();
    m_busyOverlay->resize(hint);
    m_busyOverlay->move(width() - hint.width() - 16, height() - hint.height() - 16);
}

QSizeF PageView::pageMm() const
{
    if (m_document.pages.isEmpty() || m_document.currentPage < 0 ||
        m_document.currentPage >= m_document.pages.size())
        return {};
    return pageSizeMm(m_document.pages.at(m_document.currentPage));
}

QImage PageView::composedImage() const
{
    // A test and utility accessor, never the paint path: it waits for the build
    // that matches the current document so the caller can read pixels.
    for (int pass = 0; pass < 8; ++pass) {
        if (!m_composeWatcher)
            break;
        if (!m_composeInFlight) {
            if (m_composeFailed || !m_contentDirty || m_document.pages.isEmpty() ||
                pageMm().isEmpty())
                break;
            startCompose();
            if (!m_composeInFlight)
                break;
        }
        m_composeWatcher->waitForFinished();
        const_cast<PageView *>(this)->handleComposeFinished();
    }
    return m_composed;
}

QRect PageView::canvasRect() const
{
    const int rulerThickness = fontMetrics().height() + 11;
    return rect().adjusted(rulerThickness, rulerThickness, 0, 0);
}

bool PageView::canvasContains(const QPointF &position) const
{
    return QRectF(canvasRect()).contains(position);
}

QRectF PageView::pageRect() const
{
    const QSizeF page = pageMm();
    if (!(page.width() > 0.0) || !(page.height() > 0.0))
        return {};
    const QRectF area = QRectF(canvasRect()).adjusted(24, 24, -24, -24);
    if (area.width() <= 0 || area.height() <= 0)
        return {};
    const double scale =
        std::min(area.width() / page.width(), area.height() / page.height()) * m_viewZoom;
    const QSizeF size(page.width() * scale, page.height() * scale);
    return QRectF(area.center().x() - size.width() / 2.0 + m_viewPan.x(),
                  area.center().y() - size.height() / 2.0 + m_viewPan.y(), size.width(),
                  size.height());
}

QTransform PageView::pageToWidget() const
{
    const QRectF page = pageRect();
    const QSizeF pageSize = pageMm();
    QTransform transform;
    if (page.isEmpty() || pageSize.isEmpty())
        return transform;
    transform.translate(page.left(), page.top());
    transform.scale(page.width() / pageSize.width(), page.height() / pageSize.height());
    return transform;
}

QPointF PageView::widgetToPage(const QPointF &point) const
{
    bool ok = false;
    const QTransform inverse = pageToWidget().inverted(&ok);
    return ok ? inverse.map(point) : QPointF();
}

const Frame *PageView::selectedFramePtr() const
{
    if (m_selectedId.isEmpty())
        return nullptr;
    return findFrame(m_document, m_selectedId);
}

QPolygonF PageView::frameQuadWidget(const Frame &frame) const
{
    return pageToWidget().map(PhotoItem::frameQuadMm(frame));
}

int PageView::hitFrame(const QPointF &widgetPoint) const
{
    if (m_document.pages.isEmpty())
        return -1;
    const Page &page = m_document.pages.at(m_document.currentPage);
    const QPointF pagePoint = widgetToPage(widgetPoint);
    for (int i = int(page.frames.size()) - 1; i >= 0; --i) {
        const Frame &frame = page.frames.at(i);
        if (!frameQuadWidget(frame).containsPoint(widgetPoint, Qt::OddEvenFill))
            continue;
        // A slotted photograph is only visible inside its cell, so a click on
        // the clipped-away part of a larger frame belongs to whatever is under
        // it, not to a photograph the user cannot see. A dangling slot id is
        // drawn as a free frame by the renderer, so it is hit as one too.
        if (!frame.slotId.isEmpty()) {
            const Slot *slot = SlotGeometry::slotById(page, frame.slotId);
            if (slot && !SlotGeometry::slotCellMm(page, *slot).contains(pagePoint))
                continue;
        }
        return i;
    }
    return -1;
}

int PageView::hitSlot(const QPointF &widgetPoint) const
{
    const Page *page = currentPage();
    if (!page || page->slotList.isEmpty())
        return -1;
    // The model owns the hit rule (cell rectangle, later slots win); the view
    // only converts the pointer to page millimetres.
    const Slot *slot = SlotGeometry::slotAt(*page, widgetToPage(widgetPoint));
    if (!slot)
        return -1;
    return SlotGeometry::slotIndexOf(*page, slot->id);
}

int PageView::hitHandle(const QPointF &widgetPoint) const
{
    const Frame *frame = selectedFramePtr();
    if (!frame)
        return -1;
    // A slotted frame keeps the original handles: the slot clips the photograph,
    // it does not forbid resizing or turning it inside the cell.
    const QPolygonF quad = frameQuadWidget(*frame);
    for (int i = 0; i < 4; ++i) {
        if (QLineF(quad.at(i), widgetPoint).length() <= kHandleHalfPx + 4.0)
            return i;
    }
    const QPointF rotate = rotationHandle(quad, canvasRect());
    if (QLineF(rotate, widgetPoint).length() <= kRotateHitRadiusPx)
        return 4;
    return -1;
}

void PageView::beginDrag(DragKind kind, int handle, const QPointF &pagePoint, const Frame &frame)
{
    m_drag.kind = kind;
    m_drag.handle = handle;
    m_drag.startPage = pagePoint;
    m_drag.startFrame = frame;
    m_drag.changed = false;
    m_cropZoomPulse.invalidate(); // a drag supersedes a crop or nudge burst
    m_nudgePulse.invalidate();
    const auto it = m_images.frames.constFind(frame.id);
    m_drag.pixels = it == m_images.frames.constEnd() ? QSize() : it->size();
    if (kind == DragKind::CropPan) {
        setCursor(Qt::ClosedHandCursor);
    } else if (m_cropMode && kind == DragKind::Resize) {
        // Keep the resize cursor the user grabbed the corner with, instead of
        // dropping to an arrow for the length of the drag.
        const QPolygonF quad = frameQuadWidget(frame);
        const QPointF centre = (quad.at(0) + quad.at(2)) / 2.0;
        const QPointF delta = quad.at(handle) - centre;
        const bool sameSign = (delta.x() >= 0.0) == (delta.y() >= 0.0);
        setCursor(sameSign ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
    } else if (m_cropMode && kind == DragKind::Rotate) {
        setCursor(Qt::CrossCursor);
    } else {
        setCursor(Qt::ArrowCursor);
    }
}

void PageView::updateLiveFrame(const Frame &frame, bool markDragChanged)
{
    Frame *target = findFrame(m_document, frame.id);
    if (!target)
        return;
    *target = frame;
    target->autoPlaced = false;
    if (markDragChanged)
        m_drag.changed = true;
    updateAccessibleDescription();
    // A move inside a drag keeps the running build: the frame preview advances
    // one composition behind the pointer instead of starving every build.
    contentChanged(false);
}

void PageView::flushWheelBurst() { flushWheelZoom(); }

void PageView::flushWheelZoom()
{
    if (m_zoomFrameId.isEmpty())
        return;
    const QString frameId = m_zoomFrameId;
    const Frame finalFrame = m_zoomCurrentFrame;
    const Frame startFrame = m_zoomStartFrame;
    m_zoomFrameId.clear();
    if (m_zoomTimer)
        m_zoomTimer->stop();
    const bool changed = finalFrame.cropCenter != startFrame.cropCenter ||
                         finalFrame.zoom != startFrame.zoom || finalFrame.fit != startFrame.fit ||
                         finalFrame.imageRotationDeg != startFrame.imageRotationDeg;
    if (changed && !frameId.isEmpty() && onFrameCommitted)
        onFrameCommitted(finalFrame);
    // The burst is over: sharpen the raster it left behind.
    scheduleSettle();
}

void PageView::clearSelection()
{
    setSelectedText(QString());
    setCellSelection({});
    if (m_allSelected) {
        m_allSelected = false;
        update();
        return;
    }
    if (m_selectedId.isEmpty() && m_selectedSlotId.isEmpty())
        return;
    m_selectedId.clear();
    m_selectedSlotId.clear();
    if (m_cropMode) {
        m_cropMode = false;
        if (onCropModeExited)
            onCropModeExited();
    }
    updateAccessibleDescription();
    update();
    if (onSelectionChanged)
        onSelectionChanged(QString());
    if (onSlotSelectionChanged)
        onSlotSelectionChanged(QString());
}

QString PageView::cropHint() const
{
    if (!m_cropMode)
        return {};
    const Frame *frame = selectedFramePtr();
    if (!frame)
        return {};
    if (frame->slotId.isEmpty()) {
        return QCoreApplication::translate(
            "Printypo",
            "Drag a corner to crop; the handle turns the photo. Wheel: zoom. Done: exit.");
    }
    return QCoreApplication::translate(
        "Printypo", "Cropping moves the photo inside the section. Wheel: zoom. Done: exit.");
}

void PageView::updateAccessibleDescription()
{
    QStringList parts;
    const Page *page = currentPage();
    if (page) {
        if (const Frame *frame = selectedFramePtr()) {
            if (SlotGeometry::frameIsClipped(*page, *frame)) {
                parts << QCoreApplication::translate("Printypo", "Part of the photo is clipped.");
            }
        }
    }
    const QString description = parts.join(QLatin1Char(' '));
    if (m_accessibleBase == description)
        return;
    m_accessibleBase = description;
    if (m_dropCue.isEmpty())
        setAccessibleDescription(description);
}

QColor PageView::handleOutlineColor() const
{
    // The page may now carry a background, so a light theme colour would
    // vanish on a light one; the handles also get a light underlay.
    QColor colour = palette().color(QPalette::Text);
    if (colour.lightness() > 140)
        colour = QColor(0x2c, 0x2c, 0x30);
    return colour;
}

void PageView::updateDropCue()
{
    QString cue;
    const Page *page = currentPage();
    if (!m_dropSlotId.isEmpty() && page) {
        // A filled cell is replaced, not filled: the cue says so before the
        // button is released, so a photo never disappears without warning.
        if (SlotGeometry::frameInSlot(*page, m_dropSlotId))
            cue = QCoreApplication::translate("Printypo", "Replace");
    }
    if (cue == m_dropCue)
        return;
    m_dropCue = cue;
    // The cue is what a screen reader hears while the drag hovers the cell; the
    // base description returns as soon as the drag leaves.
    if (!cue.isEmpty())
        setAccessibleDescription(cue);
    else
        setAccessibleDescription(m_accessibleBase);
    update();
}

Frame PageView::draggedFrame(const QPointF &pagePoint, bool fine) const
{
    Frame frame = m_drag.startFrame;
    switch (m_drag.kind) {
    case DragKind::Move:
        frame.cx += pagePoint.x() - m_drag.startPage.x();
        frame.cy += pagePoint.y() - m_drag.startPage.y();
        break;
    case DragKind::Resize:
        frame = PhotoItem::resizedFromCorner(frame, m_drag.handle, pagePoint, !fine);
        frame = PhotoItem::adjustCropAfterResize(frame, m_drag.pixels);
        break;
    case DragKind::Rotate: {
        if (m_cropMode) {
            // The frame is the crop window, so the rotate handle turns the
            // picture inside it, not the window on the page. The angle is the
            // pointer's own turn around the frame centre.
            const QPointF centre(frame.cx, frame.cy);
            const QPointF start = m_drag.startPage - centre;
            const QPointF now = pagePoint - centre;
            const double startAngle = qRadiansToDegrees(std::atan2(start.y(), start.x()));
            const double nowAngle = qRadiansToDegrees(std::atan2(now.y(), now.x()));
            double delta = nowAngle - startAngle;
            if (fine)
                delta = std::round(delta / 15.0) * 15.0;
            frame.imageRotationDeg = normalizedImageRotationDeg(frame.imageRotationDeg + delta);
            break;
        }
        const double dx = pagePoint.x() - frame.cx;
        const double dy = pagePoint.y() - frame.cy;
        double angle = qRadiansToDegrees(std::atan2(dy, dx)) + 90.0;
        if (fine)
            angle = std::round(angle / 15.0) * 15.0;
        while (angle > 180.0)
            angle -= 360.0;
        while (angle <= -180.0)
            angle += 360.0;
        frame.angleDeg = angle;
        break;
    }
    case DragKind::CropPan: {
        const QSizeF image = LayoutEngine::imageSizeMm(frame, m_drag.pixels);
        if (image.width() > 0.0 && image.height() > 0.0) {
            const QPointF local = PhotoItem::toFrameLocalMm(frame, pagePoint) -
                                  PhotoItem::toFrameLocalMm(frame, m_drag.startPage);
            const QPointF inImage(
                local.x() * std::cos(qDegreesToRadians(-frame.imageRotationDeg)) -
                    local.y() * std::sin(qDegreesToRadians(-frame.imageRotationDeg)),
                local.x() * std::sin(qDegreesToRadians(-frame.imageRotationDeg)) +
                    local.y() * std::cos(qDegreesToRadians(-frame.imageRotationDeg)));
            frame.cropCenter.setX(frame.cropCenter.x() - inImage.x() / image.width());
            frame.cropCenter.setY(frame.cropCenter.y() - inImage.y() / image.height());
            frame = PhotoItem::clampCrop(frame, m_drag.pixels);
        }
        break;
    }
    case DragKind::MoveText:
    case DragKind::None:
        break;
    }
    // A move, resize or turn can never take a slotted photograph out of its
    // window: the frame is pulled back until a visible part stays inside.
    if (m_drag.kind != DragKind::CropPan && m_drag.kind != DragKind::None) {
        if (const Page *page = currentPage())
            frame = SlotGeometry::clampFrameToCell(*page, frame);
    }
    return frame;
}

void PageView::setRulerPointer(std::optional<QPointF> position)
{
    const QRect canvas = canvasRect();
    if (position && !QRectF(canvas).contains(*position))
        position.reset();
    if (m_rulerPointer == position)
        return;
    m_rulerPointer = position;
    update(QRegion(rect()).subtracted(canvas));
}

void PageView::paintRulers(QPainter &painter, const QRectF &page) const
{
    const QRect canvas = canvasRect();
    const int thickness = canvas.left();
    const QRect corner(0, 0, thickness, thickness);
    const QPalette colors = palette();
    const QColor accent = colors.color(QPalette::Link);
    painter.fillRect(corner, colors.color(QPalette::Window));
    painter.setPen(colors.color(QPalette::WindowText));
    painter.drawText(corner, Qt::AlignCenter, QStringLiteral("mm"));
    if (hasFocus())
        painter.fillRect(thickness / 4, thickness - 3, thickness / 2, 2, accent);

    const QSizeF paperSizeMm = pageMm();
    const QLocale rulerLocale = locale();
    const double baseline = thickness - 0.5;
    const bool showPointer = m_rulerPointer && page.contains(*m_rulerPointer) &&
                             QRectF(canvas).contains(*m_rulerPointer);
    for (const Qt::Orientation orientation : {Qt::Horizontal, Qt::Vertical}) {
        const bool horizontal = orientation == Qt::Horizontal;
        const QRectF strip = horizontal ? QRectF(thickness, 0, canvas.width(), thickness)
                                        : QRectF(0, thickness, thickness, canvas.height());
        const double paperLengthMm = horizontal ? paperSizeMm.width() : paperSizeMm.height();

        painter.save();
        painter.setClipRect(strip);
        painter.fillRect(strip, colors.color(QPalette::Window));
        paintRulerScale(painter, orientation, strip, page, paperLengthMm, colors, rulerLocale);

        painter.setPen(colors.color(QPalette::Mid));
        const double stripEnd = horizontal ? strip.right() : strip.bottom();
        painter.drawLine(rulerPoint(orientation, thickness, baseline),
                         rulerPoint(orientation, stripEnd, baseline));
        if (showPointer) {
            const double position = horizontal ? m_rulerPointer->x() : m_rulerPointer->y();
            painter.setPen(Qt::NoPen);
            painter.setBrush(accent);
            painter.drawPolygon(QPolygonF{rulerPoint(orientation, position, baseline - 1),
                                          rulerPoint(orientation, position - 4, baseline - 7),
                                          rulerPoint(orientation, position + 4, baseline - 7)});
        }
        painter.restore();
    }
}

void PageView::paintEvent(QPaintEvent *event)
{
    QPainter painter(this);
    // WA_OpaquePaintEvent skips Qt's background fill.
    painter.fillRect(rect(), m_canvasColor);
    const QRectF page = pageRect();
    const QRect canvas = canvasRect();
    if (!canvas.contains(event->region().boundingRect()))
        paintRulers(painter, page);
    if (!event->region().intersects(canvas))
        return;
    painter.setClipRect(canvas);
    if (page.isEmpty()) {
        m_composed = QImage();
        m_composedPageMm = QSizeF();
        m_contentDirty = true;
        return;
    }

    painter.setRenderHints(QPainter::Antialiasing | QPainter::SmoothPixmapTransform);
    painter.fillRect(page.adjusted(2, 4, 2, 6), m_pageShadowColor);
    painter.fillRect(page, Qt::white);

    // The composed raster is page-local, so drawing it is a pure transform of
    // the view: a pan repaints one blit and never a recomposition. A build that
    // is still running leaves the last raster for this page on screen.
    ensureComposed();
    if (!m_composed.isNull())
        painter.drawImage(page, m_composed);

    // Preview the printed cut lines at one device pixel at every zoom.
    if (const Page *cutPage = currentPage(); cutPage && cutPage->cutGuides == CutGuides::Print) {
        QPen guidePen(QColor(0x7f, 0x7f, 0x7f), 1.0);
        guidePen.setCosmetic(true);
        painter.setPen(guidePen);
        painter.setBrush(Qt::NoBrush);
        painter.setTransform(pageToWidget());
        for (const QLineF &line : SheetLayout::cutGuideLinesMm(*cutPage))
            painter.drawLine(line);
        painter.resetTransform();
    }

    if (m_printableAreaMm.isValid()) {
        const QRectF printable = pageToWidget().mapRect(m_printableAreaMm).intersected(page);
        QPainterPath margins;
        margins.addRect(page);
        margins.addRect(printable);
        painter.fillPath(margins, QColor(120, 120, 120, 55));
        painter.setPen(QPen(QColor(80, 80, 80, 190), 1, Qt::DashLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawRect(printable);
    }

    // A light line just outside the page keeps the sheet edge visible when the
    // page and the canvas are both dark; on a light canvas it is invisible and
    // the theme border does the work.
    painter.setPen(QPen(QColor(255, 255, 255, 120), 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(page.adjusted(-1, -1, 1, 1));
    painter.setPen(QPen(m_pageBorderColor, 1));
    painter.drawRect(page);

    if (!m_emptyHint.isEmpty()) {
        QFont font = painter.font();
        font.setPointSizeF(font.pointSizeF() * 1.1);
        painter.setFont(font);
        const QRectF hintArea = page.adjusted(page.width() * 0.12, page.height() * 0.42,
                                              -page.width() * 0.12, -page.height() * 0.42);
        // The page is no longer always white, so the hint sits on a translucent
        // plate: a fixed grey would disappear on a dark or busy background.
        const QRectF textRect =
            painter.boundingRect(hintArea, Qt::AlignCenter | Qt::TextWordWrap, m_emptyHint);
        painter.fillRect(textRect.adjusted(-8, -4, 8, 4), QColor(255, 255, 255, 210));
        painter.setPen(QColor(0x55, 0x58, 0x5d));
        painter.drawText(hintArea, Qt::AlignCenter | Qt::TextWordWrap, m_emptyHint);
    }

    // Placeholders and the cell selection are editor furniture: they live here,
    // never in paintPageContent, so no raster, PDF or printer can ever see them.
    if (const Page *current = currentPage()) {
        paintSlotOverlays(painter, *current);
    }

    const auto drawTextOutline = [this, &painter](const TextItem &text) {
        QPen pen(palette().color(QPalette::Highlight));
        pen.setWidthF(1.5);
        pen.setStyle(Qt::DashLine);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(pageToWidget().map(TextGeometry::textQuadMm(text)));
    };
    const auto drawPhotoOutline = [this, &painter](const QPolygonF &quad) {
        QPen underlay(QColor(255, 255, 255, 220));
        underlay.setWidthF(3.6);
        painter.setPen(underlay);
        painter.setBrush(Qt::NoBrush);
        painter.drawPolygon(quad);
        QPen outline(palette().color(QPalette::Highlight));
        outline.setWidthF(1.6);
        painter.setPen(outline);
        painter.drawPolygon(quad);
    };

    if (m_allSelected) {
        if (const Page *current = currentPage()) {
            for (const Frame &frame : current->frames)
                drawPhotoOutline(frameQuadWidget(frame));
            for (const TextItem &text : current->texts)
                drawTextOutline(text);
        }
        return;
    }
    if (const TextItem *text = selectedTextPtr()) {
        drawTextOutline(*text);
        return;
    }

    const Frame *frame = selectedFramePtr();
    if (!frame)
        return;

    const QPolygonF quad = frameQuadWidget(*frame);
    // In crop mode the green crop line is the boundary. Drawing the blue
    // selection line under it makes the two alternate along the same pixels, so
    // the selection line is kept for the normal, non-crop selection only.
    if (!m_cropMode)
        drawPhotoOutline(quad);

    if (m_cropMode) {
        // The crop overlay marks the visible window, not the frame: a slotted
        // photograph is clipped to its cell, so the dim and the dashed outline
        // follow the intersection of the frame and the cell. It is painted
        // before the handles, so the corners stay crisp above the dim.
        QPainterPath visible;
        if (!frame->slotId.isEmpty()) {
            if (const Page *page = currentPage()) {
                if (const Slot *slot = SlotGeometry::slotById(*page, frame->slotId)) {
                    QPainterPath framePath;
                    framePath.addPolygon(quad);
                    framePath.closeSubpath();
                    QPainterPath cellPath;
                    cellPath.addRect(
                        pageToWidget().mapRect(SlotGeometry::slotCellMm(*page, *slot)));
                    visible = framePath.intersected(cellPath);
                }
            }
        }
        if (visible.isEmpty()) {
            visible.addPolygon(quad);
            visible.closeSubpath();
        }
        QPainterPath dim;
        dim.setFillRule(Qt::OddEvenFill);
        dim.addRect(page);
        dim.addPath(visible);
        painter.fillPath(dim, QColor(255, 255, 255, 170));
        QPen cropPen(QColor(0x00, 0x7a, 0x5e), 1.4, Qt::DashLine);
        painter.setPen(cropPen);
        painter.setBrush(Qt::NoBrush);
        painter.drawPath(visible);
    }

    // The handles belong to the frame's own rectangle. A free frame is its own
    // crop window, so it keeps them in crop mode. A slotted photo is cropped by
    // its cell, so its frame keeps no resize or rotate handles there: the cell
    // must stay put and pan plus wheel are the crop gestures.
    const bool frameHandles = !m_cropMode || frame->slotId.isEmpty();
    if (frameHandles) {
        // The fill and the outline are theme-aware, and the outline is forced
        // dark enough to stay visible on a light page; the light underlay keeps
        // it visible on a dark one.
        const QColor handleFill = palette().color(QPalette::Base);
        const QColor handleOutline = handleOutlineColor();
        painter.setPen(QPen(handleOutline, 1.2));
        painter.setBrush(handleFill);
        for (int i = 0; i < 4; ++i) {
            const QPointF point = quad.at(i);
            painter.drawRect(QRectF(point.x() - kHandleHalfPx, point.y() - kHandleHalfPx,
                                    kHandleHalfPx * 2.0, kHandleHalfPx * 2.0));
        }

        const QPointF topMid = (quad.at(0) + quad.at(1)) / 2.0;
        const QPointF rotate = rotationHandle(quad, canvasRect());
        painter.setPen(QPen(handleOutline, 1.2));
        painter.drawLine(topMid, rotate);
        painter.setBrush(handleFill);
        painter.drawEllipse(rotate, 5.0, 5.0);
    }

    if (m_cropMode) {
        // One short line says which gestures crop this page. It sits on a plate
        // at the bottom of the sheet, so it stays readable on a busy photo.
        const QString hint = cropHint();
        if (!hint.isEmpty()) {
            QFont font = painter.font();
            font.setPointSizeF(std::max(7.0, font.pointSizeF() * 0.9));
            painter.setFont(font);
            const QRectF area = page.adjusted(page.width() * 0.04, 0.0, -page.width() * 0.04, -6.0);
            const QRectF textRect = painter.boundingRect(
                area, Qt::AlignBottom | Qt::AlignHCenter | Qt::TextWordWrap, hint);
            painter.fillRect(textRect.adjusted(-8.0, -4.0, 8.0, 4.0), QColor(255, 255, 255, 220));
            painter.setPen(QColor(0x2c, 0x2c, 0x30));
            painter.drawText(area, Qt::AlignBottom | Qt::AlignHCenter | Qt::TextWordWrap, hint);
        }
    }
}

void PageView::paintSlotOverlays(QPainter &painter, const Page &page) const
{
    if (page.slotList.isEmpty())
        return;
    const QColor accent = palette().color(QPalette::Highlight);
    // The section outline is furniture, not selection: a muted grey that stays
    // visible on the white page whether the cell is empty or filled. The accent
    // is reserved for the selected cell.
    const QColor muted(0x8a, 0x8a, 0x92);
    const Slot *firstEmpty = SlotGeometry::firstEmptySlot(page);
    const QTransform transform = pageToWidget();
    const QFont baseFont = painter.font();

    for (const Slot &slot : page.slotList) {
        const QRectF cell = transform.mapRect(SlotGeometry::slotCellMm(page, slot));
        if (cell.width() < 4.0 || cell.height() < 4.0)
            continue;
        const SlotState state = slotStateFor(slot);
        const bool hovered = m_dropSlotId == slot.id;
        const bool selected = m_selectedSlotId == slot.id || m_selectedCellIds.contains(slot.id);
        // In crop mode the cropped cell's boundary is the green crop line. Its
        // own section ring would alternate with the dashes, blue/grey showing
        // through the gaps, so the crop line is the only boundary there.
        const bool croppedCell = m_cropMode && selected;
        const QRectF ring = cell.adjusted(1.0, 1.0, -1.0, -1.0);

        QColor border;
        QColor fill;
        QString text;
        switch (state) {
        case SlotState::Filled:
            break;
        case SlotState::Empty:
            border = muted;
            fill = QColor(muted.red(), muted.green(), muted.blue(), 18);
            if (firstEmpty && firstEmpty->id == slot.id)
                text = QCoreApplication::translate("Printypo", "Drag a photo here");
            break;
        case SlotState::Loading:
            border = QColor(0x9a, 0x9a, 0xa0);
            fill = QColor(0x9a, 0x9a, 0xa0, 14);
            break;
        case SlotState::Missing:
            border = QColor(0xb3, 0x26, 0x1e);
            fill = QColor(0xb3, 0x26, 0x1e, 14);
            text = QCoreApplication::translate("Printypo", "We cannot find this photo.");
            break;
        }

        // The clip window is always visible, filled or not: without it a
        // photograph that fills its cell would look like a free frame. The
        // two-tone ring keeps it readable on a coloured page.
        if (!croppedCell) {
            QPen pen(muted, 1.0);
            if (state != SlotState::Filled)
                pen.setDashPattern({5.0, 4.0});
            drawTwoToneRing(painter, ring, pen, 3.0);
        }

        if (state != SlotState::Filled) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill);
            painter.drawRoundedRect(ring, 3.0, 3.0);
            if (!text.isEmpty() && ring.width() > 54.0 && ring.height() > 22.0) {
                QFont font = baseFont;
                font.setPointSizeF(std::max(7.0, baseFont.pointSizeF() * 0.85));
                painter.setFont(font);
                const QString elided = painter.fontMetrics().elidedText(
                    text, Qt::ElideRight, qRound(ring.width() - 10.0));
                const QRectF textRect =
                    painter.boundingRect(ring.adjusted(4, 2, -4, -2), Qt::AlignCenter, elided);
                // The cue sits on a plate for the same reason the empty-page
                // hint does: a fixed grey disappears on a dark background.
                painter.fillRect(textRect.adjusted(-4, -2, 4, 2), QColor(255, 255, 255, 210));
                painter.setPen(state == SlotState::Missing ? border.darker(115) : border);
                painter.drawText(ring.adjusted(4, 2, -4, -2), Qt::AlignCenter, elided);
            }
        }

        if (selected && !croppedCell) {
            // A selected cell reads as one object even when the cell is filled:
            // the photograph's outline and this ring are the same rectangle.
            drawTwoToneRing(painter, ring, QPen(accent, 2.0), 3.0);
        }

        if (hovered) {
            // A filled cell is replaced, so its hover cue is not the accent drop
            // target: a distinct colour and a `Csere` badge say what the release
            // will do before the photo disappears.
            const bool occupied = SlotGeometry::frameInSlot(page, slot.id) != nullptr;
            const QColor cue = occupied ? QColor(0xc4, 0x55, 0x00) : accent;
            drawTwoToneRing(painter, cell.adjusted(1.5, 1.5, -1.5, -1.5), QPen(cue, 2.4), 4.0);
            if (occupied) {
                const QString label = QCoreApplication::translate("Printypo", "Replace");
                QFont font = baseFont;
                font.setBold(true);
                font.setPointSizeF(std::max(7.0, baseFont.pointSizeF() * 0.9));
                const QFontMetrics metrics(font);
                const int textWidth = metrics.horizontalAdvance(label) + 14;
                const int textHeight = metrics.height() + 6;
                if (cell.width() >= textWidth + 8 && cell.height() >= textHeight + 8) {
                    const QRectF badge(cell.center().x() - textWidth / 2.0, cell.top() + 6.0,
                                       textWidth, textHeight);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(cue);
                    painter.drawRoundedRect(badge, 4.0, 4.0);
                    painter.setFont(font);
                    painter.setPen(Qt::white);
                    painter.drawText(badge, Qt::AlignCenter, label);
                }
            }
        }
    }
}

void PageView::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    // The page rect changed size: draw the raster we have, scaled, and rebuild
    // it at the new scale once the resizing stops.
    m_composeFailed = false;
    positionBusyOverlay();
    scheduleSettle();
    update();
}

void PageView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    // The view may have been resized or moved to another screen while hidden.
    scheduleSettle();
}

void PageView::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    setRulerPointer(std::nullopt);
    // No mouse-up will arrive for a gesture that was running when we went away.
    flushWheelZoom();
    cancelInteraction(false);
}

void PageView::focusOutEvent(QFocusEvent *event)
{
    QWidget::focusOutEvent(event);
    // A drag whose release went to another window must not keep moving frames.
    // A wheel burst that lost focus still made its change: keep it, as one edit.
    flushWheelZoom();
    cancelInteraction(true);
}

bool PageView::event(QEvent *event)
{
    switch (event->type()) {
    case QEvent::Enter:
        setRulerPointer(static_cast<QEnterEvent *>(event)->position());
        break;
    case QEvent::Leave:
        setRulerPointer(std::nullopt);
        break;
    case QEvent::FocusIn:
    case QEvent::FocusOut: {
        const int thickness = canvasRect().left();
        update(0, 0, thickness, thickness);
        break;
    }
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    case QEvent::DevicePixelRatioChange:
#endif
    case QEvent::ScreenChangeInternal:
        // The raster is in the device pixels of the old screen: keep drawing it
        // scaled and rebuild once the window has landed on its new screen.
        m_composeFailed = false;
        scheduleSettle();
        update();
        break;
    default:
        break;
    }
    return QWidget::event(event);
}

void PageView::changeEvent(QEvent *event)
{
    switch (event->type()) {
    case QEvent::FontChange:
        m_composeFailed = false;
        scheduleSettle();
        update();
        break;
    case QEvent::ActivationChange:
    case QEvent::WindowDeactivate:
    case QEvent::ApplicationDeactivate:
        // Alt-Tab in the middle of a drag: the mouse-up will never arrive, and
        // no gesture can be running while the window is being activated.
        if (dragActive() || isPanning() || m_spaceHeld) {
            cancelInteraction(true);
            update();
        }
        break;
    default:
        break;
    }
    QWidget::changeEvent(event);
}

void PageView::mousePressEvent(QMouseEvent *event)
{
    if (!canvasContains(event->position())) {
        QWidget::mousePressEvent(event);
        return;
    }
    if (isPanning()) {
        event->accept();
        return;
    }
    if (event->button() == Qt::MiddleButton ||
        (event->button() == Qt::LeftButton && spacePanReady())) {
        if (dragActive()) {
            event->accept();
            return;
        }
        m_panButton = event->button();
        m_panPosition = event->position();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QWidget::mousePressEvent(event);
        return;
    }
    setFocus(Qt::MouseFocusReason);
    // Keep the crop and the next gesture separate in Undo.
    flushWheelZoom();
    if (event->modifiers().testFlag(Qt::ControlModifier)) {
        const QString slotId = slotAtWidget(event->position());
        if (!slotId.isEmpty()) {
            toggleCellSelection(slotId);
            event->accept();
            return;
        }
    }
    const QPointF pagePoint = widgetToPage(event->position());

    if (m_cropMode) {
        const Frame *frame = selectedFramePtr();
        if (frame) {
            // A free frame is its own crop window, so its corners resize and
            // its rotate handle turns the picture inside it. A slotted photo is
            // cropped by its cell: the frame must stay put, and pan plus wheel
            // are the crop gestures, so no frame handle is accepted there.
            if (frame->slotId.isEmpty()) {
                const int handle = hitHandle(event->position());
                if (handle >= 0) {
                    beginDrag(handle == 4 ? DragKind::Rotate : DragKind::Resize, handle, pagePoint,
                              *frame);
                    event->accept();
                    return;
                }
            }
            if (frameQuadWidget(*frame).containsPoint(event->position(), Qt::OddEvenFill)) {
                beginDrag(DragKind::CropPan, -1, pagePoint, *frame);
                event->accept();
                return;
            }
        }
        m_cropMode = false;
        if (onCropModeExited)
            onCropModeExited();
        update();
        return;
    }

    const int handle = hitHandle(event->position());
    if (handle >= 0) {
        const Frame *frame = selectedFramePtr();
        if (frame) {
            beginDrag(handle == 4 ? DragKind::Rotate : DragKind::Resize, handle, pagePoint, *frame);
            event->accept();
            return;
        }
    }

    const Page *page = currentPage();
    if (const TextItem *text = page ? TextGeometry::hit(*page, pagePoint) : nullptr) {
        const TextItem item = *text;
        selectTextOnCanvas(item.id);
        m_drag = DragState{};
        m_drag.kind = DragKind::MoveText;
        m_drag.startPage = pagePoint;
        m_drag.startText = item;
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    const int index = hitFrame(event->position());
    if (index >= 0 && page) {
        const Frame frame = page->frames.at(index);

        setSelectedFrame(frame.id);
        setSelectedSlot(frame.slotId);
        if (onSelectionChanged)
            onSelectionChanged(frame.id);
        // A drag moves the photograph's frame. Inside a cell the picture may be
        // smaller or larger than the window, and a drag moves the window with
        // it; crop mode is what pans the image inside the frame.
        beginDrag(DragKind::Move, -1, pagePoint, frame);
        event->accept();
        return;
    }

    // The whole cell is a hit, so clicking a photograph or an empty cell
    // selects the cell rather than falling through to the paper.
    const int slotIndex = hitSlot(event->position());
    if (slotIndex >= 0 && page) {
        const Slot &slot = page->slotList.at(slotIndex);
        if (const Frame *occupant = SlotGeometry::frameInSlot(*page, slot.id)) {
            const Frame frame = *occupant;

            setSelectedFrame(frame.id);
            setSelectedSlot(slot.id);
            if (onSelectionChanged)
                onSelectionChanged(frame.id);
            beginDrag(DragKind::Move, -1, pagePoint, frame);
        } else {
            m_selectedId.clear();
            setSelectedSlot(slot.id);
            if (onSlotSelectionChanged)
                onSlotSelectionChanged(slot.id);
        }
        event->accept();
        return;
    }

    clearSelection();
}

void PageView::mouseMoveEvent(QMouseEvent *event)
{
    setRulerPointer(event->position());
    if (isPanning()) {
        m_viewPan += event->position() - m_panPosition;
        m_panPosition = event->position();
        // Panning can reuse the rendered page.
        update();
        return;
    }
    if (m_drag.kind == DragKind::None) {
        if (!canvasContains(event->position())) {
            setCursor(Qt::ArrowCursor);
            return;
        }
        if (spacePanReady()) {
            setCursor(Qt::OpenHandCursor);
            return;
        }
        const Frame *frame = selectedFramePtr();
        if (frame && m_cropMode) {
            // A corner is a resize handle only when the frame is the crop
            // window. On a slotted photo the cell crops, so the frame keeps the
            // pan hand everywhere.
            if (frame->slotId.isEmpty()) {
                const int handle = hitHandle(event->position());
                if (handle >= 0) {
                    if (handle == 4) {
                        setCursor(Qt::CrossCursor);
                    } else {
                        const QPolygonF quad = frameQuadWidget(*frame);
                        const QPointF centre = (quad.at(0) + quad.at(2)) / 2.0;
                        const QPointF delta = quad.at(handle) - centre;
                        const bool sameSign = (delta.x() >= 0.0) == (delta.y() >= 0.0);
                        setCursor(sameSign ? Qt::SizeFDiagCursor : Qt::SizeBDiagCursor);
                    }
                    return;
                }
            }
            if (frameQuadWidget(*frame).containsPoint(event->position(), Qt::OddEvenFill)) {
                setCursor(Qt::OpenHandCursor);
                return;
            }
        }
        setCursor(Qt::ArrowCursor);
        return;
    }
    const QPointF pagePoint = widgetToPage(event->position());
    const bool fine = event->modifiers().testFlag(Qt::ShiftModifier) ||
                      event->modifiers().testFlag(Qt::AltModifier);
    if (m_drag.kind == DragKind::MoveText) {
        moveText(TextGeometry::movedText(m_drag.startText, pagePoint - m_drag.startPage, pageMm()));
        return;
    }
    const Frame frame = draggedFrame(pagePoint, fine);
    if (LayoutEngine::validFrame(frame))
        updateLiveFrame(frame);
}

void PageView::mouseReleaseEvent(QMouseEvent *event)
{
    if (isPanning()) {
        if (event->button() == m_panButton) {
            m_panButton = Qt::NoButton;
            setCursor(spacePanReady() ? Qt::OpenHandCursor : Qt::ArrowCursor);
            // Finish any preview render deferred during the pan.
            scheduleSettle();
        }
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        QWidget::mouseReleaseEvent(event);
        return;
    }
    const bool movingText = m_drag.kind == DragKind::MoveText;
    const bool changed = m_drag.changed;
    m_drag = DragState{};
    setCursor(Qt::ArrowCursor);
    if (changed) {
        if (movingText) {
            if (const TextItem *item = selectedTextPtr(); item && onTextMoved)
                onTextMoved(*item);
        } else if (const Frame *frame = selectedFramePtr(); frame && onFrameCommitted) {
            onFrameCommitted(*frame);
        }
    }
    // The gesture could only afford a coarse raster: schedule the full-scale
    // rebuild instead of composing inside the event that ends the drag.
    scheduleSettle();
}

void PageView::wheelEvent(QWheelEvent *event)
{
    const QPointF position = event->position();
    if (!canvasContains(position)) {
        QWidget::wheelEvent(event);
        return;
    }
    const double factor = wheelZoomFactor(event->angleDelta().y());

    // Which photograph, if any, is under the wheel? Only crop mode acts on a
    // frame; outside it the page zooms, even over a laid-out page. The frame is
    // copied out of the document first: flushWheelZoom() commits synchronously
    // and the window may publish a new document in response, so no pointer into
    // m_document may outlive it.
    Frame target;
    bool hasTarget = false;
    if (m_cropMode) {
        if (const Frame *selected = selectedFramePtr()) {
            target = *selected;
            hasTarget = true;
        }
    }
    const QString targetId = hasTarget ? target.id : QString();

    if (m_cropMode && hasTarget) {
        // Crop mode on a photograph: the wheel magnifies the image inside its
        // frame, slotted or free. The burst now commits once instead of once
        // per notch.
        const QSize pixels =
            m_images.frames.contains(targetId) ? m_images.frames.value(targetId).size() : QSize();
        const QPointF pagePoint = widgetToPage(position);
        Frame updated = PhotoItem::zoomAt(target, pagePoint, factor, pixels);
        if (PhotoItem::clampCrop(updated, pixels).cropCenter != target.cropCenter ||
            updated.zoom != target.zoom) {
            if (m_zoomFrameId != targetId) {
                flushWheelZoom();
                m_zoomStartFrame = target;
            }
            m_zoomFrameId = targetId;
            m_zoomCurrentFrame = updated;
            m_cropZoomPulse.start();
            scheduleSettle();
            updateLiveFrame(updated, false);
            m_zoomTimer->start();
        }
        event->accept();
        return;
    }

    // Outside crop mode the wheel is the page view's own zoom, exactly as it
    // was before slots existed. Ctrl is kept as an equivalent spelling.
    setViewZoom(m_viewZoom * factor);
    event->accept();
}

void PageView::copySelection() const
{
    if (const TextItem *text = selectedTextPtr()) {
        QApplication::clipboard()->setMimeData(new CopiedText(*text));
        return;
    }

    const Page *page = currentPage();
    const Frame *frame = selectedFramePtr();
    if (!page || !frame || frame->sourcePath.isEmpty())
        return;

    QPointF sourceCellOffset;
    if (const Slot *sourceCell = SlotGeometry::slotById(*page, frame->slotId)) {
        const QPointF cellCentre = SlotGeometry::slotCellMm(*page, *sourceCell).center();
        sourceCellOffset = QPointF(frame->cx, frame->cy) - cellCentre;
    }
    QApplication::clipboard()->setMimeData(new CopiedPhoto(*frame, sourceCellOffset));
}

void PageView::pasteSelection()
{
    if (!m_selectedCellIds.isEmpty())
        return;
    const QMimeData *data = QApplication::clipboard()->mimeData();
    if (const auto *text = dynamic_cast<const CopiedText *>(data); text && onTextPasted) {
        const TextItem item = text->item;
        flushWheelZoom();
        onTextPasted(item);
        return;
    }

    const auto *photo = dynamic_cast<const CopiedPhoto *>(data);
    if (!photo || !onPhotoPasted)
        return;
    Frame frame = photo->frame;
    const QPointF sourceCellOffset = photo->sourceCellOffset;
    flushWheelZoom();
    onPhotoPasted(std::move(frame), sourceCellOffset);
}

void PageView::keyPressEvent(QKeyEvent *event)
{
    const Qt::KeyboardModifiers modifiers = event->modifiers();
    // Ctrl and Shift may still be held from the keyboard zoom shortcut.
    constexpr auto zoomShortcutModifiers = Qt::ControlModifier | Qt::ShiftModifier;
    if (event->key() == Qt::Key_Space && !(modifiers & ~zoomShortcutModifiers)) {
        m_spaceHeld = true;
        if (spacePanReady() && !isPanning() && !dragActive())
            setCursor(Qt::OpenHandCursor);
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::SelectAll)) {
        selectAllOnCanvas();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Copy)) {
        copySelection();
        event->accept();
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        event->accept();
        pasteSelection();
        return;
    }

    switch (event->key()) {
    case Qt::Key_Delete:
    case Qt::Key_Backspace:
        if (onDeleteRequested) {
            onDeleteRequested();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
        return;
    case Qt::Key_Escape:
        if (m_cropMode) {
            m_cropMode = false;
            if (onCropModeExited)
                onCropModeExited();
            update();
        } else {
            clearSelection();
        }
        event->accept();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (selectedTextPtr() && onTextEditRequested) {
            onTextEditRequested();
            event->accept();
            return;
        }
        if (m_cropMode) {
            m_cropMode = false;
            if (onCropModeExited)
                onCropModeExited();
            update();
        }
        event->accept();
        return;
    default:
        break;
    }

    QPointF arrowDirection;
    switch (event->key()) {
    case Qt::Key_Left:
        arrowDirection.setX(-1);
        break;
    case Qt::Key_Right:
        arrowDirection.setX(1);
        break;
    case Qt::Key_Up:
        arrowDirection.setY(-1);
        break;
    case Qt::Key_Down:
        arrowDirection.setY(1);
        break;
    default:
        QWidget::keyPressEvent(event);
        return;
    }

    // The next mouse move would overwrite the nudge but leave its undo step.
    if (dragActive()) {
        event->accept();
        return;
    }
    if (m_spaceHeld) {
        // Space + arrows is still a pan gesture after resetting zoom.
        if (spacePanReady()) {
            constexpr double keyboardPanStepPx = 32.0;
            m_viewPan += arrowDirection * keyboardPanStepPx;
            update();
        }
        event->accept();
        return;
    }
    // A delayed crop would overwrite the nudge.
    flushWheelZoom();
    const double stepMm = modifiers.testFlag(Qt::ShiftModifier) ? 0.1 : 1.0;
    const QPointF delta = arrowDirection * stepMm;
    if (const TextItem *text = selectedTextPtr()) {
        event->accept();
        const TextItem moved = TextGeometry::movedText(*text, delta, pageMm());
        if (moved == *text)
            return;

        m_nudgePulse.start();
        moveText(moved);
        if (onTextMoved)
            onTextMoved(moved);
        return;
    }
    const Frame *frame = selectedFramePtr();
    if (!frame) {
        QWidget::keyPressEvent(event);
        return;
    }
    Frame moved = *frame;
    moved.cx += delta.x();
    moved.cy += delta.y();
    if (const Page *page = currentPage())
        moved = SlotGeometry::clampFrameToCell(*page, moved);
    if (moved == *frame) {
        event->accept();
        return;
    }
    moved.autoPlaced = false;
    // Rebuild the preview after the last nudge.
    m_nudgePulse.start();
    scheduleSettle();
    updateLiveFrame(moved);
    if (onFrameCommitted)
        onFrameCommitted(moved);
    event->accept();
}

void PageView::keyReleaseEvent(QKeyEvent *event)
{
    if (event->key() == Qt::Key_Space && m_spaceHeld) {
        if (!event->isAutoRepeat()) {
            m_spaceHeld = false;
            if (!isPanning() && !dragActive())
                setCursor(Qt::ArrowCursor);
        }
        event->accept();
        return;
    }
    QWidget::keyReleaseEvent(event);
}

void PageView::mouseDoubleClickEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !canvasContains(event->position())) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    if (spacePanReady() || isPanning()) {
        mousePressEvent(event);
        return;
    }
    if (event->modifiers().testFlag(Qt::ControlModifier) &&
        !slotAtWidget(event->position()).isEmpty()) {
        mousePressEvent(event);
        return;
    }
    if (m_cropMode) {
        m_cropMode = false;
        if (onCropModeExited)
            onCropModeExited();
        update();
        return;
    }
    const Page *page = currentPage();
    if (!page) {
        QWidget::mouseDoubleClickEvent(event);
        return;
    }
    if (const TextItem *text = TextGeometry::hit(*page, widgetToPage(event->position()))) {
        selectTextOnCanvas(text->id);
        if (onTextEditRequested)
            onTextEditRequested();
        event->accept();
        return;
    }
    const int index = hitFrame(event->position());
    const int slotIndex = index >= 0 ? -1 : hitSlot(event->position());
    const Frame *target = nullptr;
    Frame copy;
    if (index >= 0) {
        copy = page->frames.at(index);
        target = &copy;
    } else if (slotIndex >= 0) {
        target = SlotGeometry::frameInSlot(*page, page->slotList.at(slotIndex).id);
    }
    if (target) {
        setSelectedFrame(target->id);
        setSelectedSlot(target->slotId);
        if (onSelectionChanged)
            onSelectionChanged(target->id);
        m_cropMode = true;
        if (onCropModeChanged)
            onCropModeChanged(true);
        update();
    }
}

void PageView::dragEnterEvent(QDragEnterEvent *event)
{
    // Commit any pending crop zoom before a drop changes the photo.
    flushWheelZoom();
    const bool frames = event->mimeData()->hasFormat(QString::fromLatin1(kFrameMimeType));
    const bool sources = event->mimeData()->hasFormat(QString::fromLatin1(kSourceMimeType));
    if (event->mimeData()->hasUrls() || frames || sources) {
        dragMoveEvent(event);
        // Accept entry over a ruler so the drag can continue onto the paper.
        event->acceptProposedAction();
        return;
    }
    event->ignore();
}

void PageView::dragMoveEvent(QDragMoveEvent *event)
{
    setRulerPointer(event->position());
    const bool overCanvas = canvasContains(event->position());
    m_dropSlotId = overCanvas ? slotAtWidget(event->position()) : QString();
    updateDropCue();
    update();
    if (overCanvas)
        event->acceptProposedAction();
    else
        event->ignore();
}

void PageView::dragLeaveEvent(QDragLeaveEvent *event)
{
    Q_UNUSED(event)
    setRulerPointer(std::nullopt);
    m_dropSlotId.clear();
    updateDropCue();
    update();
}

void PageView::dropEvent(QDropEvent *event)
{
    setRulerPointer(event->position());
    m_dropSlotId.clear();
    updateDropCue();
    update();
    if (!canvasContains(event->position())) {
        event->ignore();
        return;
    }

    flushWheelZoom();
    const QString slotId = slotAtWidget(event->position());
    const QPointF pagePoint = widgetToPage(event->position());

    const QString frameFormat = QString::fromLatin1(kFrameMimeType);
    if (event->mimeData()->hasFormat(frameFormat)) {
        const QString frameId = QString::fromUtf8(event->mimeData()->data(frameFormat));
        if (!frameId.isEmpty() && onFrameDroppedAt)
            onFrameDroppedAt(frameId, slotId, pagePoint);
        event->acceptProposedAction();
        return;
    }

    const QString sourceFormat = QString::fromLatin1(kSourceMimeType);
    if (event->mimeData()->hasFormat(sourceFormat)) {
        const std::optional<PhotoSource> source =
            decodePhotoSourcePayload(event->mimeData()->data(sourceFormat));
        if (source && onSourceDroppedAt)
            onSourceDroppedAt(*source, slotId, pagePoint);
        event->acceptProposedAction();
        return;
    }

    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    }
    if (!paths.isEmpty() && onFilesDroppedAt)
        onFilesDroppedAt(paths, slotId);
    event->acceptProposedAction();
}

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    const QStyle *currentStyle = QApplication::style();
    if (currentStyle && !dynamic_cast<const ButtonFocusStyle *>(currentStyle))
        QApplication::setStyle(new ButtonFocusStyle(currentStyle->name()));
    resize(1280, 800);
    buildUi();
    m_previewWatcher = new QFutureWatcher<PreviewResult>(this);
    connect(m_previewWatcher, &QFutureWatcher<PreviewResult>::finished, this,
            &MainWindow::handlePreviewFinished);
    m_originalWatcher = new QFutureWatcher<OriginalResult>(this);
    connect(m_originalWatcher, &QFutureWatcher<OriginalResult>::finished, this,
            &MainWindow::handleOriginalPreviewFinished);
    applyTheme();
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            [this](Qt::ColorScheme) {
                if (!qEnvironmentVariableIsSet("PRINTYPO_THEME"))
                    applyTheme();
            });
#endif
    buildMenus();
    statusBar()->setSizeGripEnabled(false);
    statusBar()->hide();
    connect(&m_controller, &CanvasController::documentChanged, this,
            [this](const DocumentSnapshot &, CanvasController::Change change) {
                if (change == CanvasController::Change::Edit)
                    markProjectDirty();
                onDocumentChanged();
            });

    JobConfig jobConfig;
    jobConfig.workDir = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
                            .filePath(QStringLiteral("jobs"));
    jobConfig.journalPath = JobJournal::defaultPath();
    m_jobController = std::make_unique<JobController>(m_printStore, jobConfig, &m_cups);

    restoreSettings();
    m_recoveryEnabled = !qEnvironmentVariableIsSet("PRINTYPO_NO_RECOVERY");
    m_checkpointTimer = new QTimer(this);
    m_checkpointTimer->setSingleShot(true);
    m_checkpointTimer->setInterval(2000);
    connect(m_checkpointTimer, &QTimer::timeout, this, &MainWindow::checkpointNow);

    DocumentSnapshot document;
    Page page = emptyPage(currentPaper());
    page.landscape = m_landscape;
    document.pages.append(page);
    m_controller.setDocument(document);
    m_dirty = false;
    updateTitle();
    refreshPrinters();
    const int pendingPrints = JobJournal(jobConfig.journalPath).uncertainCount();
    if (pendingPrints < 0) {
        // The journal exists but cannot be read: do not claim there is nothing
        // to check, because a print may be waiting for an answer.
        statusBar()->showMessage(
            QCoreApplication::translate("Printypo", "The print log cannot be read.") +
                QLatin1Char(' ') +
                QCoreApplication::translate(
                    "Printypo", "The result of an earlier print is uncertain. Check the printer."),
            0);
    } else if (pendingPrints > 0) {
        statusBar()->showMessage(
            QCoreApplication::translate(
                "Printypo", "The result of an earlier print is uncertain. Check the printer."),
            0);
    }

    if (m_recoveryEnabled) {
        const auto latest = m_recovery.loadLatest();
        if (latest && !latest.value().document.pages.isEmpty()) {
            const auto answer = askQuestion(
                this, QStringLiteral("Printypo"),
                QCoreApplication::translate(
                    "Printypo", "An earlier job that was not saved is available. Continue it?"),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
            if (answer == QMessageBox::Yes) {
                applyLoadedProject(latest.value(), true);
            } else if (const auto cleared = m_recovery.clear(); !cleared) {
                showProblem(cleared.error().message);
            }
        }
    }
}

const PrinterCapabilities *MainWindow::printerByQueue(const QString &queue) const
{
    for (const PrinterCapabilities &capabilities : m_printers) {
        if (capabilities.queueName == queue)
            return &capabilities;
    }
    return nullptr;
}

MainWindow::~MainWindow()
{
    // Spin boxes and the canvas can commit edits when they lose focus. Hide
    // the window while the controller and its signal receivers still exist.
    hide();
    // A running CUPS call must not outlive the window that owns its watcher.
    if (m_printWatcher)
        m_printWatcher->waitForFinished();
    if (m_pdfWatcher)
        m_pdfWatcher->waitForFinished();
    // The preview worker holds a copy of the document and a pointer to the
    // image store. Stop it and wait so the store is still alive when it exits.
    if (m_previewStop)
        m_previewStop->request_stop();
    if (m_previewWatcher && m_previewWatcher->isRunning())
        m_previewWatcher->waitForFinished();
    if (m_originalStop)
        m_originalStop->request_stop();
    if (m_originalWatcher && m_originalWatcher->isRunning())
        m_originalWatcher->waitForFinished();
}

void MainWindow::addPrintSettings(QToolBar &toolbar)
{
    const QString title = QCoreApplication::translate("Printypo", "Print settings");
    auto *button = new QPushButton(title, &toolbar);
    button->setObjectName(QStringLiteral("printSettingsButton"));
    toolbar.addWidget(button);

    auto *dialog = new QDialog(&toolbar);
    dialog->setObjectName(QStringLiteral("printSettingsDialog"));
    dialog->setWindowTitle(title);
    auto *layout = new QVBoxLayout(dialog);
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto addField = [form](const QString &label, QComboBox *combo) {
        combo->setAccessibleName(label);
        form->addRow(label, combo);
    };

    m_mediaTypeCombo = new QComboBox(dialog);
    m_mediaTypeCombo->setObjectName(QStringLiteral("mediaType"));
    addField(QCoreApplication::translate("Printypo", "Paper type"), m_mediaTypeCombo);
    connect(m_mediaTypeCombo, &QComboBox::currentIndexChanged, this, [this] {
        if (m_queue.isEmpty())
            return;
        const QVariant media = m_mediaTypeCombo->currentData();
        m_mediaByQueue.insert(m_queue, media);
        turnOffUnsupportedBorderless();
        syncPrinterMargins();
        syncProjectPrintOptions();
        if (qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS"))
            return;
        QSettings settings = appSettings();
        const QString key = QStringLiteral("printer/mediaByQueue");
        QVariantMap savedMedia = settings.value(key).toMap();
        savedMedia.insert(m_queue, media);
        settings.setValue(key, savedMedia);
    });

    m_borderlessCombo = new QComboBox(dialog);
    m_borderlessCombo->setObjectName(QStringLiteral("borderlessCombo"));
    m_borderlessCombo->addItem(QCoreApplication::translate("Printypo", "Automatic"),
                               int(BorderlessOverride::Auto));
    m_borderlessCombo->addItem(QCoreApplication::translate("Printypo", "Off"),
                               int(BorderlessOverride::Off));
    m_borderlessCombo->addItem(QCoreApplication::translate("Printypo", "On"),
                               int(BorderlessOverride::On));
    addField(QCoreApplication::translate("Printypo", "Borderless printing"), m_borderlessCombo);
    connect(m_borderlessCombo, &QComboBox::currentIndexChanged, this,
            &MainWindow::borderlessChanged);

    m_qualityCombo = new QComboBox(dialog);
    m_qualityCombo->setObjectName(QStringLiteral("qualityCombo"));
    m_qualityCombo->addItem(QCoreApplication::translate("Printypo", "Best"), true);
    m_qualityCombo->addItem(QCoreApplication::translate("Printypo", "Normal"), false);
    m_qualityCombo->addItem(QCoreApplication::translate("Printypo", "Draft"), false);
    addField(QCoreApplication::translate("Printypo", "Quality"), m_qualityCombo);
    connect(m_qualityCombo, &QComboBox::currentIndexChanged, this, &MainWindow::qualityChanged);

    m_colorCombo = new QComboBox(dialog);
    m_colorCombo->setObjectName(QStringLiteral("colorCombo"));
    m_colorCombo->addItem(QCoreApplication::translate("Printypo", "In colour"), false);
    m_colorCombo->addItem(QCoreApplication::translate("Printypo", "Greyscale"), true);
    addField(QCoreApplication::translate("Printypo", "Colour"), m_colorCombo);
    connect(m_colorCombo, &QComboBox::currentIndexChanged, this, &MainWindow::colorChanged);
    layout->addLayout(form);

    auto *hint = new QLabel(
        QCoreApplication::translate(
            "Printypo", "Auto follows the printer and paper. Off may leave white margins. On may "
                        "enlarge the page slightly and crop its edges."),
        dialog);
    hint->setWordWrap(true);
    markSecondaryText(hint);
    layout->addWidget(hint);

    m_paperHint = new QLabel(dialog);
    m_paperHint->setWordWrap(true);
    markSecondaryText(m_paperHint);
    m_paperHint->hide();
    layout->addWidget(m_paperHint);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, dialog);
    auto *close = buttons->button(QDialogButtonBox::Close);
    close->setText(QCoreApplication::translate("Printypo", "Close"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    connect(button, &QPushButton::clicked, dialog, &QDialog::open);
}

void MainWindow::buildUi()
{
    auto *toolbar = addToolBar(QCoreApplication::translate("Printypo", "Main"));
    toolbar->setMovable(false);
    toolbar->setToolButtonStyle(Qt::ToolButtonTextOnly);

    auto *printerLabel = new QLabel(QCoreApplication::translate("Printypo", "Printer:"), this);
    toolbar->addWidget(printerLabel);
    m_printerCombo = new QComboBox(this);
    m_printerCombo->setObjectName(QStringLiteral("printerCombo"));
    printerLabel->setBuddy(m_printerCombo);
    m_printerCombo->setMinimumContentsLength(9);
    m_printerCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_printerCombo->setMaximumWidth(240);
    m_printerCombo->setAccessibleName(QCoreApplication::translate("Printypo", "Printer"));
    m_printerCombo->setPlaceholderText(QCoreApplication::translate("Printypo", "No printer"));
    toolbar->addWidget(m_printerCombo);
    connect(m_printerCombo, &QComboBox::currentIndexChanged, this, &MainWindow::printerChanged);
    connect(m_printerCombo, &QComboBox::activated, this, [this](int index) {
        rememberPreference(QStringLiteral("printer/queue"), m_printerCombo->itemData(index));
        syncProjectPrintOptions();
    });

    m_recheckButton = new QPushButton(toolbar);
    m_recheckButton->setObjectName(QStringLiteral("recheckPrinterButton"));
    m_recheckButton->setAccessibleName(QCoreApplication::translate("Printypo", "Refresh printers"));
    setButtonIcon(m_recheckButton, QStringLiteral("refresh"));
    toolbar->addWidget(m_recheckButton);
    connect(m_recheckButton, &QPushButton::clicked, this, &MainWindow::refreshPrinters);

    auto *refreshShortcut = new QShortcut(QKeySequence(kRefreshPrintersKey), this);
    refreshShortcut->setWhatsThis(m_recheckButton->accessibleName());
    refreshShortcut->setAutoRepeat(false);
    connect(refreshShortcut, &QShortcut::activated, m_recheckButton, &QPushButton::click);

    auto *paperLabel = new QLabel(QCoreApplication::translate("Printypo", "Paper size:"), this);
    toolbar->addWidget(paperLabel);
    m_paperCombo = new QComboBox(this);
    paperLabel->setBuddy(m_paperCombo);
    m_paperCombo->setAccessibleName(paperLabel->text());
    m_paperCombo->setMinimumContentsLength(10);
    m_paperCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_paperCombo->setMaximumWidth(228);
    toolbar->addWidget(m_paperCombo);
    m_customPaperButton = new QPushButton(QStringLiteral("+"), this);
    m_customPaperButton->setObjectName(QStringLiteral("customPaperButton"));
    m_customPaperButton->setToolTip(
        QCoreApplication::translate("Printypo", "Add or remove a custom paper size."));
    m_customPaperButton->setAccessibleName(m_customPaperButton->toolTip());
    toolbar->addWidget(m_customPaperButton);
    connect(m_customPaperButton, &QPushButton::clicked, this, &MainWindow::manageCustomPapers);
    rebuildPaperCombo(m_paperName);
    connect(m_paperCombo, &QComboBox::currentIndexChanged, this, &MainWindow::paperChanged);

    auto *orientationLabel =
        new QLabel(QCoreApplication::translate("Printypo", "Orientation:"), this);
    toolbar->addWidget(orientationLabel);
    m_orientationCombo = new QComboBox(this);
    orientationLabel->setBuddy(m_orientationCombo);
    m_orientationCombo->setObjectName(QStringLiteral("pageOrientation"));
    m_orientationCombo->setAccessibleName(QCoreApplication::translate("Printypo", "Orientation"));
    m_orientationCombo->addItem(QCoreApplication::translate("Printypo", "Portrait"));
    m_orientationCombo->addItem(QCoreApplication::translate("Printypo", "Landscape"));
    m_orientationCombo->addItem(QCoreApplication::translate("Printypo", "Automatic"));
    m_orientationCombo->setToolTip(QCoreApplication::translate(
        "Printypo", "Automatic uses the first photo to orient a blank page."));

    toolbar->addWidget(m_orientationCombo);
    connect(m_orientationCombo, &QComboBox::currentIndexChanged, this,
            &MainWindow::orientationChanged);

    addPrintSettings(*toolbar);
    toolbar->addSeparator();
    auto *viewLabel = new QLabel(QCoreApplication::translate("Printypo", "View:"), this);
    toolbar->addWidget(viewLabel);
    m_zoomCombo = new QComboBox(this);
    m_zoomCombo->setObjectName(QStringLiteral("zoomCombo"));
    // Tab focuses the control. A click opens its menu and preserves the current editor.
    m_zoomCombo->setFocusPolicy(Qt::TabFocus);
    viewLabel->setBuddy(m_zoomCombo);
    m_zoomCombo->setAccessibleName(QCoreApplication::translate("Printypo", "View zoom"));
    const QString panHint = QCoreApplication::translate(
        "Printypo", "Move the zoomed page with Space + arrow keys, Space + drag, or middle-button "
                    "drag.");
    m_zoomCombo->setToolTip(panHint);
    m_zoomCombo->addItem(QStringLiteral("50%"), 0.5);
    m_zoomCombo->addItem(QStringLiteral("100%"), 1.0);
    m_zoomCombo->addItem(QStringLiteral("200%"), 2.0);
    m_zoomCombo->setCurrentIndex(1);
    toolbar->addWidget(m_zoomCombo);
    connect(m_zoomCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (!m_pageView)
            return;
        m_pageView->setViewZoom(m_zoomCombo->itemData(index).toDouble());
    });

    auto *central = new QWidget(this);
    auto *layout = new QHBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto *side = new QWidget(central);
    side->setObjectName(QStringLiteral("inspector"));
    side->setMinimumWidth(240);
    auto *sideLayout = new QVBoxLayout(side);
    sideLayout->setContentsMargins(12, 12, 12, 12);
    const auto addSectionHeading = [](QVBoxLayout &column, const QString &text,
                                      QLabel *value = nullptr) {
        auto *label = new QLabel(text, column.parentWidget());
        label->setObjectName(QStringLiteral("sectionHeader"));
        if (!value) {
            column.addWidget(label);
            return;
        }
        auto *row = new QHBoxLayout;
        row->addWidget(label, 1);
        row->addWidget(value, 0, Qt::AlignRight);
        column.addLayout(row);
    };

    auto *library = new QWidget(central);
    library->setObjectName(QStringLiteral("library"));
    library->setMinimumWidth(210);
    auto *libraryLayout = new QVBoxLayout(library);
    libraryLayout->setContentsMargins(12, 12, 12, 12);

    m_addButton = new QPushButton(QCoreApplication::translate("Printypo", "Add photos"), library);
    m_addButton->setObjectName(QStringLiteral("addButton"));
    m_addButton->setAccessibleName(QCoreApplication::translate("Printypo", "Add photos"));
    libraryLayout->addWidget(m_addButton);
    connect(m_addButton, &QPushButton::clicked, this, &MainWindow::addPhotos);

    auto *templatesButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Templates"), library);
    templatesButton->setObjectName(QStringLiteral("templatesButton"));
    templatesButton->setToolTip(QCoreApplication::translate("Printypo", "Templates for this page"));
    libraryLayout->addWidget(templatesButton);
    connect(templatesButton, &QPushButton::clicked, this, &MainWindow::openTemplateBrowser);

    m_photoList = new PhotoListWidget(library);
    m_photoList->setAccessibleName(QCoreApplication::translate("Printypo", "Photos"));
    libraryLayout->addWidget(m_photoList, 1);
    connect(m_photoList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *current) {
        if (!m_syncing && current)
            selectFrame(current->data(FrameIdRole).toString(), true);
    });
    connect(m_photoList, &QWidget::customContextMenuRequested, this,
            &MainWindow::showPhotoListMenu);
    connect(m_photoList, &PhotoListWidget::addSelectedRequested, this, [this] {
        QList<PhotoSource> sources;
        for (int row = 0; row < m_photoList->count(); ++row) {
            const QListWidgetItem *item = m_photoList->item(row);
            if (!item->isSelected())
                continue;
            const PhotoSource source = unusedPhotoSource(*item);
            if (!source.path.isEmpty())
                sources.append(source);
        }
        placeSources(sources, QString());
    });
    connect(m_photoList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *item) {
        const PhotoSource source = unusedPhotoSource(*item);
        if (!source.path.isEmpty())
            placeSources({source}, QString());
    });

    // Each inspector tab scrolls independently. Fixed indices keep keyboard
    // navigation stable, even when the selection disables a tab.
    m_inspectorTabs = new InspectorTabs(side);
    m_inspectorTabs->setObjectName(QStringLiteral("inspectorTabs"));
    m_inspectorTabs->setAccessibleName(QCoreApplication::translate("Printypo", "Settings"));
    m_inspectorTabs->setDocumentMode(true);
    m_inspectorTabs->tabBar()->setExpanding(false);
    m_inspectorTabs->tabBar()->setDrawBase(false);
    m_inspectorTabs->tabBar()->setFocusPolicy(Qt::StrongFocus);
    connect(m_inspectorTabs, &QTabWidget::currentChanged, this, [this](int index) {
        // A page opens at the top, whatever it was last left at, and a switch
        // never inherits the previous page's scroll offset.
        if (index >= 0) {
            if (auto *scroll = qobject_cast<QScrollArea *>(m_inspectorTabs->widget(index)))
                scroll->verticalScrollBar()->setValue(0);
        }
        if (m_settingInspectorTab || index < 0)
            return;
        // A click, Ctrl+Tab or an arrow key: the user's choice holds until the
        // selection context changes, so a slider never flips the panel away.
        m_inspectorTabChosen = true;
    });

    const auto makeScrollPage = [this](QLatin1String name, const QString &accessibleName) {
        auto *scroll = new QScrollArea(m_inspectorTabs);
        scroll->setObjectName(name + QStringLiteral("Scroll"));
        scroll->setAccessibleName(accessibleName);
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        auto *content = new QWidget(scroll);
        content->setObjectName(name + QStringLiteral("Panel"));
        auto *layout = new QVBoxLayout(content);
        layout->setContentsMargins(0, 8, 12, 8);
        scroll->setWidget(content);
        return scroll;
    };

    auto *photoScroll =
        makeScrollPage(QLatin1String("photo"), QCoreApplication::translate("Printypo", "Photo"));
    auto *photoTab = photoScroll->widget();
    auto *photoLayout = qobject_cast<QVBoxLayout *>(photoTab->layout());

    auto *slotScroll =
        makeScrollPage(QLatin1String("slot"), QCoreApplication::translate("Printypo", "Placement"));
    auto *slotTab = slotScroll->widget();
    auto *slotLayout = qobject_cast<QVBoxLayout *>(slotTab->layout());

    auto *pageScroll =
        makeScrollPage(QLatin1String("page"), QCoreApplication::translate("Printypo", "Page"));
    auto *pageTab = pageScroll->widget();
    auto *pageTabLayout = qobject_cast<QVBoxLayout *>(pageTab->layout());

    m_inspectorTabs->addTab(photoScroll, QCoreApplication::translate("Printypo", "Photo"));
    m_inspectorTabs->addTab(slotScroll, QCoreApplication::translate("Printypo", "Placement"));
    m_inspectorTabs->addTab(pageScroll, QCoreApplication::translate("Printypo", "Page"));
    // --- Page: the page's own layout -----------------------------------------
    // A laid-out page is dressed as a whole, so these controls belong to the
    // page and not to one photograph. They live in the Page tab, never next to
    // the photo controls: the layout is invisible while a photo is being edited.
    auto *layoutPanel = new QWidget(pageTab);
    layoutPanel->setObjectName(QStringLiteral("layoutPanel"));
    auto *layoutLayout = new QVBoxLayout(layoutPanel);
    layoutLayout->setContentsMargins(0, 0, 0, 0);
    m_layoutPanel = layoutPanel;

    // The layout's name and how many cells it has. The name is the catalogue's
    // English suggestion, so it reads the same in every language, exactly as the
    // picker names its tiles.
    m_layoutNameLabel = new QLabel(layoutPanel);
    m_layoutNameLabel->setObjectName(QStringLiteral("layoutNameLabel"));
    m_layoutNameLabel->setWordWrap(true);
    QFont layoutNameFont = m_layoutNameLabel->font();
    layoutNameFont.setWeight(QFont::DemiBold);
    m_layoutNameLabel->setFont(layoutNameFont);
    layoutLayout->addWidget(m_layoutNameLabel);
    m_layoutCountLabel = new QLabel(layoutPanel);
    m_layoutCountLabel->setObjectName(QStringLiteral("layoutCountLabel"));
    markSecondaryText(m_layoutCountLabel);
    layoutLayout->addWidget(m_layoutCountLabel);

    // A length in millimetres. The spin gets the full width of the column, which
    // is what a "10.0 mm" value needs next to its own arrows. The two automatic
    // fields share the same shape: a named group title, an "Automatikus" switch
    // and the value below it. The title names the field, so the switch never has
    // to repeat it.
    const auto addTitle = [layoutPanel, layoutLayout](const QString &text, QLatin1String name) {
        auto *title = new QLabel(text, layoutPanel);
        title->setObjectName(name);
        title->setWordWrap(true);
        layoutLayout->addWidget(title);
    };
    const auto addLength = [layoutPanel, layoutLayout](QLatin1String spinName,
                                                       const QString &accessibleName,
                                                       double maximum) {
        auto *spin = new QDoubleSpinBox(layoutPanel);
        spin->setObjectName(spinName);
        spin->setAccessibleName(accessibleName);
        spin->setDecimals(1);
        spin->setRange(0.0, maximum);
        spin->setSingleStep(0.5);
        spin->setSuffix(QStringLiteral(" mm"));
        spin->setMinimumWidth(96);
        layoutLayout->addWidget(spin);
        return spin;
    };
    const auto addAutomatic = [layoutPanel, layoutLayout](const QString &text,
                                                          const QString &name) {
        auto *check = new QCheckBox(text, layoutPanel);
        check->setObjectName(name);
        layoutLayout->addWidget(check);
        return check;
    };

    addTitle(QCoreApplication::translate("Printypo", "Outer margin"), QLatin1String("marginTitle"));
    m_marginAutoCheck = addAutomatic(QCoreApplication::translate("Printypo", "Automatic"),
                                     QLatin1String("marginAutoCheck"));
    m_marginSpin = addLength(QLatin1String("marginSpin"),
                             QCoreApplication::translate("Printypo", "Outer margin"),
                             SlotGeometry::kMaxMarginMm);

    // The gap is the border: the white paper between two photographs. It has
    // no width and no colour of its own, only the distance.
    addTitle(QCoreApplication::translate("Printypo", "Gap between photos"),
             QLatin1String("gutterTitle"));
    m_gutterAutoCheck = addAutomatic(QCoreApplication::translate("Printypo", "Automatic"),
                                     QLatin1String("gutterAutoCheck"));
    m_gutterSpin = addLength(QLatin1String("gutterSpin"),
                             QCoreApplication::translate("Printypo", "Gap between photos"),
                             SlotGeometry::kMaxGutterMm);
    m_gutterHint = new QLabel(
        QCoreApplication::translate(
            "Printypo",
            "The outer margin is the space between the paper edge and the photos. The gap is "
            "between photos. Auto matches the outer margin, and 0 mm makes the photos touch."),
        layoutPanel);
    m_gutterHint->setObjectName(QStringLiteral("gutterHint"));
    m_gutterHint->setWordWrap(true);
    markSecondaryText(m_gutterHint);
    layoutLayout->addWidget(m_gutterHint);

    // Adding a section is a layout action and belongs here. Removing one needs a
    // selected section, so that action lives in Cell instead of sitting greyed
    // out in this panel.
    m_addSlotButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Add cell"), layoutPanel);
    m_addSlotButton->setObjectName(QStringLiteral("addSlotButton"));
    layoutLayout->addWidget(m_addSlotButton);
    connect(m_addSlotButton, &QPushButton::clicked, this, &MainWindow::addSlotToPage);

    m_dissolveLayoutButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Dissolve layout"), layoutPanel);
    m_dissolveLayoutButton->setObjectName(QStringLiteral("dissolveLayoutButton"));
    m_dissolveLayoutButton->setToolTip(
        QCoreApplication::translate("Printypo", "The photos stay where they are."));
    layoutLayout->addWidget(m_dissolveLayoutButton);
    connect(m_dissolveLayoutButton, &QPushButton::clicked, this, &MainWindow::dissolvePageLayout);

    // The template picker is already in the library column, always visible, and
    // it always acts on the current page. A second entry here would be the same
    // action twice.

    // One burst timer for the four spins: a value change restarts it, so the
    // page follows live and the whole burst lands as one undo step.
    if (!m_styleTimer) {
        m_styleTimer = new QTimer(this);
        m_styleTimer->setSingleShot(true);
        m_styleTimer->setInterval(kStyleDebounceMs);
        connect(m_styleTimer, &QTimer::timeout, this, &MainWindow::flushSlotStyle);
    }
    m_pendingStyleField.reset();
    const struct {
        QDoubleSpinBox *spin;
        SlotStyleField field;
    } styleSpins[] = {
        {m_marginSpin, SlotStyleField::Margin},
        {m_gutterSpin, SlotStyleField::Gutter},
    };
    for (const auto &entry : styleSpins) {
        connect(entry.spin, &QDoubleSpinBox::valueChanged, this,
                [this, field = entry.field](double) { queueSlotStyle(field); });
        connect(entry.spin, &QDoubleSpinBox::editingFinished, this, [this, field = entry.field] {
            if (m_pendingStyleField == field && !zoomMenuOpen())
                flushSlotStyle();
        });
    }
    connect(m_marginAutoCheck, &QCheckBox::toggled, this, [this](bool automatic) {
        // A switch is one action, not a burst: it lands at once, and its spin
        // follows it.
        m_marginSpin->setEnabled(!automatic);
        cancelPendingStyle();
        applySlotStyleField(SlotStyleField::Margin);
    });
    connect(m_gutterAutoCheck, &QCheckBox::toggled, this, [this](bool automatic) {
        m_gutterSpin->setEnabled(!automatic);
        cancelPendingStyle();
        applySlotStyleField(SlotStyleField::Gutter);
    });
    layoutPanel->setVisible(false);
    pageTabLayout->addWidget(layoutPanel);

    // The page summary takes the place of layout controls on a free page.
    m_pageSummaryPanel = new QWidget(pageTab);
    m_pageSummaryPanel->setObjectName(QStringLiteral("pageSummaryPanel"));
    auto *summaryLayout = new QVBoxLayout(m_pageSummaryPanel);
    summaryLayout->setContentsMargins(0, 0, 0, 0);
    auto *pageLayoutHint =
        new QLabel(QCoreApplication::translate("Printypo", "This page does not have a layout yet."),
                   m_pageSummaryPanel);
    pageLayoutHint->setObjectName(QStringLiteral("pageLayoutHint"));
    pageLayoutHint->setWordWrap(true);
    markSecondaryText(pageLayoutHint);
    summaryLayout->addWidget(pageLayoutHint);
    pageTabLayout->addWidget(m_pageSummaryPanel);

    // The Page tab keeps sheet tools available without selecting a photo.
    auto *pageTools = new QWidget(pageTab);
    pageTools->setObjectName(QStringLiteral("pageToolsPanel"));
    auto *pageToolsLayout = new QVBoxLayout(pageTools);
    pageToolsLayout->setContentsMargins(0, 0, 0, 0);

    m_alignButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Arrange photos…"), pageTools);
    m_alignButton->setObjectName(QStringLiteral("alignPhotosButton"));
    m_alignButton->setToolTip(
        QCoreApplication::translate("Printypo", "Photos stay in their current order."));
    pageToolsLayout->addWidget(m_alignButton);
    connect(m_alignButton, &QPushButton::clicked, this, &MainWindow::openAlignPhotos);

    auto *guideTitle = new QLabel(QCoreApplication::translate("Printypo", "Cut guides"), pageTools);
    guideTitle->setWordWrap(true);
    pageToolsLayout->addWidget(guideTitle);
    m_guidesCombo = new QComboBox(pageTools);
    m_guidesCombo->setObjectName(QStringLiteral("cutGuidesCombo"));
    m_guidesCombo->setAccessibleName(guideTitle->text());
    m_guidesCombo->addItem(QCoreApplication::translate("Printypo", "None"), int(CutGuides::None));
    m_guidesCombo->addItem(QCoreApplication::translate("Printypo", "Print"), int(CutGuides::Print));
    pageToolsLayout->addWidget(m_guidesCombo);
    connect(m_guidesCombo, &QComboBox::currentIndexChanged, this, &MainWindow::guidesChanged);
    m_guidesHint = new QLabel(pageTools);
    m_guidesHint->setObjectName(QStringLiteral("cutGuidesHint"));
    m_guidesHint->setWordWrap(true);
    markSecondaryText(m_guidesHint);
    pageToolsLayout->addWidget(m_guidesHint);

    pageToolsLayout->addStretch(1);
    pageTabLayout->addWidget(pageTools);

    // The page's own summary line: paper and size. It heads the Page tab, so the
    // page is identified before either the layout or the no-layout state talks
    // about it.
    m_pageInfo = new QLabel(pageTab);
    m_pageInfo->setWordWrap(true);
    m_pageInfo->setObjectName(QStringLiteral("pageInfoLabel"));
    pageTabLayout->insertWidget(0, m_pageInfo);

    // --- Cell: the selected empty section ------------------------------------
    // An empty section is a selection of its own, so this tab earns its open:
    // the section's facts, the action that fills this exact cell, and the action
    // that removes it. No layout numbers, no photo controls, no page tools and no
    // drop hint, because a panel is not a drop target.
    m_slotDetails = new QWidget(slotTab);
    auto *detailsLayout = new QVBoxLayout(m_slotDetails);
    detailsLayout->setContentsMargins(0, 0, 0, 0);
    slotLayout->addWidget(m_slotDetails);
    auto *slotExplanation =
        new QLabel(QCoreApplication::translate(
                       "Printypo", "An empty section is a cut-out on the page; a photo goes here."),
                   m_slotDetails);
    slotExplanation->setObjectName(QStringLiteral("slotExplanation"));
    slotExplanation->setWordWrap(true);
    markSecondaryText(slotExplanation);
    detailsLayout->addWidget(slotExplanation);

    auto *facts = new QGridLayout;
    facts->setContentsMargins(0, 4, 0, 6);
    facts->setHorizontalSpacing(10);
    facts->setVerticalSpacing(4);
    const auto addFact = [this, facts](const QString &labelText, const QString &valueName) {
        auto *label = new QLabel(labelText, m_slotDetails);
        markSecondaryText(label);
        auto *value = new QLabel(m_slotDetails);
        value->setObjectName(valueName);
        value->setWordWrap(true);
        const int row = facts->rowCount();
        facts->addWidget(label, row, 0);
        facts->addWidget(value, row, 1);
        return value;
    };
    m_slotSizeValue =
        addFact(QCoreApplication::translate("Printypo", "Size"), QStringLiteral("slotSizeValue"));
    m_slotPositionValue = addFact(QCoreApplication::translate("Printypo", "Placement"),
                                  QStringLiteral("slotPositionValue"));
    m_slotStateValue = addFact(QCoreApplication::translate("Printypo", "Status"),
                               QStringLiteral("slotStateValue"));
    m_slotClipValue = addFact(QCoreApplication::translate("Printypo", "Clipping"),
                              QStringLiteral("slotClipValue"));
    detailsLayout->addLayout(facts);

    // "Add photo" fills this cell, not the first empty one: the panel is
    // talking about this section, so the file must land here.
    m_slotFillButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Insert photo"), m_slotDetails);
    m_slotFillButton->setObjectName(QStringLiteral("slotAddPhotosButton"));
    detailsLayout->addWidget(m_slotFillButton);
    connect(m_slotFillButton, &QPushButton::clicked, this, &MainWindow::addPhotosToSelectedSlot);

    m_splitSlotButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Split cell"), m_slotDetails);
    m_splitSlotButton->setObjectName(QStringLiteral("splitSlotButton"));
    detailsLayout->addWidget(m_splitSlotButton);
    connect(m_splitSlotButton, &QPushButton::clicked, this,
            [this] { insertLayoutCell(m_selectedSlotId); });

    m_slotRemoveButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Delete cell"), slotTab);
    m_slotRemoveButton->setObjectName(QStringLiteral("slotRemoveButton"));
    slotLayout->addWidget(m_slotRemoveButton);
    connect(m_slotRemoveButton, &QPushButton::clicked, this, &MainWindow::removeSlotFromPage);
    slotLayout->addStretch(1);

    // Selected photo controls.
    auto *fitRow = new QHBoxLayout;
    m_fitButton = new QPushButton(photoTab);
    m_fitButton->setObjectName(QStringLiteral("fitButton"));
    m_fillButton = new QPushButton(photoTab);
    m_fillButton->setObjectName(QStringLiteral("fillButton"));
    fitRow->addWidget(m_fitButton);
    fitRow->addWidget(m_fillButton);
    photoLayout->addLayout(fitRow);
    connect(m_fitButton, &QPushButton::clicked, this,
            [this] { placePhoto(m_selectedId, FitMode::Full); });
    connect(m_fillButton, &QPushButton::clicked, this,
            [this] { placePhoto(m_selectedId, FitMode::Fill); });

    auto *pageMarginRow = new QHBoxLayout;
    m_photoPageMarginLabel =
        new QLabel(QCoreApplication::translate("Printypo", "Page margin"), photoTab);
    m_photoPageMarginLabel->setWordWrap(true);
    m_photoPageMargin = new QDoubleSpinBox(photoTab);
    m_photoPageMargin->setObjectName(QStringLiteral("photoPageMargin"));
    m_photoPageMargin->setAccessibleName(m_photoPageMarginLabel->text());
    m_photoPageMargin->setDecimals(1);
    m_photoPageMargin->setSingleStep(0.5);
    m_photoPageMargin->setSuffix(QStringLiteral(" mm"));
    m_photoPageMarginLabel->setBuddy(m_photoPageMargin);
    pageMarginRow->addWidget(m_photoPageMarginLabel, 1);
    pageMarginRow->addWidget(m_photoPageMargin);
    photoLayout->addLayout(pageMarginRow);
    connect(m_photoPageMargin, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (const auto frame = selectedFrame(); frame && frame->slotId.isEmpty())
            placePhoto(frame->id, frame->fit, value);
    });

    auto *actionRow = new QHBoxLayout;
    m_cropButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Adjust crop"), photoTab);
    m_cropButton->setObjectName(QStringLiteral("cropButton"));
    m_cropButton->setToolTip(QCoreApplication::translate(
        "Printypo", "Drag to reposition the photo inside the crop. Scroll to zoom the photo."));
    m_cropButton->setCheckable(true);
    m_deleteButton = new QPushButton(QCoreApplication::translate("Printypo", "Remove"), photoTab);
    m_deleteButton->setObjectName(QStringLiteral("deleteButton"));
    actionRow->addWidget(m_cropButton);
    actionRow->addWidget(m_deleteButton);
    photoLayout->addLayout(actionRow);
    connect(m_cropButton, &QPushButton::toggled, this, &MainWindow::toggleCrop);
    connect(m_deleteButton, &QPushButton::clicked, this, &MainWindow::deleteSelected);

    auto *layerRow = new QHBoxLayout;
    m_forwardButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Bring forward"), photoTab);
    m_forwardButton->setObjectName(QStringLiteral("forwardButton"));
    m_backwardButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Send backward"), photoTab);
    m_backwardButton->setObjectName(QStringLiteral("backwardButton"));
    layerRow->addWidget(m_forwardButton);
    layerRow->addWidget(m_backwardButton);
    photoLayout->addLayout(layerRow);
    connect(m_forwardButton, &QPushButton::clicked, this, [this] { reorderFrame(1); });
    connect(m_backwardButton, &QPushButton::clicked, this, [this] { reorderFrame(-1); });

    auto *toneRow = new QHBoxLayout;
    m_autoCheck = new ToggleSwitch(photoTab);
    m_autoCheck->setObjectName(QStringLiteral("autoToneSwitch"));
    m_autoCheck->setAccessibleName(QCoreApplication::translate("Printypo", "Auto exposure"));
    m_autoCheck->setToolTip(QCoreApplication::translate(
        "Printypo", "Brightens dark photos, darkens overly bright ones, and softens highlights."));
    auto *toneText = new QVBoxLayout;
    auto *toneTitle = new QLabel(m_autoCheck->accessibleName(), photoTab);
    QFont toneFont = toneTitle->font();
    toneFont.setWeight(QFont::DemiBold);
    toneTitle->setFont(toneFont);
    m_autoHint = new QLabel(photoTab);
    m_autoHint->setObjectName(QStringLiteral("autoExposureStatus"));
    markSecondaryText(m_autoHint);
    m_autoHint->setWordWrap(true);
    toneText->addWidget(toneTitle);
    toneText->addWidget(m_autoHint);
    m_originalButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Original"), photoTab);
    m_originalButton->setObjectName(QStringLiteral("originalButton"));
    m_originalButton->setToolTip(
        QCoreApplication::translate("Printypo", "Hold to see the original."));
    toneRow->addWidget(m_autoCheck);
    toneRow->addLayout(toneText);
    toneRow->addStretch(1);
    toneRow->addWidget(m_originalButton);
    photoLayout->addLayout(toneRow);
    connect(m_autoCheck, &QAbstractButton::toggled, this, &MainWindow::toggleAutoTone);
    connect(m_originalButton, &QPushButton::pressed, this, [this] { showOriginalPressed(true); });
    connect(m_originalButton, &QPushButton::released, this, [this] { showOriginalPressed(false); });

    m_brightnessSlider = new QSlider(Qt::Horizontal, photoTab);
    m_brightnessSlider->setObjectName(QStringLiteral("brightnessSlider"));
    m_brightnessSlider->setAccessibleName(QCoreApplication::translate("Printypo", "Brightness"));
    m_brightnessSlider->setRange(kBrightnessSliderMin, kBrightnessSliderMax);
    m_brightnessSlider->setValue(kBrightnessSliderNeutral);
    m_brightnessSlider->setTracking(false);
    auto *brightnessValue = new QLabel(QStringLiteral("0"), photoTab);
    brightnessValue->setObjectName(QStringLiteral("brightnessValue"));
    addSectionHeading(*photoLayout, m_brightnessSlider->accessibleName(), brightnessValue);
    photoLayout->addWidget(m_brightnessSlider);
    const auto showBrightness = [brightnessValue](int position) {
        const int offset = position - kBrightnessSliderNeutral;
        brightnessValue->setText(offset > 0 ? QStringLiteral("+%1").arg(offset)
                                            : QString::number(offset));
    };
    connect(m_brightnessSlider, &QSlider::sliderMoved, brightnessValue, showBrightness);
    connect(m_brightnessSlider, &QSlider::valueChanged, brightnessValue, showBrightness);
    connect(m_brightnessSlider, &QSlider::valueChanged, this, &MainWindow::brightnessChanged);

    // This turns the photo inside its frame. Angle below turns the frame itself.
    m_imageRotationSlider = new QSlider(Qt::Horizontal, photoTab);
    m_imageRotationSlider->setObjectName(QStringLiteral("imageRotationSlider"));
    m_imageRotationSlider->setAccessibleName(
        QCoreApplication::translate("Printypo", "Photo rotation"));
    m_imageRotationSlider->setRange(int(kMinImageRotationDeg), int(kMaxImageRotationDeg));
    m_imageRotationSlider->setSingleStep(1);
    m_imageRotationSlider->setPageStep(15);
    // Tracking off: the release is the action, so one drag is one undo step.
    m_imageRotationSlider->setTracking(false);
    m_imageRotationValue = new QLabel(QStringLiteral("0°"), photoTab);
    m_imageRotationValue->setObjectName(QStringLiteral("imageRotationValue"));
    addSectionHeading(*photoLayout, m_imageRotationSlider->accessibleName(), m_imageRotationValue);
    photoLayout->addWidget(m_imageRotationSlider);
    connect(m_imageRotationSlider, &QSlider::sliderMoved, m_imageRotationValue,
            [label = m_imageRotationValue](int degrees) {
                label->setText(QStringLiteral("%1°").arg(degrees));
            });
    connect(m_imageRotationSlider, &QSlider::valueChanged, this, &MainWindow::imageRotationChanged);

    auto *imageTurnRow = new QHBoxLayout;
    m_imageRotateLeftButton =
        new QPushButton(QCoreApplication::translate("Printypo", "90° left"), photoTab);
    m_imageRotateLeftButton->setObjectName(QStringLiteral("imageRotateLeft"));
    m_imageRotateRightButton =
        new QPushButton(QCoreApplication::translate("Printypo", "90° right"), photoTab);
    m_imageRotateRightButton->setObjectName(QStringLiteral("imageRotateRight"));
    m_imageResetButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Reset"), photoTab);
    m_imageResetButton->setObjectName(QStringLiteral("imageRotationReset"));
    m_imageResetButton->setToolTip(QCoreApplication::translate(
        "Printypo", "Resets the photo's brightness, zoom, position and rotation."));
    imageTurnRow->addWidget(m_imageRotateLeftButton);
    imageTurnRow->addWidget(m_imageRotateRightButton);
    imageTurnRow->addWidget(m_imageResetButton);
    photoLayout->addLayout(imageTurnRow);
    connect(m_imageRotateLeftButton, &QPushButton::clicked, this, [this] { rotateImageBy(-90.0); });
    connect(m_imageRotateRightButton, &QPushButton::clicked, this, [this] { rotateImageBy(90.0); });
    connect(m_imageResetButton, &QPushButton::clicked, this, &MainWindow::resetImageInsideFrame);

    addSectionHeading(*photoLayout, QCoreApplication::translate("Printypo", "Size"));
    auto *grid = new QGridLayout;
    grid->setContentsMargins(0, 0, 0, 0);
    m_widthSpin = new QDoubleSpinBox(photoTab);
    m_heightSpin = new QDoubleSpinBox(photoTab);
    m_angleSpin = new QDoubleSpinBox(photoTab);
    m_widthSpin->setObjectName(QStringLiteral("widthSpin"));
    m_heightSpin->setObjectName(QStringLiteral("heightSpin"));
    m_angleSpin->setObjectName(QStringLiteral("angleSpin"));
    for (QDoubleSpinBox *spin : {m_widthSpin, m_heightSpin}) {
        spin->setRange(kMinPhotoSizeCm, 100.0);
        spin->setDecimals(2);
        spin->setSuffix(QStringLiteral(" cm"));
        spin->setSingleStep(0.1);
    }
    m_angleSpin->setRange(-180.0, 180.0);
    m_angleSpin->setDecimals(1);
    m_angleSpin->setSuffix(QStringLiteral("°"));
    grid->addWidget(new QLabel(QCoreApplication::translate("Printypo", "Width"), photoTab), 0, 0);
    grid->addWidget(m_widthSpin, 0, 1);
    grid->addWidget(new QLabel(QCoreApplication::translate("Printypo", "Height"), photoTab), 1, 0);
    grid->addWidget(m_heightSpin, 1, 1);
    grid->addWidget(new QLabel(QCoreApplication::translate("Printypo", "Angle"), photoTab), 2, 0);
    grid->addWidget(m_angleSpin, 2, 1);
    photoLayout->addLayout(grid);
    for (QDoubleSpinBox *spin : {m_widthSpin, m_heightSpin, m_angleSpin})
        connect(spin, &QDoubleSpinBox::editingFinished, this, &MainWindow::applySizeFromControls);

    // A slotted frame can be moved, resized or turned out of its window. The
    // reset puts it back on the cell; the hint says when part of the picture is
    // clipped away.
    m_replaceInSlotButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Put the photo back"), photoTab);
    m_replaceInSlotButton->setObjectName(QStringLiteral("replaceInSlotButton"));
    m_replaceInSlotButton->setToolTip(
        QCoreApplication::translate("Printypo", "Fits the photo back onto its place."));
    m_replaceInSlotButton->setVisible(false);
    photoLayout->addWidget(m_replaceInSlotButton);
    connect(m_replaceInSlotButton, &QPushButton::clicked, this, &MainWindow::replaceFrameInSlot);

    m_clippedHint = new QLabel(
        QCoreApplication::translate("Printypo", "Part of the photo is clipped."), photoTab);
    m_clippedHint->setObjectName(QStringLiteral("clippedHint"));
    m_clippedHint->setWordWrap(true);
    markSecondaryText(m_clippedHint);
    m_clippedHint->setVisible(false);
    photoLayout->addWidget(m_clippedHint);

    m_resolutionHint = new QLabel(photoTab);
    m_resolutionHint->setWordWrap(true);
    m_resolutionHint->setProperty("warning", true);
    photoLayout->addWidget(m_resolutionHint);

    m_batchButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Duplicate…"), photoTab);
    m_batchButton->setObjectName(QStringLiteral("batchCopiesButton"));
    m_batchButton->setToolTip(
        QCoreApplication::translate("Printypo", "The same photo many times, in a straight grid."));
    photoLayout->addWidget(m_batchButton);
    connect(m_batchButton, &QPushButton::clicked, this, &MainWindow::openBatchCopies);
    photoLayout->addStretch(1);

    sideLayout->addWidget(m_inspectorTabs);

    m_pageView = new PageView(central);
    m_pageView->setAccessibleName(QCoreApplication::translate("Printypo", "Paper sheet"));
    m_pageView->setAccessibleDescription(panHint);
    m_pageView->onFilesDroppedAt = [this](const QStringList &paths, const QString &slotId) {
        addFilesAt(paths, slotId);
    };
    m_pageView->onPhotoPasted = [this](Frame frame, const QPointF &sourceCellOffset) {
        pastePhoto(std::move(frame), sourceCellOffset);
    };
    m_pageView->onTextPasted = [this](const TextItem &item) { addText(&item); };
    m_pageView->onFrameDroppedAt = [this](const QString &frameId, const QString &slotId,
                                          const QPointF &pagePoint) {
        dropFrameAt(frameId, slotId, pagePoint);
    };
    m_pageView->onSourceDroppedAt = [this](const PhotoSource &source, const QString &slotId,
                                           const QPointF &pagePoint) {
        dropSourceAt(source, slotId, pagePoint);
    };
    m_pageView->onCancelBusy = [this] { cancelPreviewWork(); };
    m_pageView->onSelectionChanged = [this](const QString &frameId) {
        selectFrame(frameId, false);
    };
    m_pageView->onSlotSelectionChanged = [this](const QString &slotId) { selectSlot(slotId); };
    m_pageView->onCellSelectionChanged = [this] { syncFrameControls(); };
    m_pageView->onTextSelectionChanged = [this] { syncTextActions(); };
    m_pageView->onTextEditRequested = [this] { editSelectedText(); };
    m_pageView->onTextMoved = [this](const TextItem &item) { moveSelectedText(item); };
    m_pageView->onFrameCommitted = [this](const Frame &frame) {
        m_controller.apply(FrameChange{frame.id, frame});
    };
    m_pageView->onDeleteRequested = [this] { deleteCanvasSelection(); };
    m_pageView->onCropModeExited = [this] {
        if (m_cropButton->isChecked()) {
            m_cropButton->blockSignals(true);
            m_cropButton->setChecked(false);
            m_cropButton->blockSignals(false);
        }
        m_pageView->setCropMode(false);
        m_cropButton->setText(QCoreApplication::translate("Printypo", "Adjust crop"));
    };
    m_pageView->onCropModeChanged = [this](bool enabled) {
        if (m_cropButton->isChecked() != enabled) {
            m_cropButton->blockSignals(true);
            m_cropButton->setChecked(enabled);
            m_cropButton->blockSignals(false);
        }
        m_pageView->setCropMode(enabled);
        m_cropButton->setText(enabled ? QCoreApplication::translate("Printypo", "Done")
                                      : QCoreApplication::translate("Printypo", "Adjust crop"));
        if (enabled)
            m_pageView->setFocus();
    };
    m_pageView->onViewZoomChanged = [this](double zoom) {
        int best = -1;
        for (int i = 0; i < m_zoomCombo->count(); ++i) {
            if (std::abs(m_zoomCombo->itemData(i).toDouble() - zoom) < 0.01)
                best = i;
        }
        m_zoomCombo->blockSignals(true);
        if (best >= 0) {
            m_zoomCombo->setCurrentIndex(best);
        } else {
            m_zoomCombo->setEditable(true);
            m_zoomCombo->setCurrentIndex(-1);
            m_zoomCombo->setEditText(QStringLiteral("%1%").arg(qRound(zoom * 100.0)));
        }
        m_zoomCombo->blockSignals(false);
    };

    // The tab bar is the top of this column and never scrolls away. Each tab page
    // owns its scroll area instead, so one page's offset can never be another
    // page's starting position.
    side->setMinimumHeight(0);
    m_inspectorPanel = side;
    layout->addWidget(library);
    layout->addWidget(m_pageView, 1);
    layout->addWidget(side);

    auto *printBar = new QWidget(central);
    printBar->setObjectName(QStringLiteral("printBar"));
    auto *printLayout = new QHBoxLayout(printBar);
    printLayout->setContentsMargins(12, 6, 12, 6);

    m_pagesPanel = new PagesPanel(printBar);
    m_pagesPanel->setObjectName(QStringLiteral("pagesPanel"));
    printLayout->addWidget(m_pagesPanel, 0);
    m_pagesPanel->onSelect = [this](int index) { pageSelected(index); };
    m_pagesPanel->onAdd = [this] { addPage(); };
    m_pagesPanel->onDuplicate = [this] { duplicatePage(); };
    m_pagesPanel->onRemove = [this] { removePage(); };
    m_pagesPanel->onMove = [this](int delta) { movePage(delta); };

    auto *notices = new QWidget(printBar);
    auto *noticeLayout = new QHBoxLayout(notices);
    noticeLayout->setContentsMargins(6, 0, 6, 0);
    auto *statusMessage = new NoticeLabel(notices);
    statusMessage->setObjectName(QStringLiteral("statusMessage"));
    statusMessage->setAlignment(Qt::AlignCenter);
    markSecondaryText(statusMessage);
    noticeLayout->addWidget(statusMessage, 1);
    const auto showStatusMessage = [statusMessage](const QString &message) {
        statusMessage->setNoticeText(message);
        statusMessage->setVisible(!message.isEmpty());
    };
    connect(statusBar(), &QStatusBar::messageChanged, statusMessage, showStatusMessage);

    auto *overflowLabel =
        new NoticeLabel(notices, QCoreApplication::translate("Printypo", "Photo cut off"));
    m_overflowLabel = overflowLabel;
    overflowLabel->setObjectName(QStringLiteral("overflowLabel"));
    overflowLabel->setAlignment(Qt::AlignTrailing | Qt::AlignVCenter);
    overflowLabel->setProperty("warning", true);
    overflowLabel->setNoticeText(
        QCoreApplication::translate("Printypo", "Part of the photo will be cut off."));
    noticeLayout->addWidget(overflowLabel);
    m_fitPageButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Fit to page"), notices);
    m_fitPageButton->setObjectName(QStringLiteral("fitPageButton"));
    m_fitPageButton->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    noticeLayout->addWidget(m_fitPageButton);
    connect(m_fitPageButton, &QPushButton::clicked, this, &MainWindow::fitPage);
    printLayout->addWidget(notices, 1);

    auto *copiesLabel = new QLabel(QCoreApplication::translate("Printypo", "Copies"), printBar);
    printLayout->addWidget(copiesLabel);
    m_copiesSpin = new QSpinBox(printBar);
    m_copiesSpin->setObjectName(QStringLiteral("printCopies"));
    m_copiesSpin->setRange(1, 99);
    m_copiesSpin->setValue(1);
    connect(m_copiesSpin, &QSpinBox::valueChanged, this, &MainWindow::syncProjectPrintOptions);
    m_copiesSpin->setAccessibleName(QCoreApplication::translate("Printypo", "Number of copies"));
    copiesLabel->setBuddy(m_copiesSpin);
    printLayout->addWidget(m_copiesSpin);
    auto *savePdfButton =
        new QPushButton(QCoreApplication::translate("Printypo", "Save PDF…"), printBar);
    savePdfButton->setObjectName(QStringLiteral("savePdfButton"));
    setButtonIcon(savePdfButton, QStringLiteral("sheet"));
    printLayout->addWidget(savePdfButton);
    connect(savePdfButton, &QPushButton::clicked, this, &MainWindow::savePdfAll);

    const QString printLabel = QCoreApplication::translate("Printypo", "Print");
    m_printButton = new QPushButton(
        QCoreApplication::translate("Printypo", "Print %n page", nullptr, 2), printBar);
    m_printButton->setAccessibleName(printLabel);
    m_printButton->setObjectName(QStringLiteral("printButton"));
    printLayout->addWidget(m_printButton);
    connect(m_printButton, &QPushButton::clicked, this, &MainWindow::printNow);
    auto *printShortcut = new QShortcut(QKeySequence::Print, m_printButton);
    printShortcut->setWhatsThis(printLabel);
    printShortcut->setAutoRepeat(false);
    connect(printShortcut, &QShortcut::activated, m_printButton, &QPushButton::click);

    auto *centralLayout = new QVBoxLayout(central);
    centralLayout->setContentsMargins(0, 0, 0, 0);
    centralLayout->setSpacing(0);
    centralLayout->addLayout(layout, 1);
    centralLayout->addWidget(printBar);
    setCentralWidget(central);

    m_resizeTimer = new QTimer(this);
    m_resizeTimer->setSingleShot(true);
    m_resizeTimer->setInterval(80);

    applyTheme();

    // Reserve room for the warning icon, Fit to page, and a status ellipsis
    // so showing a notice doesn't resize the canvas.
    statusMessage->setMinimumWidth(
        statusMessage->fontMetrics().horizontalAdvance(QStringLiteral("…")));
    notices->setMinimumSize(noticeLayout->minimumSize());
    showStatusMessage(statusBar()->currentMessage());
    updateCutOffWarning();

    // Reserve room for both print labels so the page strip stays in place.
    const int twoPagePrintWidth = m_printButton->sizeHint().width();
    m_printButton->setText(printLabel);
    m_printButton->setMinimumWidth(std::max(twoPagePrintWidth, m_printButton->sizeHint().width()));

    // Measure the translated sidebar controls after the stylesheet has set their padding.
    library->ensurePolished();
    const int libraryWidth = std::max(210, libraryLayout->minimumSize().width());
    library->setMinimumWidth(libraryWidth);
    library->setMaximumWidth(std::max(250, libraryWidth));
    side->ensurePolished();
    int inspectorWidth = std::max(240, sideLayout->minimumSize().width());
    const QMargins insets = sideLayout->contentsMargins();
    for (QScrollArea *scroll : {photoScroll, slotScroll, pageScroll}) {
        const int contentWidth = scroll->widget()->minimumSizeHint().width();
        const int scrollbarWidth = scroll->verticalScrollBar()->sizeHint().width();
        inspectorWidth = std::max(inspectorWidth,
                                  contentWidth + scrollbarWidth + insets.left() + insets.right());
    }
    inspectorWidth += 24;
    // Give translated controls room when it is available. The tab can scroll
    // horizontally when the window is too narrow for its contents.
    sideLayout->addSpacerItem(
        new QSpacerItem(inspectorWidth, 0, QSizePolicy::Preferred, QSizePolicy::Fixed));
    side->setMaximumWidth(std::max(330, inspectorWidth));
}

void MainWindow::buildMenus()
{
    const QColor iconColor = palette().color(QPalette::Link);
    const auto addAction = [iconColor](QMenu *menu, const QString &label, const char *icon) {
        QAction *action = menu->addAction(label);
        setMenuIcon(action, QString::fromLatin1(icon), iconColor);
        return action;
    };
    QMenu *fileMenu = menuBar()->addMenu(QCoreApplication::translate("Printypo", "&File"));
    fileMenu->setObjectName(QStringLiteral("fileMenu"));

    QAction *open = addAction(fileMenu, QCoreApplication::translate("Printypo", "Open project"),
                              "open_directory");
    open->setShortcut(QKeySequence::Open);
    connect(open, &QAction::triggered, this, &MainWindow::openProject);

    QAction *saveProjectAction =
        addAction(fileMenu, QCoreApplication::translate("Printypo", "Save project"), "save");
    saveProjectAction->setShortcut(QKeySequence::Save);
    connect(saveProjectAction, &QAction::triggered, this, &MainWindow::saveProject);

    QAction *saveAs =
        addAction(fileMenu, QCoreApplication::translate("Printypo", "Save project as"), "rename");
    saveAs->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+S")));
    connect(saveAs, &QAction::triggered, this, &MainWindow::saveProjectAs);

    QAction *portable =
        addAction(fileMenu, QCoreApplication::translate("Printypo", "Save portable copy"), "copy");
    connect(portable, &QAction::triggered, this, &MainWindow::savePortableCopy);

    fileMenu->addSeparator();
    QAction *add = addAction(fileMenu, QCoreApplication::translate("Printypo", "Add photos"),
                             "insert_reference");
    add->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+A")));
    connect(add, &QAction::triggered, this, &MainWindow::addPhotos);

    QAction *batch = addAction(fileMenu, QCoreApplication::translate("Printypo", "Add as batch"),
                               "insert_reference");
    batch->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_B));
    connect(batch, &QAction::triggered, this, &MainWindow::addPhotosAsBatch);

    QAction *save =
        addAction(fileMenu, QCoreApplication::translate("Printypo", "Save as PDF"), "sheet");
    save->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
    connect(save, &QAction::triggered, this, &MainWindow::savePdfAll);

    QAction *saveCurrent = addAction(
        fileMenu, QCoreApplication::translate("Printypo", "Save current page as PDF"), "sheet");
    saveCurrent->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+E")));
    connect(saveCurrent, &QAction::triggered, this, &MainWindow::savePdfCurrent);

    fileMenu->addSeparator();
    QAction *presets =
        addAction(fileMenu, QCoreApplication::translate("Printypo", "Printer presets"), "save");
    connect(presets, &QAction::triggered, this, &MainWindow::managePrinterPresets);
    buildLanguageMenu(fileMenu);
    fileMenu->addSeparator();
    QAction *quit = addAction(fileMenu, QCoreApplication::translate("Printypo", "Quit"), "quit");
    quit->setShortcut(QKeySequence::Quit);
    connect(quit, &QAction::triggered, this, &QWidget::close);

    QMenu *editMenu = menuBar()->addMenu(QCoreApplication::translate("Printypo", "&Edit"));
    m_undoAction = m_controller.undoStack()->createUndoAction(
        this, QCoreApplication::translate("Printypo", "Undo"));
    m_undoAction->setShortcut(QKeySequence::Undo);
    setMenuIcon(m_undoAction, QStringLiteral("undo"), iconColor);
    m_redoAction = m_controller.undoStack()->createRedoAction(
        this, QCoreApplication::translate("Printypo", "Redo"));
    QList<QKeySequence> redoKeys = QKeySequence::keyBindings(QKeySequence::Redo);
    const QKeySequence ctrlShiftZ(Qt::CTRL | Qt::SHIFT | Qt::Key_Z);
    if (!redoKeys.contains(ctrlShiftZ))
        redoKeys.append(ctrlShiftZ);
    m_redoAction->setShortcuts(redoKeys);
    setMenuIcon(m_redoAction, QStringLiteral("redo"), iconColor);
    editMenu->addAction(m_undoAction);
    editMenu->addAction(m_redoAction);
    editMenu->addSeparator();
    QAction *remove = addAction(
        editMenu, QCoreApplication::translate("Printypo", "Remove selected element"), "trash");
    remove->setShortcut(QKeySequence::Delete);
    connect(remove, &QAction::triggered, this, &MainWindow::deleteSelected);

    QMenu *insertMenu = menuBar()->addMenu(QCoreApplication::translate("Printypo", "&Insert"));
    QAction *textAction =
        addAction(insertMenu, QCoreApplication::translate("Printypo", "Add text"), "type");
    textAction->setShortcut(QKeySequence(QStringLiteral("Ctrl+T")));
    connect(textAction, &QAction::triggered, this, [this] { addText(); });

    editMenu->addSeparator();
    m_editTextAction =
        addAction(editMenu, QCoreApplication::translate("Printypo", "Edit selected text"), "type");
    connect(m_editTextAction, &QAction::triggered, this, &MainWindow::editSelectedText);
    m_deleteTextAction =
        addAction(editMenu, QCoreApplication::translate("Printypo", "Delete text"), "trash");
    connect(m_deleteTextAction, &QAction::triggered, this, &MainWindow::deleteSelectedText);
    syncTextActions();

    QMenu *helpMenu = menuBar()->addMenu(QCoreApplication::translate("Printypo", "&Help"));
    helpMenu->setObjectName(QStringLiteral("helpMenu"));
    QAction *shortcuts =
        addAction(helpMenu, QCoreApplication::translate("Printypo", "Keyboard shortcuts"), "type");
    shortcuts->setObjectName(QStringLiteral("keyboardShortcutsAction"));
    shortcuts->setShortcut(QKeySequence::HelpContents);
    connect(shortcuts, &QAction::triggered, this,
            [this] { showShortcutsDialog(*this, *m_pagesPanel, *m_pageView, *m_printButton); });
    QAction *diagnostics =
        addAction(helpMenu, QCoreApplication::translate("Printypo", "Diagnostics"), "search");
    connect(diagnostics, &QAction::triggered, this, &MainWindow::showDiagnostics);

    helpMenu->addSeparator();

    QAction *about = addAction(helpMenu, QCoreApplication::translate("Printypo", "About"), "about");
    connect(about, &QAction::triggered, this, &MainWindow::showAbout);
}

void MainWindow::buildLanguageMenu(QMenu *parent)
{
    QMenu *languageMenu = parent->addMenu(QCoreApplication::translate("Printypo", "Language"));
    languageMenu->setObjectName(QStringLiteral("languageMenu"));

    // The language names stay in their own script; the current one is checked.
    const QString selected = pp::i18n::selectedLanguage();
    auto *group = new QActionGroup(languageMenu);
    group->setExclusive(true);

    auto addLanguage = [languageMenu, group, selected](const QString &code) {
        QAction *action = languageMenu->addAction(pp::i18n::nativeName(code));
        action->setCheckable(true);
        action->setChecked(pp::i18n::resolveLocale(code) == selected);
        action->setData(code);
        group->addAction(action);
        return action;
    };

    connect(addLanguage(QStringLiteral("en")), &QAction::triggered, this,
            [this] { setLanguage(QStringLiteral("en")); });
    for (const pp::i18n::Language &language : pp::i18n::targetLanguages())
        connect(addLanguage(language.code), &QAction::triggered, this,
                [this, code = language.code] { setLanguage(code); });
}

void MainWindow::setLanguage(const QString &code)
{
    if (pp::i18n::resolveLocale(code) == pp::i18n::selectedLanguage())
        return;
    pp::i18n::saveLanguage(code);
    pp::i18n::installLanguage(pp::i18n::selectedLanguage());
    // The menu is still running its own event loop while the action fires, so
    // the rebuild waits until the click is fully delivered.
    QTimer::singleShot(0, this, &MainWindow::rebuildUi);
}

void MainWindow::rebuildUi()
{
    // The browser labels are translated as well; close it rather than leaving
    // a dialog in the previous language.
    if (m_templateDialog) {
        m_templateDialog->close();
        m_templateDialog = nullptr;
    }
    // Everything the user was looking at survives the language change, including
    // which inspector tab was open and whether it was a manual choice.
    const QString selected = m_selectedId;
    const bool dirty = m_dirty;
    const int copies = m_copiesSpin ? m_copiesSpin->value() : 1;
    const double zoom = m_pageView ? m_pageView->viewZoom() : 1.0;
    const bool landscape = m_landscape;
    const int inspectorTab = m_inspectorTabs ? m_inspectorTabs->currentIndex() : -1;
    const bool inspectorTabChosen = m_inspectorTabChosen;
    if (!currentPaper().name.isEmpty())
        m_paperName = currentPaper().name;

    if (m_resizeTimer) {
        m_resizeTimer->stop();
        delete m_resizeTimer;
        m_resizeTimer = nullptr;
    }
    if (m_undoAction) {
        delete m_undoAction;
        m_undoAction = nullptr;
    }
    if (m_redoAction) {
        delete m_redoAction;
        m_redoAction = nullptr;
    }
    m_editTextAction = nullptr;
    m_deleteTextAction = nullptr;
    const QList<QAction *> menuActions = menuBar()->actions();
    for (QAction *action : menuActions) {
        menuBar()->removeAction(action);
        delete action->menu();
    }
    const QList<QToolBar *> toolbars = findChildren<QToolBar *>();
    for (QToolBar *bar : toolbars) {
        removeToolBar(bar);
        delete bar;
    }
    if (m_checkpointTimer)
        m_checkpointTimer->stop();
    if (QWidget *central = takeCentralWidget())
        delete central;

    m_pageView = nullptr;
    m_photoList = nullptr;
    m_pagesPanel = nullptr;
    m_overflowLabel = nullptr;
    m_fitPageButton = nullptr;
    m_inspectorPanel = nullptr;
    m_inspectorTabs = nullptr;
    m_layoutPanel = nullptr;
    m_pageSummaryPanel = nullptr;
    m_pageInfo = nullptr;
    m_slotDetails = nullptr;
    m_slotSizeValue = nullptr;
    m_slotPositionValue = nullptr;
    m_slotStateValue = nullptr;
    m_slotClipValue = nullptr;
    m_splitSlotButton = nullptr;
    m_slotRemoveButton = nullptr;
    m_inspectorContext.clear();
    m_inspectorTabChosen = false;
    m_settingInspectorTab = false;
    m_printButton = nullptr;
    m_printerCombo = nullptr;

    m_selectedId = selected;
    buildUi();
    buildMenus();

    refreshPrinters();

    onDocumentChanged();
    // The rebuilt tabs start on the auto-selected page. Put the one the user was
    // reading back, when it still has content; a manual choice survives the
    // language change just like it survives a slider drag.
    if (m_inspectorTabs && inspectorTab >= 0 && m_inspectorTabs->isTabEnabled(inspectorTab)) {
        setInspectorTab(inspectorTab);
        m_inspectorTabChosen = inspectorTabChosen;
    }
    m_dirty = dirty;
    updateBusyOverlay();

    m_orientationCombo->blockSignals(true);
    m_orientationCombo->setCurrentIndex(m_autoOrientation ? 2 : int(landscape));
    m_orientationCombo->blockSignals(false);
    const QSignalBlocker copiesBlocker(m_copiesSpin);
    m_copiesSpin->setValue(copies);
    if (m_pageView)
        m_pageView->setViewZoom(zoom);
    m_printButton->setEnabled(!m_printInProgress);
    updateTitle();
    if (m_checkpointTimer && dirty)
        m_checkpointTimer->start();
}

void MainWindow::syncTextActions()
{
    const bool selected = selectedText().has_value();
    if (m_editTextAction)
        m_editTextAction->setEnabled(selected);
    if (m_deleteTextAction)
        m_deleteTextAction->setEnabled(selected);
}

std::optional<TextItem> MainWindow::selectedText() const
{
    if (!m_pageView)
        return std::nullopt;
    const QString id = m_pageView->selectedText();
    const DocumentSnapshot document = m_controller.document();
    if (id.isEmpty() || document.pages.isEmpty())
        return std::nullopt;
    for (const TextItem &item : document.pages.at(document.currentPage).texts) {
        if (item.id == id)
            return item;
    }
    return std::nullopt;
}

void MainWindow::addText(const TextItem *copiedText)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    Page page = document.pages.at(document.currentPage);
    if (page.texts.size() >= kMaxTextsPerPage) {
        showProblem(QCoreApplication::translate("Printypo", "A page can hold at most %1 texts.")
                        .arg(kMaxTextsPerPage));
        return;
    }
    const QSizeF sheet = pageSizeMm(page);
    TextItem item = copiedText ? *copiedText : TextItem{};
    item.id = makeId(QStringLiteral("text"));
    if (copiedText) {
        offsetPastedItem(item, page.texts, sheet);
    } else {
        item.fontPt = 14.0;
        item.cx = sheet.width() / 2.0;
        item.cy = sheet.height() * 5.0 / 6.0;
        for (const TextItem &existing : page.texts)
            item.z = std::max(item.z, std::min(existing.z + 1, kMaxTextZ));
        TextDialog dialog(item, false, this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        item = dialog.item();
    }
    page.texts.append(item);
    const auto published =
        m_controller.publishPage(page, QCoreApplication::translate("Printypo", "Add text"));
    if (!published) {
        showProblem(published.error().message);
        return;
    }
    selectFrame(QString(), false);
    m_pageView->setSelectedText(item.id);
    m_pageView->setFocus();
}

void MainWindow::editSelectedText()
{
    const auto item = selectedText();
    if (!item)
        return;
    TextDialog dialog(*item, true, this);
    if (dialog.exec() == QDialog::Accepted)
        moveSelectedText(dialog.item());
}

void MainWindow::moveSelectedText(const TextItem &item)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    Page page = document.pages.at(document.currentPage);
    for (TextItem &stored : page.texts) {
        if (stored.id == item.id) {
            stored = item;
            const auto published =
                m_controller.publishPage(page, QCoreApplication::translate("Printypo", "Text"));
            if (!published)
                showProblem(published.error().message);
            return;
        }
    }
}

void MainWindow::deleteSelectedText()
{
    const auto item = selectedText();
    if (!item)
        return;
    const DocumentSnapshot document = m_controller.document();
    Page page = document.pages.at(document.currentPage);
    page.texts.removeIf([&](const TextItem &stored) { return stored.id == item->id; });
    const auto published =
        m_controller.publishPage(page, QCoreApplication::translate("Printypo", "Delete text"));
    if (!published)
        showProblem(published.error().message);
}

void MainWindow::showAbout()
{
    AboutDialog dialog(this);
    dialog.exec();
}

PaperSpec MainWindow::currentPaper() const
{
    if (m_papers.isEmpty())
        return PaperSpec{};
    const int index = m_paperCombo ? m_paperCombo->currentIndex() : 0;
    return m_papers.at(std::clamp(index, 0, static_cast<int>(m_papers.size()) - 1));
}

QList<PaperSpec> MainWindow::papersForQueue(const QString &queue) const
{
    QList<PaperSpec> papers = defaultPapers();
    if (!qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS"))
        papers.append(m_customPaperStore.all());
    const PrinterCapabilities *printer = printerByQueue(queue);
    if (!printer || printer->pageSizes.isEmpty())
        return papers;

    papers.removeIf([&](const PaperSpec &paper) {
        return !PrinterAdapter::supportsPaperSize(*printer, paper);
    });
    for (const PageSizeCapability &mode : printer->pageSizes) {
        const double width = std::min(mode.widthMm, mode.heightMm);
        const double height = std::max(mode.widthMm, mode.heightMm);
        if (width <= 0.0 || !std::isfinite(height) || !std::isfinite(width))
            continue;
        const auto matches = [&](const PaperSpec &paper) {
            const QSizeF sheet = PaperGeometry::forPaper(paper, false).logicalSizeMm();
            return std::abs(std::min(sheet.width(), sheet.height()) - width) < 0.45 &&
                   std::abs(std::max(sheet.width(), sheet.height()) - height) < 0.45;
        };
        if (std::any_of(papers.cbegin(), papers.cend(), matches))
            continue;
        PaperSpec paper;
        paper.name =
            mode.displayName.isEmpty()
                ? sizeLabelCm(width, height)
                : QStringLiteral("%1 · %2").arg(mode.displayName, sizeLabelCm(width, height));
        paper.physicalWidthMm = width;
        paper.physicalHeightMm = height;
        papers.append(paper);
    }
    return papers;
}

void MainWindow::rebuildPaperCombo(const QString &selectedName)
{
    if (!m_paperCombo)
        return;
    m_papers = papersForQueue(m_queue);

    m_projectPaperAppended = false;
    int selected = m_papers.isEmpty() ? -1 : 0;
    for (int i = 0; i < m_papers.size(); ++i) {
        if (!selectedName.isEmpty() && m_papers.at(i).name == selectedName)
            selected = i;
    }
    m_paperName = selected >= 0 ? m_papers.at(selected).name : QString();

    const bool wasSyncing = m_syncing;
    m_syncing = true;
    m_paperCombo->clear();
    for (const PaperSpec &paper : m_papers)
        m_paperCombo->addItem(paperLabel(paper), paper.name);
    m_paperCombo->setCurrentIndex(selected);
    m_syncing = wasSyncing;
    const DocumentSnapshot document = m_controller.document();
    if (!document.pages.isEmpty()) {
        const PaperSpec &paper = document.pages.at(document.currentPage).paper;
        ensurePaperInCombo(paper);
        m_paperName = paper.name;
    }
}

void MainWindow::ensurePaperInCombo(const PaperSpec &paper)
{
    if (!m_paperCombo || paper.name.isEmpty())
        return;
    const QSignalBlocker blocker(m_paperCombo);
    int index = int(m_papers.indexOf(paper));
    // The extra entry belongs only to the current project page.
    if (m_projectPaperAppended && index != m_papers.size() - 1) {
        m_paperCombo->removeItem(m_paperCombo->count() - 1);
        m_papers.removeLast();
        m_projectPaperAppended = false;
    }
    if (index < 0) {
        const auto *printer = printerByQueue(m_queue);
        const bool unavailable = printer && !printer->pageSizes.isEmpty() &&
                                 !PrinterAdapter::supportsPaperSize(*printer, paper);
        m_papers.append(paper);
        m_projectPaperAppended = true;
        index = m_paperCombo->count();
        const QIcon icon =
            unavailable ? style()->standardIcon(QStyle::SP_MessageBoxWarning) : QIcon();
        m_paperCombo->addItem(icon, paperLabel(paper), paper.name);
        if (unavailable) {
            if (auto *model = qobject_cast<QStandardItemModel *>(m_paperCombo->model()))
                model->item(index)->setEnabled(false);
        }
    }
    m_paperCombo->setCurrentIndex(index);
}

Frame MainWindow::makeInitialFrame(const SourceImage &source, const Page &page) const
{
    const QSizeF pageSize = pageSizeMm(page);
    const QSize pixels = source.size();
    const double maxWidth = pageSize.width() * 0.7;
    const double maxHeight = pageSize.height() * 0.7;
    const double ratio =
        pixels.width() > 0 ? static_cast<double>(pixels.height()) / pixels.width() : 1.0;
    double width = maxWidth;
    double height = width * ratio;
    if (height > maxHeight) {
        height = maxHeight;
        width = height / ratio;
    }

    Frame frame;
    frame.id = makeId(QStringLiteral("frame"));
    frame.sourcePath = source.path;
    frame.sourceSha256 = source.sha256;
    frame.cx = pageSize.width() / 2.0;
    frame.cy = pageSize.height() / 2.0;
    frame.width = width;
    frame.height = height;
    frame.fit = FitMode::Full;
    return frame;
}

void MainWindow::addPhotos()
{
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QCoreApplication::translate("Printypo", "Add photos"), QString(),
        QCoreApplication::translate("Printypo", "Photos (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)"));
    if (addFilesAt(paths, QString()))
        m_pageView->setFocus();
}

void MainWindow::addPhotosToSelectedSlot()
{
    if (m_selectedSlotId.isEmpty())
        return;
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QCoreApplication::translate("Printypo", "Add photos"), QString(),
        QCoreApplication::translate("Printypo", "Photos (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)"));
    if (!paths.isEmpty())
        addFilesToSelectedSlot(paths);
}

void MainWindow::addFilesToSelectedSlot(const QStringList &paths)
{
    if (!m_selectedSlotId.isEmpty() && addFilesAt(paths, m_selectedSlotId))
        m_pageView->setFocus();
}

void MainWindow::addDroppedFiles(const QStringList &paths) { addFilesAt(paths, QString()); }

std::optional<Frame> MainWindow::photoPayload(const QString &path, const Page &page)
{
    Result<SourceImage> loaded = m_store.load(path, ImportPolicy{});
    if (!loaded) {
        showProblem(loaded.error().message);
        return std::nullopt;
    }
    return makeInitialFrame(loaded.value(), page);
}

bool MainWindow::addFilesAt(const QStringList &paths, const QString &slotId)
{
    QList<PhotoSource> sources;
    for (const QString &path : paths) {
        const QFileInfo info(path);
        if (info.exists() && info.isFile())
            sources.append({info.absoluteFilePath(), {}});
    }
    return placeSources(sources, slotId);
}

void MainWindow::pastePhoto(Frame frame, const QPointF &sourceCellOffset)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;

    Page page = document.pages.at(document.currentPage);
    const Slot *destinationCell = SlotGeometry::slotById(page, m_selectedSlotId);
    if (page.hasLayout() && !destinationCell)
        return;

    frame.id = makeId(QStringLiteral("frame"));
    if (destinationCell) {
        const QPointF centre =
            SlotGeometry::slotCellMm(page, *destinationCell).center() + sourceCellOffset;
        frame.cx = centre.x();
        frame.cy = centre.y();
        frame.slotId = destinationCell->id;
    } else {
        frame.slotId.clear();
        offsetPastedItem(frame, page.frames, pageSizeMm(page));
    }

    const auto occupant = destinationCell
                              ? std::ranges::find(page.frames, frame.slotId, &Frame::slotId)
                              : page.frames.end();
    if (occupant == page.frames.end()) {
        page.frames.append(frame);
    } else {
        const Frame replaced = *occupant;
        *occupant = frame;
        if (!appendUnusedSource(page, replaced)) {
            showProblem(QCoreApplication::translate(
                "Printypo", "The library is full. Remove a photo from the list first."));
            return;
        }
    }

    const auto published =
        m_controller.publishPage(page, QCoreApplication::translate("Printypo", "Insert photo"));
    if (!published) {
        showProblem(published.error().message);
        return;
    }
    selectFrame(frame.id, false);
}

bool MainWindow::placeSources(const QList<PhotoSource> &sources, const QString &slotId)
{
    if (sources.isEmpty())
        return false;

    finishPendingEdits();
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return false;
    const Page &original = document.pages.at(document.currentPage);
    const bool keepPositions =
        !original.texts.isEmpty() || !std::ranges::all_of(original.frames, canAutoArrange);
    Page page = original;
    QList<Frame> slotPhotos;
    QHash<QString, PhotoSource> requestedSources;
    QString photoToSelect;
    const auto removeFromLibrary = [&page](const PhotoSource &requested, const Frame &frame) {
        const PhotoSource loaded{frame.sourcePath, frame.sourceSha256};
        page.unusedPhotos.removeIf([&](const PhotoSource &entry) {
            return entry == requested || samePhotoSource(entry, loaded);
        });
    };
    const auto keepInLibrary = [this, &page](const Frame &frame) {
        if (appendUnusedSource(page, frame))
            return true;
        showProblem(QCoreApplication::translate(
            "Printypo", "The library is full. Remove a photo from the list first."));
        return false;
    };
    for (const PhotoSource &requested : sources) {
        const std::optional<Frame> payload = photoPayload(requested.path, page);
        if (!payload)
            continue;
        Frame frame = *payload;
        if (page.hasLayout()) {
            slotPhotos.append(frame);
            requestedSources.insert(frame.id, requested);
            continue;
        }

        if (m_autoOrientation && page.frames.isEmpty() && page.texts.isEmpty()) {
            const auto source = m_store.cached(frame.sourcePath);
            if (source && source->size().width() != source->size().height()) {
                page.landscape = source->size().width() > source->size().height();
                frame = makeInitialFrame(*source, page);
            }
        }
        bool placed = false;
        if (keepPositions) {
            placed = SlotLayoutEngine::fitInFreeSpace(page, frame);
            if (placed)
                page.frames.append(frame);
        } else {
            placed = appendToGrid(page, frame, m_store);
        }
        if (placed) {
            removeFromLibrary(requested, frame);
            photoToSelect = frame.id;
        } else if (!keepInLibrary(frame)) {
            return false;
        }
    }

    if (!slotPhotos.isEmpty()) {
        QString target = slotId;
        if (target.isEmpty()) {
            if (const Slot *first = SlotGeometry::firstEmptySlot(page))
                target = first->id;
        }
        SlotLayoutEngine::Report report;
        auto placed = SlotLayoutEngine::placePhotos(page, target, slotPhotos, &report);
        if (!placed) {
            showProblem(placed.error().message);
            return false;
        }
        page = std::move(placed.value());

        // Remove placed photos from the library first so their entries free room.
        for (const Frame &photo : std::as_const(slotPhotos)) {
            if (!report.leftFreeIds.contains(photo.id))
                removeFromLibrary(requestedSources.value(photo.id), photo);
        }
        for (const Frame &frame : original.frames) {
            if (report.removedFrameIds.contains(frame.id) && !keepInLibrary(frame))
                return false;
        }
        for (const Frame &photo : std::as_const(slotPhotos)) {
            if (report.leftFreeIds.contains(photo.id) && !keepInLibrary(photo))
                return false;
        }

        if (const Frame *frame = SlotGeometry::frameInSlot(page, target))
            photoToSelect = frame->id;
    }

    if (page == original)
        return false;
    const QString action = page.hasLayout()
                               ? QCoreApplication::translate("Printypo", "Insert photo")
                               : QCoreApplication::translate("Printypo", "Add photos");
    const auto result = m_controller.publishPage(page, action);
    if (!result) {
        showProblem(result.error().message);
        return false;
    }
    if (!photoToSelect.isEmpty())
        selectFrame(photoToSelect, false);
    return true;
}

void MainWindow::dropFrameAt(const QString &frameId, const QString &slotId,
                             const QPointF &pagePoint)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page page = document.pages.at(document.currentPage);

    const Frame *source = nullptr;
    for (const Frame &frame : page.frames) {
        if (frame.id == frameId) {
            source = &frame;
            break;
        }
    }
    if (!source)
        return;

    if (!page.hasLayout()) {
        // A free canvas has no cells to drop into: the drag moves the photo to
        // the drop point, as one edit, instead of being silently ignored.
        const QSizeF sheet = pageSizeMm(page);
        if (sheet.width() <= 0.0 || sheet.height() <= 0.0)
            return;
        Page placed = page;
        for (Frame &frame : placed.frames) {
            if (frame.id != frameId)
                continue;
            frame.cx = std::clamp(pagePoint.x(), 0.0, sheet.width());
            frame.cy = std::clamp(pagePoint.y(), 0.0, sheet.height());
            frame.autoPlaced = false;
            break;
        }
        if (placed == page) {
            selectFrame(frameId, false);
            return;
        }
        m_controller.publishPage(placed, QCoreApplication::translate("Printypo", "Move photo"));
        selectFrame(frameId, false);
        return;
    }

    if (slotId.isEmpty()) {
        // Dropped outside every cell: the photograph leaves the layout and
        // becomes a free frame where it stands. One undo puts it back.
        if (source->slotId.isEmpty())
            return;
        Page detached = page;
        for (Frame &frame : detached.frames) {
            if (frame.id != frameId)
                continue;
            frame.slotId.clear();
            frame.autoPlaced = false;
            break;
        }
        m_controller.publishPage(detached, QCoreApplication::translate("Printypo", "Detach photo"));
        selectFrame(frameId, false);
        selectSlot(QString());
        return;
    }

    const Frame *occupant = SlotGeometry::frameInSlot(page, slotId);
    if (occupant && occupant->id == frameId) {
        selectFrame(frameId, false); // dropped on its own cell: a selection
        return;
    }

    SlotLayoutEngine::Report report;
    const SlotLayoutEngine::PhotoTransfer transfer{.frameId = frameId, .slotId = slotId};
    auto moved = occupant ? SlotLayoutEngine::swapPhotos(page, transfer, &report)
                          : SlotLayoutEngine::movePhoto(page, transfer, &report);
    if (!moved) {
        showProblem(moved.error().message);
        return;
    }
    const QString action = occupant ? QCoreApplication::translate("Printypo", "Swap photos")
                                    : QCoreApplication::translate("Printypo", "Move photo");
    m_controller.publishPage(moved.value(), action);
    selectFrame(frameId, false);
}

void MainWindow::dropSourceAt(const PhotoSource &source, const QString &slotId,
                              const QPointF &pagePoint)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    Page page = document.pages.at(document.currentPage);

    // The drag carries the identity, so a stale drag (the entry was removed in
    // the meantime) changes nothing.
    int unusedIndex = -1;
    for (int i = 0; i < page.unusedPhotos.size(); ++i) {
        const PhotoSource &entry = page.unusedPhotos.at(i);
        if (entry.path == source.path &&
            (source.sha256.isEmpty() || entry.sha256 == source.sha256)) {
            unusedIndex = i;
            break;
        }
    }
    if (unusedIndex < 0)
        return;

    const std::optional<Frame> payload = photoPayload(page.unusedPhotos.at(unusedIndex).path, page);
    if (!payload)
        return;
    Frame frame = *payload;
    frame.autoPlaced = false;

    Page result = page;
    result.unusedPhotos.removeAt(unusedIndex);

    if (result.hasLayout() && !slotId.isEmpty()) {
        const Frame *occupant = SlotGeometry::frameInSlot(result, slotId);
        const bool replaced = occupant != nullptr;
        const Frame previous = replaced ? *occupant : Frame{};
        auto placed = SlotLayoutEngine::placePhoto(result, slotId, frame);
        if (!placed) {
            showProblem(placed.error().message);
            return;
        }
        result = placed.value();
        // The photograph that was in the cell is not lost either: it moves to
        // the library unless another frame still shows it.
        if (replaced)
            appendUnusedSource(result, previous);
    } else {
        // A free page, or a drop outside every cell: the photograph lands where
        // it was dropped, at the default size and its own aspect, but always
        // wholly on the paper. A drop on the grey canvas lands at the nearest
        // edge instead of half off the sheet.
        const QSizeF sheet = pageSizeMm(result);
        const double halfWidth = std::min(frame.width, sheet.width()) / 2.0;
        const double halfHeight = std::min(frame.height, sheet.height()) / 2.0;
        frame.cx =
            std::clamp(pagePoint.x(), halfWidth, std::max(halfWidth, sheet.width() - halfWidth));
        frame.cy = std::clamp(pagePoint.y(), halfHeight,
                              std::max(halfHeight, sheet.height() - halfHeight));
        result.frames.append(frame);
    }

    const auto published = m_controller.publishPage(
        result, QCoreApplication::translate("Printypo", "Return photo to its cell"));
    if (!published) {
        showProblem(published.error().message);
        return;
    }
    selectFrame(frame.id, false);
}

bool MainWindow::appendUnusedSource(Page &page, const Frame &frame) const
{
    if (frame.sourcePath.isEmpty())
        return true; // no source to keep, so the removal is always safe
    const PhotoSource source{frame.sourcePath, frame.sourceSha256};
    // Another frame may still show the same photograph; it is not unused then.
    if (pageUsesSource(page, source))
        return true;
    for (const PhotoSource &entry : page.unusedPhotos) {
        if (samePhotoSource(entry, source))
            return true;
    }
    if (page.unusedPhotos.size() >= kMaxUnusedPhotos)
        return false;
    page.unusedPhotos.append(source);
    return true;
}

void MainWindow::onDocumentChanged()
{
    // A pending style change belongs to the previous document state.
    cancelPendingStyle();
    rebuildPreviewImages();
    const DocumentSnapshot document = m_controller.document();
    const Page *page =
        document.pages.isEmpty() ? nullptr : &document.pages.at(document.currentPage);
    // Undo can switch pages. Copied pages reuse cell IDs, so checking
    // the cell ID alone could select a different photo.
    if (!page || page->id != m_currentPageId) {
        m_currentPageId = page ? page->id : QString();
        m_selectedId.clear();
        m_selectedSlotId.clear();
        m_cropButton->setChecked(false);
    }
    if (page) {
        m_landscape = page->landscape;
        const QSignalBlocker blocker(m_orientationCombo);
        m_orientationCombo->setCurrentIndex(m_autoOrientation ? 2 : int(m_landscape));
        ensurePaperInCombo(page->paper);
        m_paperName = page->paper.name;
    }
    const bool hasLayout = page && page->hasLayout();
    m_pageView->setDocument(document);
    m_pageView->setPageImages(displayedPageImages());

    // Selection survives a document change while its frame or cell still
    // exists. A selected photograph also selects the cell that owns it.
    if (!m_selectedId.isEmpty() && !findFrame(document, m_selectedId))
        m_selectedId.clear();
    if (!m_selectedSlotId.isEmpty() && (!page || !SlotGeometry::slotById(*page, m_selectedSlotId)))
        m_selectedSlotId.clear();
    if (const Frame *selected =
            m_selectedId.isEmpty() ? nullptr : findFrame(document, m_selectedId)) {
        m_selectedSlotId = selected->slotId;
    } else if (!m_selectedSlotId.isEmpty() && page) {
        // The selected empty cell gained a photograph (an undo, a drop, a
        // top-up): the photo becomes the selection so the next action acts on it.
        if (const Frame *occupant = SlotGeometry::frameInSlot(*page, m_selectedSlotId))
            m_selectedId = occupant->id;
    }
    // A frame that left the document cannot be "not found" any more.
    for (auto it = m_unavailableFrames.begin(); it != m_unavailableFrames.end();) {
        if (!findFrame(document, *it))
            it = m_unavailableFrames.erase(it);
        else
            ++it;
    }
    m_pageView->setSelectedFrame(m_selectedId);
    m_pageView->setSelectedSlot(m_selectedSlotId);
    m_pageView->setUnavailableFrames(m_unavailableFrames);
    refreshPhotoList();

    // A laid-out page carries its own drop hints on the cells; the page-wide
    // line would draw a second instruction over them.
    QString emptyHint;
    if (page && !hasLayout && page->frames.isEmpty() && page->texts.isEmpty())
        emptyHint =
            QCoreApplication::translate("Printypo", "Drop photos here, or choose Add photos.");
    m_pageView->setEmptyHint(emptyHint);
    updatePrintButton();
    updateCutOffWarning();
    if (m_pagesPanel)
        m_pagesPanel->setPages(document.pages, document.currentPage);
    syncFrameControls();
    syncPageTools();
    syncPrintControls();
    if (m_templateDialog && !document.pages.isEmpty()) {
        const Page &page = document.pages.at(document.currentPage);
        m_templateDialog->setPage(page.paper, page.landscape, page.frames,
                                  templatePhotoThumbnails(page), page.slotList, page.slotStyle,
                                  page.layoutId);
    }
}

void MainWindow::rebuildPreviewImages()
{
    // Every document change bumps the generation. The GUI thread never renders
    // a page preview; the previous image stays on screen until the matching
    // generation arrives and stale results are discarded.
    ++m_previewGeneration;
    m_previewDirty = true;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty()) {
        m_previewDirty = false;
        m_previewImages.clear();
        m_originalPreviews.clear();
        m_previewJobActive = false;
        updateBusyOverlay();
        return;
    }
    if (m_previewWatcher && m_previewWatcher->isRunning()) {
        if (m_previewStop)
            m_previewStop->request_stop();
        updateBusyOverlay();
        return; // handlePreviewFinished starts the newest generation
    }
    startPreviewJob();
}

void MainWindow::startPreviewJob()
{
    if (!m_previewDirty || !m_previewWatcher)
        return;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty()) {
        m_previewDirty = false;
        return;
    }
    auto job = std::make_shared<PreviewJob>();
    job->generation = m_previewGeneration;
    job->document = document;
    job->pageIndex = document.currentPage;
    job->stop = std::make_shared<std::stop_source>();
    m_previewStop = job->stop;
    m_previewDirty = false;
    m_previewJobActive = true;
    updateBusyOverlay();

    // The job owns a copy of the document. The store is a member of the
    // window, and ~MainWindow waits for this future, so the pointer cannot
    // outlive the store.
    ImageStore *store = &m_store;
    m_previewWatcher->setFuture(QtConcurrent::run(previewThreadPool(), [job, store] {
        PreviewResult result;
        result.generation = job->generation;
        result.pageIndex = job->pageIndex;
        const std::stop_token token = job->stop->get_token();
        if (job->pageIndex < 0 || job->pageIndex >= job->document.pages.size())
            return result;
        const Page &page = job->document.pages.at(job->pageIndex);
        for (const Frame &frame : page.frames) {
            if (token.stop_requested())
                break;
            Result<SourceImage> source = store->load(frame.sourcePath, ImportPolicy{}, token);
            if (!source)
                continue;
            const ColorRecipe recipe = colorRecipeForFrame(frame, job->document.recipe);
            Result<QImage> converted = store->linear(source.value(), recipe, 1600, token);
            if (converted)
                result.images.insert(frame.id, converted.value());
        }
        return result;
    }));
}

void MainWindow::handlePreviewFinished()
{
    if (!m_previewWatcher || !m_previewWatcher->isFinished())
        return;
    if (m_previewDirty) {
        startPreviewJob();
        return;
    }
    const PreviewResult result = m_previewWatcher->result();
    if (result.generation != m_previewGeneration)
        return;
    m_previewJobActive = false;
    updateBusyOverlay();
    const DocumentSnapshot document = m_controller.document();
    if (result.pageIndex != document.currentPage)
        return;
    m_previewImages = result.images;
    // What the pass could not decode is exactly the set that may say "not
    // found". Everything else that is merely absent is still loading.
    const Page &page = document.pages.at(document.currentPage);
    QSet<QString> unavailable;
    for (const Frame &frame : page.frames) {
        if (frame.sourcePath.isEmpty() || result.images.contains(frame.id))
            continue;
        unavailable.insert(frame.id);
    }
    m_unavailableFrames = unavailable;
    if (m_pageView) {
        m_pageView->setUnavailableFrames(unavailable);
        m_pageView->setPageImages(displayedPageImages());
    }
    updateResolutionHint(findFrame(document, m_selectedId));
    updateCutOffWarning();
    refreshPhotoThumbnails(page, SlotLayoutEngine::frameIndicesInDisplayOrder(page),
                           document.recipe);
}

QString MainWindow::sourceKeyFor(const Frame &frame) const
{
    // A frame's untouched layer depends on the file content and the document
    // recipe (grayscale, paper). Two frames of the same photo share one entry.
    const QString identity = frame.sourceSha256.isEmpty()
                                 ? QStringLiteral("path:") + frame.sourcePath
                                 : QString::fromLatin1(frame.sourceSha256.toHex());
    return identity + QLatin1Char('|') +
           QString::fromLatin1(sanitiseRecipe(m_controller.document().recipe).digest().toHex());
}

void MainWindow::startOriginalPreview(const Frame &frame)
{
    // The untouched layer is lazy: it is rendered the first time Eredeti is
    // pressed and then cached by source identity. Preparing it for every frame
    // of every preview batch doubled the work on a page with several photos.
    const QString sourceKey = sourceKeyFor(frame);
    if (m_originalPreviews.contains(sourceKey))
        return;
    if (m_originalJobActive && m_originalJobSourceKey == sourceKey)
        return;
    ++m_originalGeneration;
    if (m_originalStop)
        m_originalStop->request_stop();

    auto job = std::make_shared<OriginalJob>();
    job->generation = m_originalGeneration;
    job->sourceKey = sourceKey;
    job->sourcePath = frame.sourcePath;
    job->sha256 = frame.sourceSha256;
    job->recipe = sanitiseRecipe(m_controller.document().recipe);
    job->recipe.tone = PhotoTone{};
    job->stop = std::make_shared<std::stop_source>();
    m_originalStop = job->stop;
    m_originalJobSourceKey = sourceKey;
    m_originalJobActive = true;
    ++m_originalRenderCount;
    updateBusyOverlay();

    ImageStore *store = &m_store;
    m_originalWatcher->setFuture(QtConcurrent::run(previewThreadPool(), [job, store] {
        OriginalResult result;
        result.generation = job->generation;
        result.sourceKey = job->sourceKey;
        const std::stop_token token = job->stop->get_token();
        Result<SourceImage> source = store->load(job->sourcePath, ImportPolicy{}, token);
        if (!source)
            return result;
        Result<QImage> converted = store->linear(source.value(), job->recipe, 1600, token);
        if (converted)
            result.image = converted.value();
        return result;
    }));
}

void MainWindow::handleOriginalPreviewFinished()
{
    if (!m_originalWatcher || !m_originalWatcher->isFinished())
        return;
    const OriginalResult result = m_originalWatcher->result();
    if (result.generation != m_originalGeneration)
        return;
    m_originalJobActive = false;
    if (!result.image.isNull()) {
        if (m_originalPreviews.size() > 64)
            m_originalPreviews.clear();
        m_originalPreviews.insert(result.sourceKey, result.image);
    }
    updateBusyOverlay();
    if (!m_showOriginal || !m_pageView)
        return;
    const std::optional<Frame> frame = selectedFrame();
    if (frame && sourceKeyFor(*frame) == result.sourceKey)
        m_pageView->setPageImages(displayedPageImages());
}

PageImages MainWindow::displayedPageImages() const
{
    PageImages images;
    images.frames = m_previewImages;
    if (!m_showOriginal || m_selectedId.isEmpty())
        return images;
    const std::optional<Frame> frame = selectedFrame();
    if (!frame)
        return images;
    const auto original = m_originalPreviews.constFind(sourceKeyFor(*frame));
    if (original == m_originalPreviews.constEnd())
        return images;
    images.frames.insert(m_selectedId, original.value());
    return images;
}

void MainWindow::cancelPreviewWork()
{
    // The user asked to stop waiting. Bump both generations, so whatever the
    // workers still finish is dropped instead of replacing the visible page.
    ++m_previewGeneration;
    if (m_previewStop)
        m_previewStop->request_stop();
    m_previewDirty = false;
    m_previewJobActive = false;
    ++m_originalGeneration;
    if (m_originalStop)
        m_originalStop->request_stop();
    m_originalJobActive = false;
    updateBusyOverlay();
}

void MainWindow::updateBusyOverlay()
{
    if (m_pageView)
        m_pageView->setBusyOverlay(m_previewJobActive || m_originalJobActive);
    if (m_alignButton)
        m_alignButton->setEnabled(!previewPending());
}

void MainWindow::updateResolutionHint(const Frame *frame)
{
    if (!m_resolutionHint)
        return;
    m_resolutionHint->clear();
    if (!frame)
        return;
    const auto source = m_store.cached(frame->sourcePath);
    if (source &&
        LayoutEngine::resolutionHint(*frame, source->size()) == LayoutEngine::ResolutionHint::Low) {
        m_resolutionHint->setText(
            QCoreApplication::translate("Printypo", "At this size the photo may look soft."));
    }
}

bool MainWindow::previewPending() const { return m_previewDirty || m_previewJobActive; }

bool MainWindow::waitForPreview(int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        if (!previewPending())
            return true;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 15);
    return !previewPending();
}

void MainWindow::openTemplateBrowser()
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    const QList<QImage> photos = templatePhotoThumbnails(page);

    if (m_templateDialog) {
        m_templateDialog->setPage(page.paper, page.landscape, page.frames, photos, page.slotList,
                                  page.slotStyle, page.layoutId);
        m_templateDialog->raise();
        m_templateDialog->activateWindow();
        return;
    }

    TemplateBrowserRequest request;
    request.paper = page.paper;
    request.landscape = page.landscape;
    request.frames = page.frames;
    request.slotList = page.slotList;
    request.slotStyle = page.slotStyle;
    request.layoutId = page.layoutId;
    request.photos = photos;

    auto *dialog = new TemplateBrowserDialog(request, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    connect(dialog, &TemplateBrowserDialog::templateChosen, this, &MainWindow::applyTemplate);
    m_templateDialog = dialog;
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

bool MainWindow::applyTemplate(const QString &templateId)
{
    const CollageTemplates &catalogue = CollageTemplates::instance();
    const CollageTemplate *chosen = catalogue.find(templateId);
    if (!chosen)
        return false;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return false;
    const Page &page = document.pages.at(document.currentPage);

    // One engine for every page. The page's own layout is topped up: its cells
    // and assignments stay, and its empty cells take the free photographs. Any
    // other page is laid out from scratch, assigning the photographs in display
    // order. Fewer photographs than cells is legal, and more than cells stay
    // free; the picker names both before Apply, from the same engine report.
    auto applied = page.layoutId == chosen->id
                       ? SlotLayoutEngine::applyTemplateKeeping(page, *chosen)
                       : SlotLayoutEngine::applyTemplate(page, *chosen);
    if (!applied) {
        // A refusal belongs where the choice was made. The picker stays open so
        // the person can see which layout was refused and why.
        if (m_templateDialog)
            m_templateDialog->reportApplyFailure(applied.error().message);
        else
            showProblem(applied.error().message);
        return false;
    }

    // The same layout on the same page changes nothing: no second undo entry,
    // and a saved project is not marked dirty by a click that applies nothing.
    if (applied.value() == page) {
        if (m_templateDialog)
            m_templateDialog->accept();
        return true;
    }

    // The slots, the assignments and the derived geometry land as one page
    // edit, so one undo restores the previous arrangement. Frame ids survive,
    // so the selection and the cached previews stay valid.
    const auto published = m_controller.publishPage(
        applied.value(), QCoreApplication::translate("Printypo", "Apply template"));
    if (!published) {
        showProblem(published.error().message);
        return false;
    }
    if (m_templateDialog)
        m_templateDialog->accept();
    return true;
}

QList<QImage> MainWindow::templatePhotoThumbnails(const Page &page)
{
    // The picker follows the page on every document change, and a change arrives
    // for a nudge and for a selection as well. The pixels only depend on which
    // photographs are on the page, so the decode is cached by their identity.
    const ColorRecipe recipe = sanitiseRecipe(m_controller.document().recipe);
    QStringList keys;
    keys.reserve(page.frames.size() + 1);
    // The recipe is part of the identity: a grayscale page shows grey thumbnails.
    keys.append(QString::fromLatin1(recipe.digest().toHex()));
    for (const Frame &frame : page.frames) {
        keys.append(frame.id + QLatin1Char('|') + QString::fromLatin1(frame.sourceSha256.toHex()) +
                    QLatin1Char('|') + frame.sourcePath);
    }
    if (keys == m_templatePhotoKeys && m_templatePhotos.size() == page.frames.size())
        return m_templatePhotos;

    // Only what the preview job already decoded: opening the picker must not
    // block the window on ten photographs. A slot without a thumbnail keeps its
    // number, so the fill order is still readable.
    QList<QImage> photos;
    photos.reserve(page.frames.size());
    for (const Frame &frame : page.frames) {
        QImage image;
        if (const std::optional<SourceImage> source = m_store.cached(frame.sourcePath)) {
            if (const Result<QImage> small = m_store.srgb(*source, recipe, 96))
                image = small.value();
        }
        photos.append(image);
    }
    m_templatePhotoKeys = keys;
    m_templatePhotos = photos;
    return photos;
}

void MainWindow::refreshPhotoList()
{
    m_syncing = true;
    m_photoList->clear();
    const DocumentSnapshot document = m_controller.document();
    if (!document.pages.isEmpty()) {
        const Page &page = document.pages.at(document.currentPage);
        // Display order: slotted photographs by cell, then free photographs in
        // z-order. "Photo 1" therefore means the first cell, the same order the
        // drop handler fills.
        const QList<int> order = SlotLayoutEngine::frameIndicesInDisplayOrder(page);
        for (int position = 0; position < order.size(); ++position) {
            const Frame &frame = page.frames.at(order.at(position));
            auto *item = new QListWidgetItem;
            item->setToolTip(QFileInfo(frame.sourcePath).fileName());
            // The position of the frame is an index, not a quantity: it has no
            // plural forms, so it stays a plain %1 placeholder.
            item->setData(Qt::AccessibleTextRole,
                          QCoreApplication::translate("Printypo", "Photo %1").arg(position + 1));
            item->setData(FrameIdRole, frame.id);
            m_photoList->addItem(item);
        }
        // The photographs the page no longer shows stay in the library, after
        // the ones on the page. They are visibly marked and can be dragged back
        // or removed from the library explicitly.
        for (int index = 0; index < page.unusedPhotos.size(); ++index) {
            const PhotoSource &source = page.unusedPhotos.at(index);
            const QString fileName = QFileInfo(source.path).fileName();
            auto *item = new QListWidgetItem;
            // Every row needs its own name: a screen reader that hears the same
            // string N times cannot choose one.
            QString accessible = QCoreApplication::translate("Printypo", "Unused photo %1: %2")
                                     .arg(index + 1)
                                     .arg(fileName);
            const bool missing = !QFileInfo::exists(source.path);
            if (missing) {
                item->setToolTip(QStringLiteral("%1 · %2").arg(
                    fileName,
                    QCoreApplication::translate("Printypo", "We cannot find this photo.")));
                accessible += QLatin1Char(' ') +
                              QCoreApplication::translate("Printypo", "We cannot find this photo.");
            } else {
                item->setToolTip(fileName);
            }
            item->setData(Qt::AccessibleTextRole, accessible);
            item->setData(UnusedPathRole, source.path);
            item->setData(UnusedShaRole, QString::fromLatin1(source.sha256.toHex()));
            if (missing)
                item->setIcon(QIcon(missingThumbnail()));
            m_photoList->addItem(item);
        }
        refreshPhotoThumbnails(page, order, document.recipe);
        // The cache is bounded by the page that is on screen, not by the whole
        // session: a tile for an entry that left the library is dropped here.
        QSet<QString> liveKeys;
        for (const PhotoSource &source : page.unusedPhotos)
            liveKeys.insert(unusedThumbnailKey(source));
        for (auto it = m_unusedThumbnails.begin(); it != m_unusedThumbnails.end();) {
            if (!liveKeys.contains(it.key()))
                it = m_unusedThumbnails.erase(it);
            else
                ++it;
        }
        m_pageInfo->setText(paperLabel(page.paper, pageSizeMm(page)));
    }
    m_syncing = false;
    syncListSelection();
}

void MainWindow::refreshPhotoThumbnails(const Page &page, const QList<int> &frameOrder,
                                        const ColorRecipe &recipe)
{
    // Keep the sidebar selection when the preview finishes.
    const ColorRecipe previewRecipe = sanitiseRecipe(recipe);
    for (int row = 0; row < frameOrder.size(); ++row) {
        const Frame &frame = page.frames.at(frameOrder.at(row));
        const std::optional<SourceImage> source = m_store.cached(frame.sourcePath);
        if (!source)
            continue;
        const Result<QImage> thumbnail = m_store.srgb(*source, previewRecipe, libraryThumbnailSize);
        if (thumbnail)
            m_photoList->item(row)->setIcon(QIcon(libraryThumbnail(thumbnail.value())));
    }
    m_unusedDecodeBudget = 8;
    for (int index = 0; index < page.unusedPhotos.size(); ++index) {
        QListWidgetItem *item = m_photoList->item(int(frameOrder.size()) + index);
        if (!item->icon().isNull())
            continue;
        const QPixmap thumb = unusedThumbnail(page.unusedPhotos.at(index));
        if (!thumb.isNull())
            item->setIcon(QIcon(thumb));
    }
}

void MainWindow::syncListSelection()
{
    if (m_syncing)
        return;
    m_syncing = true;
    QListWidgetItem *selected = m_photoList->currentItem();
    if (selected && !selected->data(FrameIdRole).toString().isEmpty())
        selected = nullptr;
    for (int i = 0; i < m_photoList->count(); ++i) {
        QListWidgetItem *item = m_photoList->item(i);
        const QString frameId = item->data(FrameIdRole).toString();
        if (!frameId.isEmpty() && frameId == m_selectedId) {
            selected = item;
            break;
        }
    }
    if (selected) {
        m_photoList->setCurrentItem(selected, QItemSelectionModel::ClearAndSelect);
    } else {
        m_photoList->clearSelection();
        m_photoList->selectionModel()->clearCurrentIndex();
    }
    m_syncing = false;
}

QString MainWindow::unusedThumbnailKey(const PhotoSource &source) const
{
    // The colour recipe is part of the identity, exactly as it is for a used
    // thumbnail: a grayscale or tone change must not leave an old-coloured tile
    // in the library.
    const ColorRecipe recipe = sanitiseRecipe(m_controller.document().recipe);
    return QString::fromLatin1(recipe.digest().toHex()) + QLatin1Char('\n') + source.path +
           QLatin1Char('\n') + QString::fromLatin1(source.sha256.toHex());
}

QPixmap MainWindow::missingThumbnail() const
{
    const int size = 64;
    QPixmap tile(size, size);
    tile.fill(Qt::transparent);
    QPainter painter(&tile);
    painter.setRenderHint(QPainter::Antialiasing);
    QPen pen(QColor(0xb3, 0x26, 0x1e), 1.2, Qt::DashLine);
    painter.setPen(pen);
    painter.setBrush(QColor(0xb3, 0x26, 0x1e, 18));
    painter.drawRoundedRect(QRectF(0.5, 0.5, size - 1.0, size - 1.0), 6, 6);
    painter.drawLine(QPointF(12.0, 12.0), QPointF(size - 12.0, size - 12.0));
    painter.drawLine(QPointF(size - 12.0, 12.0), QPointF(12.0, size - 12.0));
    return tile;
}

QPixmap MainWindow::unusedThumbnail(const PhotoSource &source)
{
    const QString key = unusedThumbnailKey(source);
    if (const auto cached = m_unusedThumbnails.constFind(key);
        cached != m_unusedThumbnails.constEnd()) {
        return cached.value();
    }
    QImage image;
    if (const std::optional<SourceImage> cached = m_store.cached(source.path)) {
        const Result<QImage> thumb = m_store.srgb(
            *cached, sanitiseRecipe(m_controller.document().recipe), libraryThumbnailSize);
        if (thumb)
            image = thumb.value();
    }
    if (image.isNull()) {
        // A project opened with library entries has not decoded them yet. A
        // scaled read is cheap, but a full library would still stall the window,
        // so one refresh decodes only a few and the next refresh fills the rest.
        if (m_unusedDecodeBudget <= 0)
            return {};
        --m_unusedDecodeBudget;
        QImageReader reader(source.path);
        reader.setDecideFormatFromContent(true);
        const QSize size = reader.size();
        if (size.isValid())
            reader.setScaledSize(
                size.scaled(libraryThumbnailSize, libraryThumbnailSize, Qt::KeepAspectRatio));
        image = reader.read();
    }
    if (image.isNull())
        return {};
    const QPixmap tile = libraryThumbnail(image, true);
    m_unusedThumbnails.insert(key, tile);
    return tile;
}

QMenu *MainWindow::buildPhotoListMenu(const PhotoSource &source)
{
    auto *menu = new QMenu(m_photoList);
    QAction *remove =
        menu->addAction(QCoreApplication::translate("Printypo", "Remove from library"));
    remove->setObjectName(QStringLiteral("removeFromLibraryAction"));
    connect(remove, &QAction::triggered, this,
            [this, source] { removePhotosFromLibrary({}, {source}); });
    return menu;
}

void MainWindow::showPhotoListMenu(const QPoint &pos)
{
    QListWidgetItem *item = m_photoList->itemAt(pos);
    if (!item)
        return;
    const PhotoSource source = unusedPhotoSource(*item);
    if (source.path.isEmpty())
        return;
    QMenu *menu = buildPhotoListMenu(source);
    menu->exec(m_photoList->viewport()->mapToGlobal(pos));
    menu->deleteLater();
}

void MainWindow::removePhotosFromLibrary(const QSet<QString> &frameIds,
                                         const QList<PhotoSource> &sources)
{
    if (frameIds.isEmpty() && sources.isEmpty())
        return;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    Page page = document.pages.at(document.currentPage);
    page.frames.removeIf([&](const Frame &frame) { return frameIds.contains(frame.id); });
    page.unusedPhotos.removeIf([&](const PhotoSource &entry) { return sources.contains(entry); });
    const QString action =
        frameIds.size() + sources.size() == 1
            ? QCoreApplication::translate("Printypo", "Remove photo from library")
            : QCoreApplication::translate("Printypo", "Remove from library");
    const auto published = m_controller.publishPage(page, action);
    if (!published)
        showProblem(published.error().message);
}

void MainWindow::removeUnusedPhotoForTest(const QString &path)
{
    for (int row = 0; row < m_photoList->count(); ++row) {
        const PhotoSource source = unusedPhotoSource(*m_photoList->item(row));
        if (source.path == path) {
            removePhotosFromLibrary({}, {source});
            return;
        }
    }
}

QMenu *MainWindow::photoListMenuForTest(const QString &path)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return nullptr;
    const Page &page = document.pages.at(document.currentPage);
    for (const PhotoSource &source : page.unusedPhotos) {
        if (source.path != path)
            continue;
        QMenu *menu = buildPhotoListMenu(source);
        menu->setParent(this);
        return menu;
    }
    return nullptr;
}

void MainWindow::selectFrame(const QString &frameId, bool fromList)
{
    if (m_pageView && !frameId.isEmpty())
        m_pageView->setSelectedText(QString());
    const DocumentSnapshot document = m_controller.document();
    const Frame *frame = frameId.isEmpty() ? nullptr : findFrame(document, frameId);
    const QString slotId = frame ? frame->slotId : QString();
    if (m_selectedId == frameId && m_selectedSlotId == slotId)
        return;
    m_selectedId = frameId;
    m_selectedSlotId = slotId;
    if (m_pageView) {
        m_pageView->setSelectedFrame(frameId);
        m_pageView->setSelectedSlot(slotId);
    }
    if (frameId.isEmpty() && m_cropButton->isChecked()) {
        m_cropButton->setChecked(false);
        m_pageView->setCropMode(false);
    }
    if (!fromList)
        syncListSelection();
    syncFrameControls();
}

void MainWindow::selectSlot(const QString &slotId)
{
    // A cell and an overlay are exclusive selections: the cell panel only talks
    // about a section that is really the current one.
    if (slotId.isEmpty()) {
        if (m_selectedSlotId.isEmpty())
            return;
        m_selectedSlotId.clear();
        if (m_pageView) {
            m_pageView->setSelectedSlot(QString());
        }
        syncFrameControls();
        return;
    }
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    if (!SlotGeometry::slotById(page, slotId))
        return;
    // A filled cell is a photograph: selecting the cell selects the photo in it.
    if (const Frame *occupant = SlotGeometry::frameInSlot(page, slotId)) {
        selectFrame(occupant->id, false);
        return;
    }
    if (m_selectedSlotId == slotId && m_selectedId.isEmpty())
        return;
    m_selectedSlotId = slotId;
    m_selectedId.clear();
    if (m_pageView) {
        m_pageView->setSelectedFrame(QString());
        m_pageView->setSelectedSlot(slotId);
    }
    if (m_cropButton->isChecked()) {
        m_cropButton->blockSignals(true);
        m_cropButton->setChecked(false);
        m_cropButton->blockSignals(false);
        m_pageView->setCropMode(false);
        m_cropButton->setText(QCoreApplication::translate("Printypo", "Adjust crop"));
    }
    syncListSelection();
    syncFrameControls();
}

std::optional<Frame> MainWindow::selectedFrame() const
{
    if (m_selectedId.isEmpty())
        return std::nullopt;
    // The snapshot is returned by value, so copy the frame out of it here
    // instead of handing back a pointer into storage that is about to die.
    const DocumentSnapshot document = m_controller.document();
    const Frame *frame = findFrame(document, m_selectedId);
    if (!frame)
        return std::nullopt;
    return *frame;
}

void MainWindow::syncFrameControls()
{
    // One snapshot for the whole sync: document() returns by value, so each
    // extra selectedFrame() call copies every page and frame again.
    const DocumentSnapshot document = m_controller.document();
    const Frame *frame = m_selectedId.isEmpty() ? nullptr : findFrame(document, m_selectedId);
    const bool hasSelection = frame != nullptr;
    const Page *currentPage =
        document.pages.isEmpty() ? nullptr : &document.pages.at(document.currentPage);
    // A selected photo opens the Photo tab. Its cell details are available in Placement.
    const QString selectedSlotId = (currentPage && !m_selectedSlotId.isEmpty() &&
                                    SlotGeometry::slotById(*currentPage, m_selectedSlotId))
                                       ? m_selectedSlotId
                                       : QString();
    const bool cellsSelected = !m_pageView->selectedCells().isEmpty();
    if (m_inspectorPanel)
        m_inspectorPanel->setVisible(!document.pages.isEmpty());
    updateInspectorTabs(hasSelection ? frame->id : QString(), selectedSlotId, cellsSelected);
    if (currentPage)
        syncSlotFacts(*currentPage, selectedSlotId);
    m_slotDetails->setVisible(!cellsSelected);
    if (m_splitSlotButton)
        m_splitSlotButton->setEnabled(!selectedSlotId.isEmpty());
    if (m_slotRemoveButton) {
        m_slotRemoveButton->setEnabled(cellsSelected || !selectedSlotId.isEmpty());
        const QString label = cellsSelected
                                  ? QCoreApplication::translate("Printypo", "Remove")
                                  : QCoreApplication::translate("Printypo", "Delete cell");
        m_slotRemoveButton->setText(label);
    }
    const bool inCell = frame && !frame->slotId.isEmpty();
    const bool canPlace = currentPage && frame && !frame->sourcePath.isEmpty();
    m_fitButton->setText(inCell ? QCoreApplication::translate("Printypo", "Fit in cell")
                                : QCoreApplication::translate("Printypo", "Fit to page"));
    m_fillButton->setText(inCell ? QCoreApplication::translate("Printypo", "Fill cell")
                                 : QCoreApplication::translate("Printypo", "Fill page"));
    m_fitButton->setEnabled(canPlace);
    m_fillButton->setEnabled(canPlace);
    m_photoPageMarginLabel->setVisible(canPlace && !inCell);
    m_photoPageMargin->setVisible(canPlace && !inCell);
    if (currentPage) {
        const QSignalBlocker blocker(m_photoPageMargin);
        m_photoPageMargin->setMaximum(maxPhotoPageMargin(pageSizeMm(*currentPage)));
        const auto margin = frame ? placedPageMargin(*currentPage, *frame) : std::nullopt;
        m_photoPageMargin->setValue(margin.value_or(m_photoPageMarginMm));
    }
    m_cropButton->setEnabled(hasSelection);
    m_deleteButton->setEnabled(hasSelection);
    m_forwardButton->setEnabled(hasSelection);
    m_backwardButton->setEnabled(hasSelection);
    m_autoCheck->setEnabled(hasSelection);
    m_brightnessSlider->setEnabled(hasSelection);
    const PhotoTone autoAdjustment =
        frame && frame->autoTone ? sanitiseTone(frame->tone) : PhotoTone{};
    const bool hasAutoAdjustment = autoAdjustment != PhotoTone{};
    m_originalButton->setVisible(hasAutoAdjustment);
    if (!hasAutoAdjustment && m_showOriginal)
        showOriginalPressed(false);
    if (m_batchButton)
        m_batchButton->setEnabled(hasSelection);
    m_widthSpin->setEnabled(hasSelection);
    m_heightSpin->setEnabled(hasSelection);
    m_angleSpin->setEnabled(hasSelection);
    if (m_imageRotationSlider)
        m_imageRotationSlider->setEnabled(hasSelection);
    if (m_imageRotateLeftButton)
        m_imageRotateLeftButton->setEnabled(hasSelection);
    if (m_imageRotateRightButton)
        m_imageRotateRightButton->setEnabled(hasSelection);
    if (m_imageResetButton)
        m_imageResetButton->setEnabled(hasSelection);

    m_syncing = true;
    updateResolutionHint(frame);
    if (frame) {
        m_widthSpin->setValue(frame->width / 10.0);
        m_heightSpin->setValue(frame->height / 10.0);
        m_angleSpin->setValue(frame->angleDeg);
        m_displayedWidthCm = m_widthSpin->value();
        m_displayedHeightCm = m_heightSpin->value();
        m_displayedAngleDeg = m_angleSpin->value();
        syncImageRotationControls(*frame);
        const bool slotted = !frame->slotId.isEmpty();
        if (m_replaceInSlotButton)
            m_replaceInSlotButton->setVisible(slotted);
        if (m_clippedHint) {
            const bool clipped =
                slotted && currentPage && SlotGeometry::frameIsClipped(*currentPage, *frame);
            m_clippedHint->setVisible(clipped);
        }
        m_autoCheck->setChecked(frame->autoTone);
        if (m_autoHint) {
            if (!frame->autoTone)
                m_autoHint->setText(QCoreApplication::translate("Printypo", "Off"));
            else if (!hasAutoAdjustment)
                m_autoHint->setText(QCoreApplication::translate("Printypo", "No change"));
            else if (autoAdjustment.exposureEv == 0.0 && autoAdjustment.shadowLift == 0.0)
                m_autoHint->setText(QCoreApplication::translate("Printypo", "Highlights softened"));
            else
                m_autoHint->setText(QCoreApplication::translate("Printypo", "Exposure adjusted"));
        }
        m_brightnessSlider->setValue(brightnessEvToSlider(frame->brightness));
    } else {
        m_brightnessSlider->setValue(kBrightnessSliderNeutral);
        if (m_replaceInSlotButton)
            m_replaceInSlotButton->setVisible(false);
        if (m_clippedHint)
            m_clippedHint->setVisible(false);
    }
    m_syncing = false;
    syncLayoutPanel();
}

void MainWindow::syncSlotFacts(const Page &page, const QString &slotId)
{
    if (!m_slotSizeValue)
        return;
    const Slot *slot = slotId.isEmpty() ? nullptr : SlotGeometry::slotById(page, slotId);
    if (!slot) {
        m_slotSizeValue->clear();
        m_slotPositionValue->clear();
        m_slotStateValue->clear();
        m_slotClipValue->clear();
        if (m_slotFillButton)
            m_slotFillButton->setVisible(false);
        return;
    }
    const QRectF cell = SlotGeometry::slotCellMm(page, *slot);
    // A millimetre pair is digits and a unit: the same technical shape in every
    // language, which is why it is not a catalogue entry. The comma matches the
    // paper sizes the rest of the interface prints.
    const auto millimetres = [](double value) {
        QString text = QString::number(value, 'f', 1);
        text.replace(QLatin1Char('.'), QLatin1Char(','));
        return text;
    };
    m_slotSizeValue->setText(
        QStringLiteral("%1 × %2 mm").arg(millimetres(cell.width()), millimetres(cell.height())));
    int position = 0;
    for (int index = 0; index < page.slotList.size(); ++index) {
        if (page.slotList.at(index).id == slotId) {
            position = index + 1;
            break;
        }
    }
    m_slotPositionValue->setText(QStringLiteral("%1 / %2").arg(position).arg(page.slotList.size()));
    const Frame *occupant = SlotGeometry::frameInSlot(page, slotId);
    m_slotStateValue->setText(occupant ? QCoreApplication::translate("Printypo", "Occupied")
                                       : QCoreApplication::translate("Printypo", "Empty"));
    const bool clipped = occupant && SlotGeometry::frameIsClipped(page, *occupant);
    if (!occupant) {
        m_slotClipValue->setText(
            QCoreApplication::translate("Printypo", "There is no photo in the section."));
    } else {
        m_slotClipValue->setText(
            clipped ? QCoreApplication::translate("Printypo",
                                                  "Part of the photo is outside the section.")
                    : QCoreApplication::translate("Printypo",
                                                  "The whole photo is inside the section."));
    }
    // Replacing a filled cell's picture is the canvas drop or the Photo tab, not a
    // picker here. Hiding the button keeps the tab honest for a full cell.
    if (m_slotFillButton)
        m_slotFillButton->setVisible(occupant == nullptr);
}

void MainWindow::setInspectorTab(int index)
{
    if (!m_inspectorTabs || index < 0 || index >= m_inspectorTabs->count())
        return;
    if (!m_inspectorTabs->isTabEnabled(index))
        return;
    if (m_inspectorTabs->currentIndex() == index)
        return;
    // The signal below is what normally records a manual choice; this switch is
    // the programmatic one, so it must not be mistaken for the user.
    const bool wasSetting = m_settingInspectorTab;
    m_settingInspectorTab = true;
    m_inspectorTabs->setCurrentIndex(index);
    m_settingInspectorTab = wasSetting;
}

void MainWindow::updateInspectorTabs(const QString &frameId, const QString &slotId,
                                     bool cellsSelected)
{
    if (!m_inspectorTabs)
        return;

    const bool hasPhoto = !frameId.isEmpty();
    const bool hasSection = cellsSelected || !slotId.isEmpty();
    QString context = QStringLiteral("page");
    int defaultTab = 2;
    if (hasPhoto) {
        context = QStringLiteral("photo:") + frameId;
        defaultTab = 0;
    } else if (hasSection) {
        context = cellsSelected ? QStringLiteral("cells") : QStringLiteral("section:") + slotId;
        defaultTab = 1;
    }
    if (context != m_inspectorContext)
        m_inspectorTabChosen = false;
    m_inspectorContext = context;

    const int previous = m_inspectorTabs->currentIndex();
    m_inspectorTabs->setTabEnabled(0, hasPhoto);
    m_inspectorTabs->setTabEnabled(1, hasSection);
    if (!m_inspectorTabChosen || !m_inspectorTabs->isTabEnabled(previous))
        setInspectorTab(defaultTab);
}

QString MainWindow::layoutDisplayName(const Page &page) const
{
    if (page.layoutId.isEmpty())
        return QCoreApplication::translate("Printypo", "Custom layout");
    if (const CollageTemplate *chosen = CollageTemplates::instance().find(page.layoutId))
        return collageLabel(*chosen);
    // The label is kept verbatim: an unknown id is still what the page was saved
    // with, and renaming a catalogue entry must not rename a project.
    return page.layoutId;
}

void MainWindow::syncLayoutPanel()
{
    if (!m_layoutPanel)
        return;
    const DocumentSnapshot document = m_controller.document();
    const Page *page =
        document.pages.isEmpty() ? nullptr : &document.pages.at(document.currentPage);
    const bool hasLayout = page && page->hasLayout();
    m_layoutPanel->setVisible(hasLayout);
    // A page without a layout shows one line saying so instead of a column of
    // controls that could only clamp to zero. A brand-new document is empty on
    // purpose: there is nothing to explain yet, so the line stays hidden.
    if (m_pageSummaryPanel)
        m_pageSummaryPanel->setVisible(page && !hasLayout && !page->frames.isEmpty());
    if (!hasLayout)
        return;

    // Every control shows the value the page can actually use: a value that was
    // too large for this paper is displayed clamped, not silently kept.
    const QSizeF sheet = pageSizeMm(*page);
    const double shortSide = std::min(sheet.width(), sheet.height());
    const double marginLimit =
        std::max(0.0, std::min(SlotGeometry::kMaxMarginMm, shortSide / 2.0 - 2.0));
    // The gutter has its own range, so a future change to one constant cannot
    // silently move the other.
    const double gutterLimit =
        std::max(0.0, std::min(SlotGeometry::kMaxGutterMm, shortSide / 2.0 - 2.0));
    const SlotStyle style = SlotGeometry::sanitiseStyle(page->slotStyle);
    const bool wasSyncing = m_syncing;
    m_syncing = true;
    // The catalogue name is English by design, the frame around it is the
    // interface language: "Layout: Four equal photos in a 2x2 grid".
    m_layoutNameLabel->setText(
        QCoreApplication::translate("Printypo", "Layout: %1").arg(layoutDisplayName(*page)));
    const int count = int(page->slotList.size());
    m_layoutCountLabel->setText(QCoreApplication::translate("Printypo", "%n cell", nullptr, count));

    const bool automaticMargin = !style.marginMm.has_value();
    m_marginAutoCheck->setChecked(automaticMargin);
    m_marginSpin->setEnabled(!automaticMargin);
    m_marginSpin->setMaximum(marginLimit);
    m_marginSpin->setValue(style.marginMm.value_or(SlotGeometry::effectiveMarginMm(style, sheet)));

    const bool automaticGutter = !style.gutterMm.has_value();
    m_gutterAutoCheck->setChecked(automaticGutter);
    m_gutterSpin->setEnabled(!automaticGutter);
    m_gutterSpin->setMaximum(gutterLimit);
    m_gutterSpin->setValue(style.gutterMm.value_or(SlotGeometry::effectiveGutterMm(style, sheet)));

    m_syncing = wasSyncing;
}

void MainWindow::syncPageTools()
{
    if (!m_guidesCombo || !m_alignButton)
        return;
    const DocumentSnapshot document = m_controller.document();
    const Page *page =
        document.pages.isEmpty() ? nullptr : &document.pages.at(document.currentPage);
    const bool canArrange = page && !page->frames.isEmpty() && !page->hasLayout();
    // Pages with a layout use the layout spacing controls.
    m_alignButton->setVisible(canArrange);

    const CutGuides guides = page ? page->cutGuides : CutGuides::None;
    if (m_guidesHint) {
        m_guidesHint->setText(
            guides == CutGuides::Print
                ? QCoreApplication::translate(
                      "Printypo", "It also appears on the print; the cut runs along the line's "
                                  "centre, and printing asks for confirmation.")
                : QCoreApplication::translate("Printypo",
                                              "There is no cut guide on screen or on the print."));
    }

    const auto borderless = page ? page->borderlessOverride : BorderlessOverride::Auto;
    const bool wasSyncing = m_syncing;
    m_syncing = true;
    m_guidesCombo->setCurrentIndex(m_guidesCombo->findData(int(guides)));
    m_guidesCombo->setEnabled(page != nullptr);
    if (m_borderlessCombo) {
        m_borderlessCombo->setCurrentIndex(m_borderlessCombo->findData(int(borderless)));
        m_borderlessCombo->setEnabled(page != nullptr);
        syncPrinterMargins();
    }
    m_syncing = wasSyncing;
}

void MainWindow::queueSlotStyle(SlotStyleField field)
{
    if (m_syncing || !m_styleTimer)
        return;
    // A burst belongs to the control it was started in. Moving straight from one
    // spin to another lands the first one instead of rewriting the burst, so no
    // accepted value is ever dropped.
    if (m_pendingStyleField && *m_pendingStyleField != field)
        flushSlotStyle();
    // One spin keeps one undo step no matter how many notches the user clicks.
    m_pendingStyleField = field;
    m_styleTimer->start();
}

void MainWindow::cancelPendingStyle()
{
    if (m_styleTimer)
        m_styleTimer->stop();
    m_pendingStyleField.reset();
}

void MainWindow::flushSlotStyle()
{
    if (!m_pendingStyleField)
        return;
    const SlotStyleField field = *m_pendingStyleField;
    cancelPendingStyle();
    applySlotStyleField(field);
}

void MainWindow::applySlotStyleField(SlotStyleField field)
{
    if (m_syncing)
        return;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    if (!page.hasLayout())
        return;

    // Only the edited field comes from the panel. The other three stay exactly
    // as the page stores them, so a value this paper clamps on screen (a 20 mm
    // border on a sheet whose cells only allow 19.1 mm) is never written back
    // over the stored one because some other control was touched.
    SlotStyle style = page.slotStyle;
    switch (field) {
    case SlotStyleField::Margin:
        // An unchecked switch pins the value in the spin, so 0 mm is a real
        // choice and "automatic" is the absence of one.
        style.marginMm = m_marginAutoCheck->isChecked()
                             ? std::nullopt
                             : std::optional<double>(m_marginSpin->value());
        break;
    case SlotStyleField::Gutter:
        style.gutterMm = m_gutterAutoCheck->isChecked()
                             ? std::nullopt
                             : std::optional<double>(m_gutterSpin->value());
        break;
    }
    if (style == page.slotStyle) {
        // The field already holds this value, so there is nothing to undo and no
        // undo entry is pushed.
        syncLayoutPanel();
        return;
    }
    auto restyled = SlotLayoutEngine::setStyle(page, style);
    if (!restyled) {
        showProblem(restyled.error().message);
        syncLayoutPanel();
        return;
    }
    const QString label = field == SlotStyleField::Margin
                              ? QCoreApplication::translate("Printypo", "Set margin")
                              : QCoreApplication::translate("Printypo", "Set gap");
    const auto published = m_controller.publishPage(restyled.value(), label);
    if (!published) {
        showProblem(published.error().message);
        syncLayoutPanel();
    }
}

void MainWindow::addSlotToPage() { insertLayoutCell(QString()); }

void MainWindow::insertLayoutCell(const QString &splitId)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    if (!page.hasLayout())
        return;
    auto added = SlotLayoutEngine::addSlot(page, splitId);
    if (!added) {
        showProblem(added.error().message);
        return;
    }
    const auto published = m_controller.publishPage(
        added.value(), splitId.isEmpty() ? QCoreApplication::translate("Printypo", "Add cell")
                                         : QCoreApplication::translate("Printypo", "Split cell"));
    if (!published)
        showProblem(published.error().message);
}

void MainWindow::removeSlotFromPage()
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    Page page = document.pages.at(document.currentPage);
    QSet<QString> cellIds = m_pageView->selectedCells();
    if (cellIds.isEmpty() && !m_selectedSlotId.isEmpty())
        cellIds.insert(m_selectedSlotId);
    if (cellIds.isEmpty())
        return;

    // The photos become free frames at their existing positions.
    bool detached = false;
    for (Frame &frame : page.frames) {
        if (!cellIds.contains(frame.slotId))
            continue;
        frame.slotId.clear();
        frame.autoPlaced = false;
        detached = true;
    }

    auto removed = SlotLayoutEngine::removeSlots(std::move(page), cellIds);
    if (!removed) {
        showProblem(removed.error().message);
        return;
    }
    const bool singleCell = cellIds.size() == 1;
    const QString actionText = singleCell ? QCoreApplication::translate("Printypo", "Delete cell")
                                          : QCoreApplication::translate("Printypo", "Remove");
    const auto published = m_controller.publishPage(removed.value(), actionText);
    if (!published) {
        showProblem(published.error().message);
        return;
    }
    const bool dissolved = removed.value().slotList.isEmpty();
    const bool mentionPhoto = detached && singleCell;
    QString message;
    if (dissolved) {
        message = mentionPhoto
                      ? QCoreApplication::translate(
                            "Printypo", "The layout is gone and the photo stays on the page.")
                      : QCoreApplication::translate("Printypo", "The layout is gone.");
    } else if (mentionPhoto) {
        message = QCoreApplication::translate(
            "Printypo",
            "The photo stays on the page as a free photo. The other cells stay where they are.");
    } else {
        message = QCoreApplication::translate("Printypo", "The other cells stay where they are.");
    }
    statusBar()->showMessage(message, 6000);
}

void MainWindow::dissolvePageLayout()
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    if (!page.hasLayout())
        return;
    const auto answer = askQuestion(
        this, QCoreApplication::translate("Printypo", "Dissolve layout"),
        QCoreApplication::translate(
            "Printypo", "The layout goes away and the photos stay where they are as free photos."),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;
    // The photographs stay exactly where they are and become free frames again.
    const auto published =
        m_controller.publishPage(SlotLayoutEngine::dissolve(page),
                                 QCoreApplication::translate("Printypo", "Dissolve layout"));
    if (!published)
        showProblem(published.error().message);
}

void MainWindow::toggleCrop(bool enabled)
{
    if (enabled && !selectedFrame()) {
        m_cropButton->blockSignals(true);
        m_cropButton->setChecked(false);
        m_cropButton->blockSignals(false);
        return;
    }
    m_pageView->setCropMode(enabled);
    m_cropButton->setText(m_pageView->cropMode()
                              ? QCoreApplication::translate("Printypo", "Done")
                              : QCoreApplication::translate("Printypo", "Adjust crop"));
    if (m_pageView->cropMode())
        m_pageView->setFocus();
}

void MainWindow::fitPage()
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    if (page.hasLayout())
        return;
    if (page.frames.size() == 1 && !page.frames.first().sourcePath.isEmpty()) {
        placePhoto(page.frames.first().id, FitMode::Full);
        return;
    }
    m_controller.apply(FitPageEdit{document.currentPage});
}

void MainWindow::placePhoto(const QString &frameId, FitMode mode,
                            std::optional<double> requestedMargin)
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    int framePage = -1;
    const Frame *frame = findFrame(document, frameId, &framePage);
    const QSizeF sheet = pageSizeMm(page);
    if (!frame || framePage != document.currentPage || frame->sourcePath.isEmpty() ||
        sheet.isEmpty())
        return;

    QSize pixels = m_previewImages.value(frame->id).size();
    if (const auto cached = m_store.cached(frame->sourcePath)) {
        pixels = cached->size();
    } else if (pixels.isEmpty()) {
        const auto loaded = m_store.load(frame->sourcePath, ImportPolicy{});
        if (!loaded) {
            showProblem(loaded.error().message);
            return;
        }
        pixels = loaded.value().size();
    }
    if (pixels.isEmpty())
        return;

    const Slot *slot = SlotGeometry::slotById(page, frame->slotId);
    const auto previousMargin = placedPageMargin(page, *frame);
    const double preferredMargin = previousMargin.value_or(m_photoPageMarginMm);
    const double margin =
        std::clamp(requestedMargin.value_or(preferredMargin), 0.0, maxPhotoPageMargin(sheet));
    const QRectF target = slot
                              ? SlotGeometry::slotCellMm(page, *slot)
                              : QRectF(QPointF(), sheet).adjusted(margin, margin, -margin, -margin);
    if (target.isEmpty())
        return;
    Frame fitted = *frame;
    if (mode == FitMode::Full) {
        fitted = PhotoItem::fitInside(*frame, pixels, target);
    } else {
        fitted.fit = FitMode::Fill;
        fitted.zoom = 1.0;
        fitted.cx = target.center().x();
        fitted.cy = target.center().y();
        fitted.cropCenter = QPointF(0.5, 0.5);
        fitted.autoPlaced = false;
        // Use the nearest quarter turn for the frame. The remaining rotation
        // belongs to the photo so the crop stays aligned with the target.
        const double angle = normalizedImageRotationDeg(frame->angleDeg + frame->imageRotationDeg);
        fitted.angleDeg = normalizedImageRotationDeg(std::round(angle / 90.0) * 90.0);
        fitted.imageRotationDeg = normalizedImageRotationDeg(angle - fitted.angleDeg);
        const bool quarterTurn = std::abs(fitted.angleDeg) == 90.0;
        fitted.width = quarterTurn ? target.height() : target.width();
        fitted.height = quarterTurn ? target.width() : target.height();
        const QRectF crop = QTransform()
                                .rotate(-fitted.imageRotationDeg)
                                .mapRect(QRectF(0.0, 0.0, fitted.width, fitted.height));
        const double scale =
            std::max(crop.width() / pixels.width(), crop.height() / pixels.height());
        fitted.zoom = scale / LayoutEngine::baseScale(fitted, pixels);
        if (fitted.zoom > kMaxFrameZoom) {
            showProblem(QCoreApplication::translate(
                "Printypo", "Straighten the photo a little before filling."));
            return;
        }
    }
    if (!slot)
        fitted.pageMarginMm = margin;
    const auto changed = m_controller.apply(FrameChange{fitted.id, fitted});
    if (!changed) {
        showProblem(changed.error().message);
        return;
    }
    if (!slot && requestedMargin && !previousMargin) {
        m_photoPageMarginMm = margin;
        rememberPreference(QStringLiteral("photo/pageMarginMm"), margin);
    }
}

bool MainWindow::pageCutsOffPhoto(const Page &page) const
{
    const QRectF sheet(QPointF(), pageSizeMm(page));
    if (sheet.isEmpty())
        return false;
    const QRectF sheetWithTolerance = sheet.adjusted(-0.05, -0.05, 0.05, 0.05);
    for (const Frame &frame : page.frames) {
        if (!frame.slotId.isEmpty() || !LayoutEngine::validFrame(frame))
            continue;
        if (!sheetWithTolerance.contains(PhotoItem::frameQuadMm(frame).boundingRect()))
            return true;
    }

    // On a single-photo page, Fit to page can show the whole photo.
    if (page.hasLayout() || page.frames.size() != 1)
        return false;
    const Frame &frame = page.frames.first();
    if (frame.fit != FitMode::Fill || frame.sourcePath.isEmpty())
        return false;
    const auto source = m_store.cached(frame.sourcePath);
    const QSize pixels = source ? source->size() : m_previewImages.value(frame.id).size();
    if (pixels.isEmpty())
        return false;

    QTransform frameToPage;
    frameToPage.translate(frame.cx, frame.cy);
    frameToPage.rotate(frame.angleDeg);
    const QTransform imageToFrame =
        LayoutEngine::imageToPage(frame, pixels) * frameToPage.inverted();
    if (!imageToFrame.isInvertible())
        return false;
    const QRectF photo = imageToFrame.mapRect(QRectF(QPointF(), QSizeF(pixels)));
    const QRectF crop(-frame.width / 2.0, -frame.height / 2.0, frame.width, frame.height);
    constexpr double toleranceMm = 1e-6;
    return !crop.adjusted(-toleranceMm, -toleranceMm, toleranceMm, toleranceMm).contains(photo);
}

void MainWindow::deleteSelected()
{
    if (m_photoList && m_photoList->hasFocus()) {
        QSet<QString> frameIds;
        QList<PhotoSource> sources;
        for (const QListWidgetItem *item : m_photoList->selectedItems()) {
            const QString frameId = item->data(FrameIdRole).toString();
            if (!frameId.isEmpty())
                frameIds.insert(frameId);
            else
                sources.append(unusedPhotoSource(*item));
        }
        removePhotosFromLibrary(frameIds, sources);
        return;
    }
    deleteCanvasSelection();
}

void MainWindow::deleteCanvasSelection()
{
    if (!m_pageView->selectedCells().isEmpty()) {
        removeSlotFromPage();
        return;
    }
    const bool allSelected = m_pageView->allSelected();
    if (!allSelected && !m_pageView->selectedText().isEmpty()) {
        deleteSelectedText();
        return;
    }
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    Page page = document.pages.at(document.currentPage);
    QList<Frame> removed;
    if (allSelected) {
        removed.swap(page.frames);
        page.texts.clear();
    } else {
        const auto selected = std::ranges::find(page.frames, m_selectedId, &Frame::id);
        if (selected == page.frames.end())
            return;
        removed.append(*selected);
        page.frames.erase(selected);
    }
    for (const Frame &frame : removed) {
        if (!appendUnusedSource(page, frame)) {
            showProblem(QCoreApplication::translate(
                "Printypo", "The library is full. Remove a photo from the list first."));
            return;
        }
    }
    const QString action =
        allSelected ? QCoreApplication::translate("Printypo", "Remove")
                    : QCoreApplication::translate("Printypo", "Take the photo off the page");
    const auto published = m_controller.publishPage(page, action);
    if (!published)
        showProblem(published.error().message);
}

bool MainWindow::zoomMenuOpen() const
{
    // The popup takes focus from the editor and restores it on close.
    const QWidget *popup = QApplication::activePopupWidget();
    return popup && m_zoomCombo && popup->parentWidget() == m_zoomCombo;
}

void MainWindow::applySizeFromControls()
{
    if (m_syncing || zoomMenuOpen())
        return;
    const QString frameId = m_selectedId;
    if (frameId.isEmpty())
        return;
    // Compare against the displayed values so an untouched field keeps its full precision.
    const double widthCm = m_widthSpin->value();
    const double heightCm = m_heightSpin->value();
    const double angleDeg = m_angleSpin->value();
    const bool widthChanged = widthCm != m_displayedWidthCm;
    const bool heightChanged = heightCm != m_displayedHeightCm;
    const bool angleChanged = angleDeg != m_displayedAngleDeg;
    if (!widthChanged && !heightChanged && !angleChanged)
        return;

    // Committing the wheel crop refreshes the controls. Apply the captured values
    // to the newly cropped frame.
    m_pageView->flushWheelBurst();
    const std::optional<Frame> frame = selectedFrame();
    if (!frame || frame->id != frameId)
        return;
    Frame updated = *frame;
    if (widthChanged)
        updated.width = widthCm * 10.0;
    if (heightChanged)
        updated.height = heightCm * 10.0;
    if (angleChanged)
        updated.angleDeg = angleDeg;
    if (updated == *frame)
        return;
    updated.autoPlaced = false;
    if (!LayoutEngine::validFrame(updated))
        return;
    if (updated.width != frame->width || updated.height != frame->height) {
        const auto source = m_store.cached(frame->sourcePath);
        const QSize pixels = source ? source->size() : m_previewImages.value(frame->id).size();
        updated = PhotoItem::adjustCropAfterResize(updated, pixels);
    }
    m_controller.apply(FrameChange{updated.id, updated});
}

void MainWindow::paperChanged(int index)
{
    if (m_restoring || m_syncing || index < 0 || index >= m_papers.size())
        return;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    // Committing a pending layout edit synchronizes the toolbar with the old
    // page. Keep the selection that triggered the change before that happens.
    const PaperSpec chosen = m_papers.at(index);
    flushSlotStyle();
    const auto *printer = printerByQueue(m_queue);
    const QString media = m_mediaTypeCombo->currentData().toString();
    const bool borderlessSupported =
        printer ? PrinterAdapter::supportsBorderless(*printer, chosen, m_landscape, media)
                : chosen.isPhotoPaper();
    const auto result = m_controller.apply(SetProjectPaperEdit{chosen, !borderlessSupported});
    if (!result) {
        ensurePaperInCombo(document.pages.at(document.currentPage).paper);
        showProblem(result.error().message);
        return;
    }
    rememberPreference(QStringLiteral("paper/name"), chosen.name);
    refreshPhotoList();
}

void MainWindow::qualityChanged(int index)
{
    if (m_restoring || m_syncing || index < 0)
        return;
    m_controller.apply(SetPrintQualityEdit{m_qualityCombo->itemData(index).toBool(), index == 2});
}

void MainWindow::colorChanged(int index)
{
    if (m_restoring || m_syncing || index < 0)
        return;
    ColorRecipe recipe = m_controller.document().recipe;
    recipe.grayscale = m_colorCombo->itemData(index).toBool();
    m_controller.apply(SetRecipeEdit{recipe});
}

void MainWindow::syncPrintControls()
{
    if (!m_qualityCombo || !m_colorCombo)
        return;
    const DocumentSnapshot document = m_controller.document();
    const bool wasSyncing = m_syncing;
    m_syncing = true;
    int quality = document.fineQuality ? 0 : 1;
    if (document.draftQuality)
        quality = 2;
    m_qualityCombo->setCurrentIndex(quality);
    m_colorCombo->setCurrentIndex(document.recipe.grayscale ? 1 : 0);
    m_syncing = wasSyncing;
}

bool resolvedBorderless(const Page &page, bool printerBorderless)
{
    switch (page.borderlessOverride) {
    case BorderlessOverride::Off:
        return false;
    case BorderlessOverride::On:
        return true;
    case BorderlessOverride::Auto:
        break;
    }
    return printerBorderless;
}

bool MainWindow::wantBorderless(const Page &page) const
{
    const bool useAutomaticMode = page.borderlessOverride == BorderlessOverride::Auto;
    const bool printerBorderless =
        useAutomaticMode && automaticBorderless(printerByQueue(m_queue), page.paper, page.landscape,
                                                m_mediaTypeCombo->currentData().toString());
    return resolvedBorderless(page, printerBorderless);
}

void MainWindow::managePrinterPresets()
{
    const bool persist = !qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS");
    const QString key = QStringLiteral("printer/presets");
    QVariantMap presets = persist ? appSettings().value(key).toMap() : QVariantMap{};
    QDialog dialog(this);
    dialog.setWindowTitle(QCoreApplication::translate("Printypo", "Printer presets"));
    auto *layout = new QVBoxLayout(&dialog);
    auto *list = new QListWidget(&dialog);
    list->setAccessibleName(dialog.windowTitle());
    list->addItems(presets.keys());
    list->setMinimumSize(380, 160);
    layout->addWidget(list);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *apply = buttons->addButton(QCoreApplication::translate("Printypo", "Apply"),
                                     QDialogButtonBox::ActionRole);
    auto *save =
        buttons->addButton(QCoreApplication::translate("Printypo", "Save current settings…"),
                           QDialogButtonBox::ActionRole);
    auto *remove = buttons->addButton(QCoreApplication::translate("Printypo", "Delete"),
                                      QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);
    save->setEnabled(printerByQueue(m_queue));
    apply->setEnabled(false);
    remove->setEnabled(false);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    connect(list, &QListWidget::currentItemChanged, &dialog, [=](QListWidgetItem *item) {
        apply->setEnabled(item);
        remove->setEnabled(item);
    });
    connect(save, &QPushButton::clicked, &dialog, [&] {
        const DocumentSnapshot document = m_controller.document();
        if (document.pages.isEmpty())
            return;
        bool accepted = false;
        const QString name = QInputDialog::getText(&dialog, dialog.windowTitle(),
                                                   QCoreApplication::translate("Printypo", "Name"),
                                                   QLineEdit::Normal, QString(), &accepted)
                                 .trimmed();
        if (!accepted || name.isEmpty())
            return;
        if (presets.contains(name) &&
            askQuestion(
                &dialog, dialog.windowTitle(),
                QCoreApplication::translate("Printypo", "Replace the printer preset \"%1\"?")
                    .arg(name)) != QMessageBox::Yes)
            return;
        const Page &page = document.pages.at(document.currentPage);
        presets.insert(name, QVariantMap{
                                 {QStringLiteral("queue"), m_queue},
                                 {QStringLiteral("paper"), page.paper.name},
                                 {QStringLiteral("media"), m_mediaTypeCombo->currentData()},
                                 {QStringLiteral("width"), page.paper.physicalWidthMm},
                                 {QStringLiteral("height"), page.paper.physicalHeightMm},
                                 {QStringLiteral("landscape"), page.landscape},
                                 {QStringLiteral("borderless"), int(page.borderlessOverride)},
                                 {QStringLiteral("quality"), m_qualityCombo->currentIndex()},
                                 {QStringLiteral("grey"), document.recipe.grayscale},
                                 {QStringLiteral("copies"), m_copiesSpin->value()},
                             });
        if (persist)
            appSettings().setValue(key, presets);
        list->clear();
        list->addItems(presets.keys());
        list->setCurrentRow(int(presets.keys().indexOf(name)));
    });
    connect(remove, &QPushButton::clicked, &dialog, [&] {
        if (auto *item = list->currentItem()) {
            presets.remove(item->text());
            delete item;
            if (persist)
                appSettings().setValue(key, presets);
        }
    });
    connect(apply, &QPushButton::clicked, &dialog, [&] {
        const auto *item = list->currentItem();
        if (!item)
            return;
        const QVariantMap preset = presets.value(item->text()).toMap();
        const int queue = m_printerCombo->findData(preset.value(QStringLiteral("queue")));
        const QString queueName =
            queue >= 0 ? m_printerCombo->itemData(queue).toString() : QString();
        const PrinterCapabilities *printer = printerByQueue(queueName);
        const QList<PaperSpec> papers = papersForQueue(queueName);
        const auto paper =
            std::find_if(papers.cbegin(), papers.cend(), [&](const PaperSpec &entry) {
                return entry.name == preset.value(QStringLiteral("paper")).toString() &&
                       sameMillimetres(entry.physicalWidthMm,
                                       preset.value(QStringLiteral("width")).toDouble()) &&
                       sameMillimetres(entry.physicalHeightMm,
                                       preset.value(QStringLiteral("height")).toDouble());
            });
        if (!printer || paper == papers.cend()) {
            showWarning(&dialog, dialog.windowTitle(),
                        QCoreApplication::translate(
                            "Printypo", "The printer or paper for this preset is unavailable."));
            return;
        }
        const int quality = std::clamp(preset.value(QStringLiteral("quality")).toInt(), 0, 2);
        const auto borderless = static_cast<BorderlessOverride>(
            std::clamp(preset.value(QStringLiteral("borderless")).toInt(), 0, 2));
        PrintSelection selection;
        selection.queueName = queueName;
        selection.paper = *paper;
        selection.mediaTypeOption = preset.value(QStringLiteral("media")).toString();
        selection.landscape = preset.value(QStringLiteral("landscape")).toBool();
        selection.borderless = borderless == BorderlessOverride::On ||
                               (borderless == BorderlessOverride::Auto &&
                                automaticBorderless(printer, selection.paper, selection.landscape,
                                                    selection.mediaTypeOption));
        selection.fineQuality = quality == 0;
        selection.draftQuality = quality == 2;
        selection.color = !preset.value(QStringLiteral("grey")).toBool();
        const auto ticket = PrinterAdapter::resolve(*printer, selection);
        if (!ticket) {
            showWarning(&dialog, dialog.windowTitle(), ticket.error().message);
            return;
        }
        const auto applied = m_controller.apply(
            SetPrintSetupEdit{*paper, selection.landscape, borderless, selection.fineQuality,
                              selection.draftQuality, !selection.color});
        if (!applied) {
            showWarning(&dialog, dialog.windowTitle(), applied.error().message);
            return;
        }
        m_mediaByQueue.insert(queueName, selection.mediaTypeOption);
        m_printerCombo->setCurrentIndex(queue);
        rebuildPaperCombo(paper->name);
        syncMediaTypes();
        m_landscape = selection.landscape;
        m_autoOrientation = false;
        const QSignalBlocker orientationBlocker(m_orientationCombo);
        m_orientationCombo->setCurrentIndex(m_autoOrientation ? 2 : int(m_landscape));
        m_copiesSpin->setValue(preset.value(QStringLiteral("copies"), 1).toInt());
        syncProjectPrintOptions();
        dialog.accept();
    });
    dialog.exec();
}

void MainWindow::manageCustomPapers()
{
    const bool persisted = !qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS");
    QDialog dialog(this);
    dialog.setWindowTitle(QCoreApplication::translate("Printypo", "Custom paper"));
    auto *layout = new QVBoxLayout(&dialog);

    auto *list = new QListWidget(&dialog);
    list->setMinimumHeight(110);
    layout->addWidget(
        new QLabel(QCoreApplication::translate("Printypo", "Saved custom papers:"), &dialog));
    layout->addWidget(list);

    auto *form = new QGridLayout;
    auto *nameEdit = new QLineEdit(&dialog);
    nameEdit->setPlaceholderText(
        QCoreApplication::translate("Printypo", "For example: Square 12 × 12"));
    auto *widthSpin = new QDoubleSpinBox(&dialog);
    auto *heightSpin = new QDoubleSpinBox(&dialog);
    for (QDoubleSpinBox *spin : {widthSpin, heightSpin}) {
        spin->setRange(5.0, 50.0); // 50-500 mm, 0.1 mm steps
        spin->setDecimals(2);
        spin->setSingleStep(0.1);
        spin->setSuffix(QStringLiteral(" cm"));
    }
    widthSpin->setValue(12.0);
    heightSpin->setValue(18.0);
    nameEdit->setText(
        QCoreApplication::translate("Printypo", "%1 (custom)").arg(sizeLabelCm(120.0, 180.0)));
    auto *typeCombo = new QComboBox(&dialog);
    typeCombo->addItem(paperTypeLabel(PaperType::Glossy), int(PaperType::Glossy));
    typeCombo->addItem(paperTypeLabel(PaperType::Matte), int(PaperType::Matte));
    typeCombo->addItem(paperTypeLabel(PaperType::Plain), int(PaperType::Plain));
    auto *borderlessCheck =
        new QCheckBox(QCoreApplication::translate("Printypo", "Borderless"), &dialog);
    auto *matteNote = new QLabel(
        QCoreApplication::translate("Printypo", "The printer treats matte paper as inkjet paper."),
        &dialog);
    matteNote->setWordWrap(true);
    matteNote->setVisible(false);

    form->addWidget(new QLabel(QCoreApplication::translate("Printypo", "Name")), 0, 0);
    form->addWidget(nameEdit, 0, 1);
    form->addWidget(new QLabel(QCoreApplication::translate("Printypo", "Width")), 1, 0);
    form->addWidget(widthSpin, 1, 1);
    form->addWidget(new QLabel(QCoreApplication::translate("Printypo", "Height")), 2, 0);
    form->addWidget(heightSpin, 2, 1);
    form->addWidget(new QLabel(QCoreApplication::translate("Printypo", "Paper")), 3, 0);
    form->addWidget(typeCombo, 3, 1);
    layout->addLayout(form);
    layout->addWidget(matteNote);
    layout->addWidget(borderlessCheck);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QPushButton *addButton = buttons->addButton(QCoreApplication::translate("Printypo", "Add"),
                                                QDialogButtonBox::ActionRole);
    QPushButton *removeButton = buttons->addButton(
        QCoreApplication::translate("Printypo", "Delete"), QDialogButtonBox::ActionRole);
    layout->addWidget(buttons);

    QList<PaperSpec> savedPapers = persisted ? m_customPaperStore.all() : QList<PaperSpec>{};
    auto refreshList = [list, &savedPapers] {
        list->clear();
        for (const PaperSpec &paper : savedPapers) {
            auto *item = new QListWidgetItem(
                QStringLiteral("%1 · %2").arg(paper.name, paperTypeLabel(paper.type)));
            list->addItem(item);
        }
    };
    refreshList();

    const auto refreshPaperChoices = [this] { rebuildPaperCombo(m_paperName); };

    auto updateBorderless = [widthSpin, heightSpin, typeCombo, borderlessCheck] {
        PaperSpec probe;
        probe.physicalWidthMm = widthSpin->value() * 10.0;
        probe.physicalHeightMm = heightSpin->value() * 10.0;
        const bool photo = typeCombo->currentData().toInt() != int(PaperType::Plain);
        const bool allowed = photo && isFixedPhotoSize(probe);
        borderlessCheck->setEnabled(allowed);
        if (!allowed)
            borderlessCheck->setChecked(false);
    };
    connect(widthSpin, &QDoubleSpinBox::valueChanged, &dialog,
            [updateBorderless](double) { updateBorderless(); });
    connect(heightSpin, &QDoubleSpinBox::valueChanged, &dialog,
            [updateBorderless](double) { updateBorderless(); });
    connect(typeCombo, &QComboBox::currentIndexChanged, &dialog,
            [updateBorderless, matteNote, typeCombo](int) {
                matteNote->setVisible(typeCombo->currentData().toInt() == int(PaperType::Matte));
                updateBorderless();
            });
    updateBorderless();

    connect(list, &QListWidget::currentRowChanged, &dialog,
            [nameEdit, widthSpin, heightSpin, typeCombo, borderlessCheck, &savedPapers](int row) {
                if (row < 0 || row >= savedPapers.size())
                    return;
                const PaperSpec &paper = savedPapers.at(row);
                nameEdit->setText(paper.name);
                widthSpin->setValue(paper.physicalWidthMm / 10.0);
                heightSpin->setValue(paper.physicalHeightMm / 10.0);
                for (int i = 0; i < typeCombo->count(); ++i) {
                    if (typeCombo->itemData(i).toInt() == int(paper.type))
                        typeCombo->setCurrentIndex(i);
                }
                borderlessCheck->setChecked(paper.borderlessSupported &&
                                            borderlessCheck->isEnabled());
            });

    connect(addButton, &QPushButton::clicked, &dialog, [&] {
        PaperSpec paper;
        paper.custom = true;
        paper.physicalWidthMm = widthSpin->value() * 10.0;
        paper.physicalHeightMm = heightSpin->value() * 10.0;
        paper.type = static_cast<PaperType>(typeCombo->currentData().toInt());
        paper.borderlessSupported = borderlessCheck->isEnabled() && borderlessCheck->isChecked();
        paper.name = nameEdit->text().trimmed();
        if (paper.name.isEmpty())
            paper.name = sizeLabelCm(paper.physicalWidthMm, paper.physicalHeightMm);
        for (const PaperSpec &builtin : defaultPapers()) {
            if (paper.name.compare(builtin.name, Qt::CaseInsensitive) == 0) {
                showWarning(
                    &dialog, QStringLiteral("Printypo"),
                    QCoreApplication::translate(
                        "Printypo",
                        "That name is already used by a built-in paper. Choose another name."));
                return;
            }
        }
        if (!PrinterAdapter::customSizeInRange(paper.physicalWidthMm, paper.physicalHeightMm)) {
            showWarning(&dialog, QStringLiteral("Printypo"),
                        QCoreApplication::translate(
                            "Printypo", "Use paper 8.9 to 21.6 cm wide and 12.7 to 35.6 cm long."));
            return;
        }
        if (persisted) {
            const auto saved = m_customPaperStore.save(paper);
            if (!saved) {
                showWarning(&dialog, QStringLiteral("Printypo"), saved.error().message);
                return;
            }
            savedPapers = m_customPaperStore.all();
        } else {
            savedPapers.append(paper);
        }
        refreshList();
        refreshPaperChoices();
    });

    connect(removeButton, &QPushButton::clicked, &dialog, [&] {
        const int row = list->currentRow();
        if (row < 0 || row >= savedPapers.size())
            return;
        const QString name = savedPapers.at(row).name;
        if (persisted) {
            const auto removed = m_customPaperStore.remove(name);
            if (!removed) {
                showWarning(&dialog, QStringLiteral("Printypo"), removed.error().message);
                return;
            }
            savedPapers = m_customPaperStore.all();
        } else {
            for (qsizetype i = savedPapers.size() - 1; i >= 0; --i) {
                if (savedPapers.at(i).name == name)
                    savedPapers.removeAt(i);
            }
        }
        refreshList();
        refreshPaperChoices();
    });

    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    dialog.exec();
}

void MainWindow::orientationChanged(int index)
{
    if (m_restoring || m_syncing || index < 0)
        return;
    const bool automatic = index == 2;
    if (m_autoOrientation != automatic) {
        m_autoOrientation = automatic;
        syncProjectPrintOptions();
    }
    if (!m_autoOrientation && !m_controller.document().pages.isEmpty()) {
        flushSlotStyle();
        m_controller.apply(SetProjectLandscapeEdit{index == 1});
        rememberPreference(QStringLiteral("page/landscape"), index == 1);
    }
    rememberPreference(QStringLiteral("page/automaticOrientation"), m_autoOrientation);
}

void MainWindow::syncMediaTypes()
{
    const QSignalBlocker blocker(m_mediaTypeCombo);
    m_mediaTypeCombo->clear();
    m_mediaTypeCombo->addItem(QCoreApplication::translate("Printypo", "Automatic"), QString());
    const PrinterCapabilities *printer = printerByQueue(m_queue);
    if (printer) {
        for (const MediaTypeCapability &media : printer->mediaTypes)
            m_mediaTypeCombo->addItem(media.displayName, media.option);
    }
    const QString savedMedia = m_mediaByQueue.value(m_queue).toString();
    int selected = m_mediaTypeCombo->findData(savedMedia);
    if (printer && selected < 0 && !savedMedia.isEmpty()) {
        m_mediaTypeCombo->addItem(
            QCoreApplication::translate("Printypo", "Unavailable paper type (%1)").arg(savedMedia),
            savedMedia);
        selected = m_mediaTypeCombo->count() - 1;
    }
    m_mediaTypeCombo->setCurrentIndex(std::max(0, selected));
    m_mediaTypeCombo->setEnabled(m_mediaTypeCombo->count() > 1);
    syncPrinterMargins();
}

void MainWindow::turnOffUnsupportedBorderless()
{
    const auto *printer = printerByQueue(m_queue);
    if (!printer)
        return;
    const QString media = m_mediaTypeCombo->currentData().toString();
    const auto result = m_controller.disableBorderless([&](const Page &page) {
        return !PrinterAdapter::supportsBorderless(*printer, page.paper, page.landscape, media);
    });
    if (!result)
        showProblem(result.error().message);
}

void MainWindow::syncPrinterMargins()
{
    const auto document = m_controller.document();
    const auto *printer = printerByQueue(m_queue);
    QStringList hints;
    QString sizeWarning;
    QRectF printable;
    bool supported = true;
    if (printer && !document.pages.isEmpty()) {
        auto selection = printSelection(document);
        supported = PrinterAdapter::supportsBorderless(
            *printer, selection.paper, selection.landscape, selection.mediaTypeOption);
        if (selection.paper.type == PaperType::Matte)
            hints << QCoreApplication::translate("Printypo",
                                                 "The printer treats matte paper as inkjet paper.");
        if (!printer->pageSizes.isEmpty() &&
            !PrinterAdapter::supportsPaperSize(*printer, selection.paper)) {
            sizeWarning = QCoreApplication::translate(
                "Printypo", "We cannot print on this paper. Choose another paper.");
            hints << sizeWarning;
        } else if (!supported) {
            // Show the printer's margins while keeping the project's borderless setting.
            selection.borderless = false;
            if (printer->borderlessUnverified)
                hints << QCoreApplication::translate(
                    "Printypo",
                    "The printer could not confirm the selected paper size and margins.");
            else
                hints << QCoreApplication::translate(
                    "Printypo", "This paper cannot be printed without a border.");
        }
        const auto ticket = PrinterAdapter::resolve(*printer, selection);
        if (ticket && !ticket->geometry.borderless && ticket->geometry.imageableKnown) {
            printable = ticket->geometry.imageableMm;
            hints << printerMargins(ticket->geometry);
        }
    }
    auto *model = qobject_cast<QStandardItemModel *>(m_borderlessCombo->model());
    if (model)
        model->item(m_borderlessCombo->findData(int(BorderlessOverride::On)))
            ->setEnabled(supported);
    m_pageView->setPrintableArea(printable);
    QString paperTooltip = m_paperCombo->currentText();
    if (!sizeWarning.isEmpty())
        paperTooltip += QLatin1Char('\n') + sizeWarning;
    m_paperCombo->setToolTip(paperTooltip);
    m_paperCombo->setAccessibleDescription(sizeWarning);
    m_paperHint->setText(hints.join(QLatin1Char('\n')));
    m_paperHint->setVisible(!hints.isEmpty());
}

void MainWindow::showPrinterAvailability(const QString &detail)
{
    const QString shortcut = QKeySequence(kRefreshPrintersKey).toString(QKeySequence::NativeText);
    QString hint = QStringLiteral("%1 (%2)").arg(m_recheckButton->accessibleName(), shortcut);
    if (!detail.isEmpty())
        hint += QLatin1Char('\n') + detail;
    m_recheckButton->setToolTip(hint);
    m_printerCombo->setAccessibleDescription(detail);
    m_printerCombo->setToolTip(detail.isEmpty() ? m_printerCombo->currentText() : detail);
}

void MainWindow::printerChanged(int index)
{
    if (m_restoring || index < 0)
        return;
    m_queue = m_printerCombo->itemData(index).toString();
    rebuildPaperCombo(m_paperName);
    syncMediaTypes();
    const PrinterCapabilities *capabilities = printerByQueue(m_queue);
    const bool unavailable = !m_queue.isEmpty() && (!capabilities || !capabilities->online);
    showPrinterAvailability(
        unavailable ? QCoreApplication::translate("Printypo", "Printer unavailable.") : QString());
    refreshPhotoList();
    updateCutOffWarning();
}

void MainWindow::refreshPrinters()
{
    m_recheckButton->setEnabled(false);
    if (qEnvironmentVariableIsSet("PRINTYPO_NO_CUPS")) {
        m_printers.clear();
        m_printerCombo->blockSignals(true);
        m_printerCombo->clear();
        m_printerCombo->addItem(QCoreApplication::translate("Printypo", "No printer"));
        m_printerCombo->setEnabled(false);
        m_printerCombo->blockSignals(false);
        rebuildPaperCombo(m_paperName);
        syncMediaTypes();
        showPrinterAvailability();
        return;
    }
    const auto discovered = m_catalog.refresh();
    m_recheckButton->setEnabled(true);
    if (!discovered) {
        m_printers.clear();
        m_printerCombo->blockSignals(true);
        m_printerCombo->clear();
        m_printerCombo->addItem(QCoreApplication::translate("Printypo", "No printer"));
        m_printerCombo->setEnabled(false);
        m_printerCombo->blockSignals(false);
        rebuildPaperCombo(m_paperName);
        syncMediaTypes();
        showPrinterAvailability(discovered.error().message);
        return;
    }

    applyDiscoveredPrinters(discovered.value());
}

void MainWindow::applyDiscoveredPrinters(const QList<pp::PrinterCapabilities> &printers)
{
    m_printers = printers;
    QHash<QString, int> displayNames;
    for (const PrinterCapabilities &printer : m_printers)
        ++displayNames[printer.displayName];

    m_printerCombo->blockSignals(true);
    m_printerCombo->clear();
    m_printerCombo->setEnabled(true);
    for (const PrinterCapabilities &printer : m_printers) {
        const QString label =
            displayNames.value(printer.displayName) > 1
                ? QStringLiteral("%1 (%2)").arg(printer.displayName, printer.queueName)
                : printer.displayName;
        m_printerCombo->addItem(label, printer.queueName);
    }
    int selected = m_queue.isEmpty() ? -1 : m_printerCombo->findData(m_queue);
    if (selected < 0 && m_queue.isEmpty() && m_printerCombo->count() > 0) {
        m_queue = m_printerCombo->itemData(0).toString();
        selected = 0;
    }
    m_printerCombo->setCurrentIndex(selected);
    m_printerCombo->blockSignals(false);

    if (selected >= 0) {
        printerChanged(selected);
    } else {
        rebuildPaperCombo(m_paperName);
        syncMediaTypes();
        showPrinterAvailability(QCoreApplication::translate("Printypo", "Printer unavailable."));
    }
}

void MainWindow::restoreSettings()
{
    m_restoring = true;
    if (qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS")) {
        m_restoring = false;
        return;
    }
    QSettings settings = appSettings();
    m_queue = settings.value(QStringLiteral("printer/queue")).toString();
    m_mediaByQueue = settings.value(QStringLiteral("printer/mediaByQueue")).toMap();
    m_paperName = settings.value(QStringLiteral("paper/name"), QStringLiteral("A4")).toString();
    m_landscape = settings.value(QStringLiteral("page/landscape"), false).toBool();
    m_autoOrientation = settings.value(QStringLiteral("page/automaticOrientation"), false).toBool();
    const double margin = settings.value(QStringLiteral("photo/pageMarginMm"), 0.0).toDouble();
    m_photoPageMarginMm = std::isfinite(margin) ? std::max(0.0, margin) : 0.0;
    rebuildPaperCombo(m_paperName);
    m_orientationCombo->blockSignals(true);
    m_orientationCombo->setCurrentIndex(m_autoOrientation ? 2 : int(m_landscape));
    m_orientationCombo->blockSignals(false);
    m_restoring = false;
}

void MainWindow::savePdfCurrent() { exportPdf(false); }

void MainWindow::savePdfAll() { exportPdf(true); }

void MainWindow::prepareForPageChange()
{
    finishPendingEdits();
    m_selectedId.clear();
    m_selectedSlotId.clear();
}

void MainWindow::pageSelected(int index)
{
    prepareForPageChange();
    m_controller.setCurrentPage(index);
}

void MainWindow::addPage()
{
    prepareForPageChange();
    m_controller.apply(AddPageEdit{m_controller.document().currentPage});
}

void MainWindow::duplicatePage()
{
    prepareForPageChange();
    m_controller.apply(DuplicatePageEdit{m_controller.document().currentPage});
}

void MainWindow::removePage()
{
    prepareForPageChange();
    m_controller.apply(RemovePageEdit{m_controller.document().currentPage});
}

void MainWindow::movePage(int delta)
{
    finishPendingEdits();
    const int current = m_controller.document().currentPage;
    m_controller.apply(MovePageEdit{current, current + delta});
}

void MainWindow::reorderFrame(int delta)
{
    if (m_selectedId.isEmpty())
        return;
    m_controller.apply(ReorderFrameEdit{m_selectedId, delta});
}

void MainWindow::exportPdf(bool allPages)
{
    if (m_pdfWatcher)
        return;
    finishPendingEdits();
    DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    if (allPages && !projectPrintGeometryConsistent(document)) {
        showProblem(QCoreApplication::translate(
            "Printypo", "The pages use different paper or orientation. Make them the same."));
        return;
    }
    if (allPages && !projectBorderlessConsistent(document)) {
        showProblem(QCoreApplication::translate(
            "Printypo", "The pages differ in borderless printing. Make them the same."));
        return;
    }
    // The exported page numbers are the document's own, also for a single-page
    // export: page 3 stays page 3, it is not renumbered to 1 by the narrowing.
    QList<int> guardedPages;
    if (allPages) {
        guardedPages = pagesPrintingCutGuides(document);
    } else if (document.currentPage >= 0 && document.currentPage < document.pages.size() &&
               document.pages.at(document.currentPage).cutGuides == CutGuides::Print) {
        guardedPages = {document.currentPage + 1};
    }
    QString baseName = suggestedFileBaseName(document);
    if (!allPages && document.pages.size() > 1)
        baseName += QStringLiteral("-page-%1").arg(document.currentPage + 1);
    if (!allPages) {
        const int index = document.currentPage;
        DocumentSnapshot single;
        single.recipe = document.recipe;
        single.fineQuality = document.fineQuality;
        single.draftQuality = document.draftQuality;
        single.pages.append(document.pages.at(index));
        single.currentPage = 0;
        document = single;
    }
    const PrintSelection selection = printSelection(document);
    RenderOptions options;
    options.verifySources = true;
    options.printPpi = selection.fineQuality && !selection.draftQuality ? 600.0 : 300.0;
    if (const PrinterCapabilities *capabilities = printerByQueue(selection.queueName)) {
        // The PDF can cover the whole sheet even if the printer cannot.
        auto sheet = selection;
        if (sheet.borderless &&
            !PrinterAdapter::supportsBorderless(*capabilities, sheet.paper, sheet.landscape,
                                                sheet.mediaTypeOption))
            sheet.borderless = false;
        auto ticket = PrinterAdapter::resolve(*capabilities, sheet);
        if (!ticket) {
            showProblem(ticket.error().message);
            return;
        }
        ticket->geometry.borderless = selection.borderless;
        options = printRenderOptions(ticket.value());
    } else if (selection.borderless) {
        showProblem(QCoreApplication::translate("Printypo", "Choose a printer."));
        return;
    }
    // Use the project's page numbers in the cut guide warning.
    if (!confirmCutGuides(document, guardedPages))
        return;
    const QString path = QFileDialog::getSaveFileName(
        this, QCoreApplication::translate("Printypo", "Save as PDF"),
        baseName + QStringLiteral(".pdf"), QStringLiteral("PDF (*.pdf)"));
    if (path.isEmpty())
        return;
    statusBar()->showMessage(QCoreApplication::translate("Printypo", "Processing…"));
    auto *watcher = new QFutureWatcher<Result<ExportArtifact>>(this);
    m_pdfWatcher = watcher;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, path] {
        const auto artifact = watcher->result();
        m_pdfWatcher = nullptr;
        watcher->deleteLater();
        if (!artifact) {
            showProblem(artifact.error().message);
            return;
        }
        statusBar()->showMessage(QCoreApplication::translate("Printypo", "PDF saved: %1")
                                     .arg(QFileInfo(path).fileName()),
                                 6000);
    });
    watcher->setFuture(QtConcurrent::run([document, path, options] {
        ImageStore store;
        return PageRenderer(store).writePdf(document, path, {}, options);
    }));
}

QString MainWindow::printSettingsReport(const DocumentSnapshot &document) const
{
    const QString selectedQueue = m_printerCombo->currentData().toString();
    QString text;
    if (selectedQueue.isEmpty()) {
        text = QStringLiteral("  selected print queue  none\n");
        if (!m_queue.isEmpty())
            text += QStringLiteral("  saved print queue  %1 (unavailable)\n").arg(m_queue);
    } else {
        text = QStringLiteral("  selected print queue  %1\n").arg(selectedQueue);
    }
    if (!document.pages.isEmpty())
        text +=
            QStringLiteral("  paper  %1\n").arg(document.pages.at(document.currentPage).paper.name);
    text += QStringLiteral("  paper type  %1\n  quality  %2\n")
                .arg(m_mediaTypeCombo->currentText(), m_qualityCombo->currentText());
    return text;
}

void MainWindow::showDiagnostics()
{
    const DocumentSnapshot document = m_controller.document();
    QString text = QStringLiteral("Printypo %1\n\n").arg(AboutDialog::versionString());
    if (!document.pages.isEmpty()) {
        const Page &page = document.pages.at(document.currentPage);
        const QSizeF size = pageSizeMm(page);
        text += QStringLiteral("Page %1/%2  %3 x %4 mm  landscape=%5\n")
                    .arg(document.currentPage + 1)
                    .arg(document.pages.size())
                    .arg(size.width(), 0, 'f', 2)
                    .arg(size.height(), 0, 'f', 2)
                    .arg(page.landscape ? QStringLiteral("yes") : QStringLiteral("no"));
        text += QStringLiteral("Frames: %1\n\n").arg(page.frames.size());
    }
    text += QStringLiteral("Current print settings\n") + printSettingsReport(document);
    const QString queue = m_printerCombo->currentData().toString();
    const bool canCheckConnection =
        !queue.isEmpty() && !qEnvironmentVariableIsSet("PRINTYPO_NO_CUPS");
    const QString checking = QStringLiteral("checking…");
    int connectionPosition = 0;
    if (!queue.isEmpty()) {
        text += QStringLiteral("  printer connection  ");
        connectionPosition = static_cast<int>(text.size());
        text += canCheckConnection ? checking : printerConnectionText(PrinterConnection::Unknown);
        text += QLatin1Char('\n');
    }
    text += QStringLiteral("\nLast print attempt this session\n");
    if (m_lastPrintResult.isEmpty())
        text += QStringLiteral("  No print attempted.\n");
    else
        text += QStringLiteral("  result  %1\n").arg(m_lastPrintResult) + m_lastPrintSettings;

    text += QLatin1Char('\n');
    if (const std::optional<Frame> frame = selectedFrame()) {
        text += QStringLiteral("Frame %1\n").arg(frame->id);
        text += QStringLiteral("  centre  %1 / %2 mm\n")
                    .arg(frame->cx, 0, 'f', 3)
                    .arg(frame->cy, 0, 'f', 3);
        text += QStringLiteral("  size    %1 x %2 mm\n")
                    .arg(frame->width, 0, 'f', 3)
                    .arg(frame->height, 0, 'f', 3);
        text += QStringLiteral("  angle   %1 deg\n").arg(frame->angleDeg, 0, 'f', 2);
        text +=
            QStringLiteral("  fit     %1  zoom %2\n")
                .arg(frame->fit == FitMode::Full ? QStringLiteral("full") : QStringLiteral("fill"))
                .arg(frame->zoom, 0, 'f', 3);
        text += QStringLiteral("  crop    %1 / %2\n")
                    .arg(frame->cropCenter.x(), 0, 'f', 4)
                    .arg(frame->cropCenter.y(), 0, 'f', 4);
        if (const auto source = m_store.cached(frame->sourcePath)) {
            const QSize pixels = source->size();
            text += QStringLiteral("  effective ppi  %1\n")
                        .arg(LayoutEngine::effectivePpi(*frame, pixels), 0, 'f', 1);
            text += QStringLiteral("  source pixels  %1 x %2\n")
                        .arg(pixels.width())
                        .arg(pixels.height());
            text +=
                QStringLiteral("  sha256  %1\n").arg(QString::fromLatin1(source->sha256.toHex()));
            text +=
                QStringLiteral("  embedded icc  %1  valid  %2  displayP3  %3\n")
                    .arg(source->hasEmbeddedProfile ? QStringLiteral("yes") : QStringLiteral("no"))
                    .arg(source->profileValid ? QStringLiteral("yes") : QStringLiteral("no"))
                    .arg(source->displayP3 ? QStringLiteral("yes") : QStringLiteral("no"));
            text += QStringLiteral("  srgb fallback  %1  sdr  %2\n")
                        .arg(source->srgbFallback ? QStringLiteral("yes") : QStringLiteral("no"))
                        .arg(source->sdrAssumed ? QStringLiteral("yes") : QStringLiteral("no"));
        } else {
            text += QStringLiteral("  source pixels  unavailable\n");
        }
    } else {
        text += QStringLiteral("No frame selected.\n");
    }

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("diagnosticsDialog"));
    dialog.setWindowTitle(QCoreApplication::translate("Printypo", "Diagnostics"));
    dialog.resize(680, 430);
    auto *layout = new QVBoxLayout(&dialog);
    // Mark the editor before it inherits the dialog stylesheet.
    auto *edit = new QPlainTextEdit;
    edit->setObjectName(QStringLiteral("diagnosticsOutput"));
    edit->setProperty("compactScrollBars", true);
    layout->addWidget(edit);
    edit->setAccessibleName(dialog.windowTitle());
    edit->setReadOnly(true);
    edit->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    edit->setPlainText(text);
    new DiagnosticsHighlighter(edit->document(), themeColors());

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *copy = buttons->addButton(QCoreApplication::translate("Printypo", "Copy"),
                                    QDialogButtonBox::ActionRole);
    auto *close = buttons->button(QDialogButtonBox::Close);
    close->setText(QCoreApplication::translate("Printypo", "Close"));
    connect(copy, &QPushButton::clicked, edit,
            [edit] { QApplication::clipboard()->setText(edit->toPlainText()); });
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    if (canCheckConnection) {
        auto *watcher = new QFutureWatcher<PrinterConnection>(&dialog);
        const int connectionEnd = connectionPosition + static_cast<int>(checking.size());
        connect(watcher, &QFutureWatcherBase::finished, edit,
                [edit, watcher, connectionPosition, connectionEnd] {
                    QTextCursor cursor(edit->document());
                    cursor.setPosition(connectionPosition);
                    cursor.setPosition(connectionEnd, QTextCursor::KeepAnchor);
                    cursor.insertText(printerConnectionText(watcher->result()));
                });
        watcher->setFuture(
            QtConcurrent::run([queue] { return PrinterCatalog::checkConnection(queue); }));
    }
    dialog.exec();
}

void MainWindow::toggleAutoTone(bool enabled)
{
    if (m_syncing)
        return;
    const std::optional<Frame> frame = selectedFrame();
    if (!frame)
        return;
    Frame updated = *frame;
    updated.autoTone = enabled;
    if (enabled) {
        const Result<SourceImage> source = m_store.load(frame->sourcePath, ImportPolicy{});
        if (!source) {
            syncFrameControls();
            showProblem(source.error().message);
            return;
        }
        const QImage sample = ColorPipeline::toLinear(source.value(), ColorRecipe{}, 1000);
        updated.tone = ToneEngine::suggest(sample);
    }
    m_controller.apply(FrameChange{updated.id, updated});
}

void MainWindow::brightnessChanged(int value)
{
    if (m_syncing)
        return;
    const std::optional<Frame> frame = selectedFrame();
    if (!frame)
        return;
    Frame updated = *frame;
    updated.brightness = sliderToBrightnessEv(value);
    m_controller.apply(FrameChange{updated.id, updated});
}

void MainWindow::syncImageRotationControls(const Frame &frame)
{
    const bool wasSyncing = m_syncing;
    m_syncing = true;
    const int degrees = int(std::lround(
        std::clamp(frame.imageRotationDeg, kMinImageRotationDeg, kMaxImageRotationDeg)));
    if (m_imageRotationSlider && !m_imageRotationSlider->isSliderDown())
        m_imageRotationSlider->setValue(degrees);
    if (m_imageRotationValue)
        m_imageRotationValue->setText(QStringLiteral("%1°").arg(degrees));
    m_syncing = wasSyncing;
}

void MainWindow::imageRotationChanged(int degrees)
{
    if (m_syncing)
        return;
    // A wheel burst that has not settled yet becomes its own edit first, so
    // the undo stack keeps one step per gesture.
    if (m_pageView)
        m_pageView->flushWheelBurst();
    const std::optional<Frame> frame = selectedFrame();
    if (!frame)
        return;
    const QSize pixels =
        m_previewImages.contains(frame->id) ? m_previewImages.value(frame->id).size() : QSize();
    const Frame updated = PhotoItem::rotateImageTo(*frame, degrees, pixels);
    if (updated != *frame)
        m_controller.apply(FrameChange{updated.id, updated});
    syncImageRotationControls(updated);
}

void MainWindow::rotateImageBy(double degrees)
{
    if (m_syncing)
        return;
    // A wheel burst that has not settled yet becomes its own edit first, so
    // the undo stack keeps one step per gesture.
    if (m_pageView)
        m_pageView->flushWheelBurst();
    const std::optional<Frame> frame = selectedFrame();
    if (!frame)
        return;
    const QSize pixels =
        m_previewImages.contains(frame->id) ? m_previewImages.value(frame->id).size() : QSize();
    const Frame updated = PhotoItem::rotateImageBy(*frame, degrees, pixels);
    if (updated != *frame)
        m_controller.apply(FrameChange{updated.id, updated});
    syncImageRotationControls(updated);
}

void MainWindow::resetImageInsideFrame()
{
    if (m_syncing)
        return;
    // A wheel burst that has not settled yet becomes its own edit first, so
    // the undo stack keeps one step per gesture.
    if (m_pageView)
        m_pageView->flushWheelBurst();
    const std::optional<Frame> frame = selectedFrame();
    if (!frame)
        return;
    const Frame updated = PhotoItem::resetInsideFrame(*frame);
    if (updated != *frame)
        m_controller.apply(FrameChange{updated.id, updated});
    syncImageRotationControls(updated);
}

void MainWindow::replaceFrameInSlot()
{
    if (m_syncing)
        return;
    // A wheel burst that has not settled yet becomes its own edit first, so
    // the undo stack keeps one step per gesture.
    if (m_pageView)
        m_pageView->flushWheelBurst();
    const std::optional<Frame> frame = selectedFrame();
    if (!frame || frame->slotId.isEmpty())
        return;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const Page &page = document.pages.at(document.currentPage);
    const Slot *slot = SlotGeometry::slotById(page, frame->slotId);
    if (!slot)
        return;
    Frame updated = *frame;
    SlotGeometry::initialiseFrameInSlot(page, *slot, updated);
    updated.autoPlaced = false;
    if (updated != *frame)
        m_controller.apply(FrameChange{updated.id, updated});
}

void MainWindow::showOriginalPressed(bool pressed)
{
    m_showOriginal = pressed;
    if (pressed) {
        if (const std::optional<Frame> frame = selectedFrame()) {
            if (!m_originalPreviews.contains(sourceKeyFor(*frame)))
                startOriginalPreview(*frame);
        }
    }
    // A cached untouched layer swaps instantly. When it is not ready yet, the
    // current image stays and the busy overlay explains the wait; the worker
    // installs the original as soon as it exists.
    m_pageView->setPageImages(displayedPageImages());
}

bool MainWindow::projectBorderlessConsistent(const DocumentSnapshot &document) const
{
    if (document.pages.isEmpty())
        return true;
    const bool first = wantBorderless(document.pages.first());
    for (const Page &page : document.pages) {
        if (wantBorderless(page) != first)
            return false;
    }
    return true;
}

bool MainWindow::projectPrintGeometryConsistent(const DocumentSnapshot &document) const
{
    if (document.pages.isEmpty())
        return true;
    const Page &first = document.pages.first();
    for (const Page &page : document.pages) {
        if (page.paper != first.paper || page.landscape != first.landscape)
            return false;
    }
    return true;
}

PrintSelection MainWindow::printSelection(const DocumentSnapshot &document) const
{
    const Page &page = document.pages.at(document.currentPage);
    PrintSelection selection;
    selection.queueName = m_printerCombo->currentData().toString();
    selection.paper = page.paper;
    selection.mediaTypeOption = m_mediaTypeCombo->currentData().toString();
    selection.landscape = page.landscape;
    selection.borderless = wantBorderless(page);
    selection.fineQuality = document.fineQuality;
    selection.draftQuality = document.draftQuality;
    selection.color = !document.recipe.grayscale;
    return selection;
}

void MainWindow::printNow()
{
    if (m_printInProgress)
        return;
    finishPendingEdits();
    const DocumentSnapshot document = m_controller.document();
    const auto reportFailure = [this, &document](const QString &message) {
        m_lastPrintSettings = printSettingsReport(document);
        m_lastPrintResult = message;
        showProblem(message);
    };
    if (!projectPrintGeometryConsistent(document)) {
        reportFailure(QCoreApplication::translate(
            "Printypo", "The pages use different paper or orientation. Make them the same."));
        return;
    }
    if (!projectBorderlessConsistent(document)) {
        reportFailure(QCoreApplication::translate(
            "Printypo", "The pages differ in borderless printing. Make them the same."));
        return;
    }
    if (m_queue.isEmpty()) {
        reportFailure(QCoreApplication::translate("Printypo", "Choose a printer."));
        return;
    }
    if (document.pages.isEmpty())
        return;
    PrintSelection selection = printSelection(document);
    const PrinterCapabilities *capabilities = printerByQueue(selection.queueName);
    if (!capabilities) {
        reportFailure(QCoreApplication::translate("Printypo", "Printer unavailable."));
        return;
    }
    selection.copies = m_copiesSpin->value();
    const auto ticket = PrinterAdapter::resolve(*capabilities, selection);
    if (!ticket) {
        reportFailure(ticket.error().message);
        return;
    }

    const QList<int> clipped = pagesOutsidePrintableArea(document, ticket->geometry);
    if (!clipped.isEmpty()) {
        QStringList numbers;
        for (int page : clipped)
            numbers.append(QString::number(page));
        const QString warning =
            QCoreApplication::translate(
                "Printypo", "The printer may cut off content on these pages: %1. Print anyway?")
                .arg(numbers.join(QStringLiteral(", ")));
        if (askQuestion(this, QCoreApplication::translate("Printypo", "Print"),
                        printerMargins(ticket->geometry) + QStringLiteral("\n\n") + warning,
                        QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
    }
    if (!confirmCutGuides(document))
        return;
    submitPrint(document, ticket.value());
}

void MainWindow::submitPrint(const DocumentSnapshot &document, const PrintTicket &ticket)
{
    if (m_printInProgress) {
        showProblem(QCoreApplication::translate("Printypo", "A print is already in progress."));
        return;
    }
    m_lastPrintSettings = printSettingsReport(document);
    m_lastPrintSettings += QStringLiteral("  driver  %1\n  paper option  %2\n  IPP quality  %3\n")
                               .arg(ticket.driverIdentity, ticket.pageSizeOption)
                               .arg(ticket.ippPrintQuality);
    if (ticket.geometry.imageableKnown)
        m_lastPrintSettings += QStringLiteral("  %1\n").arg(printerMargins(ticket.geometry));
    if (!ticket.mediaCollection.isEmpty())
        m_lastPrintSettings += QStringLiteral("  media-col  %1\n").arg(ticket.mediaCollection);
    if (ticket.printResolutionDpi > 0)
        m_lastPrintSettings += QStringLiteral("  printer dpi  %1\n").arg(ticket.printResolutionDpi);
    if (!ticket.mediaTypeOption.isEmpty())
        m_lastPrintSettings += QStringLiteral("  media option  %1\n").arg(ticket.mediaTypeOption);
    if (ticket.driverIdentity != QLatin1String("ipp") && !ticket.qualityOption.isEmpty())
        m_lastPrintSettings += QStringLiteral("  driver quality  %1\n").arg(ticket.qualityOption);
    m_lastPrintResult = QCoreApplication::translate("Printypo", "Waiting to print.");
    m_printInProgress = true;
    m_printButton->setEnabled(false);
    statusBar()->showMessage(m_lastPrintResult);

    m_printWatcher = new QFutureWatcher<Result<JobResult>>(this);
    auto *watcher = m_printWatcher;
    connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher] {
        const auto result = watcher->result();
        m_printInProgress = false;
        m_printButton->setEnabled(true);
        if (!result) {
            m_lastPrintResult =
                QStringLiteral("%1 (%2)").arg(result.error().message, result.error().code);
            showProblem(result.error().message);
        } else {
            m_lastPrintResult = result.value().message;
            const bool uncertain = result.value().status == SubmitStatus::Uncertain;
            statusBar()->showMessage(result.value().message, uncertain ? 0 : 15000);
        }
        m_printWatcher = nullptr;
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run(
        [this, document, ticket] { return m_jobController->start(document, ticket); }));
}

void MainWindow::updatePrintButton()
{
    if (!m_printButton)
        return;
    const int pages = m_controller.pageCount();
    m_printButton->setText(
        pages > 1 ? QCoreApplication::translate("Printypo", "Print %n page", nullptr, pages)
                  : QCoreApplication::translate("Printypo", "Print"));
}

Result<void> MainWindow::applySheetEdit(const ApplyLayoutEdit &edit)
{
    return m_controller.apply(edit);
}

void MainWindow::openBatchCopies()
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const std::optional<Frame> source = selectedFrame();
    if (!source) {
        showProblem(QCoreApplication::translate("Printypo", "Select a photo to duplicate."));
        return;
    }

    // A photo the preview pass could not decode must not produce blank
    // copies: the dialog disables Create and says why.
    const bool sourceReadable = !m_unavailableFrames.contains(source->id);
    SheetToolsDialog dialog(SheetToolsDialog::Mode::Batch, document, document.currentPage, source,
                            m_previewImages, sourceReadable, this);
    if (dialog.exec() != QDialog::Accepted || !dialog.hasEdit())
        return;

    // Replacing the page's photographs is destructive in one step even though it
    // is undoable, so the count is named before anything changes. New pages
    // leave the current one alone and need no question.
    if (dialog.replacesCurrentPage()) {
        const int frames = int(document.pages.at(document.currentPage).frames.size());
        if (frames > 0) {
            const auto answer =
                askQuestion(this, QCoreApplication::translate("Printypo", "Replace photos"),
                            QCoreApplication::translate("Printypo",
                                                        "There is %n photo on the page. The copies "
                                                        "will take its place. One step, undoable.",
                                                        nullptr, frames),
                            QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (answer != QMessageBox::Yes)
                return;
        }
    }

    const auto applied = applySheetEdit(dialog.edit());
    if (!applied) {
        showProblem(applied.error().message);
        return;
    }
    dialog.rememberChoices();
    // The source frame is gone after a replacement, so the selection would fall
    // back to nothing. The first copy is what the next action should act on.
    const DocumentSnapshot after = m_controller.document();
    if (!after.pages.isEmpty()) {
        const Page &page = after.pages.at(after.currentPage);
        if (!page.frames.isEmpty())
            selectFrame(page.frames.first().id, false);
    }
}

void MainWindow::openAlignPhotos()
{
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty() || previewPending())
        return;
    const Page &page = document.pages.at(document.currentPage);
    // After cancelling a preview, Arrange needs a new pass for photos whose size is unknown.
    const bool needsPreview =
        std::any_of(page.frames.cbegin(), page.frames.cend(), [this](const Frame &frame) {
            return !frame.sourcePath.isEmpty() && !m_previewImages.contains(frame.id) &&
                   !m_unavailableFrames.contains(frame.id);
        });
    if (needsPreview) {
        rebuildPreviewImages();
        return;
    }
    SheetToolsDialog dialog(SheetToolsDialog::Mode::Align, document, document.currentPage,
                            std::nullopt, m_previewImages, true, this);
    if (dialog.exec() != QDialog::Accepted || !dialog.hasEdit())
        return;
    const auto applied = applySheetEdit(dialog.edit());
    if (!applied) {
        showProblem(applied.error().message);
        return;
    }
    dialog.rememberChoices();
}

void MainWindow::guidesChanged(int index)
{
    if (m_syncing || index < 0)
        return;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const CutGuides guides = static_cast<CutGuides>(m_guidesCombo->itemData(index).toInt());
    if (document.pages.at(document.currentPage).cutGuides == guides)
        return;

    ApplyLayoutEdit edit;
    PageLayout change;
    change.pageIndex = document.currentPage;
    change.cutGuides = guides;
    edit.pages.append(change);
    edit.selectPage = document.currentPage;
    edit.actionText = QCoreApplication::translate("Printypo", "Cut guides");
    const auto applied = applySheetEdit(edit);
    if (!applied) {
        showProblem(applied.error().message);
        syncPageTools();
    }
}

void MainWindow::borderlessChanged(int index)
{
    if (m_syncing || index < 0)
        return;
    const DocumentSnapshot document = m_controller.document();
    if (document.pages.isEmpty())
        return;
    const BorderlessOverride choice =
        static_cast<BorderlessOverride>(m_borderlessCombo->itemData(index).toInt());
    const Page &page = document.pages.at(document.currentPage);
    if (page.borderlessOverride == choice)
        return;

    flushSlotStyle();
    const auto applied = m_controller.apply(SetBorderlessEdit{page.id, choice});
    if (!applied) {
        showProblem(applied.error().message);
        syncPageTools();
    }
}

bool MainWindow::confirmCutGuides() { return confirmCutGuides(m_controller.document()); }
bool MainWindow::confirmCutGuides(const DocumentSnapshot &document)
{
    return confirmCutGuides(document, pagesPrintingCutGuides(document));
}

bool MainWindow::confirmCutGuides(const DocumentSnapshot &document, const QList<int> &pageNumbers)
{
    if (!requiresCutGuideConfirmation(document) || pageNumbers.isEmpty())
        return true;
    QStringList numbers;
    for (const int page : pageNumbers)
        numbers << QString::number(page);
    const auto answer =
        askQuestion(this, QCoreApplication::translate("Printypo", "Cut guides on the print"),
                    QCoreApplication::translate(
                        "Printypo", "Cut guides will be printed on these pages: %1. Continue?")
                        .arg(numbers.join(QStringLiteral(", "))),
                    QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    return answer == QMessageBox::Yes;
}

void MainWindow::updateCutOffWarning()
{
    if (!m_overflowLabel)
        return;
    const DocumentSnapshot document = m_controller.document();
    const Page *page =
        document.pages.isEmpty() ? nullptr : &document.pages.at(document.currentPage);
    const bool cutOff = page && pageCutsOffPhoto(*page);
    const bool canFit = page && !page->hasLayout();
    m_overflowLabel->setVisible(cutOff);
    m_fitPageButton->setVisible(cutOff && canFit);
    m_fitPageButton->setEnabled(canFit);
}

bool MainWindow::event(QEvent *event)
{
    const bool handled = QMainWindow::event(event);
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
    if (event->type() == QEvent::ApplicationPaletteChange &&
        qEnvironmentVariableIsEmpty("PRINTYPO_THEME")) {
        applyTheme();
    }
#endif
    return handled;
}

void MainWindow::applyTheme()
{
    const ThemeColors colors = themeColors();
#if QT_VERSION < QT_VERSION_CHECK(6, 5, 0)
    // Leave the application palette available for updates from the system.
    if (qEnvironmentVariableIsEmpty("PRINTYPO_THEME"))
        setPalette(themePalette(colors));
    else if (qApp)
        qApp->setPalette(themePalette(colors));
#else
    if (qApp)
        qApp->setPalette(themePalette(colors));
#endif
    setStyleSheet(themedStyleSheet(colors));
    for (QAction *action : menuBar()->findChildren<QAction *>()) {
        const QString name = action->property("menuIcon").toString();
        if (!name.isEmpty())
            action->setIcon(menuIcon(name, colors.accent));
    }
    if (m_undoAction)
        m_undoAction->setIcon(menuIcon(QStringLiteral("undo"), colors.accent));
    if (m_redoAction)
        m_redoAction->setIcon(menuIcon(QStringLiteral("redo"), colors.accent));
    if (m_pageView)
        m_pageView->setThemeColors(colors.canvas, colors.pageBorder, colors.shadow);
}

void MainWindow::updateTitle()
{
    QString title = QFileInfo(m_projectPath).completeBaseName();
    if (title.isEmpty()) {
        title = m_dirty ? QCoreApplication::translate("Printypo", "Untitled")
                        : QStringLiteral("Printypo");
    }
    if (m_dirty)
        title += QStringLiteral(" *");
    setWindowTitle(title);
}

QString MainWindow::suggestedFileBaseName(const DocumentSnapshot &document) const
{
    QString projectName = QFileInfo(m_projectPath).completeBaseName();
    if (!projectName.isEmpty())
        return projectName;
    for (const Page &page : document.pages) {
        for (const Frame &frame : page.frames) {
            const QString name = QFileInfo(frame.sourcePath).completeBaseName();
            if (!name.isEmpty())
                return name;
        }
        for (const PhotoSource &source : page.unusedPhotos) {
            const QString name = QFileInfo(source.path).completeBaseName();
            if (!name.isEmpty())
                return name;
        }
    }
    return QCoreApplication::translate("Printypo", "Untitled");
}

void MainWindow::finishPendingEdits()
{
    // Ctrl+S can run before the active field loses focus.
    for (auto *spin : {m_widthSpin, m_heightSpin, m_angleSpin}) {
        if (!spin->hasFocus())
            continue;
        spin->interpretText();
        applySizeFromControls();
        break;
    }
    flushSlotStyle();
    m_pageView->flushWheelBurst();
}

void MainWindow::saveProject()
{
    if (m_projectPath.isEmpty())
        saveProjectAs();
    else
        saveProjectTo(m_projectPath);
}

void MainWindow::saveProjectTo(const QString &path)
{
    finishPendingEdits();
    syncProjectPrintOptions();
    ProjectStore store;
    const auto saved = store.save(path, m_controller.document(), SaveMode::Normal);
    if (!saved) {
        showProblem(saved.error().message);
        return;
    }
    m_projectPath = path;
    m_dirty = false;
    if (const auto cleared = m_recovery.clear(); !cleared) {
        // The project is saved, but the recovery copy could not be removed, so
        // it may be offered again on the next start. That failure is the one
        // the user has to see: the success message would overwrite it on the
        // status bar before it could be read.
        showProblem(cleared.error().message);
        updateTitle();
        return;
    }
    updateTitle();
    statusBar()->showMessage(QCoreApplication::translate("Printypo", "Project saved."), 4000);
}

void MainWindow::saveProjectAs()
{
    const QString title = QCoreApplication::translate("Printypo", "Save project");
    QString path = QFileDialog::getSaveFileName(
        this, title, suggestedFileBaseName(m_controller.document()) + QStringLiteral(".ppj"),
        QCoreApplication::translate("Printypo", "Printypo project (*.ppj)"));
    if (path.isEmpty())
        return;
    const bool needsExtension = !path.endsWith(QStringLiteral(".ppj"), Qt::CaseInsensitive);
    if (needsExtension)
        path += QStringLiteral(".ppj");

    // The dialog checks for an existing file before we add .ppj.
    const QFileInfo target(path);
    if (needsExtension && target.isFile()) {
        const QString question =
            QCoreApplication::translate("Printypo", "Replace \"%1\"?").arg(target.fileName());
        QMessageBox prompt(QMessageBox::NoIcon, title, question, QMessageBox::Yes | QMessageBox::No,
                           this);
        prompt.setTextFormat(Qt::PlainText);
        prompt.setDefaultButton(QMessageBox::No);
        if (prompt.exec() != QMessageBox::Yes)
            return;
    }
    saveProjectTo(path);
}

void MainWindow::savePortableCopy()
{
    finishPendingEdits();
    QString path = QFileDialog::getSaveFileName(
        this, QCoreApplication::translate("Printypo", "Portable copy"),
        suggestedFileBaseName(m_controller.document()) + QStringLiteral("-portable.ppj"),
        QCoreApplication::translate("Printypo", "Printypo project (*.ppj)"));
    if (path.isEmpty())
        return;
    if (!path.endsWith(QStringLiteral(".ppj"), Qt::CaseInsensitive))
        path += QStringLiteral(".ppj");
    ProjectStore store;
    const auto saved = store.save(path, projectForSave(), SaveMode::Portable);
    if (!saved) {
        showProblem(saved.error().message);
        return;
    }
    statusBar()->showMessage(QCoreApplication::translate("Printypo", "Portable copy ready."), 5000);
}

bool MainWindow::canReplaceProject(const QString &question)
{
    finishPendingEdits();
    if (!m_dirty)
        return true;
    const auto answer = askQuestion(this, QStringLiteral("Printypo"), question,
                                    QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel,
                                    QMessageBox::Cancel);
    if (answer == QMessageBox::Save) {
        saveProject();
        return !m_dirty;
    }
    return answer == QMessageBox::Discard;
}

void MainWindow::openProject()
{
    if (!canReplaceProject(QCoreApplication::translate(
            "Printypo", "The current work is not saved. Open the other one?")))
        return;
    const QString path = QFileDialog::getOpenFileName(
        this, QCoreApplication::translate("Printypo", "Open project"), QString(),
        QCoreApplication::translate("Printypo", "Printypo project (*.ppj)"));
    if (path.isEmpty())
        return;
    ProjectStore store;
    const auto loaded = store.load(path);
    if (!loaded) {
        showProblem(loaded.error().message);
        return;
    }
    m_projectPath = path;
    applyLoadedProject(loaded.value());
}

void MainWindow::applyLoadedProject(const LoadedProject &loaded, bool recovery)
{
    m_pageView->clearSelection();
    const DocumentSnapshot &document = loaded.document;
    if (document.printOptions) {
        const auto &options = *document.printOptions;
        m_queue = options.queueName;
        m_mediaByQueue.insert(m_queue, options.mediaType);
        m_autoOrientation = options.automaticOrientation;
        const QSignalBlocker blocker(m_copiesSpin);
        m_copiesSpin->setValue(options.copies);
    }
    m_controller.setDocument(document);
    if (document.printOptions && !m_printers.isEmpty())
        applyDiscoveredPrinters(m_printers);
    m_sourceIssues = loaded.issues;
    m_recoveryEnabled = !qEnvironmentVariableIsSet("PRINTYPO_NO_RECOVERY");
    if (recovery) {
        m_projectPath.clear();
        m_dirty = true;
        m_checkpointTimer->start();
    } else {
        m_dirty = false;
        if (const auto cleared = m_recovery.clear(); !cleared)
            showProblem(cleared.error().message);
    }
    updateTitle();
    promptMissingSources();
}

void MainWindow::promptMissingSources()
{
    // Source issues were computed while loading; re-read them from a fresh load
    // would lose the current document, so the frames themselves are checked.
    DocumentSnapshot document = m_controller.document();
    for (int p = 0; p < document.pages.size(); ++p) {
        for (int f = 0; f < document.pages.at(p).frames.size(); ++f) {
            const Frame frame = document.pages.at(p).frames.at(f);
            if (frame.sourcePath.isEmpty())
                continue;
            const bool exists = QFileInfo::exists(frame.sourcePath);
            const QByteArray current = exists ? fileSha256(frame.sourcePath) : QByteArray();
            const bool changed =
                exists && !frame.sourceSha256.isEmpty() && current != frame.sourceSha256;
            if (exists && !changed)
                continue;

            QMessageBox box(this);
            box.setWindowTitle(QStringLiteral("Printypo"));
            box.setText(
                exists ? QCoreApplication::translate(
                             "Printypo",
                             "This photo has changed. Add it again if you want to print it.")
                       : QCoreApplication::translate("Printypo", "We cannot find this photo."));
            QPushButton *find = box.addButton(
                QCoreApplication::translate("Printypo", "Find the photo"), QMessageBox::ActionRole);
            box.addButton(QCoreApplication::translate("Printypo", "Skip"), QMessageBox::RejectRole);
            box.exec();
            if (box.clickedButton() != find)
                continue;

            const QString replacement = QFileDialog::getOpenFileName(
                this, QCoreApplication::translate("Printypo", "Find the photo"),
                QFileInfo(frame.sourcePath).absolutePath(),
                QCoreApplication::translate("Printypo",
                                            "Photos (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)"));
            if (replacement.isEmpty())
                continue;
            const auto loaded = m_store.load(replacement, ImportPolicy{});
            if (!loaded) {
                showProblem(loaded.error().message);
                continue;
            }
            QList<Frame> frames = document.pages.at(p).frames;
            frames[f].sourcePath = loaded.value().path;
            frames[f].sourceSha256 = loaded.value().sha256;
            m_controller.apply(SetFramesEdit{p, frames});
            document = m_controller.document();
        }
    }

    // A blocked project-relative source has no path the frame can point at, so
    // the loop above never sees it. Offer the same relink dialog starting next
    // to the cleaned stored path, which is only used as a directory hint.
    const QList<SourceIssue> issues = m_sourceIssues;
    for (const SourceIssue &issue : issues) {
        if (!issue.blocked || issue.refusedPath.isEmpty())
            continue;
        int pageIndex = -1;
        const Frame *frame = findFrame(document, issue.frameId, &pageIndex);
        if (!frame || !frame->sourcePath.isEmpty() || pageIndex < 0)
            continue;

        QMessageBox box(this);
        box.setWindowTitle(QStringLiteral("Printypo"));
        box.setText(QCoreApplication::translate("Printypo", "We cannot find this photo."));
        QPushButton *find = box.addButton(QCoreApplication::translate("Printypo", "Find the photo"),
                                          QMessageBox::ActionRole);
        box.addButton(QCoreApplication::translate("Printypo", "Skip"), QMessageBox::RejectRole);
        box.exec();
        if (box.clickedButton() != find)
            continue;

        const QString replacement = QFileDialog::getOpenFileName(
            this, QCoreApplication::translate("Printypo", "Find the photo"),
            QFileInfo(issue.refusedPath).absolutePath(),
            QCoreApplication::translate("Printypo",
                                        "Photos (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)"));
        if (replacement.isEmpty())
            continue;
        const auto loaded = m_store.load(replacement, ImportPolicy{});
        if (!loaded) {
            showProblem(loaded.error().message);
            continue;
        }
        QList<Frame> frames = document.pages.at(pageIndex).frames;
        int frameIndex = -1;
        for (int i = 0; i < frames.size(); ++i) {
            if (frames.at(i).id == issue.frameId) {
                frameIndex = i;
                break;
            }
        }
        if (frameIndex < 0)
            continue;
        frames[frameIndex].sourcePath = loaded.value().path;
        frames[frameIndex].sourceSha256 = loaded.value().sha256;
        m_controller.apply(SetFramesEdit{pageIndex, frames});
        document = m_controller.document();
    }
}

void MainWindow::checkpointNow()
{
    if (!m_recoveryEnabled || !m_dirty)
        return;
    const auto saved = m_recovery.checkpoint(projectForSave());
    Q_UNUSED(saved)
}

DocumentSnapshot MainWindow::projectForSave() const
{
    DocumentSnapshot project = m_controller.document();
    project.printOptions = currentPrintOptions();
    return project;
}

ProjectPrintOptions MainWindow::currentPrintOptions() const
{
    return {m_queue, m_mediaByQueue.value(m_queue).toString(), m_copiesSpin->value(),
            m_autoOrientation};
}

void MainWindow::syncProjectPrintOptions()
{
    m_controller.apply(SetProjectPrintOptionsEdit{currentPrintOptions()});
}

void MainWindow::markProjectDirty()
{
    m_dirty = true;
    updateTitle();
    if (m_checkpointTimer)
        m_checkpointTimer->start();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    finishPendingEdits();
    if (!m_dirty) {
        event->accept();
        return;
    }
    const auto answer = askQuestion(
        this, QStringLiteral("Printypo"),
        QCoreApplication::translate("Printypo", "Save the work before quitting?"),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel) {
        event->ignore();
        return;
    }
    if (answer == QMessageBox::Save) {
        saveProject();
        if (m_dirty) {
            event->ignore();
            return;
        }
    } else if (const auto cleared = m_recovery.clear(); !cleared) {
        qWarning() << "recovery cleanup failed:" << cleared.error().message;
    }
    event->accept();
}

void MainWindow::showProblem(const QString &message) { statusBar()->showMessage(message, 8000); }

} // namespace pp
