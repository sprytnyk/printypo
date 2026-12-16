#pragma once

#include "Document.h"
#include "Result.h"

#include <QLineF>
#include <QList>
#include <QPointF>
#include <QRectF>
#include <QSize>
#include <QSizeF>
#include <QString>

namespace pp {

namespace SheetLayout {

constexpr double kAssumedClipMm = 3.0;

constexpr double kMinMarginMm = 3.5;

constexpr double kMinCellMm = 15.0;

constexpr double kMinCopyMm = 10.0;
constexpr double kMaxCopyMm = 500.0;

constexpr double kMaxGutterMm = 50.0;
constexpr double kMaxMarginMm = 50.0;

constexpr int kMaxCopies = 100;
constexpr int kMaxCopiesPerPage = 100;
constexpr int kMaxPagesPerAction = 20;

struct Sheet {
    double width = 0.0;
    double height = 0.0;

    bool isValid() const;
};

Sheet sheetOf(const Page &page);
Sheet sheetOf(const PaperSpec &paper, bool landscape);

double finiteOr(double value, double fallback);

double marginMm(double requested);
double gutterMm(double requested);
double copyMm(double requested, double fallback = 35.0);
int countOf(int requested);

constexpr int maxCount() { return kMaxCopies; }

constexpr int maxPages() { return kMaxPagesPerAction; }

double visibleFraction(double sourceAspect, double cellAspect);

struct CopyPreset {
    QString id;
    QString label;
    double widthMm = 0.0;
    double heightMm = 0.0;
};

const QList<CopyPreset> &copyPresets();
const CopyPreset *findCopyPreset(const QString &id);

struct BatchSpec {
    double copyWidthMm = 35.0;
    double copyHeightMm = 45.0;
    double gutterMm = 3.0;
    double marginMm = kMinMarginMm;
    int count = 6;
    bool fillPage = true;
    double sourceAspect = 0.0;
};

struct BatchGrid {
    Sheet sheet;
    double copyWidthMm = 0.0;
    double copyHeightMm = 0.0;
    double gutterMm = 0.0;
    double marginMm = 0.0;
    int columns = 0;
    int rows = 0;
    int perPage = 0;
    int count = 0;
    double blockWidthMm = 0.0;
    double blockHeightMm = 0.0;
    double originXMm = 0.0;
    double originYMm = 0.0;
    double leftMarginMm = 0.0;
    double rightMarginMm = 0.0;
    double topMarginMm = 0.0;
    double bottomMarginMm = 0.0;
    double pitchXMm = 0.0;
    double pitchYMm = 0.0;
    double minVisible = 1.0;
    QList<QList<QRectF>> pagesMm;

    int pageCount() const { return static_cast<int>(pagesMm.size()); }
};

Result<BatchGrid> batchGrid(const Sheet &sheet, const BatchSpec &spec);
Result<BatchGrid> batchGrid(const PaperSpec &paper, bool landscape, const BatchSpec &spec);
Result<BatchGrid> batchGrid(const Page &page, const BatchSpec &spec);

Result<QList<Frame>> batchFrames(const Frame &source, const BatchGrid &grid);

Result<QList<QList<Frame>>> batchPageFrames(const Frame &source, const BatchGrid &grid);

Result<QList<Page>> batchPages(const Page &targetPage, const BatchSpec &spec, const Frame &source);
Result<QList<Page>> batchPages(const PaperSpec &paper, bool landscape, const BatchSpec &spec,
                               const Frame &source);

struct AlignSpec {
    double marginMm = 10.0;
    double gutterMm = 10.0;
    int columns = 0;
    bool fill = true;
};

struct AlignPlan {
    int columns = 0;
    int rows = 0;
    double cellWidthMm = 0.0;
    double cellHeightMm = 0.0;
    double score = 0.0;
    double meanVisible = 0.0;
    double minVisible = 1.0;
    int frameCount = 0;
    QList<QPointF> centresMm;
};

Result<AlignPlan> alignGrid(const QList<Frame> &frames, const Sheet &sheet, const AlignSpec &spec,
                            const QList<QSize> &sourcePixels = {});
Result<AlignPlan> alignGrid(const Page &page, const AlignSpec &spec,
                            const QList<QSize> &sourcePixels = {});

Result<QList<Frame>> alignFrames(const QList<Frame> &frames, const Sheet &sheet,
                                 const AlignSpec &spec, const QList<QSize> &sourcePixels = {});
Result<QList<Frame>> alignFrames(const Page &page, const AlignSpec &spec,
                                 const QList<QSize> &sourcePixels = {});

enum class DistributeAxis { Horizontal, Vertical };

struct DistributeSpec {
    DistributeAxis axis = DistributeAxis::Horizontal;
    double gapMm = 5.0;
    double marginMm = 10.0;
};

struct DistributePlan {
    DistributeAxis axis = DistributeAxis::Horizontal;
    double requestedGapMm = 0.0;
    double gapMm = 0.0;
    double blockMm = 0.0;
    double startMm = 0.0;
    QList<int> order;
    QList<QPointF> centresMm;
};

Result<DistributePlan> distribute(const QList<Frame> &frames, const Sheet &sheet,
                                  const DistributeSpec &spec);
Result<DistributePlan> distribute(const Page &page, const DistributeSpec &spec);
Result<QList<Frame>> distributeFrames(const QList<Frame> &frames, const Sheet &sheet,
                                      const DistributeSpec &spec);
Result<QList<Frame>> distributeFrames(const Page &page, const DistributeSpec &spec);

QList<QLineF> cutGuideLinesMm(const Page &page);

}
}
