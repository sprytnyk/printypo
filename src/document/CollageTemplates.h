#pragma once

#include "Document.h"
#include "PaperGeometry.h"
#include "Result.h"

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QRectF>
#include <QSizeF>
#include <QString>
#include <QStringList>

namespace pp {

/// A template cell in 0..1 coordinates, with the origin at the top left of
/// the content box. x increases to the right and y increases down. The cells
/// tile the content box. The mapper adds gutters when it lays out the page.
struct CollageSlot {
    QRectF rect{0.0, 0.0, 1.0, 1.0};
    /// Aspect hint from the template data. The loader checks it against the
    /// normalised rectangle. The picker uses collageAspectMm() on the mapped
    /// cell because the sheet dimensions affect the printed aspect ratio.
    QString normalizedAspect = QStringLiteral("any");
};

/// The catalogue lists slots in fill order. The first photograph goes in slot 0,
/// which can be below another slot on the page.
struct CollageTemplate {
    QString id;     ///< stable key, n plus the count and the layout name
    QString name;   ///< English name used in the interface
    QString family; ///< full, equal, hero, strip, mosaic, frame, bands, columns
    int photoCount = 0;
    /// The slots in fill order. The field is not called `slots` because Qt
    /// reserves that word as a macro keyword.
    QList<CollageSlot> slotList;
};

/// Margin between the paper edge and the photographs, and between two
/// neighbouring photographs. Five percent of the short side, capped at ten
/// millimetres, floored at four so the usual three millimetre hardware clip is
/// never crossed on a small sheet. A sheet that cannot describe a paper gives
/// zero; the mapper then refuses the template instead of dividing by nothing.
double collageMarginMm(const QSizeF &sheetMm);

/// Physical aspect class of a mapped slot: landscape when the millimetre ratio
/// is at least 1.5, portrait when at most 0.667, otherwise square. This is the
/// hint the picker must use, because the normalised hint in the data says
/// nothing about the sheet. Empty for a degenerate rectangle.
QString collageAspectMm(const QRectF &slotMm);

/// One apply() call's destructive side effects, so the dialog can warn honestly
/// instead of guessing. The engine changes nothing else about a frame.
struct CollageApplyReport {
    /// Frames whose crop centre and zoom were reset because the slot aspect is
    /// too far from the frame's current aspect.
    QStringList cropResetIds;
    /// Frames whose frame rotation (angleDeg) was non-zero and is set to zero.
    QStringList rotationResetIds;

    bool isEmpty() const { return cropResetIds.isEmpty() && rotationResetIds.isEmpty(); }
};

/// The shipped catalogue, loaded and validated from
/// `:/templates/collage.json`. The data file is the single source: nothing here
/// is generated into C++.
class CollageTemplates
{
public:
    /// Loads the embedded catalogue. On invalid data, logs the error, returns
    /// an empty catalogue, and makes the reason available through loadError().
    static const CollageTemplates &instance();

    /// The embedded catalogue's load error. Empty when the load succeeds.
    static QString loadError();

    /// Validates the entire catalogue. A malformed entry fails the load.
    /// Rejects `landscapeSlots` because both orientations use the same geometry.
    static Result<CollageTemplates> fromJson(const QByteArray &json);

    /// Every template, in catalogue order.
    const QList<CollageTemplate> &catalogue() const { return m_templates; }

    /// The templates for exactly this many photographs, in catalogue order.
    /// Empty outside 1..10 (and empty when the catalogue failed to load).
    QList<CollageTemplate> templatesForCount(int photoCount) const;

    /// Resolves an id. Null when the id is unknown; the pointer is owned by the
    /// catalogue and valid for as long as its instance lives.
    const CollageTemplate *find(const QString &id) const;

    bool isEmpty() const { return m_templates.isEmpty(); }

    /// Slot rectangles in page millimetres for the physical sheet of `geometry`.
    /// The content box is the sheet inset by half a margin and every slot gives
    /// up half a margin on every edge, so the outer margin and every gutter are
    /// the same value and two equal cells stay equal photographs. Fails with
    /// `template-too-small` when any slot would be under 15 mm on either axis.
    Result<QList<QRectF>> slotsMm(const CollageTemplate &t, const PaperGeometry &geometry) const;

    /// Convenience overload for callers that only have the paper.
    Result<QList<QRectF>> slotsMm(const CollageTemplate &t, const PaperSpec &paper,
                                  bool landscape) const;

    /// The physical aspect class of every slot, in fill order, on this paper.
    /// Same failure as slotsMm().
    Result<QStringList> aspectsMm(const CollageTemplate &t, const PaperSpec &paper,
                                  bool landscape) const;

    /// The frame list a template produces from `page.frames`, or an error.
    /// Exactly one frame per slot, in the same order and with the same ids.
    /// A template whose photoCount disagrees with its slot list is refused, so a
    /// hand-built template can never index past its slots.
    /// Geometry comes from the slot; angle becomes zero, fit becomes Fill and
    /// autoPlaced becomes false so a later added photograph never reflows the
    /// layout. Every other field is copied unchanged, including the source, its
    /// sha, the image rotation, the tone and the effect.
    ///
    /// Crop policy: the crop center and zoom survive when the slot aspect is
    /// within 15 % of the frame's current aspect (relative to the larger of the
    /// two), otherwise they reset to the centre and 1. What was reset is listed
    /// in `report`, so the page can say so before the user commits. The engine
    /// never applies the edit itself; the caller publishes the returned list as
    /// one SetFramesEdit, so one undo restores the layout.
    Result<QList<Frame>> apply(const CollageTemplate &t, const Page &page,
                               CollageApplyReport *report = nullptr) const;

    /// Overload for a page that is not being edited yet.
    Result<QList<Frame>> apply(const CollageTemplate &t, const PaperSpec &paper, bool landscape,
                               const QList<Frame> &frames,
                               CollageApplyReport *report = nullptr) const;

private:
    QList<CollageTemplate> m_templates;
    QHash<QString, qsizetype> m_indexById;
};

/// The catalogue name, falling back to the id for an unnamed template.
QString collageLabel(const CollageTemplate &t);

} // namespace pp
