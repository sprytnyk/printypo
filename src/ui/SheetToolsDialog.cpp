#include "SheetToolsDialog.h"
#include "AppSettings.h"
#include "ColorPipeline.h"
#include "PageRenderer.h"
#include "PhotoItem.h"

#include <QAccessible>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QScrollArea>
#include <QSettings>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace pp {

namespace {

const QColor copySizeInk(0x3f, 0x73, 0xea);
const QColor copyGapInk(0xbb, 0x6b, 0x11);
const QColor copyMarginShade(0xef, 0xe7, 0xf8);
const QColor copyMarginInk(0x92, 0x64, 0xbb);
const QColor cutGuideInk(0x7f, 0x7f, 0x7f);

QString uiText(const char *text, int count = -1)
{
    return QCoreApplication::translate("Printypo", text, nullptr, count < 0 ? -1 : count);
}

/// One decimal, no trailing ".0": a margin of 3.5 mm reads "3.5", a cell of
/// 90.0 mm reads "90".
QString mmText(double value)
{
    // Locale-aware: a Hungarian interface writes 13,5 mm and an English one
    // 13.5 mm. The trailing zero group is removed in the same locale.
    QString text = QLocale().toString(value, 'f', 1);
    const QString zero = QStringLiteral("0");
    if (text.endsWith(QLocale().decimalPoint() + zero))
        text.chop(2);
    return text;
}

double clampSetting(double value, double fallback, double low, double high)
{
    if (!std::isfinite(value))
        return fallback;
    return std::clamp(value, low, high);
}

bool settingsEnabled() { return !qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS"); }

/// The default align margin is the collage rule: 5 % of the short side, kept
/// between 4 and 10 mm, so "auto align" and a template agree about a sane
/// margin.
double defaultAlignMargin(const SheetLayout::Sheet &sheet)
{
    if (!sheet.isValid())
        return 10.0;
    return std::clamp(0.05 * std::min(sheet.width, sheet.height), 4.0, 10.0);
}

void paintMeasure(QPainter &painter, QPointF start, QPointF end, QPointF tickOffset)
{
    painter.drawLine(start, end);
    painter.drawLine(start - tickOffset, start + tickOffset);
    if (QLineF(start, end).length() >= 1.0)
        painter.drawLine(end - tickOffset, end + tickOffset);
}

QString legendEntry(const QColor &colour, const QString &label, const QString &value)
{
    return QStringLiteral("<span style=\"color: %1\">&#9632;</span>&nbsp;%2&nbsp;"
                          "<b>%3</b>")
        .arg(colour.name(), label.toHtmlEscaped(), value.toHtmlEscaped());
}

} // namespace

SheetPreview::SheetPreview(QWidget *parent) : QWidget(parent)
{
    setObjectName(QStringLiteral("sheetPreview"));
    setAttribute(Qt::WA_StyledBackground);
    setAutoFillBackground(true);
    setMinimumWidth(240);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void SheetPreview::setSheetMm(const SheetLayout::Sheet &sheet)
{
    m_sheet = sheet;
    update();
}

void SheetPreview::setCopyLayout(const QList<QRectF> &cells, int columns, double minimumMarginMm)
{
    m_copyCells = cells;
    m_copyColumns = columns;
    m_minimumMarginMm = minimumMarginMm;
    update();
}

void SheetPreview::setFrames(const QList<Frame> &frames, const QList<QImage> &images)
{
    m_frames = frames;
    m_images.clear();
    m_images.reserve(images.size());
    // The canvas preview cache holds linear Rec.2020 layers, which the page
    // painter converts at composition time. A dialog has no composition, so the
    // conversion happens once per distinct image here; otherwise every flat
    // colour and every photograph would show up dark and oversaturated.
    QHash<qint64, QImage> display;
    for (const QImage &image : images) {
        if (image.isNull()) {
            m_images.append(image);
            continue;
        }
        const qint64 key = image.cacheKey();
        if (!display.contains(key)) {
            display.insert(key, image.format() == QImage::Format_RGBA64_Premultiplied
                                    ? ColorPipeline::linearToSrgb(image)
                                    : image);
        }
        m_images.append(display.value(key));
    }
    setAccessibleDescription(description());
    update();
}

void SheetPreview::setGuideState(CutGuides guides)
{
    m_guides = guides;
    update();
}

QString SheetPreview::description() const
{
    return uiText(QT_TRANSLATE_NOOP("Printypo", "Preview")) + QStringLiteral(" · ") +
           QString::number(m_frames.size());
}

void SheetPreview::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    if (!m_sheet.isValid())
        return;

    const QRectF area = QRectF(rect()).adjusted(14.0, 14.0, -14.0, -14.0);
    if (area.width() <= 0.0 || area.height() <= 0.0)
        return;
    const double scale = std::min(area.width() / m_sheet.width, area.height() / m_sheet.height);
    const QSizeF pageSize(m_sheet.width * scale, m_sheet.height * scale);
    const QRectF page(area.center().x() - pageSize.width() / 2.0,
                      area.center().y() - pageSize.height() / 2.0, pageSize.width(),
                      pageSize.height());

    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(page.translated(2.0, 3.0), QColor(0, 0, 0, 28));
    if (m_minimumMarginMm > 0.0) {
        const double inset = m_minimumMarginMm * scale;
        const QRectF usable = page.adjusted(inset, inset, -inset, -inset);
        painter.fillRect(page, copyMarginShade);
        if (usable.isValid()) {
            painter.fillRect(usable, Qt::white);
            painter.setPen(QPen(copyMarginInk, 1.0, Qt::DashLine));
            painter.setBrush(Qt::NoBrush);
            painter.drawRect(usable);
            painter.setPen(QPen(copyMarginInk, 1.5));
            const double y = page.center().y();
            paintMeasure(painter, QPointF(page.left(), y), QPointF(usable.left(), y),
                         QPointF(0.0, 3.0));
        }
    } else {
        painter.fillRect(page, Qt::white);
    }
    painter.setPen(QPen(QColor(0xc7, 0xc7, 0xcc), 1.0));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(page);

    QTransform pageTransform;
    pageTransform.translate(page.left(), page.top());
    pageTransform.scale(scale, scale);

    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    for (int i = 0; i < m_frames.size(); ++i) {
        const Frame &frame = m_frames.at(i);
        const QImage image = m_images.value(i);
        if (!image.isNull()) {
            paintFramePhoto(painter, frame, image, pageTransform);
        } else {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0xe6, 0xe6, 0xea));
            painter.drawPolygon(pageTransform.map(PhotoItem::frameQuadMm(frame)));
        }
    }

    if (m_guides == CutGuides::Print) {
        painter.save();
        QPen pen(cutGuideInk, 1.0);
        pen.setCosmetic(true);
        painter.setPen(pen);
        painter.setBrush(Qt::NoBrush);
        painter.setTransform(pageTransform);
        for (const Frame &frame : m_frames)
            painter.drawPolygon(PhotoItem::frameQuadMm(frame));
        painter.restore();
    }

    if (!m_copyCells.isEmpty())
        paintCopyMeasurements(painter, pageTransform);
}

void SheetPreview::paintCopyMeasurements(QPainter &painter, const QTransform &pageTransform) const
{
    const QRectF first = pageTransform.mapRect(m_copyCells.first());
    constexpr double offset = 6.0;
    const QPointF above(0.0, -offset);
    const QPointF left(-offset, 0.0);
    const QPointF verticalTick(0.0, 3.0);
    const QPointF horizontalTick(3.0, 0.0);

    painter.setPen(QPen(copySizeInk, 1.5));
    paintMeasure(painter, first.topLeft() + above, first.topRight() + above, verticalTick);
    paintMeasure(painter, first.topLeft() + left, first.bottomLeft() + left, horizontalTick);

    painter.setPen(QPen(copyGapInk, 1.5));
    if (m_copyColumns > 1 && m_copyCells.size() > 1) {
        const QRectF nextColumn = pageTransform.mapRect(m_copyCells.at(1));
        const double y = first.center().y();
        paintMeasure(painter, QPointF(first.right(), y), QPointF(nextColumn.left(), y),
                     verticalTick);
    }
    if (m_copyCells.size() > m_copyColumns) {
        const QRectF nextRow = pageTransform.mapRect(m_copyCells.at(m_copyColumns));
        const double x = first.center().x();
        paintMeasure(painter, QPointF(x, first.bottom()), QPointF(x, nextRow.top()),
                     horizontalTick);
    }
}

