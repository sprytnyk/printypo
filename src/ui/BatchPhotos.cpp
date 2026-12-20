#include "MainWindow.h"

#include "SheetToolsDialog.h"

#include <QCollator>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFormLayout>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QPromise>
#include <QPushButton>
#include <QStandardItemModel>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <utility>

namespace pp {

namespace {

struct BatchPhoto {
    PhotoSource source;
    QSize pixels;
    QImage preview;
};

using BatchPhotosResult = Result<QList<BatchPhoto>>;

void readBatchPhotos(QPromise<BatchPhotosResult> &promise, const QStringList &paths,
                     const ColorRecipe &recipe)
{
    QList<BatchPhoto> photos;
    photos.reserve(paths.size());
    ImageStore store;
    for (const QString &path : paths) {
        if (promise.isCanceled())
            return;
        const auto reportError = [&promise, &path](const Error &problem) {
            const QString message =
                QFileInfo(path).fileName() + QLatin1Char('\n') + problem.message;
            promise.addResult(error(problem.code, message));
        };
        const auto source = store.load(path, ImportPolicy{});
        if (!source) {
            reportError(source.error());
            return;
        }
        const auto preview = store.srgb(source.value(), recipe, 480);
        if (!preview) {
            reportError(preview.error());
            return;
        }
        photos.append({{source->path, source->sha256}, source->size(), preview.value()});
        store.clear();
    }
    promise.addResult(BatchPhotosResult(std::move(photos)));
}

QRectF batchPhotoArea(const SheetLayout::Sheet &sheet, bool borderless)
{
    const double margin = borderless ? 0.0 : 5.0;
    return QRectF(margin, margin, sheet.width - 2.0 * margin, sheet.height - 2.0 * margin);
}

Frame makeBatchFrame(const BatchPhoto &photo, const QRectF &area)
{
    Frame frame;
    frame.sourcePath = photo.source.path;
    frame.sourceSha256 = photo.source.sha256;
    frame.fit = FitMode::Fill;
    frame.autoPlaced = false;
    frame.pageMarginMm = area.left();
    frame.cx = area.center().x();
    frame.cy = area.center().y();
    const QSize pixels = photo.pixels;
    const bool photoIsLandscape = pixels.width() > pixels.height();
    const bool rotate = pixels.width() != pixels.height() && area.width() != area.height() &&
                        photoIsLandscape != (area.width() > area.height());
    frame.width = rotate ? area.height() : area.width();
    frame.height = rotate ? area.width() : area.height();
    frame.angleDeg = rotate ? 90.0 : 0.0;
    return frame;
}

}

void MainWindow::addPhotosAsBatch()
{
    createPhotoBatch(QFileDialog::getOpenFileNames(
        this, QCoreApplication::translate("Printypo", "Add as batch"), QString(),
        QCoreApplication::translate("Printypo", "Photos (*.jpg *.jpeg *.png *.JPG *.JPEG *.PNG)")));
}

void MainWindow::createPhotoBatch(QStringList paths)
{
    if (paths.isEmpty())
        return;

    const QList<PaperSpec> papers = papersForQueue(m_queue);
    if (papers.isEmpty()) {
        showProblem(QCoreApplication::translate(
            "Printypo", "We cannot print on this paper. Choose another paper."));
        return;
    }

    QCollator order{QLocale(QLocale::English)};
    order.setNumericMode(true);
    std::stable_sort(
        paths.begin(), paths.end(), [&order](const QString &left, const QString &right) {
            return order.compare(QFileInfo(left).fileName(), QFileInfo(right).fileName()) < 0;
        });

    DocumentSnapshot batch = m_controller.document();
    batch.currentPage = 0;
    batch.pages.clear();
    batch.recipe.tone = PhotoTone{};

    QDialog dialog(this);
    dialog.setObjectName(QStringLiteral("batchPhotosDialog"));
    dialog.setWindowTitle(QCoreApplication::translate("Printypo", "Add as batch"));
    dialog.resize(760, 620);
    auto *layout = new QVBoxLayout(&dialog);
    auto *form = new QFormLayout;
    layout->addLayout(form);
    const auto addField = [form](const QString &label, QWidget *field) {
        field->setAccessibleName(label);
        form->addRow(label, field);
    };

    auto *paperChoice = new QComboBox(&dialog);
    paperChoice->setObjectName(QStringLiteral("batchPhotosPaper"));
    for (const PaperSpec &choice : papers)
        paperChoice->addItem(paperLabel(choice), choice.name);
    const int currentPaperIndex = int(papers.indexOf(currentPaper()));
    paperChoice->setCurrentIndex(std::max(0, currentPaperIndex));
    addField(QCoreApplication::translate("Printypo", "Paper"), paperChoice);

    auto *layoutChoice = new QComboBox(&dialog);
    layoutChoice->setObjectName(QStringLiteral("batchPhotosLayout"));
    layoutChoice->addItem(QCoreApplication::translate("Printypo", "5 mm border"), false);
    layoutChoice->addItem(QCoreApplication::translate("Printypo", "Borderless"), true);
    addField(QCoreApplication::translate("Printypo", "Layout"), layoutChoice);

    auto *navigation = new QHBoxLayout;
    auto *previous = new QPushButton(QStringLiteral("<"), &dialog);
    previous->setObjectName(QStringLiteral("batchPhotosPrevious"));
    previous->setAccessibleName(QCoreApplication::translate("Printypo", "Previous page"));
    auto *next = new QPushButton(QStringLiteral(">"), &dialog);
    next->setObjectName(QStringLiteral("batchPhotosNext"));
    next->setAccessibleName(QCoreApplication::translate("Printypo", "Next page"));
    for (auto *button : {previous, next}) {
        button->setToolTip(button->accessibleName());
        button->setFixedWidth(30);
        button->setAutoDefault(false);
        button->setFocusPolicy(Qt::TabFocus);
        button->setEnabled(false);
    }

    const QString position = QStringLiteral("%1 / %2");
    auto *photoNumber = new QLabel(position.arg(1).arg(paths.size()), &dialog);
    photoNumber->setObjectName(QStringLiteral("batchPhotosPreviewNumber"));
    photoNumber->setAlignment(Qt::AlignCenter);
    photoNumber->setMinimumWidth(
        photoNumber->fontMetrics().horizontalAdvance(position.arg(paths.size()).arg(paths.size())));
    navigation->addWidget(previous);
    navigation->addWidget(photoNumber);
    navigation->addWidget(next);
    navigation->addStretch();
    form->addRow(QCoreApplication::translate("Printypo", "Preview"), navigation);

    auto *status = new QLabel(QCoreApplication::translate("Printypo", "Processing…"), &dialog);
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto *preview = new SheetPreview(&dialog);
    layout->addWidget(preview, 1);

    auto *buttons = new QDialogButtonBox(&dialog);
    auto *create = buttons->addButton(
        QCoreApplication::translate("Printypo", "Create %n page", nullptr, int(paths.size())),
        QDialogButtonBox::AcceptRole);
    create->setObjectName(QStringLiteral("batchPhotosCreate"));
    create->setDefault(true);
    create->setEnabled(false);
    auto *cancel = buttons->addButton(QCoreApplication::translate("Printypo", "Cancel"),
                                      QDialogButtonBox::RejectRole);
    cancel->setAutoDefault(false);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    QList<BatchPhoto> photos;
    qsizetype previewIndex = 0;
    bool landscape = m_landscape;
    const auto updatePreview = [&] {
        const PaperSpec &paper = papers.at(paperChoice->currentIndex());
        if (m_autoOrientation && !photos.isEmpty())
            landscape = paper.landscapeForPhoto(photos.first().pixels, m_landscape);
        const auto *printer = printerByQueue(m_queue);
        const bool borderlessAvailable =
            !printer || PrinterAdapter::supportsBorderless(
                            *printer, paper, landscape, m_mediaTypeCombo->currentData().toString());
        if (auto *model = qobject_cast<QStandardItemModel *>(layoutChoice->model()))
            model->item(1)->setEnabled(borderlessAvailable);
        const bool borderless = layoutChoice->currentData().toBool();
        if (borderless && !borderlessAvailable) {
            layoutChoice->setCurrentIndex(0);
            return;
        }
        if (photos.isEmpty())
            return;
        const auto sheet = SheetLayout::sheetOf(paper, landscape);
        const QRectF area = batchPhotoArea(sheet, borderless);
        const bool fits = area.isValid();
        create->setEnabled(fits);
        photoNumber->setText(position.arg(previewIndex + 1).arg(photos.size()));
        previous->setEnabled(previewIndex > 0);
        next->setEnabled(previewIndex + 1 < photos.size());
        preview->setSheetMm(sheet);
        if (!fits) {
            preview->setFrames({}, {});
            status->setText(
                QCoreApplication::translate("Printypo", "The paper size is not valid."));
            return;
        }
        const BatchPhoto &photo = photos.at(previewIndex);
        preview->setFrames({makeBatchFrame(photo, area)}, {photo.preview});
        status->setText(QFileInfo(photo.source.path).fileName());
    };
    connect(paperChoice, &QComboBox::currentIndexChanged, &dialog, updatePreview);
    connect(layoutChoice, &QComboBox::currentIndexChanged, &dialog, updatePreview);
    updatePreview();
    connect(previous, &QPushButton::clicked, &dialog, [&] {
        --previewIndex;
        updatePreview();
    });
    connect(next, &QPushButton::clicked, &dialog, [&] {
        ++previewIndex;
        updatePreview();
    });

    QFutureWatcher<BatchPhotosResult> watcher;
    connect(&watcher, &QFutureWatcher<BatchPhotosResult>::finished, &dialog, [&] {
        BatchPhotosResult result = watcher.result();
        if (!result) {
            status->setText(result.error().message);
            return;
        }
        photos = std::move(result.value());
        updatePreview();
    });
    watcher.setFuture(QtConcurrent::run(readBatchPhotos, paths, batch.recipe));
    if (dialog.exec() != QDialog::Accepted) {
        watcher.cancel();
        return;
    }

    if (!canReplaceProject(QCoreApplication::translate(
            "Printypo", "Save the current project before creating the batch?")))
        return;

    const PaperSpec &selected = papers.at(paperChoice->currentIndex());
    const bool borderless = layoutChoice->currentData().toBool();
    const QRectF area = batchPhotoArea(SheetLayout::sheetOf(selected, landscape), borderless);
    for (const BatchPhoto &photo : std::as_const(photos)) {
        Frame frame = makeBatchFrame(photo, area);
        frame.id = makeId(QStringLiteral("frame"));
        Page page;
        page.id = makeId(QStringLiteral("page"));
        page.paper = selected;
        page.landscape = landscape;
        page.borderlessOverride = borderless ? BorderlessOverride::On : BorderlessOverride::Off;
        page.frames.append(frame);
        batch.pages.append(page);
    }

    prepareForPageChange();
    m_pageView->clearSelection();
    m_projectPath.clear();
    m_projectLock.reset();
    m_dirty = true;
    m_controller.setDocument(batch);
    useNormalIfDraftUnavailable();
    m_checkpointTimer->start();
    updateTitle();
}

}
