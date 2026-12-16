#include "CanvasController.h"

#include "LayoutEngine.h"
#include "SlotGeometry.h"
#include "SlotLayoutEngine.h"

#include <QCoreApplication>
#include <QSet>
#include <QUndoCommand>

#include <QtMath>

#include <algorithm>
#include <cmath>

namespace pp {

namespace {

struct LocatedFrame {
    int pageIndex = -1;
    int frameIndex = -1;
    Frame frame;
};

LocatedFrame locate(const DocumentSnapshot &snapshot, const QString &frameId)
{
    LocatedFrame located;
    for (int p = 0; p < snapshot.pages.size(); ++p) {
        const Page &page = snapshot.pages.at(p);
        for (int f = 0; f < page.frames.size(); ++f) {
            if (page.frames.at(f).id == frameId) {
                located.pageIndex = p;
                located.frameIndex = f;
                located.frame = page.frames.at(f);
                return located;
            }
        }
    }
    return located;
}

Result<void> validateSlotState(const QList<Slot> &slotValues, const QList<Frame> &frames,
                               const SlotStyle &style)
{
    // The editor may only publish a style it could have produced: an
    // out-of-range margin or gap, or a non-finite radius, is a bug in the
    // caller, not something to sanitise silently behind its back.
    if (!(SlotGeometry::sanitiseStyle(style) == style)) {
        return error(QStringLiteral("layout-slot-style"),
                     QCoreApplication::translate(
                         "Printypo", "The margin, gap or corner radius value is invalid."));
    }
    QSet<QString> slotIds;
    for (const Slot &slot : slotValues) {
        if (slot.id.isEmpty() || slotIds.contains(slot.id)) {
            return error(
                QStringLiteral("layout-slot-id"),
                QCoreApplication::translate("Printypo", "A slot identifier is empty or repeated."));
        }
        if (!SlotGeometry::unitRectIsValid(slot.unitRect)) {
            return error(QStringLiteral("layout-slot-unit"),
                         QCoreApplication::translate("Printypo", "A slot falls outside the page."));
        }
        slotIds.insert(slot.id);
    }
    QSet<QString> assigned;
    for (const Frame &frame : frames) {
        if (frame.slotId.isEmpty())
            continue;
        if (!slotIds.contains(frame.slotId)) {
            return error(QStringLiteral("layout-slot-dangling"),
                         QCoreApplication::translate(
                             "Printypo", "A photo refers to a slot that does not exist."));
        }
        if (assigned.contains(frame.slotId)) {
            return error(
                QStringLiteral("layout-slot-duplicate"),
                QCoreApplication::translate("Printypo", "Two photos cannot occupy the same slot."));
        }
        assigned.insert(frame.slotId);
    }
    return Result<void>();
}

} // namespace

Result<void> validateLayoutEdit(const DocumentSnapshot &document, const ApplyLayoutEdit &edit)
{
    QSet<int> touched;
    for (const PageLayout &change : edit.pages) {
        if (change.pageIndex < 0 || change.pageIndex >= document.pages.size()) {
            return error(QStringLiteral("layout-page-index"),
                         QCoreApplication::translate("Printypo", "Invalid page number."));
        }
        if (touched.contains(change.pageIndex)) {
            return error(QStringLiteral("layout-page-duplicate"),
                         QCoreApplication::translate("Printypo",
                                                     "A page can appear only once in the change."));
        }
        touched.insert(change.pageIndex);

        // The slot invariant is validated on the page the edit produces, not on
        // the edit's fields alone: replacing only the frames or only the slot
        // list must not be able to create a dangling assignment.
        const Page &page = document.pages.at(change.pageIndex);
        const QList<Slot> &slotValues = change.slotList ? *change.slotList : page.slotList;
        const QList<Frame> &frames = change.frames ? *change.frames : page.frames;
        const SlotStyle &style = change.slotStyle ? *change.slotStyle : page.slotStyle;
        auto slotState = validateSlotState(slotValues, frames, style);
        if (!slotState)
            return slotState;
    }

    QSet<QString> pageIds;
    for (const Page &page : document.pages)
        pageIds.insert(page.id);
    QSet<QString> newIds;
    for (const Page &page : edit.newPages) {
        if (page.id.isEmpty()) {
            return error(QStringLiteral("layout-page-id"),
                         QCoreApplication::translate("Printypo", "The page id cannot be empty."));
        }
        if (pageIds.contains(page.id)) {
            return error(QStringLiteral("layout-page-id"),
                         QCoreApplication::translate("Printypo", "A new page id already exists."));
        }
        if (newIds.contains(page.id)) {
            return error(
                QStringLiteral("layout-page-id"),
                QCoreApplication::translate("Printypo", "Two new pages have the same id."));
        }
        newIds.insert(page.id);
    }

    if (edit.insertIndex < -1 || edit.insertIndex > document.pages.size()) {
        return error(QStringLiteral("layout-insert-index"),
                     QCoreApplication::translate("Printypo", "Invalid insertion position."));
    }

    const int finalPages = int(document.pages.size()) + int(edit.newPages.size());
    if (edit.selectPage < -1 || edit.selectPage >= finalPages) {
        return error(QStringLiteral("layout-select-page"),
                     QCoreApplication::translate("Printypo", "Invalid selected page."));
    }
    return Result<void>();
}

void rotatePageTo(Page &page, bool targetLandscape)
{
    if (page.landscape == targetLandscape)
        return;
    // A slotted frame is re-mapped from the cell it had on the old sheet to the
    // cell it has on the new one, so its composition inside the section
    // survives the turn. The old page is the reference for that mapping.
    const Page before = page;
    const QSizeF oldSize = sheetSizeMm(page);
    const bool forward = targetLandscape;
    page.landscape = targetLandscape;
    for (Frame &frame : page.frames) {
        if (!frame.slotId.isEmpty())
            continue;
        const double oldX = frame.cx;
        const double oldY = frame.cy;
        if (forward) {
            frame.cx = oldSize.height() - oldY;
            frame.cy = oldX;
            frame.angleDeg += 90.0;
        } else {
            frame.cx = oldY;
            frame.cy = oldSize.width() - oldX;
            frame.angleDeg -= 90.0;
        }
        while (frame.angleDeg > 180.0)
            frame.angleDeg -= 360.0;
        while (frame.angleDeg <= -180.0)
            frame.angleDeg += 360.0;
    }
    // A caption turns with the sheet.
    for (TextItem &text : page.texts) {
        const double oldX = text.cx;
        const double oldY = text.cy;
        if (forward) {
            text.cx = oldSize.height() - oldY;
            text.cy = oldX;
            text.angleDeg += 90.0;
        } else {
            text.cx = oldY;
            text.cy = oldSize.width() - oldX;
            text.angleDeg -= 90.0;
        }
        text.angleDeg = normalizedImageRotationDeg(text.angleDeg);
    }
    if (page.hasLayout())
        page = SlotGeometry::remapToPaper(before, std::move(page));
}

Page fittedPage(const Page &page)
{
    Page fitted = page;
    const QSizeF size = sheetSizeMm(page);
    if (size.width() <= 0.0 || size.height() <= 0.0)
        return fitted;
    double factor = 1.0;
    for (const Frame &frame : page.frames) {
        // A slotted photograph is clipped to its cell, so it can never overflow
        // the sheet and fitting it would only break the composition inside the
        // section.
        if (!frame.slotId.isEmpty())
            continue;
        if (!LayoutEngine::validFrame(frame))
            continue;
        const double rad = qDegreesToRadians(frame.angleDeg);
        const double width =
            std::abs(frame.width * std::cos(rad)) + std::abs(frame.height * std::sin(rad));
        const double height =
            std::abs(frame.width * std::sin(rad)) + std::abs(frame.height * std::cos(rad));
        const double extentX = std::abs(frame.cx - size.width() / 2.0) + width / 2.0;
        const double extentY = std::abs(frame.cy - size.height() / 2.0) + height / 2.0;
        if (extentX > 0.0)
            factor = std::min(factor, (size.width() / 2.0) / extentX);
        if (extentY > 0.0)
            factor = std::min(factor, (size.height() / 2.0) / extentY);
    }
    factor = std::clamp(factor, 0.02, 1.0);
    for (Frame &frame : fitted.frames) {
        if (!frame.slotId.isEmpty())
            continue;
        frame.cx = size.width() / 2.0 + (frame.cx - size.width() / 2.0) * factor;
        frame.cy = size.height() / 2.0 + (frame.cy - size.height() / 2.0) * factor;
        frame.width *= factor;
        frame.height *= factor;
    }
    return fitted;
}

class SnapshotCommand : public QUndoCommand
{
public:
    struct CoalesceKey {
        QString value;
    };

