#pragma once

#include "CanvasController.h"
#include "CupsBackend.h"
#include "Document.h"
#include "ImageSource.h"
#include "JobController.h"
#include "PageRenderer.h"
#include "PagesPanel.h"
#include "PaperCatalog.h"
#include "PrinterCatalog.h"
#include "ProjectStore.h"
#include "RecoveryStore.h"

#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QListWidget>
#include <QMainWindow>
#include <QPixmap>
#include <QPointer>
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

class SheetToolsDialog;
class TemplateBrowserDialog;

/// The page's borderless decision. `Auto` follows the printer's own default;
/// `Off` and `On` pin it per page, so a saved batch sheet prints at its exact
/// copy size even when the printer would offer a bleed. `On` is still checked
/// against what the printer accepts further down the print path.
bool resolvedBorderless(const Page &page, bool printerBorderless);

/// The drag payload a photo in the library publishes. The frame id travels as
/// the data, so the canvas knows exactly which photo to move instead of guessing
/// from a thumbnail. Never shown to the user.
inline constexpr char kFrameMimeType[] = "application/x-printypo-frame";

/// The drag payload an unused library entry publishes: the photograph's path
/// and content hash, so the canvas can put it back on the page even after the
/// list was rebuilt. Never shown to the user.
inline constexpr char kSourceMimeType[] = "application/x-printypo-source";

/// The data roles one library item carries. A used item names its frame; an
/// unused item names the source it would put back. The two are exclusive, so a
/// reader never has to guess which kind of item it is looking at.
enum PhotoListRole {
    FrameIdRole = Qt::UserRole, ///< the frame id of a photograph on the page
    UnusedPathRole,             ///< the path of a photograph only in the library
    UnusedShaRole               ///< that photograph's content hash, as hex
};

/// The unused-source drag payload. Shared by the list, the canvas and the
/// tests, so the bytes one side writes are the bytes the other side reads.
QByteArray encodePhotoSourcePayload(const PhotoSource &source);
std::optional<PhotoSource> decodePhotoSourcePayload(const QByteArray &payload);

/// The left photo list. It is the current page's frames followed by the
/// photographs the page no longer shows, so dragging out of it is a move for a
/// used frame and a put-back for an unused source. The drag is started here
/// explicitly, not by the model's drag flags: the list is an icon grid and the
/// model's own drag never began reliably.
class PhotoListWidget : public QListWidget
{
    Q_OBJECT

public:
    explicit PhotoListWidget(QWidget *parent = nullptr);

    /// The payload a drag of this item would publish, or null when the item is
    /// neither a frame nor a source. Test hook and the one place the payload is
    /// built, so a test checks the bytes the widget really sends.
    QMimeData *dragDataForItem(const QListWidgetItem *item) const;

    /// How a started drag is run. The default calls QDrag::exec; a test replaces
    /// it to inspect the drag without a live drag manager, which the offscreen
    /// platform does not have.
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

/// The paper surface. It paints the same page recipe the export uses and adds
/// editor-only marks; the marks never reach the PDF.
class PageView : public QWidget
{
    Q_OBJECT

public:
    explicit PageView(QWidget *parent = nullptr);
    ~PageView() override;

