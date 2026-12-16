#include "TemplateBrowserDialog.h"

#include "PaperCatalog.h"
#include "PaperGeometry.h"
#include "SlotLayoutEngine.h"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAccessible>
#include <QButtonGroup>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QShowEvent>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace pp {

namespace {

constexpr int kMaxPreviewPx = 260;
constexpr int kNumberBadge = 14;
constexpr int kSyncDelayMs = 120;

QSizeF safePageMm(const QSizeF &pageMm)
{
    if (std::isfinite(pageMm.width()) && std::isfinite(pageMm.height()) && pageMm.width() > 0.0 &&
        pageMm.height() > 0.0)
        return pageMm;
    return QSizeF(100.0, 150.0);
}

class CountChip : public QPushButton
{
public:
    explicit CountChip(int count, QWidget *parent = nullptr)
        : QPushButton(QString::number(count), parent), m_count(count)
    {
        setObjectName(QStringLiteral("templateCountChip"));
        setCheckable(true);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setFixedSize(38, 32);
        setAccessibleName(QCoreApplication::translate("Printypo", "%n photo", nullptr, count));
    }

    int count() const { return m_count; }

    std::function<void(int)> onStep;

protected:
    void keyPressEvent(QKeyEvent *event) override
    {
        int delta = 0;
        if (event->key() == Qt::Key_Right || event->key() == Qt::Key_Down)
            delta = 1;
        else if (event->key() == Qt::Key_Left || event->key() == Qt::Key_Up)
            delta = -1;
        if (delta != 0) {
            if (onStep)
                onStep(delta);
            event->accept();
            return;
        }
        QPushButton::keyPressEvent(event);
    }

private:
    int m_count;
};

}

TemplateBrowserDialog::TemplateBrowserDialog(const TemplateBrowserRequest &request, QWidget *parent)
    : QDialog(parent), m_request(request)
{
    setObjectName(QStringLiteral("templateBrowserDialog"));
    const QString title = QCoreApplication::translate("Printypo", "Templates for this page");
    setWindowTitle(title);
    setAccessibleName(title);
    setModal(false);
    setAttribute(Qt::WA_WindowPropagation);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setMinimumSize(500, 600);
    resize(540, 720);

    if (m_request.photos.size() < m_request.frames.size())
        m_request.photos.resize(m_request.frames.size());
    orderByDisplay();

    m_syncTimer = new QTimer(this);
    m_syncTimer->setSingleShot(true);
    m_syncTimer->setInterval(kSyncDelayMs);
    connect(m_syncTimer, &QTimer::timeout, this, &TemplateBrowserDialog::runPendingSync);

    buildUi();
    fillChips();
    rebuildTiles();
    refreshStatus();
}

QString TemplateBrowserDialog::countLabel(int count) const
{
    return QCoreApplication::translate("Printypo", "%n photo", nullptr, count);
}

