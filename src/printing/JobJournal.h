#pragma once

#include "Result.h"

#include <QDateTime>
#include <QList>
#include <QString>
#include <QUuid>

class QFile;

namespace pp {

/// Append-only record of print intent and outcome. The intent is durable before
/// the first side-effecting CUPS call, so a crash cannot silently resubmit.
struct JobRecord {
    QUuid id;
    QString state; ///< intent, queued, rejected, uncertain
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

    /// Appends one record and syncs it to disk before returning success.
    /// On a write or sync failure, the journal restores its previous length.
    /// If that fails too, it returns 'journal-uncertain'. Keep the spool for
    /// that error because the record may have survived.
    Result<void> appendIntent(const QUuid &id, const QString &queue, const QString &pdfSha256);
    /// Uses the same error codes as appendIntent().
    Result<void> appendOutcome(const QUuid &id, const QString &state, qint64 jobId = -1,
                               const QString &detail = QString());

    /// Every readable record, oldest first. A missing file is a first run and
    /// returns an empty list; an existing but unreadable file is an error.
    /// Lines damaged by a crash are skipped instead of becoming junk records.
    Result<QList<JobRecord>> readAll() const;

    /// Convenience wrapper: an unreadable journal looks empty here. Use
    /// readAll() where "cannot read" must not mean "nothing happened".
    QList<JobRecord> entries() const;

    /// Counts jobs whose last state is intent or uncertain.
    /// Returns -1 if the journal cannot be read.
    int uncertainCount() const;

    QString path() const { return m_path; }
    static QString defaultPath();

protected:
    /// Syncs the file to disk. Tests override this to check rollback after a failed sync.
    virtual Result<void> syncFile(QFile &file);

    /// Restores the journal's previous length after a failed append. Tests
    /// override this to check which files the caller keeps when truncation fails.
    virtual bool truncateTo(QFile &file, qint64 size);

private:
    Result<void> appendLine(const JobRecord &record);
    /// Caller holds the journal lock: it reads, rewrites and replaces the file.
    Result<void> compactIfNeeded();
    QString m_path;
    /// Size the journal has to grow past before the next compaction. It is
    /// remembered per instance, so the owner must keep the journal for the
    /// session (JobController does): a fresh object per print would bound
    /// nothing.
    qint64 m_compactAfter = 0;
};

} // namespace pp