    void setDocument(const DocumentSnapshot &document);
    void setPageImages(const PageImages &images);
    /// Test-only convenience: the frames of a page with no background picture.
    void setFrameImages(const QHash<QString, QImage> &images);
    void setViewZoom(double zoom);
    double viewZoom() const { return m_viewZoom; }
    void setSelectedFrame(const QString &frameId);
    QString selectedFrame() const { return m_selectedId; }
    /// The cell selected for editing, including the cell of a selected photo.
    void setSelectedSlot(const QString &slotId);
    QString selectedSlot() const { return m_selectedSlotId; }
    /// The cells selected for removal with Ctrl+click or Select All.
    const QSet<QString> &selectedCells() const { return m_selectedCellIds; }
    void setSelectedText(const QString &textId);
    QString selectedText() const { return m_selectedTextId; }
    bool allSelected() const { return m_allSelected; }
    void clearSelection();
    /// The page-wide hint line, empty when the page has content. A test hook:
    QString emptyHint() const { return m_emptyHint; }
    /// The short instruction the canvas shows while crop mode is on. It names
    /// the gestures that actually crop: pan and wheel for a slotted photo, the
    /// corner and the rotate handle for a free one. Empty outside crop mode.
    QString cropHint() const;
    /// Lands a pending wheel burst now as one edit. An inspector action calls
    /// this first, so a wheel gesture and the action stay separate undo steps.
    void flushWheelBurst();
    /// How a laid-out cell looks on screen right now. The three placeholder
    /// states are screen-only; they are never part of the page raster.
    enum class SlotState {
        Filled,  ///< a photograph is decoded and the raster shows it
        Empty,   ///< the cell has no photograph at all
        Loading, ///< a photograph is assigned but its pixels are still decoding
        Missing  ///< the photograph cannot be read (missing or undecodable)
    };
    SlotState slotState(const QString &slotId) const;
    /// The frame ids the window has proven unreadable. A cell is "loading" until
    /// the window says otherwise, so a fresh drop never flashes "not found".
    void setUnavailableFrames(const QSet<QString> &frameIds);
    /// A slot's cell in widget coordinates, or an empty rect. A utility for
    /// tests and for pointing a hint at a cell; it is not used by paintEvent.
    QRectF slotRect(const QString &slotId) const;
    /// The slot under a widget point, or an empty id.
    QString slotAtWidget(const QPointF &widgetPoint) const;
    /// While a drag hovers a filled cell this is the cue the canvas shows and
    /// announces (`Csere`); empty otherwise. Test hook and accessibility aid.
    QString dropCue() const { return m_dropCue; }
    /// Test hooks: run the platform's drag handlers without a live drag
    /// manager, which the offscreen platform does not have. The handlers are
    /// the same code the window sees in use.
    void dragEnterForTest(QDragEnterEvent *event) { dragEnterEvent(event); }
    void dragMoveForTest(QDragMoveEvent *event) { dragMoveEvent(event); }
    void dragLeaveForTest(QDragLeaveEvent *event) { dragLeaveEvent(event); }
    void dropForTest(QDropEvent *event) { dropEvent(event); }
    void setCropMode(bool enabled);
    bool cropMode() const { return m_cropMode; }
    void setEmptyHint(const QString &text);
    void setPrintableArea(const QRectF &areaMm);
    void setThemeColors(const QColor &canvas, const QColor &border, const QColor &shadow);
    /// A small non-blocking overlay in the corner while a preview generation
    /// runs. The cancel button calls onCancelBusy; the widget never covers the
    /// rest of the canvas.
    void setBusyOverlay(bool busy);

    QSizeF pageMm() const;
    QRectF pageRect() const;
    /// Blocks until the raster matches the current document, so callers can read
    /// pixels. The paint path never uses this; it draws what is installed.
    QImage composedImage() const;
    /// The size of the raster installed right now, without waiting for a build.
    QSize composedRasterSize() const { return m_composed.size(); }

    /// Test hook: how many page rasters have been installed. Panning never
    /// raises it; a zoom or a resize raises it once, when the settle fires.
    quint64 compositionCount() const { return m_compositions; }
    /// Test hook: how many raster builds were started, installed or not.
    quint64 compositionRequestCount() const { return m_composeRequests; }
    /// Test hook: is a build running on the worker thread right now.
    bool compositionPending() const;
    /// Test hook: make the following builds fail the way an allocation or an
    /// lcms error would, so the retry guard can be exercised.
    void failCompositionsForTest(bool fail) { m_failCompositions = fail; }
    /// Test hook: keep the worker busy for this long before it composes, so a
    /// test can change the document while a build is in flight.
    void setComposeDelayForTest(int milliseconds) { m_composeDelayMs = milliseconds; }
    /// Clears the failed-build guard and tries once more.
    void retryComposition();

    std::function<void(const QString &)> onSelectionChanged;
    std::function<void(const QString &)> onSlotSelectionChanged;
    std::function<void()> onCellSelectionChanged;
    std::function<void()> onTextSelectionChanged;
    std::function<void()> onTextEditRequested;
    std::function<void(const TextItem &)> onTextMoved;
    std::function<void(const Frame &)> onFrameCommitted;
    std::function<void()> onDeleteRequested;
    std::function<void()> onCropModeExited;
    /// File paths dropped on the canvas and their destination cell (if any).
    std::function<void(const QStringList &, const QString &)> onFilesDroppedAt;
    /// The copied frame and its offset from the centre of its source cell.
    std::function<void(Frame, const QPointF &)> onPhotoPasted;
    std::function<void(const TextItem &)> onTextPasted;
    /// One frame dragged out of the library
    /// (frame id, slot id or empty when dropped outside every slot, and the drop
    /// point in page millimetres so a layout-free page can place it there).
    std::function<void(const QString &, const QString &, const QPointF &)> onFrameDroppedAt;
    /// An unused library entry dragged back onto the page: the source, the cell
    /// under the cursor (empty outside every cell) and the drop point in page
    /// millimetres for a free placement.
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