void TemplateBrowserDialog::buildUi()
{
    auto *outer = new QVBoxLayout(this);

    m_subtitle = new QLabel(this);
    m_subtitle->setObjectName(QStringLiteral("templateSubtitle"));
    m_subtitle->setProperty("secondary", true);
    outer->addWidget(m_subtitle);

    m_currentLabel = new QLabel(this);
    m_currentLabel->setObjectName(QStringLiteral("templateCurrentLayout"));
    m_currentLabel->setWordWrap(true);
    m_currentLabel->setVisible(false);
    outer->addWidget(m_currentLabel);

    auto *chipHeader =
        new QLabel(QCoreApplication::translate("Printypo", "How many photos?"), this);
    chipHeader->setObjectName(QStringLiteral("templateChipHeader"));
    QFont headerFont = chipHeader->font();
    headerFont.setBold(true);
    chipHeader->setFont(headerFont);
    outer->addWidget(chipHeader);

    m_chipRow = new QWidget(this);
    m_chipRow->setObjectName(QStringLiteral("templateCountChips"));
    m_chipRow->setAccessibleName(QCoreApplication::translate("Printypo", "Photo count"));
    m_chipLayout = new QHBoxLayout(m_chipRow);
    m_chipLayout->setContentsMargins(0, 0, 0, 0);
    m_chipLayout->setSpacing(6);
    m_chipGroup = new QButtonGroup(this);
    m_chipGroup->setExclusive(true);
    outer->addWidget(m_chipRow);

    m_grid = new QListWidget(this);
    m_grid->setObjectName(QStringLiteral("templateGrid"));
    m_grid->setAccessibleName(gridAccessibleName());
    m_grid->setViewMode(QListView::IconMode);
    m_grid->setResizeMode(QListView::Adjust);
    m_grid->setMovement(QListView::Static);
    m_grid->setSelectionMode(QAbstractItemView::SingleSelection);
    m_grid->setSpacing(10);
    m_grid->setWordWrap(true);
    m_grid->setUniformItemSizes(true);
    m_grid->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    outer->addWidget(m_grid, 1);

    m_paperLabel = new QLabel(this);
    m_paperLabel->setObjectName(QStringLiteral("templatePaperMessage"));
    m_paperLabel->setWordWrap(true);
    m_paperLabel->setVisible(false);
    outer->addWidget(m_paperLabel);

    m_noticeLabel = new QLabel(this);
    m_noticeLabel->setObjectName(QStringLiteral("templatePositionNotice"));
    m_noticeLabel->setWordWrap(true);
    m_noticeLabel->setVisible(false);
    outer->addWidget(m_noticeLabel);

    m_errorLabel = new QLabel(this);
    m_errorLabel->setObjectName(QStringLiteral("templateApplyError"));
    m_errorLabel->setWordWrap(true);
    m_errorLabel->setVisible(false);
    outer->addWidget(m_errorLabel);

    auto *buttonRow = new QHBoxLayout;
    buttonRow->addStretch(1);
    m_applyButton = new QPushButton(QCoreApplication::translate("Printypo", "Apply"), this);
    m_applyButton->setObjectName(QStringLiteral("templateApplyButton"));
    m_applyButton->setAutoDefault(false);
    m_cancelButton = new QPushButton(QCoreApplication::translate("Printypo", "Cancel"), this);
    m_cancelButton->setObjectName(QStringLiteral("templateCancelButton"));
    m_cancelButton->setAutoDefault(false);
    buttonRow->addWidget(m_applyButton);
    buttonRow->addWidget(m_cancelButton);
    outer->addLayout(buttonRow);

    connect(m_cancelButton, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_applyButton, &QPushButton::clicked, this, &TemplateBrowserDialog::chooseSelected);
    connect(m_chipGroup, &QButtonGroup::idClicked, this, [this](int count) {
        if (!m_building)
            selectCount(count);
    });
    connect(m_grid, &QListWidget::currentRowChanged, this, [this](int) {
        if (m_building)
            return;
        const int row = m_grid->currentRow();
        m_selectedId = row >= 0 && row < m_tiles.size() ? m_tiles.at(row).id : QString();
        m_applyError.clear();
        refreshSelection();
        refreshStatus();
    });
    connect(m_grid, &QListWidget::itemActivated, this, [this](QListWidgetItem *) {
        QMetaObject::invokeMethod(this, [this] { chooseSelected(); }, Qt::QueuedConnection);
    });
}

void TemplateBrowserDialog::fillChips()
{
    m_building = true;
    for (auto *button : std::as_const(m_chipButtons)) {
        m_chipGroup->removeButton(button);
        delete button;
    }
    m_chipButtons.clear();
    QList<int> counts;
    for (const CollageTemplate &layout : CollageTemplates::instance().catalogue()) {
        if (layout.photoCount > 1 && !counts.contains(layout.photoCount))
            counts.append(layout.photoCount);
    }
    std::sort(counts.begin(), counts.end());
    for (const int count : counts) {
        auto *chip = new CountChip(count, m_chipRow);
        chip->setToolTip(countLabel(count));
        chip->onStep = [this](int delta) { stepCount(delta); };
        m_chipGroup->addButton(chip, count);
        m_chipLayout->addWidget(chip);
        m_chipButtons.append(chip);
    }
    m_chipLayout->addStretch(1);
    m_building = false;

    selectCount(preferredCount());
}

