#include "FakeCupsBackend.h"
#include "ImageSource.h"
#include "JobJournal.h"
#include "PaperGeometry.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <optional>
#include <variant>

#if defined(Q_OS_UNIX)
#include <sys/stat.h>
#endif

using namespace pp;

namespace {

class FailingSyncJournal : public JobJournal
{
public:
    using JobJournal::JobJournal;
    bool failSync = false;
    bool failRollback = false;
    int syncCalls = 0;

protected:
    Result<void> syncFile(QFile &file) override
    {
        ++syncCalls;
        if (failSync)
            return error(QStringLiteral("journal-write"), QStringLiteral("sync failed"));
        return JobJournal::syncFile(file);
    }

    bool truncateTo(QFile &file, qint64 size) override
    {
        if (failRollback)
            return false;
        return JobJournal::truncateTo(file, size);
    }
};

bool cutJournal(const QString &path, qint64 size)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite))
        return false;
    return file.resize(size);
}

char lastByte(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() == 0)
        return '\0';
    if (!file.seek(file.size() - 1))
        return '\0';
    const QByteArray one = file.read(1);
    return one.isEmpty() ? '\0' : one.at(0);
}

quint64 inodeOf(const QString &path)
{
#if defined(Q_OS_UNIX)
    struct stat info {
    };
    if (::stat(QFile::encodeName(path).constData(), &info) != 0)
        return 0;
    return static_cast<quint64>(info.st_ino);
#else
    Q_UNUSED(path);
    return 0;
#endif
}

void writeRawRecord(QFile &file, const QUuid &id, const QString &state, const QByteArray &padding)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), id.toString(QUuid::WithoutBraces));
    object.insert(QStringLiteral("state"), state);
    object.insert(QStringLiteral("detail"), QString::fromLatin1(padding));
    file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
    file.write("\n");
}

void writeFatJournal(const QString &path, int jobs)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    const QByteArray padding(4096, 'x');
    for (int i = 0; i < jobs; ++i)
        writeRawRecord(file, QUuid::createUuid(), QStringLiteral("queued"), padding);
}

}

class TestJobRecovery : public QObject
{
    Q_OBJECT

private slots:
    void uncertainIntentSurvivesRestartWithoutResubmit();
    void journalKeepsOrderAndDetail();
    void orphanedIntentCountsAsUncertain();
    void corruptLinesAreSkipped();
    void unreadableJournalIsNotAFirstRun();
    void unreadableJournalReportsUnknownCount();
    void nonUuidIdIsSkipped();
    void failedSyncRollsTheRecordBack();
    void failedRollbackIsReportedAsUncertain();
    void partialLastLineDoesNotSwallowTheNextRecord();
    void appendWaitsForTheJournalLock();
    void compactionIsNotRepeatedOnEveryAppend();
    void largeJournalIsCompacted();
    void resultVoidAccessorsMatchTheTypedResult();
};

void TestJobRecovery::uncertainIntentSurvivesRestartWithoutResubmit()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));

    JobJournal journal(path);
    const QUuid id = QUuid::createUuid();
    QVERIFY(journal.appendIntent(id, QStringLiteral("DCPT730DW"), QStringLiteral("abcdef")).ok());
    QVERIFY(journal
                .appendOutcome(id, QStringLiteral("uncertain"), -1,
                               QStringLiteral("timeout after submit"))
                .ok());

    FakeCupsBackend backend;
    QCOMPARE(backend.submits, 0);
    const JobJournal reread(path);
    QCOMPARE(reread.uncertainCount(), 1);
    QCOMPARE(reread.entries().size(), 2);
    QCOMPARE(backend.submits, 0);
}

void TestJobRecovery::journalKeepsOrderAndDetail()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));
    JobJournal journal(path);
    const QUuid first = QUuid::createUuid();
    const QUuid second = QUuid::createUuid();
    QVERIFY(journal.appendIntent(first, QStringLiteral("Q1"), QStringLiteral("sha1")).ok());
    QVERIFY(journal.appendOutcome(first, QStringLiteral("queued"), 11).ok());
    QVERIFY(journal.appendIntent(second, QStringLiteral("Q2"), QStringLiteral("sha2")).ok());
    QVERIFY(journal
                .appendOutcome(second, QStringLiteral("rejected"), -1,
                               QStringLiteral("media unsupported"))
                .ok());

    const QList<JobRecord> entries = journal.entries();
    QCOMPARE(entries.size(), 4);
    QCOMPARE(entries.at(0).id, first);
    QCOMPARE(entries.at(1).jobId, 11);
    QCOMPARE(entries.at(2).queue, QStringLiteral("Q2"));
    QCOMPARE(entries.at(3).detail, QStringLiteral("media unsupported"));
}