    /// One raster build, handed to a worker thread. Everything the worker needs
    /// is copied in: it never touches PageView or its members.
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

    /// A dark outline that stays visible on a light page, even when the
    /// theme's text colour is light. The handles also carry a light underlay,
    /// so they stay visible on a dark background.
    QColor handleOutlineColor() const;
    /// Recomputes the base accessible description: the clipped-photo warning
    /// when the selected frame is partly outside its cell.
    void updateAccessibleDescription();
    void setCellSelection(QSet<QString> cellIds);
    void toggleCellSelection(const QString &slotId);
    void selectAllOnCanvas();
    void copySelection() const;
    void pasteSelection();
    /// Recomputes the drag cue for the cell under the pointer and updates the
    /// accessible description with it, restoring the base text afterwards.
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
    // Two different edit bursts: a crop zoom is a gesture and composes at the
    // fitted scale like a drag, an arrow nudge lets the photo trail and composes
    // once when the burst ends.
    QElapsedTimer m_cropZoomPulse;
    QElapsedTimer m_nudgePulse;
    // A wheel burst on a photo inside a slot: the live frame follows every
    // notch and one commit lands when the wheel stops.
    QTimer *m_zoomTimer = nullptr;
    QString m_zoomFrameId;
    Frame m_zoomStartFrame;
    Frame m_zoomCurrentFrame;

    QColor m_canvasColor{0xd9, 0xd9, 0xde};
    QColor m_pageBorderColor{0xc7, 0xc7, 0xcc};
    QColor m_pageShadowColor{0, 0, 0, 38};
    // Page raster cache. A build runs on a worker thread from a copy of the
    // document and the prepared images and is installed by
    // handleComposeFinished(); the GUI thread only ever draws what is installed,
    // so no paint, pan, zoom or release waits for a composition.
    mutable QImage m_composed;
    QRectF m_printableAreaMm;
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
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    DocumentSnapshot document() const { return m_controller.document(); }
    /// The cell the canvas has selected, or empty. A photo inside a layout
    /// selects its cell too; an empty cell can be selected on its own. The
    /// layout panel of the next slice reads this state.
    QString selectedSlot() const { return m_selectedSlotId; }

    /// Test hooks for the asynchronous page preview. The GUI thread starts a
    /// job and returns; the previous image stays installed until the matching
    /// result arrives.
    bool previewPending() const;
    bool waitForPreview(int timeoutMs = 5000);
    bool showingOriginal() const { return m_showOriginal; }
    bool originalPreviewPending() const { return m_originalJobActive; }
    int originalRenderCountForTest() const { return m_originalRenderCount; }