int TemplateBrowserDialog::preferredCount() const
{
    int photos = int(m_request.frames.size());
    if (const CollageTemplate *layout = templateFor(effectiveLayoutId()))
        photos = layout->photoCount;

    for (const QPushButton *chip : m_chipButtons) {
        const int count = static_cast<const CountChip *>(chip)->count();
        if (count >= photos)
            return count;
    }
    return countChipValue(countChipCount() - 1);
}

QString TemplateBrowserDialog::effectiveLayoutId() const
{
    if (m_request.layoutId.isEmpty())
        return QString();
    const CollageTemplate *layout = templateFor(m_request.layoutId);
    if (!layout || m_request.slotList.size() != layout->slotList.size())
        return QString();
    constexpr double epsilon = 1e-6;
    for (int i = 0; i < layout->slotList.size(); ++i) {
        const QRectF &stored = m_request.slotList.at(i).unitRect;
        const QRectF &catalogue = layout->slotList.at(i).rect;
        if (std::abs(stored.x() - catalogue.x()) > epsilon ||
            std::abs(stored.y() - catalogue.y()) > epsilon ||
            std::abs(stored.width() - catalogue.width()) > epsilon ||
            std::abs(stored.height() - catalogue.height()) > epsilon) {
            return QString();
        }
    }
    return m_request.layoutId;
}

Page TemplateBrowserDialog::requestPage() const
{
    Page page;
    page.paper = m_request.paper;
    page.landscape = m_request.landscape;
    page.frames = m_request.frames;
    page.slotList = m_request.slotList;
    page.slotStyle = m_request.slotStyle;
    page.layoutId = m_request.layoutId;
    return page;
}

int TemplateBrowserDialog::countChipCount() const { return int(m_chipButtons.size()); }

int TemplateBrowserDialog::countChipValue(int index) const
{
    if (index < 0 || index >= m_chipButtons.size())
        return 0;
    return static_cast<CountChip *>(m_chipButtons.at(index))->count();
}

bool TemplateBrowserDialog::countChipEnabled(int count) const
{
    for (QPushButton *chip : m_chipButtons) {
        if (static_cast<CountChip *>(chip)->count() == count)
            return chip->isEnabled();
    }
    return false;
}

void TemplateBrowserDialog::selectCount(int count)
{
    QAbstractButton *chip = m_chipGroup->button(count);
    if (!chip)
        return;
    chip->setChecked(true);
    if (!m_building)
        rebuildTiles();
}

void TemplateBrowserDialog::stepCount(int delta)
{
    const int index =
        int(m_chipButtons.indexOf(qobject_cast<QPushButton *>(m_chipGroup->checkedButton())));
    if (index < 0)
        return;
    const int next = countChipValue(std::clamp(index + delta, 0, int(m_chipButtons.size()) - 1));
    selectCount(next);
    if (QAbstractButton *chip = m_chipGroup->button(next))
        chip->setFocus();
}

int TemplateBrowserDialog::selectedCount() const { return currentChipCount(); }

int TemplateBrowserDialog::currentChipCount() const
{
    return m_chipGroup ? std::max(0, m_chipGroup->checkedId()) : 0;
}

QSizeF TemplateBrowserDialog::pageMm() const
{
    return safePageMm(PaperGeometry::forPaper(m_request.paper, m_request.landscape).sheetSizeMm());
}

QSize TemplateBrowserDialog::previewSize() const
{
    const QSizeF mm = pageMm();
    const qreal dpr = std::max<qreal>(1.0, devicePixelRatioF());
    const int logicalWidth = std::max(40, m_request.tileLogicalPx);
    const int deviceWidth = std::min(kMaxPreviewPx, int(std::lround(logicalWidth * dpr)));
    const int deviceHeight =
        std::clamp(int(std::lround(deviceWidth * mm.height() / mm.width())), 60, kMaxPreviewPx * 2);
    return QSize(std::max(40, int(std::lround(deviceWidth / dpr))),
                 std::max(20, int(std::lround(deviceHeight / dpr))));
}

