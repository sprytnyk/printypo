#pragma once

#include "Document.h"
#include "Result.h"

#include <QList>
#include <QString>

#include <memory>

class QSettings;

namespace pp {

inline constexpr double kPaperSizeToleranceMm = 0.45;

bool samePaperSize(double width, double height, double otherWidth, double otherHeight);

QList<PaperSpec> defaultPapers();

QString paperLabel(const PaperSpec &paper, const QSizeF &sheetSize = {});

QString sizeLabelCm(double widthMm, double heightMm);

struct LoadedPaper;
struct PrintTicket;
QString normalizePrinterModel(QString name);
void completeIppPaperReport(QList<LoadedPaper> &papers, const QList<QSizeF> &sizes,
                            const QString &normalizedModel);
QString paperMismatchWarning(const PrintTicket &ticket, const QList<LoadedPaper> &ready);

QString paperTypeLabel(PaperType type);

struct MediaTypeCapability;

QString printerMediaTypeLabel(const MediaTypeCapability &media);

QString paperTypeKey(PaperType type);

PaperType paperTypeFromKey(const QString &key, bool legacyPhoto = false);

bool isFixedPhotoSize(const PaperSpec &paper);

class CustomPaperStore
{
public:
    explicit CustomPaperStore(const QString &settingsFile = QString());
    ~CustomPaperStore();

    CustomPaperStore(const CustomPaperStore &) = delete;
    CustomPaperStore &operator=(const CustomPaperStore &) = delete;

    Result<QList<PaperSpec>> readAll() const;

    QList<PaperSpec> all() const;

    Result<void> save(const PaperSpec &paper);
    Result<void> remove(const QString &name);

private:
    std::unique_ptr<QSettings> openSettings() const;

    QString writeLockPath() const;

    QString m_settingsFile;
};

}