    /// The confirmation the print path and the PDF export both show when a page
    /// carries printed cut guides. Public so a test can answer the box without a
    /// printer queue. Returns true when the job may proceed.
    bool confirmCutGuides();
    /// The same question for a document that is already narrowed to what will be
    /// exported (the current-page PDF, for instance), so the page numbers name
    /// the sheets in that file.
    bool confirmCutGuides(const DocumentSnapshot &document);
    /// The same question with the page numbers the caller will name, so a
    /// current-page export says "3" rather than renumbering it to 1.
    bool confirmCutGuides(const DocumentSnapshot &document, const QList<int> &pageNumbers);
    /// Applies one sheet-tool edit through the normal controller, one undo step.
    /// The same path the dialogs take, exposed so a test can drive it.
    Result<void> applySheetEdit(const ApplyLayoutEdit &edit);
    QUndoStack *undoStackForTest() { return m_controller.undoStack(); }
    /// Test hook: the sRGB previews the canvas is showing, keyed by frame id, so
    /// a test can build a sheet-tool dialog that paints real photographs.
    QHash<QString, QImage> previewImagesForTest() const { return m_previewImages; }
    /// Test hook: the frames the preview pass proved unreadable. The batch
    /// dialog's enable rule is built from this set.
    QSet<QString> unavailableFramesForTest() const { return m_unavailableFrames; }
    /// Test hook for the document-wide borderless rule the print path applies.
    bool borderlessConsistentForTest() const
    {
        return projectBorderlessConsistent(m_controller.document());
    }
    /// Test hook: the library's "remove from the library" action, without a
    /// modal context menu. `path` names the unused entry.
    void removeUnusedPhotoForTest(const QString &path);
    /// Test hook: the context menu the library would show for an unused entry,
    /// parented to the window. Null when the path is not in the library.
    QMenu *photoListMenuForTest(const QString &path);

protected:
    void closeEvent(QCloseEvent *event) override;
    bool event(QEvent *event) override;

private:
    /// Which field of the page's layout style a control edits. A commit writes
    /// only this one, so an untouched control can never republish its clamped
    /// display over the stored value.
    enum class SlotStyleField { Margin, Gutter };

private slots:
    void addPhotos();
    void addPhotosAsBatch();
    void createPhotoBatch(QStringList paths);
    /// Fills the selected empty section with the pictures the picker returns. The
    /// panel is talking about that section, so the file lands there and not in
    /// whichever cell happens to be first.
    void addPhotosToSelectedSlot();
    /// The part of the fill that a test can drive without a file dialog: the
    /// paths go into the selected section, exactly as the button does.
    void addFilesToSelectedSlot(const QStringList &paths);
    void addDroppedFiles(const QStringList &paths);
    void paperChanged(int index);
    void orientationChanged(int index);
    void printerChanged(int index);
    void qualityChanged(int index);
    void colorChanged(int index);
    void manageCustomPapers();
    void refreshPrinters();
    void applyDiscoveredPrinters(const QList<pp::PrinterCapabilities> &printers);
    void onDocumentChanged();
    void selectFrame(const QString &frameId, bool fromList);
    void toggleCrop(bool enabled);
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
    void openProject();
    void printNow();
    void toggleAutoTone(bool enabled);
    void brightnessChanged(int value);
    /// The photograph's own rotation inside its frame. The slider, the quarter
    /// turns and the reset each write one FrameChange, so one action is one
    /// undo step. The frame angle stays a separate control.
    void imageRotationChanged(int degrees);
    void rotateImageBy(double degrees);
    void resetImageInsideFrame();
    /// Fits the selected slotted frame back onto its cell, one undo step.
    void replaceFrameInSlot();
    void showOriginalPressed(bool pressed);
    void applySizeFromControls();
    /// The page-level layout panel. A style edit names the one field the user
    /// touched, and that field alone is written: the other three are taken from
    /// the page, so a value the current paper clamps on screen is never written
    /// back over the stored one.
    ///
    /// `queueSlotStyle` runs on every value change and restarts a short timer, so
    /// the page follows the panel while the spin is still being used and the
    /// whole burst becomes one edit. `flushSlotStyle` lands it now, and is what
    /// editingFinished, the timer and a paper change call.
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
    /// Restores a loaded project. It is a slot so a test can deliver a project
    /// without driving the file dialog; the recovery and open paths use it
    /// directly.
    void applyLoadedProject(const pp::LoadedProject &loaded, bool recovery = false);
    /// The collage template picker for the current page. Browsing never touches
    /// the document; the chosen template comes back to applyTemplate().
    void openTemplateBrowser();
    /// The two sheet tools. Browsing is dialog-local; accepting one edit lands
    /// through applySheetEdit and one undo step restores the page list.
    void openBatchCopies();
    void openAlignPhotos();
    /// The per-page cut guide state. Changing it is an undoable edit, so the
    /// state a project was printed with can always be recovered.
    void guidesChanged(int index);
    /// The per-page borderless override. Auto follows the printer; Off and On
    /// pin the decision so a batch sheet prints at its exact copy size.
    void borderlessChanged(int index);
    /// Applies one catalogue template to the current page as one page edit, so
    /// one undo restores the layout. The slot engine creates the cells (and the
    /// layout label) and assigns the photographs in display order; the page's
    /// own layout is topped up, any other page is laid out from scratch. Fewer
    /// photographs than cells is legal and the surplus stays free. Returns false
    /// and says why when the engine refuses.
    bool applyTemplate(const QString &templateId);

private:
    void addText(const TextItem *copiedText = nullptr);
    void editSelectedText();
    void deleteSelectedText();
    void moveSelectedText(const TextItem &item);
    std::optional<TextItem> selectedText() const;
    void syncTextActions();
    void managePrinterPresets();
    void syncMediaTypes();
    void syncPrinterMargins();
    void turnOffUnsupportedBorderless();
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
    /// Add files in one undo step. On a template, an empty slot ID starts at the first empty cell.
    bool addFilesAt(const QStringList &paths, const QString &slotId);
    bool placeSources(const QList<PhotoSource> &sources, const QString &slotId);
    void pastePhoto(Frame frame, const QPointF &sourceCellOffset);
    /// One photo dragged out of the library: move or swap into a slot, detach to
    /// a free frame outside the layout, or place it on a layout-free page at the
    /// drop point.
    void dropFrameAt(const QString &frameId, const QString &slotId, const QPointF &pagePoint);
    void deleteCanvasSelection();
    /// Appends a removed photograph to the page's library, unless another frame
    /// still uses it or it is already there. Returns false when the library is
    /// full and the entry could not be kept, so the caller can refuse the
    /// removal instead of dropping the photograph silently.
    bool appendUnusedSource(Page &page, const Frame &frame) const;
    /// An unused library entry dragged back onto the page: into the cell under
    /// the cursor, or a free frame at the drop point. One undo step.
    void dropSourceAt(const PhotoSource &source, const QString &slotId, const QPointF &pagePoint);
    void removePhotosFromLibrary(const QSet<QString> &frameIds, const QList<PhotoSource> &sources);
    /// The library's context menu for one unused entry.
    QMenu *buildPhotoListMenu(const PhotoSource &source);
    void showPhotoListMenu(const QPoint &pos);
    /// A dimmed tile for a photograph that is only in the library. The used
    /// thumbnail path is untouched, so the two kinds read differently.
    QPixmap unusedThumbnail(const PhotoSource &source);
    /// The cache key of an unused tile: the colour recipe is part of the
    /// identity, exactly as it is for a used thumbnail.
    QString unusedThumbnailKey(const PhotoSource &source) const;
    /// A tile for a library entry whose file is gone: a dashed box with a
    /// cross, so the row says "missing" before the tooltip is read.
    QPixmap missingThumbnail() const;
    /// Selects a cell; a filled cell selects its photograph instead.
    void selectSlot(const QString &slotId);
    std::optional<Frame> photoPayload(const QString &path, const Page &page);
    void refreshPhotoList();
    void refreshPhotoThumbnails(const Page &page, const QList<int> &frameOrder,
                                const ColorRecipe &recipe);
    void rebuildPreviewImages();
    void startPreviewJob();
    void handlePreviewFinished();
    void startOriginalPreview(const Frame &frame);
    void handleOriginalPreviewFinished();
    void cancelPreviewWork();
    void updateBusyOverlay();
    QString sourceKeyFor(const Frame &frame) const;
    PageImages displayedPageImages() const;
    void updateResolutionHint(const Frame *frame);
    void syncFrameControls();
    void syncLayoutPanel();
    /// Writes the selected section's facts into the Cell tab: its cell size, its
    /// position on the page, whether it holds a photograph and whether that
    /// photograph is clipped. The panel shows the same section the canvas has
    /// selected, so these are the numbers it is talking about.
    void syncSlotFacts(const Page &page, const QString &slotId);
    /// The contextual inspector: Photo, Cell and Page. Only the selected photo's
    /// tab, only the selected section's tab, otherwise Page. `frameId` is the
    /// selected photograph, `slotId` the selected section (a photograph also
    /// selects its own cell, so Cell can describe it), `emptySection` says
    /// whether that section has no photograph yet. The selection context decides;
    /// a manual tab choice survives until that context changes, so a slider never
    /// flips the panel under the pointer. Tabs without content are disabled, Page
    /// never is.
    void updateInspectorTabs(const QString &frameId, const QString &slotId, bool cellsSelected);
    /// Switches the inspector tab programmatically. A user switch goes through
    /// QTabWidget itself, which is what records the manual choice.
    void setInspectorTab(int index);
    /// Writes the photograph's own rotation into the slider and its readout,
    /// skipping the slider while the user is dragging it.
    void syncImageRotationControls(const Frame &frame);
    void prepareForPageChange();
    bool canReplaceProject(const QString &question);
    /// The page-level sheet controls: the align button and the cut guide combo,
    /// plus the batch entry's enabled state.
    void syncPageTools();
    /// The page's layout name for the panel: the English catalogue name when the
    /// layout came from the catalogue, a neutral label for a hand-made one.
    QString layoutDisplayName(const Page &page) const;
    void syncListSelection();
    void showProblem(const QString &message);
    void exportPdf(bool allPages);
    QString printSettingsReport(const DocumentSnapshot &document) const;
    void submitPrint(const DocumentSnapshot &document, const PrintTicket &ticket);
    void updatePrintButton();
    void updateCutOffWarning();
    void applyTheme();
    void rebuildPaperCombo(const QString &selectedName);
    void ensurePaperInCombo(const PaperSpec &paper);
    void syncPrintControls();
    bool wantBorderless(const Page &page) const;
    void promptMissingSources();
    void checkpointNow();
    void updateTitle();
    QString suggestedFileBaseName(const DocumentSnapshot &document) const;
    DocumentSnapshot projectForSave() const;
    ProjectPrintOptions currentPrintOptions() const;
    void syncProjectPrintOptions();
    void markProjectDirty();
    Frame makeInitialFrame(const SourceImage &source, const Page &page) const;
    /// Small sRGB thumbnails in frame order, for the template previews. A photo
    /// that is not cached yet is left null rather than loaded on the GUI thread.
    /// The list is cached by frame identity, because a document change arrives
    /// for every nudge and every selection and the pixels did not change.
    QList<QImage> templatePhotoThumbnails(const Page &page);
    bool pageCutsOffPhoto(const Page &page) const;
    PrintSelection printSelection(const DocumentSnapshot &document) const;
    bool projectPrintGeometryConsistent(const DocumentSnapshot &document) const;
    /// The print path sends one ticket for the whole job, so pages that disagree
    /// about borderless cannot be printed honestly.
    bool projectBorderlessConsistent(const DocumentSnapshot &document) const;
    std::optional<Frame> selectedFrame() const;
    PaperSpec currentPaper() const;
    const PrinterCapabilities *printerByQueue(const QString &queue) const;

