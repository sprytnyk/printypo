#pragma once

#include "Result.h"

#include <QDateTime>
#include <QList>
#include <QString>
#include <QUuid>

class QFile;

namespace pp {

struct JobRecord {
    QUuid id;
    QString state;
    QString queue;
    QString pdfSha256;
    qint64 jobId = -1;
    QDateTime at;
    QString detail;
};

class JobJournal
{
public:
    explicit JobJournal(QString path = QString());
    virtual ~JobJournal() = default;

    Result<void> appendIntent(const QUuid &id, const QString &queue, const QString &pdfSha256);
    Result<void> appendOutcome(const QUuid &id, const QString &state, qint64 jobId = -1,
                               const QString &detail = QString());

    Result<QList<JobRecord>> readAll() const;

    QList<JobRecord> entries() const;

    int uncertainCount() const;

    QString path() const { return m_path; }
    static QString defaultPath();

protected:
    virtual Result<void> syncFile(QFile &file);

    virtual bool truncateTo(QFile &file, qint64 size);

private:
    Result<void> appendLine(const JobRecord &record);
    Result<void> compactIfNeeded();
    QString m_path;
    qint64 m_compactAfter = 0;
};

}
