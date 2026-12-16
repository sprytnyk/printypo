#pragma once

#include "Document.h"
#include "Result.h"

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

namespace pp {

struct CollageTemplate;

namespace SlotLayoutEngine {

constexpr double kMinPickerSlotMm = 15.0;

struct Report {
    QStringList cropResetIds;
    QStringList rotationResetIds;
    QStringList leftFreeIds;
    QStringList removedFrameIds;
    int emptySlotsAfter = 0;
};

QList<int> frameIndicesInDisplayOrder(const Page &page);

QList<Frame> photographsInDisplayOrder(const Page &page);

bool matchesTemplate(const QList<Slot> &cells, const CollageTemplate &layout);

Result<Page> applyTemplate(const Page &page, const CollageTemplate &t, Report *report = nullptr);

Result<Page> applyTemplateKeeping(const Page &page, const CollageTemplate &t,
                                  Report *report = nullptr);

Result<Page> fillEmptySlots(Page page, Report *report = nullptr);

Result<Page> placePhoto(Page page, const QString &slotId, Frame frame, Report *report = nullptr);

Result<Page> placePhotos(Page page, const QString &slotId, const QList<Frame> &frames,
                         Report *report = nullptr);

struct PhotoTransfer {
    QString frameId;
    QString slotId;
};

Result<Page> movePhoto(Page page, const PhotoTransfer &transfer, Report *report = nullptr);

Result<Page> swapPhotos(Page page, const PhotoTransfer &transfer, Report *report = nullptr);

Result<Page> emptySlot(Page page, const QString &slotId, Report *report = nullptr);

Page dissolve(const Page &page);

Result<Page> setStyle(Page page, const SlotStyle &style);

bool fitInFreeSpace(const Page &page, Frame &photo);

Result<Page> addSlot(Page page, const QString &afterSlotId = QString());

Result<Page> removeSlot(Page page, const QString &slotId);
Result<Page> removeSlots(Page page, const QSet<QString> &slotIds);

Result<Page> repair(Page page);

Result<DocumentSnapshot> repair(DocumentSnapshot document);

}
}