    SnapshotCommand(CanvasController *controller, DocumentSnapshot before, DocumentSnapshot after,
                    const QString &text, CoalesceKey coalesceKey = {}, bool keepSelection = false)
        : m_controller(controller), m_before(std::move(before)), m_after(std::move(after)),
          m_coalesceKey(std::move(coalesceKey.value)), m_keepSelection(keepSelection)
    {
        setText(text);
    }

    /// A non-empty key makes consecutive edits with the same key fold into one
    /// step: the typing debounce uses this so a paragraph is one undo.
    int id() const override { return m_coalesceKey.isEmpty() ? -1 : 1; }

    bool mergeWith(const QUndoCommand *other) override
    {
        const auto *next = static_cast<const SnapshotCommand *>(other);
        if (m_coalesceKey.isEmpty() || next->m_coalesceKey != m_coalesceKey)
            return false;
        // Keep this command's "before" and take the newer "after", so one undo
        // restores the state before the session started.
        m_after = next->m_after;
        return true;
    }

    void undo() override { m_controller->replaceSnapshot(m_before, m_keepSelection); }
    void redo() override { m_controller->replaceSnapshot(m_after, m_keepSelection); }

    void updatePrintSettings(const CanvasController::PrintChange &change) const
    {
        change(m_before);
        change(m_after);
    }

private:
    CanvasController *m_controller;
    // QUndoStack exposes const commands. Their saved pages follow manual print settings.
    mutable DocumentSnapshot m_before;
    mutable DocumentSnapshot m_after;
    QString m_coalesceKey;
    bool m_keepSelection;
};

CanvasController::CanvasController(QObject *parent) : QObject(parent), m_undo(new QUndoStack(this))
{
    m_undo->setUndoLimit(200);
}

void CanvasController::setDocument(const DocumentSnapshot &document)
{
    m_document = document;
    repairDocument();
    m_undo->clear();
    emit documentChanged(m_document, Change::Load);
}

Result<void> CanvasController::applyPrintChange(const PrintChange &change)
{
    DocumentSnapshot after = m_document;
    change(after);
    auto repaired = SlotLayoutEngine::repair(std::move(after));
    if (!repaired)
        return repaired.error();
    // Paper and orientation also move the artwork. Apply the same change to
    // both sides of each canvas edit, including edits waiting to be redone.
    for (int i = 0; i < m_undo->count(); ++i)
        static_cast<const SnapshotCommand *>(m_undo->command(i))->updatePrintSettings(change);
    if (repaired.value() == m_document)
        return {};
    m_document = std::move(repaired.value());
    emit documentChanged(m_document, Change::Edit);
    return {};
}

Result<void>
CanvasController::disableBorderless(const std::function<bool(const Page &)> &unsupported)
{
    return applyPrintChange([&](DocumentSnapshot &document) {
        for (Page &page : document.pages) {
            if (page.borderlessOverride == BorderlessOverride::On && unsupported(page))
                page.borderlessOverride = BorderlessOverride::Off;
        }
    });
}

void CanvasController::pushPageEdit(DocumentSnapshot after)
{
    m_undo->push(new SnapshotCommand(this, m_document, std::move(after), {},
                                     SnapshotCommand::CoalesceKey{}, true));
}

Result<void> CanvasController::apply(const DocumentEdit &edit)
{
    return std::visit(
        [this](const auto &value) -> Result<void> {
            using T = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<T, FrameChange>) {
                const LocatedFrame located = locate(m_document, value.frameId);
                if (located.frameIndex < 0)
                    return Result<void>();
                // Repair the proposed state before the no-op comparison, so a
                // FrameChange that repairs to the current document (a dangling
                // slot id, say) does not push a dead undo step. Geometry is not
                // repaired: a slotted frame's rectangle is the user's.
                DocumentSnapshot probe = m_document;
                if (Frame *target = findFrame(probe, value.frameId)) {
                    *target = value.frame;
                } else {
                    return Result<void>();
                }
                auto repaired = SlotLayoutEngine::repair(std::move(probe));
                if (!repaired)
                    return repaired.error();
                const Frame *after = findFrame(repaired.value(), value.frameId);
                if (!after || located.frame == *after)
                    return Result<void>();
                pushPageEdit(std::move(repaired.value()));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, AddFrameEdit>) {
                if (m_document.pages.isEmpty())
                    return Result<void>();
                DocumentSnapshot after = m_document;
                const int index = value.pageIndex >= 0 && value.pageIndex < after.pages.size()
                                      ? value.pageIndex
                                      : after.currentPage;
                after.pages[index].frames.append(value.frame);
                pushPageEdit(std::move(after));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, FitPageEdit>) {
                if (value.pageIndex >= 0 && value.pageIndex < m_document.pages.size() &&
                    !m_document.pages.at(value.pageIndex).frames.isEmpty()) {
                    DocumentSnapshot after = m_document;
                    after.pages[value.pageIndex] = fittedPage(after.pages.at(value.pageIndex));
                    pushPageEdit(std::move(after));
                }
                return Result<void>();
            } else if constexpr (std::is_same_v<T, RotatePageEdit>) {
                if (value.pageIndex >= 0 && value.pageIndex < m_document.pages.size()) {
                    DocumentSnapshot after = m_document;
                    Page &page = after.pages[value.pageIndex];
                    rotatePageTo(page, !page.landscape);
                    pushPageEdit(std::move(after));
                }
                return Result<void>();
            } else if constexpr (std::is_same_v<T, AddPageEdit>) {
                DocumentSnapshot after = m_document;
                Page page;
                page.id = makeId(QStringLiteral("page"));
                if (after.currentPage >= 0 && after.currentPage < after.pages.size()) {
                    const Page &current = after.pages.at(after.currentPage);
                    page.paper = current.paper;
                    page.landscape = current.landscape;
                    page.borderlessOverride = current.borderlessOverride;
                }
                int index = value.afterIndex >= 0 && value.afterIndex < after.pages.size()
                                ? value.afterIndex + 1
                                : after.pages.size();
                after.pages.insert(index, page);
                after.currentPage = index;
                m_undo->push(new SnapshotCommand(
                    this, m_document, after, QCoreApplication::translate("Printypo", "Add page")));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, DuplicatePageEdit>) {
                if (value.pageIndex < 0 || value.pageIndex >= m_document.pages.size())
                    return Result<void>();
                DocumentSnapshot after = m_document;
                Page copy = after.pages.at(value.pageIndex);
                copy.id = makeId(QStringLiteral("page"));
                for (Frame &frame : copy.frames)
                    frame.id = makeId(QStringLiteral("frame"));
                for (TextItem &text : copy.texts)
                    text.id = makeId(QStringLiteral("text"));
                after.pages.insert(value.pageIndex + 1, copy);
                after.currentPage = value.pageIndex + 1;
                m_undo->push(
                    new SnapshotCommand(this, m_document, after,
                                        QCoreApplication::translate("Printypo", "Copy the page")));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, RemovePageEdit>) {
                if (m_document.pages.size() <= 1 || value.pageIndex < 0 ||
                    value.pageIndex >= m_document.pages.size())
                    return Result<void>();
                DocumentSnapshot after = m_document;
                after.pages.removeAt(value.pageIndex);
                after.currentPage = std::clamp(value.pageIndex, 0, int(after.pages.size()) - 1);
                m_undo->push(
                    new SnapshotCommand(this, m_document, after,
                                        QCoreApplication::translate("Printypo", "Delete page")));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, MovePageEdit>) {
                if (value.from < 0 || value.from >= m_document.pages.size() || value.to < 0 ||
                    value.to >= m_document.pages.size() || value.from == value.to)
                    return Result<void>();
                DocumentSnapshot after = m_document;
                after.pages.move(value.from, value.to);
                after.currentPage = value.to;
                m_undo->push(
                    new SnapshotCommand(this, m_document, after,
                                        QCoreApplication::translate("Printypo", "Reorder pages")));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, ReorderFrameEdit>) {
                const LocatedFrame located = locate(m_document, value.frameId);
                if (located.pageIndex < 0)
                    return Result<void>();
                Page &page = m_document.pages[located.pageIndex];
                const int target =
                    std::clamp(located.frameIndex + value.delta, 0, int(page.frames.size()) - 1);
                if (target == located.frameIndex)
                    return Result<void>();
                DocumentSnapshot after = m_document;
                after.pages[located.pageIndex].frames.move(located.frameIndex, target);
                m_undo->push(
                    new SnapshotCommand(this, m_document, after,
                                        QCoreApplication::translate("Printypo", "Layer order")));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, SetProjectPaperEdit>) {
                return applyPrintChange([&](DocumentSnapshot &document) {
                    for (Page &page : document.pages) {
                        if (page.paper != value.paper) {
                            const Page before = page;
                            page.paper = value.paper;
                            page = SlotGeometry::remapToPaper(before, std::move(page));
                        }
                        if (value.turnOffBorderless &&
                            page.borderlessOverride == BorderlessOverride::On)
                            page.borderlessOverride = BorderlessOverride::Off;
                    }
                });
            } else if constexpr (std::is_same_v<T, SetProjectLandscapeEdit>) {
                return applyPrintChange([&](DocumentSnapshot &document) {
                    for (Page &page : document.pages)
                        rotatePageTo(page, value.landscape);
                });
            } else if constexpr (std::is_same_v<T, SetPrintSetupEdit>) {
                return applyPrintChange([&](DocumentSnapshot &document) {
                    for (Page &page : document.pages) {
                        if (page.paper != value.paper) {
                            const Page before = page;
                            page.paper = value.paper;
                            page = SlotGeometry::remapToPaper(before, std::move(page));
                        }
                        rotatePageTo(page, value.landscape);
                        page.borderlessOverride = value.borderless;
                    }
                    document.fineQuality = value.fineQuality;
                    document.draftQuality = value.draftQuality;
                    document.recipe.grayscale = value.grayscale;
                });
            } else if constexpr (std::is_same_v<T, SetPrintQualityEdit>) {
                return applyPrintChange([&](DocumentSnapshot &document) {
                    document.fineQuality = value.fineQuality;
                    document.draftQuality = value.draftQuality;
                });
            } else if constexpr (std::is_same_v<T, SetRecipeEdit>) {
                return applyPrintChange(
                    [&](DocumentSnapshot &document) { document.recipe = value.recipe; });
            } else if constexpr (std::is_same_v<T, SetBorderlessEdit>) {
                return applyPrintChange([&](DocumentSnapshot &document) {
                    const int index = pageIndexOf(document, value.pageId);
                    if (index >= 0)
                        document.pages[index].borderlessOverride = value.mode;
                });
            } else if constexpr (std::is_same_v<T, SetProjectPrintOptionsEdit>) {
                return applyPrintChange(
                    [&](DocumentSnapshot &document) { document.printOptions = value.options; });
            } else if constexpr (std::is_same_v<T, SetFramesEdit>) {
                if (value.pageIndex < 0 || value.pageIndex >= m_document.pages.size())
                    return Result<void>();
                DocumentSnapshot after = m_document;
                after.pages[value.pageIndex].frames = value.frames;
                // Repair the slot assignments first; if the result equals the
                // current document it is not an edit and must not push a dead
                // undo step. Frame geometry is the user's and is kept.
                auto repaired = SlotLayoutEngine::repair(std::move(after));
                if (!repaired)
                    return repaired.error();
                after = repaired.value();
                if (after == m_document)
                    return Result<void>();
                m_undo->push(new SnapshotCommand(
                    this, m_document, after, QCoreApplication::translate("Printypo", "Layout")));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, ApplyLayoutEdit>) {
                auto valid = validateLayoutEdit(m_document, value);
                if (!valid)
                    return valid;
                DocumentSnapshot after = m_document;
                int firstChanged = -1;
                for (const PageLayout &change : value.pages) {
                    if (change.pageIndex < 0 || change.pageIndex >= after.pages.size())
                        continue;
                    Page &page = after.pages[change.pageIndex];
                    if (change.landscape)
                        page.landscape = *change.landscape;
                    if (change.frames)
                        page.frames = *change.frames;
                    if (change.cutGuides)
                        page.cutGuides = *change.cutGuides;
                    if (change.borderlessOverride)
                        page.borderlessOverride = *change.borderlessOverride;
                    if (change.slotList)
                        page.slotList = *change.slotList;
                    if (change.slotStyle)
                        page.slotStyle = *change.slotStyle;
                    if (change.layoutId)
                        page.layoutId = *change.layoutId;
                    if (change.texts)
                        page.texts = *change.texts;
                    if (change.unusedPhotos)
                        page.unusedPhotos = *change.unusedPhotos;
                    if (firstChanged < 0 || change.pageIndex < firstChanged)
                        firstChanged = change.pageIndex;
                }
                const int insertAt = value.insertIndex < 0 ? int(after.pages.size())
                                                           : std::clamp(value.insertIndex, 0,
                                                                        int(after.pages.size()));
                for (int i = 0; i < value.newPages.size(); ++i)
                    after.pages.insert(insertAt + i, value.newPages.at(i));

                // Repair before the no-op comparison. A stale-geometry edit that
                // repairs to the current document is navigation, not an edit.
                auto repaired = SlotLayoutEngine::repair(std::move(after));
                if (!repaired)
                    return repaired.error();
                after = repaired.value();

                // A page selection alone is navigation, not an edit: it changes
                // currentPage and emits the document, but adds no undo step.
                if (after == m_document) {
                    if (value.selectPage >= 0 && value.selectPage != m_document.currentPage)
                        setCurrentPage(value.selectPage);
                    return Result<void>();
                }

                int target = value.selectPage;
                if (target < 0) {
                    if (firstChanged >= 0) {
                        target = firstChanged;
                        if (!value.newPages.isEmpty() && insertAt <= target)
                            target += int(value.newPages.size());
                    } else if (!value.newPages.isEmpty()) {
                        target = insertAt;
                    } else {
                        target = after.currentPage;
                    }
                }
                after.currentPage = std::clamp(target, 0, int(after.pages.size()) - 1);

                const QString text = value.actionText.isEmpty()
                                         ? QCoreApplication::translate("Printypo", "Layout")
                                         : value.actionText;
                m_undo->push(new SnapshotCommand(this, m_document, after, text,
                                                 SnapshotCommand::CoalesceKey{value.coalesceKey}));
                return Result<void>();
            } else if constexpr (std::is_same_v<T, SetPaperEdit>) {
                if (value.pageIndex >= 0 && value.pageIndex < m_document.pages.size() &&
                    m_document.pages.at(value.pageIndex).paper != value.paper) {
                    DocumentSnapshot after = m_document;
                    Page &page = after.pages[value.pageIndex];
                    const Page before = page;
                    page.paper = value.paper;
                    page = SlotGeometry::remapToPaper(before, std::move(page));
                    pushPageEdit(std::move(after));
                }
                return Result<void>();
            }
            return Result<void>();
        },
        edit);
}