SheetToolsDialog::SheetToolsDialog(Mode mode, DocumentSnapshot document, int pageIndex,
                                   std::optional<Frame> sourceFrame,
                                   QHash<QString, QImage> previews, bool sourceReadable,
                                   QWidget *parent)
    : QDialog(parent), m_mode(mode), m_document(std::move(document)), m_pageIndex(pageIndex),
      m_source(std::move(sourceFrame)), m_sourceReadable(sourceReadable),
      m_previews(std::move(previews))
{
    setAttribute(Qt::WA_WindowPropagation);
    setObjectName(QStringLiteral("sheetToolsDialog"));
    setWindowTitle(mode == Mode::Batch
                       ? uiText(QT_TRANSLATE_NOOP("Printypo", "Print multiple copies"))
                       : uiText(QT_TRANSLATE_NOOP("Printypo", "Arrange photos")));
    // The settings scroll on their own so the feedback and action stay in view.
    setMinimumSize(760, 560);
    resize(1020, 720);

    auto *outer = new QVBoxLayout(this);
    auto *body = new QHBoxLayout;
    body->setSpacing(16);

    auto *scroll = new QScrollArea(this);
    scroll->setObjectName(QStringLiteral("sheetToolsScroll"));
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto *page = new QWidget(scroll);
    page->setObjectName(QStringLiteral("sheetToolsPanel"));
    auto *form = new QVBoxLayout(page);
    form->setContentsMargins(4, 8, 4, 8);
    scroll->setWidget(page);
    body->addWidget(scroll, 1);

    auto *previewColumn = new QVBoxLayout;
    auto *previewTitle = new QLabel(uiText(QT_TRANSLATE_NOOP("Printypo", "Preview")), this);
    QFont titleFont = previewTitle->font();
    titleFont.setWeight(QFont::DemiBold);
    previewTitle->setFont(titleFont);
    previewColumn->addWidget(previewTitle);
    m_preview = new SheetPreview(this);
    m_preview->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Preview")));
    previewColumn->addWidget(m_preview, 1);
    if (mode == Mode::Batch) {
        m_previewLegend = new QLabel(this);
        m_previewLegend->setObjectName(QStringLiteral("previewLegend"));
        m_previewLegend->setTextFormat(Qt::RichText);
        m_previewLegend->setWordWrap(true);
        previewColumn->addWidget(m_previewLegend);
    }
    m_caption = new QLabel(this);
    m_caption->setObjectName(QStringLiteral("previewCaption"));
    m_caption->setWordWrap(true);
    m_caption->setProperty("secondary", true);
    previewColumn->addWidget(m_caption);

    body->addLayout(previewColumn, 1);
    outer->addLayout(body, 1);
    buildFeedback();

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    m_createButton = buttons->addButton(QString(), QDialogButtonBox::AcceptRole);
    m_createButton->setObjectName(QStringLiteral("sheetCreateButton"));
    m_createButton->setDefault(true);
    buttons->button(QDialogButtonBox::Cancel)
        ->setText(uiText(QT_TRANSLATE_NOOP("Printypo", "Cancel")));
    outer->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_createButton, &QPushButton::clicked, this, &SheetToolsDialog::accept);
    if (mode == Mode::Batch) {
        buildBatchForm(page, form);
        updateBatch();
    } else {
        buildAlignForm(page, form);
        updateAlign();
    }
}