    /// One preview build. The worker receives a copy of everything it needs and
    /// never touches the window; a newer generation cancels it between stages.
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
    };

    /// One untouched layer, rendered only when the user first asks for it and
    /// cached by source identity, so two frames of the same photo share it.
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

    CanvasController m_controller;
    ImageStore m_store;
    ImageStore m_printStore;

    PageView *m_pageView = nullptr;
    PhotoListWidget *m_photoList = nullptr;
    /// The line under the library that says a photo removed from the page stays
    /// here. It is the only place the rule is explained.
    /// Dimmed library tiles, keyed by the photograph's path and hash, so a
    /// document change does not re-read a file just to redraw the same tile.
    QHash<QString, QPixmap> m_unusedThumbnails;
    /// How many uncached library files one list refresh may decode on the GUI
    /// thread. A project opened with a full library fills the rest in over the
    /// next refreshes instead of stalling the window.
    int m_unusedDecodeBudget = 0;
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
    QPushButton *m_fitButton = nullptr;
    QPushButton *m_fillButton = nullptr;
    QPushButton *m_cropButton = nullptr;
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
    // The controls round and clamp values when displaying a frame.
    double m_displayedWidthCm = 0.0;
    double m_displayedHeightCm = 0.0;
    double m_displayedAngleDeg = 0.0;
    /// The photograph's own rotation inside its frame, kept compact inside the
    /// Photo tab. The frame angle is the separate spin above; this one turns the
    /// picture, not the window.
    QSlider *m_imageRotationSlider = nullptr;
    QLabel *m_imageRotationValue = nullptr;
    QPushButton *m_imageRotateLeftButton = nullptr;
    QPushButton *m_imageRotateRightButton = nullptr;
    QPushButton *m_imageResetButton = nullptr;
    /// Fits a slotted frame back onto its cell. Hidden for a free frame.
    QPushButton *m_replaceInSlotButton = nullptr;
    /// Says that part of the photograph is outside its cell and is clipped.
    QLabel *m_clippedHint = nullptr;
    /// The page's own inspector: visible whenever the page has slots, even with
    /// no photograph selected. It is the content of the Page tab, so it cannot
    /// coexist with the selected-photograph sections any more.
    QWidget *m_layoutPanel = nullptr;
    /// The contextual inspector. Three stable indices: Photo (0), Cell (1) and
    /// Page (2). The selection decides which one opens; a tab with no content is
    /// disabled instead of removed, so the indices and the tab order stay put.
    /// The tab strip is outside the pages; each page owns its scroll area.
    QTabWidget *m_inspectorTabs = nullptr;
    /// The Page tab's no-layout state: one line saying the page has no layout, so
    /// a free page is not a stack of controls that would only clamp to zero.
    QWidget *m_pageSummaryPanel = nullptr;
    /// The Cell tab's section facts: size in millimetres, position, occupancy and
    /// clipping state of the selected cell.
    QWidget *m_slotDetails = nullptr;
    QLabel *m_slotSizeValue = nullptr;
    QLabel *m_slotPositionValue = nullptr;
    QLabel *m_slotStateValue = nullptr;
    QLabel *m_slotClipValue = nullptr;
    QPushButton *m_slotFillButton = nullptr;
    QPushButton *m_splitSlotButton = nullptr;
    QPushButton *m_slotRemoveButton = nullptr;
    /// What the inspector was showing last: the selected photograph, the
    /// selected empty section, or nothing. A change re-opens the matching tab;
    /// a manual choice holds until then.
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
    /// The live style burst: every value change restarts the timer, and the page
    /// is updated once the user stops, so a spin that is held down is one undo.
    QTimer *m_styleTimer = nullptr;
    std::optional<SlotStyleField> m_pendingStyleField;
    PagesPanel *m_pagesPanel = nullptr;
    QLabel *m_pageInfo = nullptr;
    QWidget *m_inspectorPanel = nullptr;
    QLabel *m_paperHint = nullptr;
    QLabel *m_overflowLabel = nullptr;
    QPushButton *m_fitPageButton = nullptr;
    QDoubleSpinBox *m_photoPageMargin = nullptr;
    QLabel *m_photoPageMarginLabel = nullptr;
    QPushButton *m_recheckButton = nullptr;
    QLabel *m_resolutionHint = nullptr;
    QLabel *m_autoHint = nullptr;
    QAction *m_editTextAction = nullptr;
    QAction *m_deleteTextAction = nullptr;
    QAction *m_undoAction = nullptr;
    QAction *m_redoAction = nullptr;
    /// The visible way into the full text editor, next to the panel button.
    QTimer *m_resizeTimer = nullptr;

