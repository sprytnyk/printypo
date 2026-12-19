#pragma once

#include "Document.h"
#include "Result.h"

#include <QHash>
#include <QObject>
#include <QSet>
#include <QUndoStack>

#include <functional>
#include <optional>
#include <variant>

namespace pp {

struct FrameChange {
    QString frameId;
    Frame frame;
};

struct AddFrameEdit {
    Frame frame;
    int pageIndex = -1;
};

struct SetPaperEdit {
    int pageIndex = 0;
    PaperSpec paper;
};

struct RotatePageEdit {
    int pageIndex = 0;
};

struct FitPageEdit {
    int pageIndex = 0;
};

struct AddPageEdit {
    int afterIndex = -1;
};

struct DuplicatePageEdit {
    int pageIndex = 0;
};

struct RemovePageEdit {
    int pageIndex = 0;
};

struct MovePageEdit {
    int from = 0;
    int to = 0;
};

struct ReorderFrameEdit {
    QString frameId;
    int delta = 1;
};

struct SetFramesEdit {
    int pageIndex = 0;
    QList<Frame> frames;
};

struct PageLayout {
    int pageIndex = -1;
    std::optional<bool> landscape;
    std::optional<QList<Frame>> frames;
    std::optional<CutGuides> cutGuides;
    std::optional<BorderlessOverride> borderlessOverride;
    std::optional<QList<Slot>> slotList;
    std::optional<SlotStyle> slotStyle;
    std::optional<QString> layoutId;
    std::optional<QList<TextItem>> texts;
    std::optional<QList<PhotoSource>> unusedPhotos;
};

struct ApplyLayoutEdit {
    QList<PageLayout> pages;
    QList<Page> newPages;
    int insertIndex = -1;
    int selectPage = -1;
    QString actionText;
    QString coalesceKey;
};

Result<void> validateLayoutEdit(const DocumentSnapshot &document, const ApplyLayoutEdit &edit);

struct SetRecipeEdit {
    ColorRecipe recipe;
};

struct SetProjectPaperEdit {
    PaperSpec paper;
    bool turnOffBorderless = false;
};

struct SetProjectLandscapeEdit {
    bool landscape = false;
};

struct SetPrintQualityEdit {
    bool fineQuality = true;
    bool draftQuality = false;
};

struct SetBorderlessEdit {
    QString pageId;
    BorderlessOverride mode = BorderlessOverride::Auto;
};

struct SetProjectPrintOptionsEdit {
    ProjectPrintOptions options;
};

struct SetPrintSetupEdit {
    PaperSpec paper;
    std::optional<bool> landscape;
    BorderlessOverride borderless;
    bool fineQuality;
    bool draftQuality;
    bool grayscale;
};

using DocumentEdit =
    std::variant<FrameChange, AddFrameEdit, SetPaperEdit, RotatePageEdit, FitPageEdit, AddPageEdit,
                 DuplicatePageEdit, RemovePageEdit, MovePageEdit, ReorderFrameEdit, SetFramesEdit,
                 ApplyLayoutEdit, SetRecipeEdit, SetProjectPaperEdit, SetProjectLandscapeEdit,
                 SetPrintQualityEdit, SetPrintSetupEdit, SetBorderlessEdit,
                 SetProjectPrintOptionsEdit>;

class CanvasController : public QObject
{
    Q_OBJECT

public:
    explicit CanvasController(QObject *parent = nullptr);

    DocumentSnapshot document() const { return m_document; }
    int pageCount() const { return static_cast<int>(m_document.pages.size()); }
    void setDocument(const DocumentSnapshot &document);
    void setCurrentPage(int index);
    Result<void> apply(const DocumentEdit &edit);
    Result<void> disableBorderless(const std::function<bool(const Page &)> &unsupported);

    Result<void> publishPage(const Page &page, const QString &actionText = QString(),
                             const QString &coalesceKey = QString());

    QUndoStack *undoStack() const { return m_undo; }
    QSet<QString> retainedPhotoPaths() const;
    void remapPhotoPaths(const QHash<QString, QString> &paths);
    bool canUndo() const { return m_undo->canUndo(); }
    bool canRedo() const { return m_undo->canRedo(); }

    enum class Change { Edit, Navigation, Load };

signals:
    void documentChanged(const DocumentSnapshot &document, Change change);

private:
    friend class SnapshotCommand;
    using SnapshotChange = std::function<void(DocumentSnapshot &)>;
    void updateHistory(const SnapshotChange &change);
    Result<void> applyPrintChange(const SnapshotChange &change);
    void pushPageEdit(DocumentSnapshot after);
    void replaceSnapshot(const DocumentSnapshot &snapshot, bool keepSelection = false);
    void finishEdit();
    void repairDocument();

    DocumentSnapshot m_document;
    QUndoStack *m_undo = nullptr;
};

}