void SheetToolsDialog::buildBatchForm(QWidget *page, QVBoxLayout *v)
{
    auto *intro = new QLabel(
        uiText(QT_TRANSLATE_NOOP("Printypo", "The same photo many times, in a straight grid.")),
        page);
    intro->setWordWrap(true);
    v->addWidget(intro);

    auto *sourceLabel = new QLabel(page);
    sourceLabel->setObjectName(QStringLiteral("batchSourceLabel"));
    sourceLabel->setWordWrap(true);
    if (m_source) {
        const QString name = QFileInfo(m_source->sourcePath).fileName();
        const QFontMetrics metrics(sourceLabel->font());
        sourceLabel->setText(uiText(QT_TRANSLATE_NOOP("Printypo", "Photo: %1"))
                                 .arg(metrics.elidedText(name, Qt::ElideMiddle, 360)));
    } else {
        sourceLabel->setText(uiText(QT_TRANSLATE_NOOP("Printypo", "Select a photo to duplicate.")));
    }
    v->addWidget(sourceLabel);

    auto *placeGroup = new QGroupBox(uiText(QT_TRANSLATE_NOOP("Printypo", "Placement")), page);
    auto *placeLayout = new QVBoxLayout(placeGroup);
    m_batchCurrent =
        new QRadioButton(uiText(QT_TRANSLATE_NOOP("Printypo", "On the current page")), placeGroup);
    m_batchCurrent->setObjectName(QStringLiteral("batchPlaceCurrent"));
    m_batchNew = new QRadioButton(placeGroup);
    m_batchNew->setObjectName(QStringLiteral("batchPlaceNew"));
    m_batchPlaceNote = new QLabel(placeGroup);
    m_batchPlaceNote->setObjectName(QStringLiteral("batchPlaceNote"));
    m_batchPlaceNote->setWordWrap(true);
    m_batchPlaceNote->setProperty("secondary", true);
    placeLayout->addWidget(m_batchCurrent);
    placeLayout->addWidget(m_batchPlaceNote);
    placeLayout->addWidget(m_batchNew);
    v->addWidget(placeGroup);

    auto *sizeGroup = new QGroupBox(uiText(QT_TRANSLATE_NOOP("Printypo", "Size")), page);
    auto *sizeForm = new QFormLayout(sizeGroup);
    m_batchPreset = new QComboBox(sizeGroup);
    m_batchPreset->setObjectName(QStringLiteral("batchPreset"));
    m_batchPreset->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Size")));
    for (const SheetLayout::CopyPreset &preset : SheetLayout::copyPresets()) {
        m_batchPreset->addItem(
            QCoreApplication::translate("Printypo", preset.label.toUtf8().constData()), preset.id);
    }
    m_batchPreset->addItem(uiText(QT_TRANSLATE_NOOP("Printypo", "Custom size")), QString());
    sizeForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Size")), m_batchPreset);

    m_batchWidthCm = new QDoubleSpinBox(sizeGroup);
    m_batchWidthCm->setObjectName(QStringLiteral("batchWidthCm"));
    m_batchWidthCm->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Width")));
    m_batchHeightCm = new QDoubleSpinBox(sizeGroup);
    m_batchHeightCm->setObjectName(QStringLiteral("batchHeightCm"));
    m_batchHeightCm->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Height")));
    for (QDoubleSpinBox *spin : {m_batchWidthCm, m_batchHeightCm}) {
        spin->setRange(SheetLayout::kMinCopyMm / 10.0, SheetLayout::kMaxCopyMm / 10.0);
        spin->setDecimals(1);
        spin->setSingleStep(0.1);
        spin->setSuffix(QStringLiteral(" cm"));
    }
    sizeForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Width")), m_batchWidthCm);
    sizeForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Height")), m_batchHeightCm);
    m_batchSwap = new QPushButton(uiText(QT_TRANSLATE_NOOP("Printypo", "Swap size")), sizeGroup);
    m_batchSwap->setObjectName(QStringLiteral("batchSwap"));
    m_batchSwap->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Swap width and height")));
    sizeForm->addRow(QString(), m_batchSwap);

    auto *sizeNote = new QLabel(
        uiText(QT_TRANSLATE_NOOP(
            "Printypo", "35 × 45 mm is the usual passport photo size. This tool only positions "
                        "the copies; it does not check whether the photo meets the rules.")),
        sizeGroup);
    sizeNote->setWordWrap(true);
    sizeNote->setProperty("secondary", true);
    sizeForm->addRow(sizeNote);
    v->addWidget(sizeGroup);

    auto *layoutGroup = new QGroupBox(uiText(QT_TRANSLATE_NOOP("Printypo", "Layout")), page);
    auto *layoutForm = new QFormLayout(layoutGroup);
    m_batchGutter = new QDoubleSpinBox(layoutGroup);
    m_batchGutter->setObjectName(QStringLiteral("batchGutter"));
    m_batchGutter->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Gap")));
    m_batchGutter->setRange(0.0, SheetLayout::kMaxGutterMm);
    m_batchGutter->setDecimals(1);
    m_batchGutter->setSingleStep(0.5);
    m_batchGutter->setSuffix(QStringLiteral(" mm"));
    layoutForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Gap")), m_batchGutter);

    m_batchMargin = new QDoubleSpinBox(layoutGroup);
    m_batchMargin->setObjectName(QStringLiteral("batchMargin"));
    m_batchMargin->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Minimum margin")));
    m_batchMargin->setRange(SheetLayout::kMinMarginMm, SheetLayout::kMaxMarginMm);
    m_batchMargin->setDecimals(1);
    m_batchMargin->setSingleStep(0.5);
    m_batchMargin->setSuffix(QStringLiteral(" mm"));
    layoutForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Minimum margin")), m_batchMargin);

    auto *marginHint = new QLabel(
        uiText(QT_TRANSLATE_NOOP("Printypo", "The shaded area shows the minimum margin. "
                                             "Centering the copies can leave wider margins.")),
        layoutGroup);
    marginHint->setWordWrap(true);
    marginHint->setProperty("secondary", true);
    layoutForm->addRow(marginHint);

    auto *countRow = new QWidget(layoutGroup);
    auto *countLayout = new QHBoxLayout(countRow);
    countLayout->setContentsMargins(0, 0, 0, 0);
    m_batchCount = new QSpinBox(countRow);
    m_batchCount->setObjectName(QStringLiteral("batchCount"));
    m_batchCount->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Count")));
    m_batchCount->setRange(1, SheetLayout::maxCount());
    m_batchCount->setSuffix(QStringLiteral(" ") + uiText(QT_TRANSLATE_NOOP("Printypo", "pcs")));
    m_batchFill = new QCheckBox(uiText(QT_TRANSLATE_NOOP("Printypo", "As many as fit")), countRow);
    m_batchFill->setObjectName(QStringLiteral("batchFill"));
    countLayout->addWidget(m_batchCount);
    countLayout->addWidget(m_batchFill);
    countLayout->addStretch(1);
    layoutForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Count")), countRow);
    v->addWidget(layoutGroup);

    auto *guideGroup = new QGroupBox(uiText(QT_TRANSLATE_NOOP("Printypo", "Cut guides")), page);
    auto *guideForm = new QFormLayout(guideGroup);
    m_batchGuides = new QComboBox(guideGroup);
    m_batchGuides->setObjectName(QStringLiteral("batchGuides"));
    m_batchGuides->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Cut guides")));
    m_batchGuides->addItem(uiText(QT_TRANSLATE_NOOP("Printypo", "None")), int(CutGuides::None));
    m_batchGuides->addItem(uiText(QT_TRANSLATE_NOOP("Printypo", "Print")), int(CutGuides::Print));
    guideForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Cut guides")), m_batchGuides);
    m_batchGuideHint = new QLabel(guideGroup);
    m_batchGuideHint->setObjectName(QStringLiteral("batchGuideHint"));
    m_batchGuideHint->setWordWrap(true);
    m_batchGuideHint->setProperty("secondary", true);
    guideForm->addRow(m_batchGuideHint);
    v->addWidget(guideGroup);

    v->addStretch(1);

    m_batchGutter->setValue(3.0);
    m_batchMargin->setValue(SheetLayout::kMinMarginMm);
    m_batchFill->setChecked(true);
    const CutGuides guides = m_pageIndex >= 0 && m_pageIndex < m_document.pages.size()
                                 ? m_document.pages.at(m_pageIndex).cutGuides
                                 : CutGuides::None;
    m_batchGuides->setCurrentIndex(m_batchGuides->findData(int(guides)));
    m_batchCurrent->setChecked(true);
    if (const SheetLayout::CopyPreset *preset =
            SheetLayout::findCopyPreset(QStringLiteral("passport"))) {
        m_batchWidthCm->setValue(preset->widthMm / 10.0);
        m_batchHeightCm->setValue(preset->heightMm / 10.0);
    }
    m_batchPreset->setCurrentIndex(0);

    if (settingsEnabled()) {
        QSettings settings = appSettings();
        const QString sizeId =
            settings.value(QStringLiteral("layout/batch/sizeId"), QStringLiteral("passport"))
                .toString();
        const double customW =
            clampSetting(settings.value(QStringLiteral("layout/batch/customWcm"), 3.5).toDouble(),
                         3.5, SheetLayout::kMinCopyMm / 10.0, SheetLayout::kMaxCopyMm / 10.0);
        const double customH =
            clampSetting(settings.value(QStringLiteral("layout/batch/customHcm"), 4.5).toDouble(),
                         4.5, SheetLayout::kMinCopyMm / 10.0, SheetLayout::kMaxCopyMm / 10.0);
        if (const SheetLayout::CopyPreset *saved = SheetLayout::findCopyPreset(sizeId)) {
            m_batchWidthCm->setValue(saved->widthMm / 10.0);
            m_batchHeightCm->setValue(saved->heightMm / 10.0);
            const QList<SheetLayout::CopyPreset> &presets = SheetLayout::copyPresets();
            for (int i = 0; i < presets.size(); ++i) {
                if (presets.at(i).id == saved->id)
                    m_batchPreset->setCurrentIndex(i);
            }
        } else {
            m_batchWidthCm->setValue(customW);
            m_batchHeightCm->setValue(customH);
            m_batchPreset->setCurrentIndex(m_batchPreset->count() - 1);
        }
        m_batchGutter->setValue(
            clampSetting(settings.value(QStringLiteral("layout/batch/gutterMm"), 3.0).toDouble(),
                         3.0, 0.0, SheetLayout::kMaxGutterMm));
        m_batchMargin->setValue(
            clampSetting(settings.value(QStringLiteral("layout/batch/marginMm"), 3.5).toDouble(),
                         3.5, SheetLayout::kMinMarginMm, SheetLayout::kMaxMarginMm));
        m_batchFill->setChecked(settings.value(QStringLiteral("layout/batch/fill"), true).toBool());
        m_batchRequestedCount = std::clamp(
            settings.value(QStringLiteral("layout/batch/count"), m_batchRequestedCount).toInt(), 1,
            SheetLayout::maxCount());
        const QString place =
            settings.value(QStringLiteral("layout/batch/place"), QStringLiteral("current"))
                .toString();
        if (place == QLatin1String("new"))
            m_batchNew->setChecked(true);
    }
    m_batchCount->setValue(m_batchRequestedCount);
    m_batchCount->setEnabled(!m_batchFill->isChecked());

    connect(m_batchPreset, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (const SheetLayout::CopyPreset *chosen =
                SheetLayout::findCopyPreset(m_batchPreset->itemData(index).toString())) {
            const QSignalBlocker blockWidth(m_batchWidthCm);
            const QSignalBlocker blockHeight(m_batchHeightCm);
            m_batchWidthCm->setValue(chosen->widthMm / 10.0);
            m_batchHeightCm->setValue(chosen->heightMm / 10.0);
        }
        updateBatch();
    });
    const auto sizeEdited = [this] {
        const SheetLayout::CopyPreset *chosen =
            SheetLayout::findCopyPreset(m_batchPreset->currentData().toString());
        const bool matches = chosen &&
                             std::abs(m_batchWidthCm->value() - chosen->widthMm / 10.0) < 0.001 &&
                             std::abs(m_batchHeightCm->value() - chosen->heightMm / 10.0) < 0.001;
        if (!matches) {
            const QSignalBlocker blocker(m_batchPreset);
            m_batchPreset->setCurrentIndex(m_batchPreset->count() - 1);
        }
        updateBatch();
    };
    connect(m_batchWidthCm, &QDoubleSpinBox::valueChanged, this,
            [sizeEdited](double) { sizeEdited(); });
    connect(m_batchHeightCm, &QDoubleSpinBox::valueChanged, this,
            [sizeEdited](double) { sizeEdited(); });
    connect(m_batchSwap, &QPushButton::clicked, this, [this, sizeEdited] {
        const QSignalBlocker blockWidth(m_batchWidthCm);
        const QSignalBlocker blockHeight(m_batchHeightCm);
        const double width = m_batchWidthCm->value();
        m_batchWidthCm->setValue(m_batchHeightCm->value());
        m_batchHeightCm->setValue(width);
        sizeEdited();
    });
    connect(m_batchGutter, &QDoubleSpinBox::valueChanged, this, [this](double) { updateBatch(); });
    connect(m_batchMargin, &QDoubleSpinBox::valueChanged, this, [this](double) { updateBatch(); });
    connect(m_batchCount, &QSpinBox::valueChanged, this, [this](int count) {
        m_batchRequestedCount = count;
        updateBatch();
    });
    connect(m_batchFill, &QCheckBox::toggled, this, [this](bool fillPage) {
        m_batchCount->setEnabled(!fillPage);
        if (!fillPage) {
            // Restore the manual count after showing how many copies fit.
            const QSignalBlocker blocker(m_batchCount);
            m_batchCount->setValue(m_batchRequestedCount);
        }
        updateBatch();
    });
    connect(m_batchGuides, &QComboBox::currentIndexChanged, this, [this](int) { updateBatch(); });
    connect(m_batchCurrent, &QRadioButton::toggled, this, [this](bool) { updateBatch(); });
}

