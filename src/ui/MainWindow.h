#pragma once

#include "CanvasController.h"
#include "DesktopPortal.h"
#include "Document.h"
#include "ImageSource.h"
#include "JobController.h"
#include "PageRenderer.h"
#include "PagesPanel.h"
#include "PaperCatalog.h"
#include "PrintBackend.h"
#include "PrinterPresetRepository.h"
#include "ProjectRepository.h"
#include "RecoveryStore.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QListWidget>
#include <QMainWindow>
#include <QPixmap>
#include <QSet>
#include <QVariant>

#include <QFutureWatcher>

#include <functional>
#include <memory>
#include <optional>
#include <stop_token>

class QAbstractButton;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QDrag;
class QDragEnterEvent;
class QDragLeaveEvent;
class QDragMoveEvent;
class QDropEvent;
class QKeyEvent;
class QLabel;
class QLockFile;
class QMenu;
class QMouseEvent;
class QPlainTextEdit;
class QPushButton;
class QSlider;
class QSpinBox;
class QTabWidget;
class QTimer;
class QToolBar;
class QToolButton;

namespace pp {

class PaperLegend;
class SheetToolsDialog;
class TemplateBrowserDialog;

bool resolvedBorderless(const Page &page, bool printerBorderless);

inline constexpr char kFrameMimeType[] = "application/x-printypo-frame";

inline constexpr char kSourceMimeType[] = "application/x-printypo-source";

enum PhotoListRole { FrameIdRole = Qt::UserRole, UnusedPathRole, UnusedShaRole };

QByteArray encodePhotoSourcePayload(const PhotoSource &source);
std::optional<PhotoSource> decodePhotoSourcePayload(const QByteArray &payload);

class PhotoListWidget : public QListWidget
{
    Q_OBJECT

public:
    explicit PhotoListWidget(QWidget *parent = nullptr);

    QMimeData *dragDataForItem(const QListWidgetItem *item) const;

    std::function<void(QDrag *)> dragRunner;

signals:
    void addSelectedRequested();

protected:
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    QPoint m_dragStart;
};

class PageView : public QWidget
{
    Q_OBJECT

public:
    explicit PageView(QWidget *parent = nullptr);
    ~PageView() override;

    void setDocument(const DocumentSnapshot &document);
    void setPageImages(const PageImages &images);
    void setFrameImages(const QHash<QString, QImage> &images);
    void setViewZoom(double zoom);
    double viewZoom() const { return m_viewZoom; }
    void setSelectedFrame(const QString &frameId);
    QString selectedFrame() const { return m_selectedId; }
    void setSelectedSlot(const QString &slotId);
    QString selectedSlot() const { return m_selectedSlotId; }
    const QSet<QString> &selectedCells() const { return m_selectedCellIds; }
    void setSelectedText(const QString &textId);
    QString selectedText() const { return m_selectedTextId; }
    bool allSelected() const { return m_allSelected; }
    void clearSelection();
    QString emptyHint() const { return m_emptyHint; }
    QString cropHint() const;
    void flushWheelBurst();
    enum class SlotState { Filled, Empty, Loading, Missing };
    SlotState slotState(const QString &slotId) const;
    void setUnavailableFrames(const QSet<QString> &frameIds);
    QRectF slotRect(const QString &slotId) const;
    QString slotAtWidget(const QPointF &widgetPoint) const;
    QString dropCue() const { return m_dropCue; }
    void dragEnterForTest(QDragEnterEvent *event) { dragEnterEvent(event); }
    void dragMoveForTest(QDragMoveEvent *event) { dragMoveEvent(event); }
    void dragLeaveForTest(QDragLeaveEvent *event) { dragLeaveEvent(event); }
    void dropForTest(QDropEvent *event) { dropEvent(event); }
    void setCropMode(bool enabled);
    void setCropZoom(double zoom);
    bool cropMode() const { return m_cropMode; }
    void setEmptyHint(const QString &text);
    void setPrintPreview(const QRectF &printableMm, const QRectF &driverPageMm);
    void setThemeColors(const QColor &canvas, const QColor &border, const QColor &shadow);
    void setBusyOverlay(bool busy);