Result<void> CanvasController::publishPage(const Page &page, const QString &actionText,
                                           const QString &coalesceKey)
{
    if (page.id.isEmpty()) {
        return error(QStringLiteral("page-missing"),
                     QCoreApplication::translate("Printypo", "Invalid page number."));
    }
    const int index = pageIndexOf(m_document, page.id);
    if (index < 0) {
        return error(QStringLiteral("page-missing"),
                     QCoreApplication::translate("Printypo", "Invalid page number."));
    }
    // Every field of the finished page is published, so a caller cannot forget
    // the slot list, the style or the label: the page it computed is the page
    // that lands, and a validation failure comes back to the caller.
    ApplyLayoutEdit edit;
    PageLayout change;
    change.pageIndex = index;
    change.landscape = page.landscape;
    change.frames = page.frames;
    change.cutGuides = page.cutGuides;
    change.borderlessOverride = page.borderlessOverride;
    change.slotList = page.slotList;
    change.slotStyle = page.slotStyle;
    change.layoutId = page.layoutId;
    change.texts = page.texts;
    change.unusedPhotos = page.unusedPhotos;
    edit.pages.append(change);
    edit.actionText = actionText;
    edit.selectPage = index;
    edit.coalesceKey = coalesceKey;
    return apply(edit);
}

