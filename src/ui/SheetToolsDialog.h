#pragma once

#include "CanvasController.h"
#include "Document.h"
#include "SheetLayout.h"

#include <QDialog>
#include <QHash>
#include <QImage>
#include <QList>
#include <QRectF>

#include <optional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QPainter;
class QPushButton;
class QRadioButton;
class QSpinBox;
class QStackedWidget;
class QVBoxLayout;

namespace pp {

/// A dialog-local sheet preview. It paints the paper, the photos, the guides
/// and measurements for copy sheets.
class SheetPreview : public QWidget
{
    Q_OBJECT

public:
    explicit SheetPreview(QWidget *parent = nullptr);

    void setSheetMm(const SheetLayout::Sheet &sheet);
    void setCopyLayout(const QList<QRectF> &cells, int columns, double minimumMarginMm);
    void setFrames(const QList<Frame> &frames, const QList<QImage> &images);
    void setGuideState(CutGuides guides);
    /// What the preview is showing, for the accessible description.
    QString description() const;

    QSize minimumSizeHint() const override { return QSize(240, 320); }
    QSize sizeHint() const override { return QSize(300, 400); }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void paintCopyMeasurements(QPainter &painter, const QTransform &pageTransform) const;

    SheetLayout::Sheet m_sheet;
    double m_minimumMarginMm = 0.0;
    QList<QRectF> m_copyCells;
    int m_copyColumns = 0;
    QList<Frame> m_frames;
    QList<QImage> m_images;
    CutGuides m_guides = CutGuides::None;
};

/// A dialog for printing copies of one photo or arranging the photos on a page.
/// It owns a document copy and only produces an ApplyLayoutEdit on accept, so
/// the window applies one edit and pushes one undo step.
class SheetToolsDialog : public QDialog
{
    Q_OBJECT

public:
    enum class Mode { Batch, Align };

    /// `previews` maps a frame id to its preview layer: either already sRGB or
    /// the canvas's linear layer, which the preview converts once per image.
    /// `sourceReadable` is the window's unavailable-frame answer: a missing or
    /// undecodable source disables the batch action instead of making blank
    /// copies. Align ignores it.
    SheetToolsDialog(Mode mode, DocumentSnapshot document, int pageIndex,
                     std::optional<Frame> sourceFrame, QHash<QString, QImage> previews,
                     bool sourceReadable = true, QWidget *parent = nullptr);

    /// The edit the last successful accept() produced.
    ApplyLayoutEdit edit() const { return m_edit; }
    bool hasEdit() const { return m_hasEdit; }
    void rememberChoices() const;
    /// True when the accepted edit replaces the current page's frames, which is
    /// what the window asks about before applying a batch.
    bool replacesCurrentPage() const;

    /// Accepting builds the edit for the requested tool. A refused state stays
    /// open. Tests can call this without a modal event loop.
    void accept() override;

    // Test hooks: the computed result of the current controls, exactly what the
    // preview and the summary are built from. Nothing is applied by reading
    // these.
    std::optional<SheetLayout::BatchGrid> batchGridForTest() const;
    std::optional<SheetLayout::AlignPlan> alignPlanForTest() const;
    std::optional<SheetLayout::DistributePlan> distributePlanForTest() const;
    QString summaryTextForTest() const;
    QString captionTextForTest() const;
    QString warningTextForTest() const;
    bool createEnabledForTest() const;
    bool lastSheetNoteVisibleForTest() const;

private:
    void buildBatchForm(QWidget *page, QVBoxLayout *v);
    void buildAlignForm(QWidget *page, QVBoxLayout *v);
    void buildFeedback();
    void updateBatch();
    void updateAlign();
    void updatePreview();
    void updateBatchPreviewText(const SheetLayout::BatchGrid &grid, const QList<QRectF> &cells,
                                CutGuides guides);
    void updatePageNavigation();
    void applyFeedback();
    void updateActionLabels();
    void announce();

    SheetLayout::BatchSpec batchSpec() const;
    SheetLayout::AlignSpec alignSpec() const;
    SheetLayout::DistributeSpec distributeSpec() const;
    QList<QSize> sourcePixels() const;
    bool buildBatchEdit(ApplyLayoutEdit *edit);
    bool buildAlignEdit(ApplyLayoutEdit *edit);
    /// The frames a batch produces, with the source's slot reference cleared: a
    /// copy is a free frame, and it must not claim a cell of the source page.
    QList<Frame> freeFrames(const QList<Frame> &frames) const;

    const Mode m_mode;
    DocumentSnapshot m_document;
    int m_pageIndex = 0;
    std::optional<Frame> m_source;
    bool m_sourceReadable = true;
    QHash<QString, QImage> m_previews;
    ApplyLayoutEdit m_edit;
    bool m_hasEdit = false;
    bool m_alignValid = false;
    bool m_replacesCurrentPage = false;
    int m_previewPage = 0;
    QString m_summaryText;
    QString m_warningText;
    std::optional<SheetLayout::BatchGrid> m_batchGrid;
    std::optional<SheetLayout::AlignPlan> m_alignPlan;
    std::optional<SheetLayout::DistributePlan> m_distributePlan;
    QList<Frame> m_alignFrames;

    SheetPreview *m_preview = nullptr;
    QLabel *m_previewLegend = nullptr;
    QLabel *m_caption = nullptr;
    QPushButton *m_createButton = nullptr;

    // Feedback lives outside the scroll area, so a warning, the sheet count,
    // the page indicator and Create are visible without scrolling.
    QWidget *m_feedback = nullptr;
    QLabel *m_summary = nullptr;
    QLabel *m_warning = nullptr;
    QLabel *m_note = nullptr;
    QLabel *m_exactNote = nullptr;
    QLabel *m_pageLabel = nullptr;
    QPushButton *m_prevPage = nullptr;
    QPushButton *m_nextPage = nullptr;

    // Batch form.
    QComboBox *m_batchPreset = nullptr;
    QDoubleSpinBox *m_batchWidthCm = nullptr;
    QDoubleSpinBox *m_batchHeightCm = nullptr;
    QPushButton *m_batchSwap = nullptr;
    QDoubleSpinBox *m_batchGutter = nullptr;
    QDoubleSpinBox *m_batchMargin = nullptr;
    QSpinBox *m_batchCount = nullptr;
    int m_batchRequestedCount = 6;
    QCheckBox *m_batchFill = nullptr;
    QComboBox *m_batchGuides = nullptr;
    QRadioButton *m_batchCurrent = nullptr;
    QRadioButton *m_batchNew = nullptr;
    QLabel *m_batchPlaceNote = nullptr;
    QLabel *m_batchGuideHint = nullptr;

    // Arrange form.
    QRadioButton *m_alignGridMode = nullptr;
    QRadioButton *m_alignGapMode = nullptr;
    QStackedWidget *m_alignStack = nullptr;
    QDoubleSpinBox *m_alignMargin = nullptr;
    QDoubleSpinBox *m_alignGutter = nullptr;
    QComboBox *m_alignColumns = nullptr;
    QCheckBox *m_alignFill = nullptr;
    QComboBox *m_alignAxis = nullptr;
    QDoubleSpinBox *m_alignGap = nullptr;
};

} // namespace pp