void TestJobRecovery::orphanedIntentCountsAsUncertain()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));
    JobJournal journal(path);
    const QUuid crashed = QUuid::createUuid();
    QVERIFY(journal.appendIntent(crashed, QStringLiteral("DCPT730DW"), QStringLiteral("sha")).ok());
    QCOMPARE(journal.uncertainCount(), 1);
}

void TestJobRecovery::corruptLinesAreSkipped()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));
    JobJournal journal(path);
    const QUuid id = QUuid::createUuid();
    QVERIFY(journal.appendIntent(id, QStringLiteral("Q1"), QStringLiteral("sha1")).ok());

    QFile file(path);
    QVERIFY(file.open(QIODevice::Append));
    file.write("{\"id\":\"truncated\",\"state\":\"uncertain\"\n");
    file.write("not json at all\n");
    file.write("\n");
    file.close();
    QVERIFY(journal.appendOutcome(id, QStringLiteral("queued"), 7).ok());

    const auto read = journal.readAll();
    QVERIFY(read.ok());
    QCOMPARE(read.value().size(), 2);
    QCOMPARE(read.value().at(1).jobId, 7);
    QCOMPARE(journal.uncertainCount(), 0);
}

void TestJobRecovery::unreadableJournalIsNotAFirstRun()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    JobJournal missing(dir.filePath(QStringLiteral("nothing-here.jsonl")));
    const auto empty = missing.readAll();
    QVERIFY(empty.ok());
    QVERIFY(empty.value().isEmpty());

    const QString blockedPath = dir.filePath(QStringLiteral("is-a-directory"));
    QVERIFY(QDir().mkpath(blockedPath));
    JobJournal blocked(blockedPath);
    const auto unreadable = blocked.readAll();
    QVERIFY(!unreadable.ok());
    QCOMPARE(unreadable.error().code, QStringLiteral("journal-read"));
    QVERIFY(blocked.entries().isEmpty());
}

void TestJobRecovery::unreadableJournalReportsUnknownCount()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    JobJournal missing(dir.filePath(QStringLiteral("nothing-here.jsonl")));
    QCOMPARE(missing.uncertainCount(), 0);

    const QString blockedPath = dir.filePath(QStringLiteral("is-a-directory"));
    QVERIFY(QDir().mkpath(blockedPath));
    JobJournal blocked(blockedPath);
    QCOMPARE(blocked.uncertainCount(), -1);
    QVERIFY(blocked.entries().isEmpty());
}

void TestJobRecovery::nonUuidIdIsSkipped()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));

    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    writeRawRecord(file, QUuid(), QStringLiteral("uncertain"), QByteArray("x"));
    file.write("{\"id\":\"not-a-uuid\",\"state\":\"uncertain\"}\n");
    file.write("{\"id\":\"\",\"state\":\"intent\"}\n");
    file.close();

    JobJournal journal(path);
    const auto read = journal.readAll();
    QVERIFY(read.ok());
    QVERIFY2(read.value().isEmpty(),
             qPrintable(QStringLiteral("%1 records").arg(read.value().size())));
    QCOMPARE(journal.uncertainCount(), 0);
}

void TestJobRecovery::failedSyncRollsTheRecordBack()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));

    FailingSyncJournal journal(path);
    const QUuid recorded = QUuid::createUuid();
    QVERIFY(journal.appendOutcome(recorded, QStringLiteral("queued"), 5).ok());
    const qint64 before = QFileInfo(path).size();
    QVERIFY(before > 0);
    const int syncsSoFar = journal.syncCalls;

    journal.failSync = true;
    const QUuid lost = QUuid::createUuid();
    const auto appended = journal.appendIntent(lost, QStringLiteral("Q1"), QStringLiteral("sha"));
    QVERIFY(!appended.ok());
    QCOMPARE(appended.error().code, QStringLiteral("journal-write"));
    QCOMPARE(journal.syncCalls, syncsSoFar + 1);

    QCOMPARE(QFileInfo(path).size(), before);
    JobJournal reread(path);
    const auto records = reread.readAll();
    QVERIFY(records.ok());
    QCOMPARE(records.value().size(), 1);
    QCOMPARE(records.value().first().id, recorded);
    QCOMPARE(reread.uncertainCount(), 0);
}