    QSizeF pageMm() const;
    QRectF pageRect() const;
    QImage composedImage() const;
    QSize composedRasterSize() const { return m_composed.size(); }

    quint64 compositionCount() const { return m_compositions; }
    quint64 compositionRequestCount() const { return m_composeRequests; }
    bool compositionPending() const;
    void failCompositionsForTest(bool fail) { m_failCompositions = fail; }
    void setComposeDelayForTest(int milliseconds) { m_composeDelayMs = milliseconds; }
    void retryComposition();

    std::function<void(const QString &)> onSelectionChanged;
    std::function<void(const QString &)> onSlotSelectionChanged;
    std::function<void()> onCellSelectionChanged;
    std::function<void()> onTextSelectionChanged;
    std::function<void()> onTextEditRequested;
    std::function<void(const TextItem &)> onTextMoved;
    std::function<void(const Frame &)> onFrameCommitted;
    std::function<void()> onDeleteRequested;
    std::function<void(double)> onCropZoomChanged;
    std::function<void(const QStringList &, const QString &)> onFilesDroppedAt;
    std::function<void(Frame, const QPointF &)> onPhotoPasted;
    std::function<void(const TextItem &)> onTextPasted;
    std::function<void(const QString &, const QString &, const QPointF &)> onFrameDroppedAt;
    std::function<void(const PhotoSource &, const QString &, const QPointF &)> onSourceDroppedAt;
    std::function<void(double)> onViewZoomChanged;
    std::function<void(bool)> onCropModeChanged;
    std::function<void()> onCancelBusy;

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void changeEvent(QEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void mouseDoubleClickEvent(QMouseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dragMoveEvent(QDragMoveEvent *event) override;
    void dragLeaveEvent(QDragLeaveEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    enum class DragKind {
        None,
        Move,
        Resize,
        Rotate,
        CropPan,
        MoveText,
    };

    struct DragState {
        DragKind kind = DragKind::None;
        int handle = -1;
        QPointF startPage;
        TextItem startText;
        Frame startFrame;
        QSize pixels;
        bool changed = false;
    };

    struct ComposeJob {
        quint64 generation = 0;
        quint64 revision = 0;
        DocumentSnapshot document;
        PageImages images;
        QSizeF pageMm;
        QSize pixels;
        int delayMs = 0;
        bool forceFailure = false;
        std::shared_ptr<std::stop_source> stop;
    };

    struct ComposeResult {
        QImage image;
        QSizeF pageMm;
        quint64 generation = 0;
        quint64 revision = 0;
        bool cancelled = false;
    };

    const Frame *selectedFramePtr() const;
    const TextItem *selectedTextPtr() const;
    void moveText(const TextItem &item);
    void selectTextOnCanvas(const QString &id);
    const Page *currentPage() const;
    QRect canvasRect() const;
    bool canvasContains(const QPointF &position) const;
    void paintRulers(QPainter &painter, const QRectF &page) const;
    void setRulerPointer(std::optional<QPointF> position);
    QTransform pageToWidget() const;
    QPointF widgetToPage(const QPointF &point) const;
    QPolygonF frameQuadWidget(const Frame &frame) const;
    int hitFrame(const QPointF &widgetPoint) const;
    int hitSlot(const QPointF &widgetPoint) const;
    int hitHandle(const QPointF &widgetPoint) const;
    SlotState slotStateFor(const Slot &slot) const;
    void paintSlotOverlays(QPainter &painter, const Page &page) const;

    QColor handleOutlineColor() const;
    void updateAccessibleDescription();
    void setCellSelection(QSet<QString> cellIds);
    void toggleCellSelection(const QString &slotId);
    void selectAllOnCanvas();
    void copySelection() const;
    void pasteSelection();
    void updateDropCue();
    void beginDrag(DragKind kind, int handle, const QPointF &pagePoint, const Frame &frame);
    void ensureComposed() const;
    void startCompose() const;
    void handleComposeFinished();
    void installCompose(const ComposeResult &result);
    void contentChanged(bool supersede);
    bool dragActive() const;
    bool interactionActive() const;
    bool isPanning() const { return m_panButton != Qt::NoButton; }
    bool spacePanReady() const { return m_spaceHeld && m_viewZoom > 1.0; }
    bool interactionPulseActive() const;
    bool cropZoomPulseActive() const;
    bool nudgePulseActive() const;
    bool buildAllowed() const;
    void cancelInteraction(bool commitEdit);
    QSize targetRasterSize() const;
    QSize gestureRasterSize() const;
    bool rasterMatchesTarget() const;
    void settleRaster();
    void scheduleSettle();
    static QSize capRasterSize(QSize pixels, qint64 maxPixels);
    static ComposeResult composePage(const ComposeJob &job);
    void updateLiveFrame(const Frame &frame, bool markDragChanged = true);
    Frame draggedFrame(const QPointF &pagePoint, bool fine) const;
    void previewCropZoom(Frame frame, const QPointF &anchor, double factor);
    void flushWheelZoom();
    void positionBusyOverlay();

    DocumentSnapshot m_document;
    PageImages m_images;
    QSet<QString> m_unavailable;
    QString m_selectedId;
    QString m_selectedTextId;
    QString m_selectedSlotId;
    QSet<QString> m_selectedCellIds;
    QString m_dropSlotId;
    QString m_dropCue;
    QString m_accessibleBase;
    QString m_emptyHint;
    bool m_allSelected = false;
    bool m_cropMode = false;
    double m_viewZoom = 1.0;
    QPointF m_viewPan;
    std::optional<QPointF> m_rulerPointer;
    bool m_spaceHeld = false;
    Qt::MouseButton m_panButton = Qt::NoButton;
    QPointF m_panPosition;
    DragState m_drag;
    QElapsedTimer m_cropZoomPulse;
    QElapsedTimer m_nudgePulse;
    QTimer *m_zoomTimer = nullptr;
    QString m_zoomFrameId;
    Frame m_zoomStartFrame;
    Frame m_zoomCurrentFrame;

    QColor m_canvasColor{0xd9, 0xd9, 0xde};
    QColor m_pageBorderColor{0xc7, 0xc7, 0xcc};
    QColor m_pageShadowColor{0, 0, 0, 38};
    mutable QImage m_composed;
    QRectF m_printableAreaMm;
    QRectF m_driverPageMm;
    mutable QSizeF m_composedPageMm;
    mutable bool m_contentDirty = true;
    mutable bool m_composeFailed = false;
    mutable int m_composeDelayMs = 0;
    mutable int m_blankRetries = 0;
    mutable quint64 m_contentRevision = 1;
    mutable quint64 m_composeGeneration = 0;
    mutable quint64 m_handledGeneration = 0;
    mutable quint64 m_composeRequests = 0;
    mutable quint64 m_compositions = 0;
    mutable bool m_failCompositions = false;
    mutable bool m_composeInFlight = false;
    mutable QFutureWatcher<ComposeResult> *m_composeWatcher = nullptr;
    mutable std::shared_ptr<std::stop_source> m_activeStop;
    QTimer *m_settleTimer = nullptr;
    QWidget *m_busyOverlay = nullptr;
    QLabel *m_busyLabel = nullptr;
    QPushButton *m_busyCancel = nullptr;
};

class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr,
                        std::shared_ptr<PrintBackend> backend = createPrintBackend(),
                        std::shared_ptr<ProjectRepository> projects = createProjectRepository(),
                        PrinterPresetRepository presets = {});
    ~MainWindow() override;

    static bool activateOpenProject(const QString &path, const MainWindow *except = nullptr);
    DocumentSnapshot document() const { return m_controller.document(); }
    QString selectedSlot() const { return m_selectedSlotId; }

    bool previewPending() const;
    bool waitForPreview(int timeoutMs = 5000);
    bool showingOriginal() const { return m_showOriginal; }
    bool originalPreviewPending() const { return m_originalJobActive; }
    int originalRenderCountForTest() const { return m_originalRenderCount; }

    bool confirmCutGuides();
    bool confirmCutGuides(const DocumentSnapshot &document);
    bool confirmCutGuides(const DocumentSnapshot &document, const QList<int> &pageNumbers);
    Result<void> applySheetEdit(const ApplyLayoutEdit &edit);
    QUndoStack *undoStackForTest() { return m_controller.undoStack(); }
    QHash<QString, QImage> previewImagesForTest() const { return m_previewImages; }
    QSet<QString> unavailableFramesForTest() const { return m_unavailableFrames; }
    bool borderlessConsistentForTest() const
    {
        return projectBorderlessConsistent(m_controller.document());
    }
    void removeUnusedPhotoForTest(const QString &path);
    QMenu *photoListMenuForTest(const QString &path);

public slots:
    void openProject(QString path = {});
    void addDroppedFiles(const QStringList &paths);

protected:
    void closeEvent(QCloseEvent *event) override;
    bool event(QEvent *event) override;

private:
    enum class SlotStyleField { Margin, Gutter };

private slots:
    void addPhotos();
    void addPhotosAsBatch();
    void createPhotoBatch(QStringList paths);
    void addPhotosToSelectedSlot();
    void addFilesToSelectedSlot(const QStringList &paths);
    void paperChanged(int index);
    void orientationChanged(int index);
    void printerChanged(int index);
    void qualityChanged(int index);
    void colorChanged(int index);
    void manageCustomPapers();
    void refreshPrinters(bool startup = false);
    void applyDiscoveredPrinters(const QList<pp::PrinterCapabilities> &printers);
    void onDocumentChanged();
    void selectFrame(const QString &frameId, bool fromList);
    void syncCropZoom(double zoom);
    void deleteSelected();
    void fitPage();
    void placePhoto(const QString &frameId, FitMode mode,
                    std::optional<double> requestedMargin = std::nullopt);
    void pageSelected(int index);
    void addPage();
    void duplicatePage();
    void removePage();
    void movePage(int delta);
    void reorderFrame(int delta);
    void savePdfCurrent();
    void savePdfAll();
    void saveProject();
    void saveProjectAs();
    void saveProjectTo(const QString &path);
    void savePortableCopy();
    void printNow();
    void toggleAutoTone(bool enabled);
    void brightnessChanged(int value);
    void imageRotationChanged(int degrees);
    void rotateImageBy(double degrees);
    void resetImageInsideFrame();
    void replaceFrameInSlot();
    void showOriginalPressed(bool pressed);
    void applySizeFromControls();
    void queueSlotStyle(SlotStyleField field);
    void flushSlotStyle();
    void cancelPendingStyle();
    void applySlotStyleField(SlotStyleField field);
    void addSlotToPage();
    void insertLayoutCell(const QString &splitId);
    void removeSlotFromPage();
    void dissolvePageLayout();
    void showDiagnostics();
    void restoreSettings();
    void applyLoadedProject(const pp::LoadedProject &loaded, bool recovery = false);
    void openTemplateBrowser();
    void openBatchCopies();
    void openAlignPhotos();
    void guidesChanged(int index);
    void borderlessChanged(int index);
    bool applyTemplate(const QString &templateId);

private:
    void addText(const TextItem *copiedText = nullptr);
    void editSelectedText();
    void deleteSelectedText();
    void moveSelectedText(const TextItem &item);
    std::optional<TextItem> selectedText() const;
    void syncTextActions();
    void managePrinterPresets();
    Result<void> applyPrinterPreset(const PrinterPreset &preset);
    void syncMediaTypes();
    void syncPrinterMargins();
    void showNoPrinter(const QString &detail = {});
    void turnOffUnsupportedBorderless();
    void useNormalIfDraftUnavailable();
    void showPrinterAvailability(const QString &detail = {});
    QList<PaperSpec> papersForQueue(const QString &queue) const;
    void buildUi();
    bool zoomMenuOpen() const;
    void finishPendingEdits();
    void addPrintSettings(QToolBar &toolbar);
    void buildMenus();
    void buildLanguageMenu(QMenu *parent);
    void rebuildUi();
    void setLanguage(const QString &code);
    void showAbout();
    bool addFilesAt(const QStringList &paths, const QString &slotId);
    bool placeSources(const QList<PhotoSource> &sources, const QString &slotId);
    void pastePhoto(Frame frame, const QPointF &sourceCellOffset);
    void dropFrameAt(const QString &frameId, const QString &slotId, const QPointF &pagePoint);
    void deleteCanvasSelection();
    bool appendUnusedSource(Page &page, const Frame &frame) const;
    void dropSourceAt(const PhotoSource &source, const QString &slotId, const QPointF &pagePoint);
    void removePhotosFromLibrary(const QSet<QString> &frameIds, const QList<PhotoSource> &sources);
    QMenu *buildPhotoListMenu(const PhotoSource &source);
    void showPhotoListMenu(const QPoint &pos);
    void loadUnusedThumbnails();
    QPixmap unusedThumbnail(const PhotoSource &source);
    QString unusedThumbnailKey(const PhotoSource &source) const;
    QPixmap missingThumbnail() const;
    void selectSlot(const QString &slotId);
    bool shouldOrientPage(const Page &page) const;
    std::optional<Frame> photoPayload(const QString &path, Page &page);
    void refreshPhotoList();
    void refreshPhotoThumbnails(const Page &page, const QList<int> &frameOrder,
                                const ColorRecipe &recipe);
    void rebuildPreviewImages();
    void startPreviewJob();
    void handlePreviewFinished();
    void matchPreviewsToFrames(const Page &page, const ColorRecipe &recipe);
    void startOriginalPreview(const Frame &frame);
    void handleOriginalPreviewFinished();
    void cancelPreviewWork();
    void updateBusyOverlay();
    QString sourceKeyFor(const Frame &frame) const;
    PageImages displayedPageImages() const;
    void updateResolutionHint(const Frame *frame);
    void syncFrameControls();
    void syncLayoutPanel();
    void syncSlotFacts(const Page &page, const QString &slotId);
    void updateInspectorTabs(const QString &frameId, const QString &slotId, bool cellsSelected);
    void setInspectorTab(int index);
    void syncImageRotationControls(const Frame &frame);
    void prepareForPageChange();
    std::shared_ptr<QLockFile> lockProject(const QString &path, ProjectAccess access);
    bool canReplaceProject(const QString &question);
    void syncPageTools();
    QString layoutDisplayName(const Page &page) const;
    void syncListSelection();
    void showProblem(const QString &message);
    void exportPdf(bool allPages);
    QString printSettingsReport(const DocumentSnapshot &document) const;
    void submitPrint(const DocumentSnapshot &document, const PrintTicket &ticket, QString settings);
    void updatePrintButton();
    void updateCutOffWarning();
    void applyTheme();
    void rebuildPaperCombo(const QString &selectedName);
    void ensurePaperInCombo(const PaperSpec &paper);
    void syncPrintControls();
    bool wantBorderless(const Page &page) const;
    QString chooseSavePath(const QString &title, const QString &baseName, const QString &suffix,
                           const QString &filter);
    void promptMissingSources(const QList<SourceIssue> &issues);
    void checkpointNow();
    Result<void> clearRecovery();
    void updateTitle();
    QString suggestedFileBaseName(const DocumentSnapshot &document) const;
    DocumentSnapshot projectForSave() const;
    ProjectPrintOptions currentPrintOptions() const;
    void syncProjectPrintOptions();
    void markProjectDirty();
    Frame makeInitialFrame(const SourceImage &source, const Page &page) const;
    QImage photoThumbnail(const Frame &frame, const ColorRecipe &recipe);
    QList<QImage> templatePhotoThumbnails(const Page &page);
    TemplateBrowserDialog *activeTemplateDialog() const;
    void syncTemplateDialog(const Page &page);
    QString photoCutOffWarning(const Page &page) const;
    PrintSelection printSelection(const DocumentSnapshot &document) const;
    bool projectPaperConsistent(const DocumentSnapshot &document) const;
    bool projectBorderlessConsistent(const DocumentSnapshot &document) const;
    std::optional<Frame> selectedFrame() const;
    PaperSpec currentPaper() const;
    const PrinterCapabilities *printerByQueue(const QString &queue) const;

    struct PreviewJob {
        quint64 generation = 0;
        DocumentSnapshot document;
        int pageIndex = 0;
        std::shared_ptr<std::stop_source> stop;
    };

    struct PreviewResult {
        quint64 generation = 0;
        int pageIndex = -1;
        QHash<QString, QImage> images;
        QHash<QString, QImage> thumbnails;
    };

    struct OriginalJob {
        quint64 generation = 0;
        QString sourceKey;
        QString sourcePath;
        QByteArray sha256;
        ColorRecipe recipe;
        std::shared_ptr<std::stop_source> stop;
    };

    struct OriginalResult {
        quint64 generation = 0;
        QString sourceKey;
        QImage image;
    };

    struct PrintAttempt {
        QString settings;
        QString result;
        QDateTime started = QDateTime::currentDateTime();
    };

    DesktopPortal m_desktop;
    CanvasController m_controller;
    ImageStore m_store;
    ImageStore m_printStore;

    PageView *m_pageView = nullptr;
    PhotoListWidget *m_photoList = nullptr;
    QHash<QString, QPixmap> m_unusedThumbnails;
    QTimer *m_thumbnailTimer = nullptr;
    int m_nextThumbnailRow = 0;
    QComboBox *m_printerCombo = nullptr;
    QComboBox *m_paperCombo = nullptr;
    QComboBox *m_mediaTypeCombo = nullptr;
    QVariantMap m_mediaByQueue;
    QComboBox *m_orientationCombo = nullptr;
    QComboBox *m_zoomCombo = nullptr;
    QComboBox *m_qualityCombo = nullptr;
    QComboBox *m_colorCombo = nullptr;
    QPushButton *m_customPaperButton = nullptr;
    QPushButton *m_addButton = nullptr;
    QLabel *m_fitHeading = nullptr;
    QLabel *m_fitHint = nullptr;
    QPushButton *m_fitButton = nullptr;
    QPushButton *m_fillButton = nullptr;
    QPushButton *m_cropWithoutResizingButton = nullptr;
    QPushButton *m_centreButton = nullptr;
    QPushButton *m_cropButton = nullptr;
    QWidget *m_cropZoomPanel = nullptr;
    QSlider *m_cropZoomSlider = nullptr;
    QLabel *m_cropZoomValue = nullptr;
    QPushButton *m_deleteButton = nullptr;
    QPushButton *m_forwardButton = nullptr;
    QAbstractButton *m_autoCheck = nullptr;
    QSlider *m_brightnessSlider = nullptr;
    QPushButton *m_originalButton = nullptr;
    QSpinBox *m_copiesSpin = nullptr;
    QPushButton *m_printButton = nullptr;
    QPushButton *m_batchButton = nullptr;
    QPushButton *m_alignButton = nullptr;
    QComboBox *m_guidesCombo = nullptr;
    QLabel *m_guidesHint = nullptr;
    QComboBox *m_borderlessCombo = nullptr;
    QPushButton *m_backwardButton = nullptr;
    QDoubleSpinBox *m_widthSpin = nullptr;
    QDoubleSpinBox *m_heightSpin = nullptr;
    QDoubleSpinBox *m_angleSpin = nullptr;
    double m_displayedWidthCm = 0.0;
    double m_displayedHeightCm = 0.0;
    double m_displayedAngleDeg = 0.0;
    QSlider *m_imageRotationSlider = nullptr;
    QLabel *m_imageRotationValue = nullptr;
    QPushButton *m_imageRotateLeftButton = nullptr;
    QPushButton *m_imageRotateRightButton = nullptr;
    QPushButton *m_imageResetButton = nullptr;
    QPushButton *m_replaceInSlotButton = nullptr;
    QLabel *m_clippedHint = nullptr;
    QWidget *m_layoutPanel = nullptr;
    QTabWidget *m_inspectorTabs = nullptr;
    QWidget *m_pageSummaryPanel = nullptr;
    QWidget *m_slotDetails = nullptr;
    QLabel *m_slotSizeValue = nullptr;
    QLabel *m_slotPositionValue = nullptr;
    QLabel *m_slotStateValue = nullptr;
    QLabel *m_slotClipValue = nullptr;
    QPushButton *m_slotFillButton = nullptr;
    QPushButton *m_splitSlotButton = nullptr;
    QPushButton *m_slotRemoveButton = nullptr;
    QString m_inspectorContext;
    bool m_inspectorTabChosen = false;
    bool m_settingInspectorTab = false;
    QLabel *m_layoutNameLabel = nullptr;
    QLabel *m_layoutCountLabel = nullptr;
    QDoubleSpinBox *m_marginSpin = nullptr;
    QCheckBox *m_marginAutoCheck = nullptr;
    QDoubleSpinBox *m_gutterSpin = nullptr;
    QCheckBox *m_gutterAutoCheck = nullptr;
    QLabel *m_gutterHint = nullptr;
    QPushButton *m_addSlotButton = nullptr;
    QPushButton *m_dissolveLayoutButton = nullptr;
    QTimer *m_styleTimer = nullptr;
    std::optional<SlotStyleField> m_pendingStyleField;
    PagesPanel *m_pagesPanel = nullptr;
    QLabel *m_pageInfo = nullptr;
    QWidget *m_inspectorPanel = nullptr;
    QLabel *m_paperHint = nullptr;
    PaperLegend *m_paperLegend = nullptr;
    QLabel *m_overflowLabel = nullptr;
    QLabel *m_textOverflowLabel = nullptr;
    QPushButton *m_fitPageButton = nullptr;
    QDoubleSpinBox *m_photoPageMargin = nullptr;
    QWidget *m_photoPageMarginRow = nullptr;
    QPushButton *m_recheckButton = nullptr;
    QLabel *m_resolutionHint = nullptr;
    QLabel *m_autoHint = nullptr;
    QAction *m_editTextAction = nullptr;
    QAction *m_deleteTextAction = nullptr;
    QAction *m_undoAction = nullptr;
    QAction *m_redoAction = nullptr;
    QTimer *m_resizeTimer = nullptr;

    bool m_syncing = false;
    QString m_currentPageId;
    QString m_selectedId;
    QString m_selectedSlotId;
    QHash<QString, QImage> m_previewImages;
    QHash<QString, QImage> m_previewsBySource;
    QSet<QString> m_unavailableFrames;
    QHash<QString, QImage> m_originalPreviews;
    QHash<QString, QImage> m_photoThumbnails;
    QFutureWatcher<PreviewResult> *m_previewWatcher = nullptr;
    std::shared_ptr<std::stop_source> m_previewStop;
    quint64 m_previewGeneration = 0;
    bool m_previewDirty = false;
    bool m_previewJobActive = false;
    QFutureWatcher<OriginalResult> *m_originalWatcher = nullptr;
    std::shared_ptr<std::stop_source> m_originalStop;
    quint64 m_originalGeneration = 0;
    bool m_originalJobActive = false;
    QString m_originalJobSourceKey;
    int m_originalRenderCount = 0;
    QList<PaperSpec> m_papers;
    bool m_projectPaperAppended = false;
    CustomPaperStore m_customPaperStore;
    bool m_refreshingPrinters = false;
    QList<PrinterCapabilities> m_printers;
    std::optional<PrintSelection> m_previewSelection;
    std::optional<PrintTicket> m_previewTicket;
    QString m_queue;
    bool m_restoring = false;
    bool m_dirty = false;
    bool m_showOriginal = false;
    QString m_projectPath;
    std::shared_ptr<QLockFile> m_projectLock;
    std::shared_ptr<ProjectRepository> m_projects;
    RecoveryStore m_recovery;
    QTimer *m_checkpointTimer = nullptr;
    std::shared_ptr<PrintBackend> m_backend;
    PrinterPresetRepository m_presets;
    std::unique_ptr<JobController> m_jobController;
    QList<PrintAttempt> m_printAttempts;
    bool m_printInProgress = false;
    QFutureWatcher<Result<JobResult>> *m_printWatcher = nullptr;
    QFutureWatcher<Result<ExportArtifact>> *m_pdfWatcher = nullptr;
    QString m_paperName;
    bool m_landscape = false;
    bool m_autoOrientation = true;
    double m_photoPageMarginMm = 0.0;
};

}