void SheetToolsDialog::buildAlignForm(QWidget *page, QVBoxLayout *v)
{
    auto *intro = new QLabel(
        uiText(QT_TRANSLATE_NOOP("Printypo", "Photos stay in their current order.")), page);
    intro->setWordWrap(true);
    v->addWidget(intro);

    auto *modeRow = new QHBoxLayout;
    m_alignGridMode = new QRadioButton(uiText(QT_TRANSLATE_NOOP("Printypo", "Into a grid")), page);
    m_alignGridMode->setObjectName(QStringLiteral("alignGridMode"));
    m_alignGapMode = new QRadioButton(uiText(QT_TRANSLATE_NOOP("Printypo", "Equalise gaps")), page);
    m_alignGapMode->setObjectName(QStringLiteral("alignGapMode"));
    m_alignGridMode->setChecked(true);
    modeRow->addWidget(m_alignGridMode);
    modeRow->addWidget(m_alignGapMode);
    modeRow->addStretch(1);
    v->addLayout(modeRow);

    m_alignStack = new QStackedWidget(page);
    m_alignStack->setObjectName(QStringLiteral("alignStack"));
    v->addWidget(m_alignStack);

    auto *gridPage = new QWidget(m_alignStack);
    auto *gridLayout = new QVBoxLayout(gridPage);
    gridLayout->setContentsMargins(0, 0, 0, 0);
    auto *gridForm = new QFormLayout;
    m_alignMargin = new QDoubleSpinBox(gridPage);
    m_alignMargin->setObjectName(QStringLiteral("alignMargin"));
    m_alignMargin->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Outer margin")));
    m_alignMargin->setRange(SheetLayout::kMinMarginMm, SheetLayout::kMaxMarginMm);
    m_alignMargin->setDecimals(1);
    m_alignMargin->setSingleStep(0.5);
    m_alignMargin->setSuffix(QStringLiteral(" mm"));
    gridForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Outer margin")), m_alignMargin);

    m_alignGutter = new QDoubleSpinBox(gridPage);
    m_alignGutter->setObjectName(QStringLiteral("alignGutter"));
    m_alignGutter->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Gap")));
    m_alignGutter->setRange(0.0, SheetLayout::kMaxGutterMm);
    m_alignGutter->setDecimals(1);
    m_alignGutter->setSingleStep(0.5);
    m_alignGutter->setSuffix(QStringLiteral(" mm"));
    gridForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Gap")), m_alignGutter);

    m_alignColumns = new QComboBox(gridPage);
    m_alignColumns->setObjectName(QStringLiteral("alignColumns"));
    m_alignColumns->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Columns")));
    gridForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Columns")), m_alignColumns);
    gridLayout->addLayout(gridForm);

    m_alignFill =
        new QCheckBox(uiText(QT_TRANSLATE_NOOP("Printypo", "Show the whole photo")), gridPage);
    m_alignFill->setObjectName(QStringLiteral("alignFill"));
    gridLayout->addWidget(m_alignFill);
    auto *fillHint = new QLabel(gridPage);
    fillHint->setWordWrap(true);
    fillHint->setProperty("secondary", true);
    gridLayout->addWidget(fillHint);
    const auto describeFit = [fillHint](bool whole) {
        const char *hint =
            whole ? QT_TRANSLATE_NOOP("Printypo", "Any space around the photo stays white.")
                  : QT_TRANSLATE_NOOP("Printypo", "The photos go into equal cells. Each photo "
                                                  "fills its cell and the overflow is cropped.");
        fillHint->setText(uiText(hint));
    };
    describeFit(m_alignFill->isChecked());
    connect(m_alignFill, &QCheckBox::toggled, fillHint, describeFit);
    gridLayout->addStretch(1);
    m_alignStack->addWidget(gridPage);

    auto *gapPage = new QWidget(m_alignStack);
    auto *gapLayout = new QVBoxLayout(gapPage);
    gapLayout->setContentsMargins(0, 0, 0, 0);
    auto *gapHint = new QLabel(
        uiText(QT_TRANSLATE_NOOP(
            "Printypo", "The photos keep their size. The space between them becomes equal.")),
        gapPage);
    gapHint->setWordWrap(true);
    gapHint->setProperty("secondary", true);
    gapLayout->addWidget(gapHint);

    auto *gapForm = new QFormLayout;
    m_alignAxis = new QComboBox(gapPage);
    m_alignAxis->setObjectName(QStringLiteral("alignAxis"));
    m_alignAxis->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Direction")));
    m_alignAxis->addItem(uiText(QT_TRANSLATE_NOOP("Printypo", "Side by side")),
                         int(SheetLayout::DistributeAxis::Horizontal));
    m_alignAxis->addItem(uiText(QT_TRANSLATE_NOOP("Printypo", "One below the other")),
                         int(SheetLayout::DistributeAxis::Vertical));
    gapForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Direction")), m_alignAxis);
    m_alignGap = new QDoubleSpinBox(gapPage);
    m_alignGap->setObjectName(QStringLiteral("alignGap"));
    m_alignGap->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Gap")));
    m_alignGap->setRange(0.0, SheetLayout::kMaxGutterMm);
    m_alignGap->setDecimals(1);
    m_alignGap->setSingleStep(0.5);
    m_alignGap->setSuffix(QStringLiteral(" mm"));
    gapForm->addRow(uiText(QT_TRANSLATE_NOOP("Printypo", "Gap")), m_alignGap);
    gapLayout->addLayout(gapForm);
    auto *gapNote = new QLabel(
        uiText(QT_TRANSLATE_NOOP("Printypo", "If it does not fit, the program shrinks the gap.")),
        gapPage);
    gapNote->setWordWrap(true);
    gapNote->setProperty("secondary", true);
    gapLayout->addWidget(gapNote);
    gapLayout->addStretch(1);
    m_alignStack->addWidget(gapPage);

    v->addStretch(1);

    const SheetLayout::Sheet sheet = m_pageIndex >= 0 && m_pageIndex < m_document.pages.size()
                                         ? SheetLayout::sheetOf(m_document.pages.at(m_pageIndex))
                                         : SheetLayout::Sheet{};
    double margin = defaultAlignMargin(sheet);
    double gutter = margin;
    double gap = 5.0;
    int mode = 0;
    int axis = int(SheetLayout::DistributeAxis::Horizontal);
    bool fill = true;
    if (settingsEnabled()) {
        QSettings settings = appSettings();
        const QString savedMode =
            settings.value(QStringLiteral("layout/align/mode"), QStringLiteral("grid")).toString();
        mode = savedMode == QLatin1String("gap") ? 1 : 0;
        margin =
            clampSetting(settings.value(QStringLiteral("layout/align/marginMm"), margin).toDouble(),
                         margin, SheetLayout::kMinMarginMm, SheetLayout::kMaxMarginMm);
        gutter =
            clampSetting(settings.value(QStringLiteral("layout/align/gutterMm"), gutter).toDouble(),
                         gutter, 0.0, SheetLayout::kMaxGutterMm);
        fill = settings.value(QStringLiteral("layout/align/fill"), true).toBool();
        axis =
            settings.value(QStringLiteral("layout/align/axis"), QStringLiteral("h")).toString() ==
                    QLatin1String("v")
                ? int(SheetLayout::DistributeAxis::Vertical)
                : int(SheetLayout::DistributeAxis::Horizontal);
        gap = clampSetting(settings.value(QStringLiteral("layout/align/gapMm"), 5.0).toDouble(),
                           5.0, 0.0, SheetLayout::kMaxGutterMm);
    }
    m_alignMargin->setValue(margin);
    m_alignGutter->setValue(gutter);
    // The switch says "the whole photo is visible", the geometry stores Fill.
    m_alignFill->setChecked(!fill);
    m_alignGap->setValue(gap);
    m_alignAxis->setCurrentIndex(axis == int(SheetLayout::DistributeAxis::Vertical) ? 1 : 0);
    m_alignGapMode->setChecked(mode == 1);
    m_alignGridMode->setChecked(mode != 1);
    m_alignStack->setCurrentIndex(mode);

    connect(m_alignGridMode, &QRadioButton::toggled, this, [this](bool grid) {
        m_alignStack->setCurrentIndex(grid ? 0 : 1);
        updateAlign();
    });
    connect(m_alignMargin, &QDoubleSpinBox::valueChanged, this, [this](double) { updateAlign(); });
    connect(m_alignGutter, &QDoubleSpinBox::valueChanged, this, [this](double) { updateAlign(); });
    connect(m_alignColumns, &QComboBox::currentIndexChanged, this, [this](int) { updateAlign(); });
    connect(m_alignFill, &QCheckBox::toggled, this, [this](bool) { updateAlign(); });
    connect(m_alignAxis, &QComboBox::currentIndexChanged, this, [this](int) { updateAlign(); });
    connect(m_alignGap, &QDoubleSpinBox::valueChanged, this, [this](double) { updateAlign(); });
}