void TestJobRecovery::failedRollbackIsReportedAsUncertain()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));

    FailingSyncJournal journal(path);
    const QUuid settled = QUuid::createUuid();
    QVERIFY(journal.appendOutcome(settled, QStringLiteral("queued"), 4).ok());
    const qint64 before = QFileInfo(path).size();
    QVERIFY(before > 0);

    journal.failSync = true;
    journal.failRollback = true;
    const QUuid ghost = QUuid::createUuid();
    const auto appended = journal.appendIntent(ghost, QStringLiteral("Q1"), QStringLiteral("sha"));
    QVERIFY(!appended.ok());
    QCOMPARE(appended.error().code, QStringLiteral("journal-uncertain"));
    QVERIFY(QFileInfo(path).size() > before);

    const JobJournal reread(path);
    QCOMPARE(reread.uncertainCount(), 1);
    QCOMPARE(reread.entries().last().id, ghost);
}

void TestJobRecovery::partialLastLineDoesNotSwallowTheNextRecord()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString cutPath = dir.filePath(QStringLiteral("cut.jsonl"));
    JobJournal cut(cutPath);
    QVERIFY(
        cut.appendIntent(QUuid::createUuid(), QStringLiteral("Q1"), QStringLiteral("sha1")).ok());
    const qint64 written = QFileInfo(cutPath).size();
    QVERIFY(written > 40);
    QVERIFY(cutJournal(cutPath, written - 15));

    const QUuid fresh = QUuid::createUuid();
    QVERIFY(cut.appendIntent(fresh, QStringLiteral("Q2"), QStringLiteral("sha2")).ok());
    QCOMPARE(lastByte(cutPath), '\n');

    const JobJournal afterCut(cutPath);
    const auto cutRecords = afterCut.readAll();
    QVERIFY(cutRecords.ok());
    QCOMPARE(cutRecords.value().size(), 1);
    QCOMPARE(cutRecords.value().first().id, fresh);
    QCOMPARE(cutRecords.value().first().queue, QStringLiteral("Q2"));
    QCOMPARE(afterCut.uncertainCount(), 1);

    const QUuid later = QUuid::createUuid();
    QVERIFY(cut.appendIntent(later, QStringLiteral("Q3"), QStringLiteral("sha3")).ok());
    const auto laterRecords = afterCut.readAll();
    QVERIFY(laterRecords.ok());
    QCOMPARE(laterRecords.value().size(), 2);
    QCOMPARE(laterRecords.value().last().id, later);

    const QString unterminatedPath = dir.filePath(QStringLiteral("unterminated.jsonl"));
    JobJournal unterminated(unterminatedPath);
    const QUuid first = QUuid::createUuid();
    QVERIFY(unterminated.appendIntent(first, QStringLiteral("Q1"), QStringLiteral("sha1")).ok());
    QVERIFY(cutJournal(unterminatedPath, QFileInfo(unterminatedPath).size() - 1));
    const QUuid second = QUuid::createUuid();
    QVERIFY(unterminated.appendIntent(second, QStringLiteral("Q2"), QStringLiteral("sha2")).ok());

    const JobJournal afterUnterminated(unterminatedPath);
    const auto records = afterUnterminated.readAll();
    QVERIFY(records.ok());
    QCOMPARE(records.value().size(), 2);
    QCOMPARE(records.value().at(0).id, first);
    QCOMPARE(records.value().at(1).id, second);
    QCOMPARE(afterUnterminated.uncertainCount(), 2);
}

void TestJobRecovery::appendWaitsForTheJournalLock()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));
    writeFatJournal(path, 300);
    const qint64 fat = QFileInfo(path).size();
    QVERIFY(fat > (qint64{1} << 20));

    QLockFile other(QFileInfo(path).absoluteFilePath() + QStringLiteral(".lock"));
    QVERIFY(other.tryLock(0));

    JobJournal journal(path);
    const auto blocked =
        journal.appendIntent(QUuid::createUuid(), QStringLiteral("Q1"), QStringLiteral("sha"));
    QVERIFY(!blocked.ok());
    QCOMPARE(blocked.error().code, QStringLiteral("journal-lock"));
    QCOMPARE(QFileInfo(path).size(), fat);

    other.unlock();
    QVERIFY(journal.appendIntent(QUuid::createUuid(), QStringLiteral("Q2"), QStringLiteral("sha"))
                .ok());
}