QString TemplateBrowserDialog::signature() const
{
    QStringList parts;
    parts << m_request.paper.name << QString::number(m_request.paper.sheetWidthMm, 'f', 3)
          << QString::number(m_request.paper.sheetHeightMm, 'f', 3)
          << (m_request.landscape ? QStringLiteral("landscape") : QStringLiteral("portrait"))
          << QString::number(currentChipCount()) << effectiveLayoutId();
    for (const Slot &slot : m_request.slotList) {
        parts << slot.id << QString::number(slot.unitRect.x(), 'f', 6)
              << QString::number(slot.unitRect.y(), 'f', 6)
              << QString::number(slot.unitRect.width(), 'f', 6)
              << QString::number(slot.unitRect.height(), 'f', 6);
    }
    for (const QImage &photo : m_request.photos)
        parts << QString::number(photo.isNull() ? 0 : photo.cacheKey());
    return parts.join(QLatin1Char('|'));
}

void TemplateBrowserDialog::scheduleSync() { m_syncTimer->start(); }

void TemplateBrowserDialog::runPendingSync()
{
    if (signature() == m_builtSignature) {
        refreshStatus();
        return;
    }
    rebuildTiles();
}

bool TemplateBrowserDialog::waitForPendingSync(int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (m_syncTimer->isActive() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    return !m_syncTimer->isActive();
}

void TemplateBrowserDialog::setPage(const PaperSpec &paper, bool landscape,
                                    const QList<Frame> &frames, const QList<QImage> &photos,
                                    const QList<Slot> &slotList, const SlotStyle &slotStyle,
                                    const QString &layoutId)
{
    m_request.paper = paper;
    m_request.landscape = landscape;
    m_request.frames = frames;
    m_request.slotList = slotList;
    m_request.slotStyle = slotStyle;
    m_request.layoutId = layoutId;
    m_request.photos = photos;
    if (m_request.photos.size() < m_request.frames.size())
        m_request.photos.resize(m_request.frames.size());
    orderByDisplay();

    const int target = preferredCount();
    if (target != currentChipCount()) {
        m_building = true;
        if (QAbstractButton *chip = m_chipGroup->button(target))
            chip->setChecked(true);
        m_building = false;
    }
    scheduleSync();
}

void TemplateBrowserDialog::orderByDisplay()
{
    if (!m_request.frames.isEmpty() && m_request.photos.size() < m_request.frames.size())
        m_request.photos.resize(m_request.frames.size());
    if (m_request.frames.size() < 2 || m_request.slotList.isEmpty())
        return;

    Page page;
    page.paper = m_request.paper;
    page.landscape = m_request.landscape;
    page.frames = m_request.frames;
    page.slotList = m_request.slotList;
    const QList<int> order = SlotLayoutEngine::frameIndicesInDisplayOrder(page);
    if (order.size() != m_request.frames.size())
        return;

    QList<Frame> frames;
    QList<QImage> photos;
    frames.reserve(order.size());
    photos.reserve(order.size());
    for (int index : order) {
        frames.append(m_request.frames.at(index));
        photos.append(m_request.photos.value(index));
    }
    m_request.frames = frames;
    m_request.photos = photos;
}

void TemplateBrowserDialog::rebuildTiles()
{
    const QSize preview = previewSize();
    m_grid->setIconSize(preview);
    m_grid->setGridSize(QSize(preview.width() + 20, preview.height() + 52));
    m_grid->setAccessibleName(gridAccessibleName());

    m_building = true;
    m_grid->clear();
    m_tiles.clear();
    m_applyError.clear();

    const int count = currentChipCount();
    const QString currentId = effectiveLayoutId();
    const auto &catalogue = CollageTemplates::instance();
    for (const CollageTemplate &t : catalogue.templatesForCount(count)) {
        TemplateTileState tile;
        tile.id = t.id;
        tile.photoCount = t.photoCount;
        const auto mapping = catalogue.slotsMm(t, m_request.paper, m_request.landscape);
        tile.mapped = mapping.ok();
        if (tile.mapped)
            tile.slotRects = mapping.value();
        else
            tile.paperMessage = mapping.error().message;
        tile.preview = renderPreview(tile.slotRects, false, t.id == currentId);
        tile.marked = QPixmap();
        tile.current = QPixmap();
        tile.markedCurrent = QPixmap();

        auto *item = new QListWidgetItem(m_grid);
        item->setIcon(QIcon(tile.preview));
        const QString label = collageLabel(t);
        item->setText(t.photoCount == 3 ? QStringLiteral("Three") : label);
        item->setTextAlignment(Qt::AlignHCenter);
        item->setData(Qt::UserRole, t.id);
        item->setData(Qt::AccessibleTextRole, templateAccessibleName(t.id));
        item->setToolTip(tile.mapped ? label : tile.paperMessage);
        if (!tile.mapped)
            item->setForeground(palette().color(QPalette::Disabled, QPalette::WindowText));
        m_tiles.append(tile);
    }

    int keep = indexOfTemplate(m_selectedId);
    if (keep < 0 && !currentId.isEmpty())
        keep = indexOfTemplate(currentId);
    if (keep >= 0 && !m_tiles.at(keep).mapped)
        keep = -1;
    m_grid->setCurrentRow(keep);
    m_selectedId = keep >= 0 ? m_tiles.at(keep).id : QString();
    m_building = false;

    m_builtSignature = signature();
    ++m_rebuilds;
    refreshSelection();
    refreshStatus();
}

QPixmap TemplateBrowserDialog::renderPreview(const QList<QRectF> &slotRects, bool marked,
                                             bool current) const
{
    const QSize size = previewSize();
    const qreal dpr = std::max<qreal>(1.0, devicePixelRatioF());
    QImage image(QSize(int(std::lround(size.width() * dpr)), int(std::lround(size.height() * dpr))),
                 QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QRectF sheet(0.5, 0.5, size.width() - 1.0, size.height() - 1.0);
    painter.setPen(QPen(QColor(0, 0, 0, 70), 1.0));
    painter.setBrush(Qt::white);
    painter.drawRoundedRect(sheet, 3.0, 3.0);

    const QSizeF mm = pageMm();
    const double scaleX = sheet.width() / mm.width();
    const double scaleY = sheet.height() / mm.height();

    if (slotRects.isEmpty()) {
        painter.setPen(QPen(QColor(0, 0, 0, 55), 1.0, Qt::DashLine));
        painter.drawLine(sheet.topLeft() + QPointF(4, 4), sheet.bottomRight() - QPointF(4, 4));
        painter.drawLine(sheet.bottomLeft() + QPointF(4, -4), sheet.topRight() + QPointF(-4, 4));
    }

    QFont numberFont = painter.font();
    numberFont.setPixelSize(9);
    numberFont.setBold(true);
    painter.setFont(numberFont);

    for (int i = 0; i < slotRects.size(); ++i) {
        const QRectF &slot = slotRects.at(i);
        const QRectF box(sheet.left() + slot.x() * scaleX, sheet.top() + slot.y() * scaleY,
                         slot.width() * scaleX, slot.height() * scaleY);
        if (box.width() < 2.0 || box.height() < 2.0)
            continue;
        QPainterPath clip;
        clip.addRoundedRect(box, 2.0, 2.0);
        painter.save();
        painter.setClipPath(clip);
        const QImage photo = m_request.photos.value(i);
        const bool empty = photo.isNull();
        if (!empty) {
            const QSize target((box.size() * dpr).toSize());
            const QImage scaled =
                photo.scaled(target, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
            const int cropX = std::max(0, (scaled.width() - target.width()) / 2);
            const int cropY = std::max(0, (scaled.height() - target.height()) / 2);
            painter.drawImage(box, scaled, QRectF(cropX, cropY, target.width(), target.height()));
        } else {
            painter.fillRect(box, QColor(0xe4, 0xe8, 0xef));
        }
        painter.restore();

        painter.setPen(QPen(empty ? QColor(0x00, 0x7a, 0xff, 120) : QColor(0, 0, 0, 45), 1.0,
                            empty ? Qt::DashLine : Qt::SolidLine));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box, 2.0, 2.0);

        if (box.width() >= kNumberBadge + 3 && box.height() >= kNumberBadge + 3) {
            const QRectF badge(box.left() + 3.0, box.top() + 3.0, kNumberBadge, kNumberBadge);
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 155));
            painter.drawEllipse(badge);
            painter.setPen(Qt::white);
            painter.drawText(badge, Qt::AlignCenter, QString::number(i + 1));
        }
    }

    if (current) {
        const QRectF ring(sheet.left() + 4.0, sheet.bottom() - 17.0, 12.0, 12.0);
        painter.setPen(QPen(palette().color(QPalette::Highlight), 1.6));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(ring, 2.0, 2.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().color(QPalette::Highlight));
        painter.drawEllipse(ring.center(), 2.2, 2.2);
    }

    if (marked) {
        const QRectF badge(sheet.right() - 20.0, sheet.bottom() - 20.0, 15.0, 15.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().color(QPalette::Highlight));
        painter.drawEllipse(badge);
        painter.setPen(palette().color(QPalette::HighlightedText));
        QFont checkFont = painter.font();
        checkFont.setPixelSize(10);
        checkFont.setBold(true);
        painter.setFont(checkFont);
        painter.drawText(badge, Qt::AlignCenter, QStringLiteral("\u2713"));
    }

    return QPixmap::fromImage(image);
}