SheetLayout::BatchSpec SheetToolsDialog::batchSpec() const
{
    SheetLayout::BatchSpec spec;
    spec.copyWidthMm = SheetLayout::copyMm(m_batchWidthCm->value() * 10.0, 35.0);
    spec.copyHeightMm = SheetLayout::copyMm(m_batchHeightCm->value() * 10.0, 45.0);
    spec.gutterMm = SheetLayout::gutterMm(m_batchGutter->value());
    spec.marginMm = SheetLayout::marginMm(m_batchMargin->value());
    spec.fillPage = m_batchFill->isChecked();
    spec.count = m_batchRequestedCount;
    if (m_source) {
        const auto image = m_previews.constFind(m_source->id);
        if (image != m_previews.constEnd() && !image->isNull() && image->width() > 0) {
            double aspect = double(image->height()) / double(image->width());
            const double turns = std::fmod(std::abs(m_source->imageRotationDeg), 180.0);
            if (std::abs(turns - 90.0) < 1e-6)
                aspect = 1.0 / aspect;
            spec.sourceAspect = aspect;
        }
    }
    return spec;
}

SheetLayout::AlignSpec SheetToolsDialog::alignSpec() const
{
    SheetLayout::AlignSpec spec;
    spec.marginMm = m_alignMargin->value();
    spec.gutterMm = m_alignGutter->value();
    spec.columns = m_alignColumns->currentData().toInt();
    spec.fill = !m_alignFill->isChecked();
    return spec;
}

SheetLayout::DistributeSpec SheetToolsDialog::distributeSpec() const
{
    SheetLayout::DistributeSpec spec;
    spec.axis = m_alignAxis->currentData().toInt() == int(SheetLayout::DistributeAxis::Vertical)
                    ? SheetLayout::DistributeAxis::Vertical
                    : SheetLayout::DistributeAxis::Horizontal;
    spec.gapMm = m_alignGap->value();
    spec.marginMm = m_alignMargin->value();
    return spec;
}

QList<QSize> SheetToolsDialog::sourcePixels() const
{
    QList<QSize> sizes;
    if (m_pageIndex < 0 || m_pageIndex >= m_document.pages.size())
        return sizes;
    for (const Frame &frame : m_document.pages.at(m_pageIndex).frames) {
        const auto image = m_previews.constFind(frame.id);
        sizes.append(image != m_previews.constEnd() ? image->size() : QSize());
    }
    return sizes;
}

QList<Frame> SheetToolsDialog::freeFrames(const QList<Frame> &frames) const
{
    QList<Frame> result = frames;
    for (Frame &frame : result)
        frame.slotId.clear();
    return result;
}

void SheetToolsDialog::buildFeedback()
{
    m_feedback = new QWidget(this);
    m_feedback->setObjectName(QStringLiteral("sheetFeedback"));
    auto *feedbackLayout = new QVBoxLayout(m_feedback);
    feedbackLayout->setContentsMargins(0, 6, 0, 0);
    feedbackLayout->setSpacing(4);

    auto *summaryRow = new QHBoxLayout;
    m_summary = new QLabel(m_feedback);
    m_summary->setObjectName(QStringLiteral("sheetSummary"));
    m_summary->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Summary")));
    m_summary->setWordWrap(true);
    QFont summaryFont = m_summary->font();
    summaryFont.setWeight(QFont::DemiBold);
    m_summary->setFont(summaryFont);
    summaryRow->addWidget(m_summary, 1);

    m_prevPage = new QPushButton(QStringLiteral("‹"), m_feedback);
    m_prevPage->setObjectName(QStringLiteral("sheetPrevPage"));
    m_prevPage->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Previous sheet")));
    m_prevPage->setFixedWidth(30);
    summaryRow->addWidget(m_prevPage);
    m_pageLabel = new QLabel(m_feedback);
    m_pageLabel->setObjectName(QStringLiteral("sheetPageLabel"));
    summaryRow->addWidget(m_pageLabel);
    m_nextPage = new QPushButton(QStringLiteral("›"), m_feedback);
    m_nextPage->setObjectName(QStringLiteral("sheetNextPage"));
    m_nextPage->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Next sheet")));
    m_nextPage->setFixedWidth(30);
    summaryRow->addWidget(m_nextPage);
    feedbackLayout->addLayout(summaryRow);

    m_warning = new QLabel(m_feedback);
    m_warning->setObjectName(QStringLiteral("sheetWarning"));
    m_warning->setAccessibleName(uiText(QT_TRANSLATE_NOOP("Printypo", "Warning")));
    m_warning->setWordWrap(true);
    m_warning->setProperty("warning", true);
    m_warning->setVisible(false);
    feedbackLayout->addWidget(m_warning);

    m_note = new QLabel(m_feedback);
    m_note->setObjectName(QStringLiteral("sheetLastSheetNote"));
    m_note->setWordWrap(true);
    m_note->setProperty("secondary", true);
    m_note->setVisible(false);
    feedbackLayout->addWidget(m_note);

    m_exactNote = new QLabel(m_feedback);
    m_exactNote->setObjectName(QStringLiteral("sheetExactSizeNote"));
    m_exactNote->setWordWrap(true);
    m_exactNote->setProperty("secondary", true);
    feedbackLayout->addWidget(m_exactNote);

    layout()->addWidget(m_feedback);

    connect(m_prevPage, &QPushButton::clicked, this, [this] {
        if (!m_batchGrid)
            return;
        m_previewPage = std::max(0, m_previewPage - 1);
        updatePageNavigation();
        updatePreview();
        announce();
    });
    connect(m_nextPage, &QPushButton::clicked, this, [this] {
        if (!m_batchGrid)
            return;
        m_previewPage = std::min(m_batchGrid->pageCount() - 1, m_previewPage + 1);
        updatePageNavigation();
        updatePreview();
        announce();
    });
}

void SheetToolsDialog::applyFeedback()
{
    if (!m_summary)
        return;
    m_summary->setText(m_summaryText);
    m_warning->setText(m_warningText);
    m_warning->setVisible(!m_warningText.isEmpty());
}

void SheetToolsDialog::updatePageNavigation()
{
    if (!m_pageLabel)
        return;
    const bool multiple = m_batchGrid && m_batchGrid->pageCount() > 1;
    m_prevPage->setVisible(multiple);
    m_nextPage->setVisible(multiple);
    m_pageLabel->setVisible(multiple);
    if (!multiple)
        return;
    m_previewPage = std::clamp(m_previewPage, 0, m_batchGrid->pageCount() - 1);
    m_pageLabel->setText(uiText(QT_TRANSLATE_NOOP("Printypo", "%1/%2 sheet"))
                             .arg(m_previewPage + 1)
                             .arg(m_batchGrid->pageCount()));
    m_prevPage->setEnabled(m_previewPage > 0);
    m_nextPage->setEnabled(m_previewPage + 1 < m_batchGrid->pageCount());
}

