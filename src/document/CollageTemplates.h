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

struct CollageSlot {
    QRectF rect{0.0, 0.0, 1.0, 1.0};
    QString normalizedAspect = QStringLiteral("any");
};

struct CollageTemplate {
    QString id;
    QString name;
    QString family;
    int photoCount = 0;
    QList<CollageSlot> slotList;
};

double collageMarginMm(const QSizeF &sheetMm);

QString collageAspectMm(const QRectF &slotMm);

struct CollageApplyReport {
    QStringList cropResetIds;
    QStringList rotationResetIds;

    bool isEmpty() const { return cropResetIds.isEmpty() && rotationResetIds.isEmpty(); }
};

class CollageTemplates
{
public:
    static const CollageTemplates &instance();

    static QString loadError();

    static Result<CollageTemplates> fromJson(const QByteArray &json);

    const QList<CollageTemplate> &catalogue() const { return m_templates; }

    QList<CollageTemplate> templatesForCount(int photoCount) const;

    const CollageTemplate *find(const QString &id) const;

    bool isEmpty() const { return m_templates.isEmpty(); }

    Result<QList<QRectF>> slotsMm(const CollageTemplate &t, const PaperGeometry &geometry) const;

    Result<QList<QRectF>> slotsMm(const CollageTemplate &t, const PaperSpec &paper,
                                  bool landscape) const;

    Result<QStringList> aspectsMm(const CollageTemplate &t, const PaperSpec &paper,
                                  bool landscape) const;

    Result<QList<Frame>> apply(const CollageTemplate &t, const Page &page,
                               CollageApplyReport *report = nullptr) const;

    Result<QList<Frame>> apply(const CollageTemplate &t, const PaperSpec &paper, bool landscape,
                               const QList<Frame> &frames,
                               CollageApplyReport *report = nullptr) const;

private:
    QList<CollageTemplate> m_templates;
    QHash<QString, qsizetype> m_indexById;
};

QString collageLabel(const CollageTemplate &t);

}