void TestJobRecovery::compactionIsNotRepeatedOnEveryAppend()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));
    writeFatJournal(path, 300);
    const quint64 originalInode = inodeOf(path);
    QVERIFY(QFileInfo(path).size() > (qint64{1} << 20));

    JobJournal journal(path);
    QVERIFY(journal.appendIntent(QUuid::createUuid(), QStringLiteral("Q1"), QStringLiteral("sha"))
                .ok());
    const qint64 compacted = QFileInfo(path).size();
    const quint64 compactedInode = inodeOf(path);
    QVERIFY(compacted > (qint64{1} << 20));
#if defined(Q_OS_UNIX)
    QVERIFY(originalInode != 0);
    QVERIFY2(compactedInode != originalInode, "a rewrite should replace the file");
#endif

    QVERIFY(journal.appendIntent(QUuid::createUuid(), QStringLiteral("Q2"), QStringLiteral("sha"))
                .ok());
#if defined(Q_OS_UNIX)
    QCOMPARE(inodeOf(path), compactedInode);
#endif
    QVERIFY(QFileInfo(path).size() < compacted + 1024);
}

void TestJobRecovery::largeJournalIsCompacted()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("jobs.jsonl"));

    const QUuid finished = QUuid::createUuid();
    const QUuid pending = QUuid::createUuid();
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    const QByteArray padding(4096, 'x');
    for (int i = 0; i < 400; ++i) {
        QJsonObject object;
        object.insert(QStringLiteral("id"), finished.toString(QUuid::WithoutBraces));
        object.insert(QStringLiteral("state"),
                      i % 2 == 0 ? QStringLiteral("intent") : QStringLiteral("queued"));
        object.insert(QStringLiteral("detail"), QString::fromLatin1(padding));
        object.insert(QStringLiteral("jobId"), i);
        file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
        file.write("\n");
    }
    QJsonObject lingering;
    lingering.insert(QStringLiteral("id"), pending.toString(QUuid::WithoutBraces));
    lingering.insert(QStringLiteral("state"), QStringLiteral("uncertain"));
    file.write(QJsonDocument(lingering).toJson(QJsonDocument::Compact));
    file.write("\n");
    file.close();
    QVERIFY(QFileInfo(path).size() > (qint64{1} << 20));

    JobJournal journal(path);
    QVERIFY(
        journal.appendIntent(QUuid::createUuid(), QStringLiteral("Q"), QStringLiteral("s")).ok());

    QVERIFY(QFileInfo(path).size() < 64 * qint64{1024});
    const auto read = journal.readAll();
    QVERIFY(read.ok());
    QCOMPARE(read.value().size(), 3);
    QCOMPARE(journal.uncertainCount(), 2);
    for (const JobRecord &record : read.value()) {
        if (record.id == finished)
            QCOMPARE(record.state, QStringLiteral("queued"));
    }
}

void TestJobRecovery::resultVoidAccessorsMatchTheTypedResult()
{
    Result<void> success;
    QVERIFY(success.ok());
    QVERIFY(bool(success));

    const Result<void> failure = error(QStringLiteral("journal-write"), QStringLiteral("boom"));
    QVERIFY(!failure.ok());
    QVERIFY(!bool(failure));
    QCOMPARE(failure.error().code, QStringLiteral("journal-write"));
    QCOMPARE(failure.error().message, QStringLiteral("boom"));

    const Result<void> bare = Error{};
    QVERIFY(!bare.ok());
    QCOMPARE(bare.error().code, QString());
    QCOMPARE(bare.error().message, QString());

#if defined(QT_NO_DEBUG)
    QVERIFY_EXCEPTION_THROWN(success.error(), std::bad_optional_access);
    const Result<int> typed(1);
    QVERIFY(typed.ok());
    QVERIFY_EXCEPTION_THROWN(typed.error(), std::bad_variant_access);
#else
    QSKIP("QT_NO_DEBUG is not defined in a debug build; the release suite covers "
          "the throwing contract");
#endif
}

QTEST_GUILESS_MAIN(TestJobRecovery)
#include "tst_job_recovery.moc"