void TemplateBrowserDialog::refreshSelection()
{
    const QString chosenLabel = QCoreApplication::translate("Printypo", "Selected");
    const QString currentLabel = QCoreApplication::translate("Printypo", "Current layout");
    const QString currentId = effectiveLayoutId();
    for (int i = 0; i < m_tiles.size() && i < m_grid->count(); ++i) {
        TemplateTileState &tile = m_tiles[i];
        const bool chosen = tile.id == m_selectedId && tile.mapped;
        const bool current = tile.id == currentId;
        QPixmap pixmap = tile.preview;
        if (chosen && current) {
            if (tile.markedCurrent.isNull())
                tile.markedCurrent = renderPreview(tile.slotRects, true, true);
            pixmap = tile.markedCurrent;
        } else if (chosen) {
            if (tile.marked.isNull())
                tile.marked = renderPreview(tile.slotRects, true, false);
            pixmap = tile.marked;
        } else if (current) {
            if (tile.current.isNull())
                tile.current = renderPreview(tile.slotRects, false, true);
            pixmap = tile.current;
        }
        QListWidgetItem *item = m_grid->item(i);
        item->setIcon(QIcon(pixmap));
        QStringList states;
        if (chosen)
            states.append(chosenLabel);
        if (current)
            states.append(currentLabel);
        item->setData(Qt::AccessibleDescriptionRole, states.join(QStringLiteral(" · ")));
    }
}

