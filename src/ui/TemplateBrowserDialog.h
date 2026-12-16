#pragma once

#include "CollageTemplates.h"
#include "Document.h"

#include <QDialog>
#include <QImage>
#include <QList>
#include <QPixmap>
#include <QSizeF>
#include <QStringList>

class QButtonGroup;
class QHBoxLayout;
class QLabel;
class QListWidget;
class QPushButton;
class QTimer;

namespace pp {

struct TemplateBrowserRequest {
    PaperSpec paper;
    bool landscape = false;
    QList<Frame> frames;
    QList<Slot> slotList;
    SlotStyle slotStyle;
    QString layoutId;
    QList<QImage> photos;
    int tileLogicalPx = 120;
};

struct TemplateTileState {
    QString id;
    int photoCount = 0;
    bool mapped = false;
    QString paperMessage;
    QList<QRectF> slotRects;
    QPixmap preview;
    QPixmap marked;
    QPixmap current;
    QPixmap markedCurrent;
};

class TemplateBrowserDialog : public QDialog
{
    Q_OBJECT

public:
    explicit TemplateBrowserDialog(const TemplateBrowserRequest &request,
                                   QWidget *parent = nullptr);

    void setPage(const PaperSpec &paper, bool landscape, const QList<Frame> &frames,
                 const QList<QImage> &photos = {}, const QList<Slot> &slotList = {},
                 const SlotStyle &slotStyle = {}, const QString &layoutId = QString());
    void reportApplyFailure(const QString &message);
    bool waitForPendingSync(int timeoutMs = 2000);

    int countChipCount() const;
    int countChipValue(int index) const;
    bool countChipEnabled(int count) const;
    void selectCount(int count);
    int selectedCount() const;

    int templateTileCount() const;
    QStringList templateIds() const;
    void selectTemplate(const QString &id);
    QString selectedTemplateId() const;
    QString templateLabel(const QString &id) const;
    QString templateAccessibleName(const QString &id) const;
    QString templateAccessibleDescription(const QString &id) const;
    QImage templateTileImage(const QString &id) const;
    bool templateMarkedChosen(const QString &id) const;
    bool templateMapped(const QString &id) const;
    QString currentLayoutId() const;
    bool templateIsCurrent(const QString &id) const;
    QString currentLayoutText() const;
    QString gridAccessibleName() const;
    int tileRebuildCount() const { return m_rebuilds; }

    bool applyEnabled() const;
    QString paperMessageText() const;
    QString positionNoticeText() const;
    QString applyErrorText() const;

signals:
    void templateChosen(const QString &templateId);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void buildUi();
    void fillChips();
    void rebuildTiles();
    void refreshSelection();
    void refreshStatus();
    void chooseSelected();
    void orderByDisplay();
    void stepCount(int delta);
    void scheduleSync();
    void runPendingSync();
    QString signature() const;
    void announce();
    QSizeF pageMm() const;
    QSize previewSize() const;
    int currentChipCount() const;
    int preferredCount() const;
    QString effectiveLayoutId() const;
    Page requestPage() const;
    int indexOfTemplate(const QString &id) const;
    const CollageTemplate *templateFor(const QString &id) const;
    QPixmap renderPreview(const QList<QRectF> &slotRects, bool marked, bool current) const;
    QString positionNotice(const TemplateTileState &tile) const;
    QString countLabel(int count) const;

    TemplateBrowserRequest m_request;
    QList<TemplateTileState> m_tiles;
    QString m_selectedId;
    QString m_applyError;
    QString m_builtSignature;
    QString m_announced;
    int m_rebuilds = 0;
    bool m_building = false;

    QLabel *m_subtitle = nullptr;
    QLabel *m_currentLabel = nullptr;
    QWidget *m_chipRow = nullptr;
    QHBoxLayout *m_chipLayout = nullptr;
    QButtonGroup *m_chipGroup = nullptr;
    QList<QPushButton *> m_chipButtons;
    QListWidget *m_grid = nullptr;
    QLabel *m_paperLabel = nullptr;
    QLabel *m_noticeLabel = nullptr;
    QLabel *m_errorLabel = nullptr;
    QPushButton *m_applyButton = nullptr;
    QPushButton *m_cancelButton = nullptr;
    QTimer *m_syncTimer = nullptr;
};

}