    bool m_syncing = false;
    QString m_currentPageId;
    QString m_selectedId;
    QString m_selectedSlotId;
    QHash<QString, QImage> m_previewImages;
    /// Frames whose source could not be decoded on the last preview pass, so a
    /// slot can say "not found" instead of pretending to load forever. A frame
    /// that is simply not decoded yet is not in here.
    QSet<QString> m_unavailableFrames;
    QHash<QString, QImage> m_originalPreviews;
    QPointer<TemplateBrowserDialog> m_templateDialog;
    QStringList m_templatePhotoKeys;
    QList<QImage> m_templatePhotos;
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
    PrinterCatalog m_catalog;
    QList<PrinterCapabilities> m_printers;
    QString m_queue;
    bool m_restoring = false;
    bool m_dirty = false;
    bool m_showOriginal = false;
    bool m_recoveryEnabled = true;
    QString m_projectPath;
    QList<SourceIssue> m_sourceIssues;
    RecoveryStore m_recovery;
    QTimer *m_checkpointTimer = nullptr;
    RealCupsBackend m_cups;
    std::unique_ptr<JobController> m_jobController;
    QString m_lastPrintSettings;
    QString m_lastPrintResult;
    bool m_printInProgress = false;
    QFutureWatcher<Result<JobResult>> *m_printWatcher = nullptr;
    QFutureWatcher<Result<ExportArtifact>> *m_pdfWatcher = nullptr;
    QString m_paperName;
    bool m_landscape = false;
    bool m_autoOrientation = false;
    double m_photoPageMarginMm = 0.0;
};

} // namespace pp