void SheetToolsDialog::announce()
{
    if (!m_preview)
        return;
    QString description = m_summaryText;
    if (!m_warningText.isEmpty())
        description += QLatin1Char('\n') + m_warningText;
    if (m_note && !m_note->isHidden() && !m_note->text().isEmpty())
        description += QLatin1Char('\n') + m_note->text();
    if (m_exactNote && !m_exactNote->isHidden())
        description += QLatin1Char('\n') + m_exactNote->text();
    if (m_pageLabel && !m_pageLabel->isHidden())
        description += QLatin1Char('\n') + m_pageLabel->text();
    if (m_mode == Mode::Batch && !m_caption->text().isEmpty())
        description += QLatin1Char('\n') + m_caption->text();
    m_preview->setAccessibleDescription(description);
    QAccessibleEvent event(m_summary, QAccessible::NameChanged);
    QAccessible::updateAccessibility(&event);
}

void SheetToolsDialog::updateBatch()
{
    m_batchGrid.reset();
    m_summaryText.clear();
    m_warningText.clear();
    const auto refuse = [this](const QString &message) {
        m_summaryText = message;
        m_warningText.clear();
        m_note->clear();
        m_note->setVisible(false);
        m_prevPage->setVisible(false);
        m_nextPage->setVisible(false);
        m_pageLabel->setVisible(false);
        m_exactNote->setVisible(false);
        m_createButton->setEnabled(false);
        applyFeedback();
        updateActionLabels();
        updatePreview();
        announce();
    };

    const auto guideChoice = static_cast<CutGuides>(m_batchGuides->currentData().toInt());
    if (m_batchGuideHint) {
        m_batchGuideHint->setText(
            guideChoice == CutGuides::Print
                ? uiText(QT_TRANSLATE_NOOP("Printypo",
                                           "It also appears on the print; the cut runs along the "
                                           "line's centre, and printing asks for confirmation."))
                : uiText(QT_TRANSLATE_NOOP("Printypo",
                                           "There is no cut guide on screen or on the print.")));
    }

    if (m_pageIndex < 0 || m_pageIndex >= m_document.pages.size() || !m_source) {
        refuse(m_source ? uiText(QT_TRANSLATE_NOOP("Printypo", "Invalid paper size."))
                        : uiText(QT_TRANSLATE_NOOP("Printypo", "Select a photo to duplicate.")));
        return;
    }
    if (!m_sourceReadable) {
        refuse(uiText(QT_TRANSLATE_NOOP("Printypo", "The selected photo cannot be read.")));
        return;
    }

    const Page &page = m_document.pages.at(m_pageIndex);
    const SheetLayout::BatchSpec spec = batchSpec();
    const auto grid = SheetLayout::batchGrid(page, spec);
    if (!grid) {
        refuse(grid.error().message);
        return;
    }

    m_batchGrid = grid.value();
    const SheetLayout::BatchGrid &chosen = *m_batchGrid;
    if (m_batchFill->isChecked() && m_batchCount->value() != chosen.perPage) {
        const QSignalBlocker blocker(m_batchCount);
        m_batchCount->setValue(chosen.perPage);
    }

    QString summary =
        uiText(QT_TRANSLATE_N_NOOP("Printypo", "%n copy fits on one sheet."), chosen.perPage);
    if (chosen.pageCount() > 1)
        summary += QLatin1Char(' ') +
                   uiText(QT_TRANSLATE_N_NOOP("Printypo", "Goes on %n sheet."), chosen.pageCount());
    // A full sheet of very small copies hits the per-page cap: "as many as fit"
    // then means the cap, and the summary has to say which number stopped it.
    // The shaped block of a single sheet is not the raw capacity, so count the
    // cells the paper would hold before the cap.
    const double rawWidth = chosen.sheet.width - 2.0 * chosen.marginMm;
    const double rawHeight = chosen.sheet.height - 2.0 * chosen.marginMm;
    const double cell = chosen.copyWidthMm + chosen.gutterMm;
    const double cellY = chosen.copyHeightMm + chosen.gutterMm;
    const qint64 rawCapacity = cell > 0.0 && cellY > 0.0
                                   ? qint64(std::floor((rawWidth + chosen.gutterMm) / cell)) *
                                         qint64(std::floor((rawHeight + chosen.gutterMm) / cellY))
                                   : 0;
    if (spec.fillPage && rawCapacity > chosen.perPage) {
        summary += QLatin1Char(' ') +
                   uiText(QT_TRANSLATE_NOOP("Printypo", "At most %1 copies go on one sheet."))
                       .arg(chosen.perPage);
    }
    if (!spec.fillPage && spec.count >= SheetLayout::maxCount()) {
        summary += QLatin1Char(' ') +
                   uiText(QT_TRANSLATE_NOOP("Printypo", "At most %1 copies can be made at once."))
                       .arg(SheetLayout::maxCount());
    }
    m_summaryText = summary;

    QStringList warnings;
    if (m_source && std::abs(m_source->angleDeg) > 1e-9) {
        warnings << uiText(QT_TRANSLATE_NOOP(
            "Printypo",
            "The selected photo is rotated. The copies are placed upright in the grid."));
    }
    if (chosen.minVisible < 0.6)
        warnings << uiText(
            QT_TRANSLATE_NOOP("Printypo", "The edges of the selected photo will be cropped."));
    if (guideChoice == CutGuides::Print && chosen.marginMm < 5.0) {
        warnings << uiText(QT_TRANSLATE_NOOP(
            "Printypo", "With a margin this tight the printer may cut off the outer cut guide."));
    }
    if (!m_batchNew->isChecked() && page.hasLayout()) {
        warnings << uiText(QT_TRANSLATE_NOOP(
            "Printypo",
            "The page's layout is removed and the copies are placed freely on the page."));
    }
    if (!m_batchNew->isChecked() && page.cutGuides != guideChoice) {
        warnings << uiText(QT_TRANSLATE_NOOP("Printypo",
                                             "The page's cut guide setting changes too: %1."))
                        .arg(m_batchGuides->currentText());
    }
    m_warningText = warnings.join(QLatin1Char('\n'));

    if (!m_batchNew->isChecked() && !page.frames.isEmpty()) {
        const int replacedPhotos = static_cast<int>(page.frames.size());
        m_batchPlaceNote->setText(
            uiText(QT_TRANSLATE_N_NOOP("Printypo", "Replaces %n photo"), replacedPhotos));
    } else {
        m_batchPlaceNote->clear();
    }

    m_note->setText(
        chosen.pageCount() > 1
            ? uiText(QT_TRANSLATE_NOOP(
                  "Printypo",
                  "The remainder fills from the first cells, so the sheets can be cut together."))
            : QString());
    m_note->setVisible(chosen.pageCount() > 1);
    m_exactNote->setText(
        page.borderlessOverride == BorderlessOverride::Off
            ? uiText(QT_TRANSLATE_NOOP("Printypo", "The copies print at exactly the chosen size, "
                                                   "with no enlargement."))
            : uiText(QT_TRANSLATE_NOOP("Printypo", "For exact-size copies, set Borderless printing "
                                                   "to Off on the copy pages.")));
    m_exactNote->setVisible(true);
    m_previewPage = std::clamp(m_previewPage, 0, chosen.pageCount() - 1);
    m_createButton->setEnabled(true);
    applyFeedback();
    updatePageNavigation();
    updateActionLabels();
    updatePreview();
    announce();
}