int TemplateBrowserDialog::indexOfTemplate(const QString &id) const
{
    if (id.isEmpty())
        return -1;
    for (int i = 0; i < m_tiles.size(); ++i) {
        if (m_tiles.at(i).id == id)
            return i;
    }
    return -1;
}

const CollageTemplate *TemplateBrowserDialog::templateFor(const QString &id) const
{
    return CollageTemplates::instance().find(id);
}

int TemplateBrowserDialog::templateTileCount() const { return int(m_tiles.size()); }

QStringList TemplateBrowserDialog::templateIds() const
{
    QStringList ids;
    ids.reserve(m_tiles.size());
    for (const TemplateTileState &tile : m_tiles)
        ids.append(tile.id);
    return ids;
}

void TemplateBrowserDialog::selectTemplate(const QString &id)
{
    const int index = indexOfTemplate(id);
    if (index >= 0)
        m_grid->setCurrentRow(index);
}

QString TemplateBrowserDialog::selectedTemplateId() const { return m_selectedId; }

QString TemplateBrowserDialog::templateLabel(const QString &id) const
{
    const CollageTemplate *t = templateFor(id);
    return t ? collageLabel(*t) : QString();
}

QString TemplateBrowserDialog::templateAccessibleName(const QString &id) const
{
    const CollageTemplate *t = templateFor(id);
    if (!t)
        return QString();
    return QStringLiteral("%1 · %2").arg(countLabel(t->photoCount), collageLabel(*t));
}