void CanvasController::setCurrentPage(int index)
{
    if (index < 0 || index >= m_document.pages.size() || index == m_document.currentPage)
        return;
    m_document.currentPage = index;
    emit documentChanged(m_document, Change::Navigation);
}

void CanvasController::replaceSnapshot(const DocumentSnapshot &snapshot, bool keepSelection)
{
    const int currentPage = m_document.currentPage;
    const bool keepPage = keepSelection || m_document.pages == snapshot.pages;
    m_document = snapshot;
    if (keepPage)
        m_document.currentPage = currentPage;
    if (m_document.currentPage < 0 || m_document.currentPage >= m_document.pages.size())
        m_document.currentPage =
            std::clamp(m_document.currentPage, 0, std::max(0, int(m_document.pages.size()) - 1));
    finishEdit();
}

void CanvasController::finishEdit()
{
    repairDocument();
    emit documentChanged(m_document, Change::Edit);
}

void CanvasController::repairDocument()
{
    const auto repaired = SlotLayoutEngine::repair(m_document);
    if (!repaired)
        return;
    m_document = repaired.value();
#ifndef QT_NO_DEBUG
    // The invariant is asserted here and tested directly; a debug build stops at
    // the first writer that broke it instead of painting a drifted page.
    for (const Page &page : m_document.pages) {
        const QSizeF sheet = sheetSizeMm(page);
        if (sheet.width() > 0.0 && sheet.height() > 0.0)
            Q_ASSERT(SlotGeometry::layoutConsistent(page));
    }
#endif
}

} // namespace pp