void SheetToolsDialog::updateAlign()
{
    m_alignPlan.reset();
    m_distributePlan.reset();
    m_alignFrames.clear();
    m_alignValid = false;
    m_summaryText.clear();
    m_warningText.clear();
    const auto refuse = [this](const QString &message) {
        m_summaryText = message;
        m_warningText.clear();
        m_note->clear();
        m_note->setVisible(false);
        m_prevPage->setVisible(false);
        m_nextPage->setVisible(false);
        m_pageLabel->setVisible(false);
        m_exactNote->setVisible(false);
        m_createButton->setEnabled(false);
        applyFeedback();
        updateActionLabels();
        updatePreview();
        announce();
    };

    if (m_pageIndex < 0 || m_pageIndex >= m_document.pages.size()) {
        refuse(uiText(QT_TRANSLATE_NOOP("Printypo", "There is no photo on this page.")));
        return;
    }
    const Page &page = m_document.pages.at(m_pageIndex);
    const int count = int(page.frames.size());

    // The columns combo follows the page. Rebuilding it on every update would
    // reset a choice the user just made, so it is rebuilt only when the frame
    // count changes. Its data is the column count, 0 for automatic.
    if (m_alignColumns->count() != count + 1) {
        const int previous = m_alignColumns->currentData().toInt();
        const QSignalBlocker blocker(m_alignColumns);
        m_alignColumns->clear();
        m_alignColumns->addItem(uiText(QT_TRANSLATE_NOOP("Printypo", "Automatic")), 0);
        for (int columns = 1; columns <= count; ++columns)
            m_alignColumns->addItem(QString::number(columns), columns);
        const int index = m_alignColumns->findData(previous);
        m_alignColumns->setCurrentIndex(index >= 0 ? index : 0);
    }

    if (page.hasLayout()) {
        refuse(uiText(QT_TRANSLATE_NOOP(
            "Printypo", "This page has a layout. Remove the layout to arrange the photos.")));
        return;
    }
    if (count == 0) {
        refuse(uiText(QT_TRANSLATE_NOOP("Printypo", "There is no photo on this page.")));
        return;
    }

    const QList<QSize> pixels = sourcePixels();
    if (m_alignGridMode->isChecked()) {
        const SheetLayout::AlignSpec spec = alignSpec();
        const auto plan = SheetLayout::alignGrid(page, spec, pixels);
        if (!plan) {
            refuse(plan.error().message);
            return;
        }
        m_alignPlan = plan.value();
        const auto frames = SheetLayout::alignFrames(page, spec, pixels);
        if (!frames) {
            refuse(frames.error().message);
            return;
        }
        m_alignFrames = frames.value();
        m_alignValid = true;
        if (count == 1 && spec.fill) {
            m_summaryText = uiText(QT_TRANSLATE_NOOP(
                "Printypo",
                "There is one photo on the page. It is only centred; its size does not change."));
        } else {
            const auto &grid = *m_alignPlan;
            m_summaryText = uiText(QT_TRANSLATE_N_NOOP("Printypo", "%n photo in a %1 × %2 grid. "
                                                                   "Each cell is %3 × %4 mm."),
                                   count)
                                .arg(grid.columns)
                                .arg(grid.rows)
                                .arg(mmText(grid.cellWidthMm), mmText(grid.cellHeightMm));
            if (spec.fill && grid.minVisible < 0.5) {
                m_warningText = uiText(QT_TRANSLATE_NOOP(
                    "Printypo", "The grid crops more than half of some photos. "
                                "Select \"Show the whole photo\" or \"Equalise gaps\"."));
            }
        }
    } else {
        const SheetLayout::DistributeSpec spec = distributeSpec();
        const auto plan = SheetLayout::distribute(page, spec);
        if (!plan) {
            refuse(plan.error().message);
            return;
        }
        m_distributePlan = plan.value();
        const auto frames = SheetLayout::distributeFrames(page, spec);
        if (!frames) {
            refuse(frames.error().message);
            return;
        }
        m_alignFrames = frames.value();
        m_alignValid = true;
        if (count == 1) {
            m_summaryText = uiText(QT_TRANSLATE_NOOP(
                "Printypo",
                "There is one photo on the page. It is only centred; its size does not change."));
        } else {
            m_summaryText =
                uiText(QT_TRANSLATE_N_NOOP("Printypo", "%n photo, %1 mm gap. The margin is %2 mm."),
                       count)
                    .arg(mmText(m_distributePlan->gapMm), mmText(m_distributePlan->startMm));
            if (m_distributePlan->gapMm < m_distributePlan->requestedGapMm) {
                m_warningText =
                    uiText(QT_TRANSLATE_NOOP("Printypo", "The gap became %1 mm so the photos fit."))
                        .arg(mmText(m_distributePlan->gapMm));
            }
        }
    }

    m_note->clear();
    m_note->setVisible(false);
    m_exactNote->setVisible(false);
    m_prevPage->setVisible(false);
    m_nextPage->setVisible(false);
    m_pageLabel->setVisible(false);
    m_createButton->setEnabled(true);
    applyFeedback();
    updateActionLabels();
    updatePreview();
    announce();
}

void SheetToolsDialog::updatePreview()
{
    if (!m_preview)
        return;
    if (m_mode == Mode::Batch) {
        if (!m_source || !m_batchGrid || m_batchGrid->pagesMm.isEmpty()) {
            m_preview->setSheetMm(m_pageIndex >= 0 && m_pageIndex < m_document.pages.size()
                                      ? SheetLayout::sheetOf(m_document.pages.at(m_pageIndex))
                                      : SheetLayout::Sheet{});
            m_preview->setFrames({}, {});
            m_preview->setGuideState(CutGuides::None);
            m_preview->setCopyLayout({}, 0, m_batchMargin->value());
            m_previewLegend->hide();
            m_caption->clear();
            return;
        }
        const SheetLayout::BatchGrid &grid = *m_batchGrid;
        m_previewPage = std::clamp(m_previewPage, 0, grid.pageCount() - 1);
        const auto copies = SheetLayout::batchPageFrames(*m_source, grid);
        QList<QImage> images;
        const QList<Frame> frames = copies ? copies.value().at(m_previewPage) : QList<Frame>{};
        images.fill(m_previews.value(m_source->id), frames.size());
        m_preview->setSheetMm(grid.sheet);
        m_preview->setFrames(frames, images);
        const auto guides = static_cast<CutGuides>(m_batchGuides->currentData().toInt());
        m_preview->setGuideState(guides);
        const QList<QRectF> &cells = grid.pagesMm.at(m_previewPage);
        m_preview->setCopyLayout(cells, grid.columns, grid.marginMm);
        updateBatchPreviewText(grid, cells, guides);
        return;
    }

    if (m_pageIndex < 0 || m_pageIndex >= m_document.pages.size()) {
        m_preview->setSheetMm(SheetLayout::Sheet{});
        m_preview->setFrames({}, {});
        m_preview->setGuideState(CutGuides::None);
        m_caption->clear();
        return;
    }
    const Page &page = m_document.pages.at(m_pageIndex);
    QList<QImage> images;
    for (const Frame &frame : m_alignFrames)
        images.append(m_previews.value(frame.id));
    m_preview->setSheetMm(SheetLayout::sheetOf(page));
    m_preview->setFrames(m_alignFrames, images);
    m_preview->setGuideState(page.cutGuides);
    m_caption->setText(uiText(QT_TRANSLATE_NOOP("Printypo", "The preview is approximate")));
}

void SheetToolsDialog::updateBatchPreviewText(const SheetLayout::BatchGrid &grid,
                                              const QList<QRectF> &cells, CutGuides guides)
{
    const QString size =
        QStringLiteral("%1 × %2 mm").arg(mmText(grid.copyWidthMm), mmText(grid.copyHeightMm));
    QStringList legend = {
        legendEntry(copySizeInk, m_batchPreset->accessibleName(), size),
        legendEntry(copyGapInk, m_batchGutter->accessibleName(),
                    mmText(grid.gutterMm) + QStringLiteral(" mm")),
        legendEntry(copyMarginInk, m_batchMargin->accessibleName(),
                    mmText(grid.marginMm) + QStringLiteral(" mm")),
    };
    if (guides == CutGuides::Print) {
        legend.append(legendEntry(cutGuideInk, m_batchGuides->accessibleName(),
                                  m_batchGuides->currentText()));
    }
    m_previewLegend->setText(legend.join(QStringLiteral("&nbsp;&nbsp; ")));
    m_previewLegend->show();

    const bool onCurrentPage = m_previewPage == 0 && m_batchCurrent->isChecked();
    const QString destination =
        onCurrentPage ? m_batchCurrent->text() : uiText(QT_TRANSLATE_NOOP("Printypo", "New page"));
    const int photoCount = static_cast<int>(cells.size());
    const QString photoCountText = uiText(QT_TRANSLATE_N_NOOP("Printypo", "%n photo"), photoCount);
    QRectF photoBounds;
    for (const QRectF &cell : cells)
        photoBounds = photoBounds.united(cell);
    const QString left = mmText(photoBounds.left());
    const QString right = mmText(grid.sheet.width - photoBounds.right());
    const QString top = mmText(photoBounds.top());
    const QString bottom = mmText(grid.sheet.height - photoBounds.bottom());
    QString margins;
    if (left == right && top == bottom) {
        margins = uiText(QT_TRANSLATE_NOOP("Printypo", "The photos leave %1 mm on each side and "
                                                       "%2 mm above and below."))
                      .arg(left, top);
    } else {
        margins =
            uiText(QT_TRANSLATE_NOOP("Printypo", "The photos leave %1 mm on the left, %2 mm "
                                                 "on the right, %3 mm above and %4 mm below."))
                .arg(left, right, top, bottom);
    }
    m_caption->setText(destination + QStringLiteral(" · ") + photoCountText + QLatin1Char('\n') +
                       margins + QLatin1Char('\n') +
                       uiText(QT_TRANSLATE_NOOP("Printypo", "The preview is approximate")));
}