QString TemplateBrowserDialog::templateAccessibleDescription(const QString &id) const
{
    const int index = indexOfTemplate(id);
    if (index < 0 || index >= m_grid->count())
        return QString();
    return m_grid->item(index)->data(Qt::AccessibleDescriptionRole).toString();
}

QImage TemplateBrowserDialog::templateTileImage(const QString &id) const
{
    const int index = indexOfTemplate(id);
    if (index < 0)
        return QImage();
    const TemplateTileState &tile = m_tiles.at(index);
    const bool chosen = tile.id == m_selectedId && tile.mapped;
    const bool current = tile.id == effectiveLayoutId();
    if (chosen && current && !tile.markedCurrent.isNull())
        return tile.markedCurrent.toImage();
    if (chosen && !tile.marked.isNull())
        return tile.marked.toImage();
    if (current && !tile.current.isNull())
        return tile.current.toImage();
    return tile.preview.toImage();
}

bool TemplateBrowserDialog::templateMarkedChosen(const QString &id) const
{
    const int index = indexOfTemplate(id);
    return index >= 0 && m_tiles.at(index).id == m_selectedId && m_tiles.at(index).mapped;
}

bool TemplateBrowserDialog::templateIsCurrent(const QString &id) const
{
    const QString current = effectiveLayoutId();
    return !current.isEmpty() && id == current && indexOfTemplate(id) >= 0;
}

QString TemplateBrowserDialog::currentLayoutId() const { return effectiveLayoutId(); }

QString TemplateBrowserDialog::currentLayoutText() const
{
    if (!m_currentLabel || !m_currentLabel->isVisible())
        return QString();
    return m_currentLabel->text();
}

bool TemplateBrowserDialog::templateMapped(const QString &id) const
{
    const int index = indexOfTemplate(id);
    return index >= 0 && m_tiles.at(index).mapped;
}

QString TemplateBrowserDialog::gridAccessibleName() const
{
    return QStringLiteral("%1 · %2").arg(windowTitle(), paperLabel(m_request.paper));
}

bool TemplateBrowserDialog::applyEnabled() const
{
    return m_applyButton && m_applyButton->isEnabled();
}

QString TemplateBrowserDialog::paperMessageText() const
{
    return m_paperLabel && m_paperLabel->isVisible() ? m_paperLabel->text() : QString();
}

QString TemplateBrowserDialog::positionNoticeText() const
{
    return m_noticeLabel && m_noticeLabel->isVisible() ? m_noticeLabel->text() : QString();
}

QString TemplateBrowserDialog::applyErrorText() const
{
    return m_errorLabel && m_errorLabel->isVisible() ? m_errorLabel->text() : QString();
}

QString TemplateBrowserDialog::positionNotice(const TemplateTileState &tile) const
{
    const CollageTemplate *t = templateFor(tile.id);
    if (!t)
        return QString();

    const Page page = requestPage();
    SlotLayoutEngine::Report report;
    auto applied = page.layoutId == t->id
                       ? SlotLayoutEngine::applyTemplateKeeping(page, *t, &report)
                       : SlotLayoutEngine::applyTemplate(page, *t, &report);
    if (!applied)
        return QString();
    if (applied.value() == page) {
        return QCoreApplication::translate("Printypo", "This layout is already on the page.");
    }

    QString notice;
    const bool crops = !report.cropResetIds.isEmpty();
    const bool rotations = !report.rotationResetIds.isEmpty();
    if (crops && rotations) {
        notice = QCoreApplication::translate(
            "Printypo", "The new layout puts every photo in its own place, and both the crops "
                        "and the rotation are adjusted to it.");
    } else if (crops) {
        notice = QCoreApplication::translate(
            "Printypo",
            "The new layout puts every photo in its own place, and the crops are adjusted to it.");
    } else if (rotations) {
        notice = QCoreApplication::translate(
            "Printypo",
            "The new layout puts every photo in its own place, and the rotation is set to zero.");
    } else {
        notice = QCoreApplication::translate("Printypo",
                                             "The new layout puts every photo in its own place.");
    }
    if (report.emptySlotsAfter > 0) {
        notice +=
            QLatin1Char(' ') + QCoreApplication::translate("Printypo", "%n empty cell remains.",
                                                           nullptr, report.emptySlotsAfter);
    }
    if (!report.leftFreeIds.isEmpty()) {
        notice +=
            QLatin1Char(' ') + QCoreApplication::translate("Printypo", "%n photo stays free.",
                                                           nullptr, int(report.leftFreeIds.size()));
    }
    return notice;
}

void TemplateBrowserDialog::refreshStatus()
{
    const int index = indexOfTemplate(m_selectedId);
    const TemplateTileState *tile = index >= 0 ? &m_tiles.at(index) : nullptr;

    m_subtitle->setText(QStringLiteral("%1 · %2").arg(
        paperLabel(m_request.paper), m_request.landscape
                                         ? QCoreApplication::translate("Printypo", "Landscape")
                                         : QCoreApplication::translate("Printypo", "Portrait")));

    QString currentLine;
    if (const CollageTemplate *current = templateFor(effectiveLayoutId())) {
        currentLine = QCoreApplication::translate("Printypo", "Current layout: %1")
                          .arg(collageLabel(*current));
    }
    m_currentLabel->setText(currentLine);
    m_currentLabel->setAccessibleName(currentLine);
    m_currentLabel->setVisible(!currentLine.isEmpty());

    QString paperMessage;
    if (tile && !tile->mapped) {
        paperMessage = tile->paperMessage;
    } else if (!tile) {
        for (const TemplateTileState &candidate : m_tiles) {
            if (!candidate.mapped) {
                paperMessage = candidate.paperMessage;
                break;
            }
        }
    }
    m_paperLabel->setText(paperMessage);
    m_paperLabel->setAccessibleName(paperMessage);
    m_paperLabel->setVisible(!paperMessage.isEmpty());

    const QString notice = tile && tile->mapped ? positionNotice(*tile) : QString();
    m_noticeLabel->setText(notice);
    m_noticeLabel->setAccessibleName(notice);
    m_noticeLabel->setVisible(!notice.isEmpty());

    m_errorLabel->setText(m_applyError);
    m_errorLabel->setAccessibleName(m_applyError);
    m_errorLabel->setVisible(!m_applyError.isEmpty());

    m_applyButton->setEnabled(tile && tile->mapped);

    announce();
}

void TemplateBrowserDialog::announce()
{
    QStringList lines;
    for (const QLabel *label : {m_currentLabel, m_paperLabel, m_noticeLabel, m_errorLabel}) {
        if (label && label->isVisible() && !label->text().isEmpty())
            lines.append(label->text());
    }
    const QString guidance = lines.join(QLatin1Char(' '));
    if (guidance == m_announced)
        return;
    const bool hadGuidance = !m_announced.isEmpty();
    m_announced = guidance;
    setAccessibleDescription(guidance);
    if (hadGuidance && !guidance.isEmpty() && isVisible()) {
        QAccessibleEvent alert(this, QAccessible::Alert);
        QAccessible::updateAccessibility(&alert);
    }
}

void TemplateBrowserDialog::reportApplyFailure(const QString &message)
{
    m_applyError = message;
    refreshStatus();
}

void TemplateBrowserDialog::chooseSelected()
{
    const int index = indexOfTemplate(m_selectedId);
    if (index < 0 || !m_tiles.at(index).mapped || !applyEnabled())
        return;
    emit templateChosen(m_selectedId);
}

void TemplateBrowserDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    QAbstractButton *chip = m_chipGroup->checkedButton();
    if (m_grid->currentRow() < 0 && chip)
        chip->setFocus();
    else
        m_grid->setFocus();
}

}