void SheetToolsDialog::updateActionLabels()
{
    if (!m_createButton)
        return;
    if (m_mode == Mode::Align) {
        m_createButton->setText(uiText(QT_TRANSLATE_NOOP("Printypo", "Arrange")));
        return;
    }
    const int pages = m_batchGrid ? m_batchGrid->pageCount() : 0;
    m_batchNew->setText(pages > 1 ? uiText(QT_TRANSLATE_NOOP("Printypo", "On new pages"))
                                  : uiText(QT_TRANSLATE_NOOP("Printypo", "On a new page")));
    if (pages > 1) {
        m_createButton->setText(
            uiText(QT_TRANSLATE_N_NOOP("Printypo", "Create (%n sheet)"), pages));
    } else {
        m_createButton->setText(uiText(QT_TRANSLATE_NOOP("Printypo", "Create")));
    }
}

bool SheetToolsDialog::buildBatchEdit(ApplyLayoutEdit *out)
{
    if (m_pageIndex < 0 || m_pageIndex >= m_document.pages.size() || !m_source)
        return false;
    const SheetLayout::BatchSpec spec = batchSpec();
    const auto pages = SheetLayout::batchPages(m_document.pages.at(m_pageIndex), spec, *m_source);
    if (!pages || pages.value().isEmpty())
        return false;

    const CutGuides guides = static_cast<CutGuides>(m_batchGuides->currentData().toInt());
    QList<Page> generated = pages.value();
    for (Page &page : generated) {
        page.frames = freeFrames(page.frames);
        page.cutGuides = guides;
    }

    ApplyLayoutEdit edit;
    edit.actionText = uiText(QT_TRANSLATE_NOOP("Printypo", "Print multiple copies"));
    edit.insertIndex = m_pageIndex + 1;
    if (m_batchNew->isChecked()) {
        for (const Page &page : generated)
            edit.newPages.append(page);
        edit.selectPage = m_pageIndex + 1;
    } else {
        PageLayout change;
        change.pageIndex = m_pageIndex;
        change.frames = generated.first().frames;
        change.cutGuides = guides;
        // Remove the old layout because the copies are free frames.
        change.slotList = QList<Slot>{};
        change.layoutId = QString();
        edit.pages.append(change);
        for (int i = 1; i < generated.size(); ++i)
            edit.newPages.append(generated.at(i));
        edit.selectPage = m_pageIndex;
    }
    *out = edit;
    return true;
}

bool SheetToolsDialog::buildAlignEdit(ApplyLayoutEdit *out)
{
    if (!m_alignValid || m_alignFrames.isEmpty())
        return false;

    ApplyLayoutEdit edit;
    PageLayout change;
    change.pageIndex = m_pageIndex;
    change.frames = m_alignFrames;
    edit.pages.append(change);
    edit.actionText = uiText(QT_TRANSLATE_NOOP("Printypo", "Arrange photos"));
    edit.selectPage = m_pageIndex;
    *out = edit;
    return true;
}

void SheetToolsDialog::accept()
{
    // A disabled Create is a refusal, not a shortcut: nothing is built even if
    // a caller reaches accept() directly.
    if (!m_createButton || !m_createButton->isEnabled())
        return;
    ApplyLayoutEdit built;
    const bool batch = m_mode == Mode::Batch;
    const bool ok = batch ? buildBatchEdit(&built) : buildAlignEdit(&built);
    if (!ok)
        return;
    m_edit = built;
    m_hasEdit = true;
    m_replacesCurrentPage = batch && !m_batchNew->isChecked() && !m_edit.pages.isEmpty();
    QDialog::accept();
}

void SheetToolsDialog::rememberChoices() const
{
    if (!settingsEnabled())
        return;
    QSettings settings = appSettings();
    if (m_mode == Mode::Batch) {
        const double copyWidth = m_batchWidthCm->value();
        const double copyHeight = m_batchHeightCm->value();
        const SheetLayout::CopyPreset *preset =
            SheetLayout::findCopyPreset(m_batchPreset->currentData().toString());
        const bool presetMatches = preset && std::abs(copyWidth - preset->widthMm / 10.0) < 0.001 &&
                                   std::abs(copyHeight - preset->heightMm / 10.0) < 0.001;
        settings.setValue(QStringLiteral("layout/batch/sizeId"),
                          presetMatches ? preset->id : QString());
        settings.setValue(QStringLiteral("layout/batch/customWcm"), copyWidth);
        settings.setValue(QStringLiteral("layout/batch/customHcm"), copyHeight);
        settings.setValue(QStringLiteral("layout/batch/gutterMm"), m_batchGutter->value());
        settings.setValue(QStringLiteral("layout/batch/marginMm"), m_batchMargin->value());
        settings.setValue(QStringLiteral("layout/batch/fill"), m_batchFill->isChecked());
        settings.setValue(QStringLiteral("layout/batch/count"), m_batchRequestedCount);
        settings.setValue(QStringLiteral("layout/batch/place"), m_batchNew->isChecked()
                                                                    ? QStringLiteral("new")
                                                                    : QStringLiteral("current"));
    } else {
        const bool gridMode = m_alignGridMode->isChecked();
        settings.setValue(QStringLiteral("layout/align/mode"),
                          gridMode ? QStringLiteral("grid") : QStringLiteral("gap"));
        settings.setValue(QStringLiteral("layout/align/marginMm"), m_alignMargin->value());
        settings.setValue(QStringLiteral("layout/align/gutterMm"), m_alignGutter->value());
        settings.setValue(QStringLiteral("layout/align/fill"), !m_alignFill->isChecked());
        settings.setValue(QStringLiteral("layout/align/axis"),
                          m_alignAxis->currentData().toInt() ==
                                  int(SheetLayout::DistributeAxis::Vertical)
                              ? QStringLiteral("v")
                              : QStringLiteral("h"));
        settings.setValue(QStringLiteral("layout/align/gapMm"), m_alignGap->value());
    }
}

bool SheetToolsDialog::replacesCurrentPage() const
{
    // Only a batch edit that wrote the current page's frame list replaces it.
    // An align edit also carries a PageLayout, but it keeps the page's identity
    // and its guides, so it must not trigger the replacement question.
    return m_hasEdit && m_replacesCurrentPage;
}

std::optional<SheetLayout::BatchGrid> SheetToolsDialog::batchGridForTest() const
{
    return m_batchGrid;
}

std::optional<SheetLayout::AlignPlan> SheetToolsDialog::alignPlanForTest() const
{
    return m_alignPlan;
}

std::optional<SheetLayout::DistributePlan> SheetToolsDialog::distributePlanForTest() const
{
    return m_distributePlan;
}

QString SheetToolsDialog::summaryTextForTest() const { return m_summary->text(); }

QString SheetToolsDialog::captionTextForTest() const { return m_caption->text(); }

QString SheetToolsDialog::warningTextForTest() const { return m_warning->text(); }

bool SheetToolsDialog::createEnabledForTest() const { return m_createButton->isEnabled(); }

bool SheetToolsDialog::lastSheetNoteVisibleForTest() const
{
    // isHidden(), not isVisible(): a dialog a test drives without show() is not
    // visible, but setVisible(true) has already cleared the hidden flag.
    return !m_note->isHidden();
}

} // namespace pp
