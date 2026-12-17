#include "JobJournal.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>

#if defined(Q_OS_UNIX)
#include <unistd.h>
#elif defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <io.h>
#endif

#include <algorithm>

namespace pp {

namespace {

constexpr qint64 kCompactBytes = 1024LL * 1024;

constexpr int kLockWaitMsecs = 2000;

Error writeError()
{
    return error(QStringLiteral("journal-write"),
                 QCoreApplication::translate("Printypo", "The print log cannot be written."));
}

Error uncertainError()
{
    return error(
        QStringLiteral("journal-uncertain"),
        QCoreApplication::translate(
            "Printypo",
            "The journal could not be written, and the half-written entry could not be removed."));
}

Result<void> syncToDisk(QFile &file)
{
    if (!file.flush())
        return writeError();
#if defined(Q_OS_MACOS)
    if (::fsync(file.handle()) != 0)
        return writeError();
#elif defined(Q_OS_UNIX)
    if (::fdatasync(file.handle()) != 0)
        return writeError();
#elif defined(Q_OS_WIN)
    const int descriptor = static_cast<int>(file.handle());
    if (descriptor < 0)
        return writeError();
    const intptr_t raw = ::_get_osfhandle(descriptor);
    if (raw == -1 || !::FlushFileBuffers(reinterpret_cast<HANDLE>(raw)))
        return writeError();
#endif
    return Result<void>();
}

bool endsWithNewline(QFile &file, qint64 size)
{
    if (size <= 0)
        return true;
    if (!file.seek(size - 1))
        return false;
    return file.read(1) == QByteArrayLiteral("\n");
}

QString lockPathFor(const QString &path)
{
    return QFileInfo(path).absoluteFilePath() + QStringLiteral(".lock");
}

QByteArray lineFor(const JobRecord &record)
{
    QJsonObject object;
    object.insert(QStringLiteral("id"), record.id.toString(QUuid::WithoutBraces));
    object.insert(QStringLiteral("state"), record.state);
    object.insert(QStringLiteral("queue"), record.queue);
    object.insert(QStringLiteral("pdfSha256"), record.pdfSha256);
    object.insert(QStringLiteral("jobId"), record.jobId);
    object.insert(QStringLiteral("at"), record.at.toString(Qt::ISODateWithMs));
    object.insert(QStringLiteral("detail"), record.detail);
    QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    line.append('\n');
    return line;
}

}

QString JobJournal::defaultPath()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(base).filePath(QStringLiteral("jobs.jsonl"));
}

JobJournal::JobJournal(QString path)
    : m_path(path.isEmpty() ? defaultPath() : std::move(path)), m_compactAfter(kCompactBytes)
{
}

Result<void> JobJournal::syncFile(QFile &file) { return syncToDisk(file); }

bool JobJournal::truncateTo(QFile &file, qint64 size)
{
    file.flush();
    if (file.resize(size))
        return true;
    qWarning("JobJournal: failed to truncate the journal to %lld bytes: %s",
             static_cast<long long>(size), qPrintable(file.errorString()));
    return false;
}

Result<void> JobJournal::appendLine(const JobRecord &record)
{
    if (!QDir().mkpath(QFileInfo(m_path).absolutePath()))
        return writeError();

    QLockFile lock(lockPathFor(m_path));
    if (!lock.tryLock(kLockWaitMsecs)) {
        return error(QStringLiteral("journal-lock"),
                     QCoreApplication::translate("Printypo", "The print log is currently in use."));
    }

    const auto compacted = compactIfNeeded();
    if (!compacted)
        return compacted.error();

    const qint64 before = QFileInfo(m_path).size();
    QFile file(m_path);
    if (!file.open(QIODevice::ReadWrite | QIODevice::Append))
        return writeError();

    QByteArray payload;
    if (!endsWithNewline(file, before))
        payload.append('\n');
    payload.append(lineFor(record));

    if (file.write(payload) != payload.size()) {
        if (!truncateTo(file, before))
            return uncertainError();
        return writeError();
    }
    const auto synced = syncFile(file);
    if (!synced) {
        if (!truncateTo(file, before))
            return uncertainError();
        return synced.error();
    }
    return Result<void>();
}

Result<void> JobJournal::compactIfNeeded()
{
    const QFileInfo info(m_path);
    if (!info.exists() || info.size() <= m_compactAfter)
        return Result<void>();

    const auto records = readAll();
    if (!records)
        return records.error();

    QList<JobRecord> kept;
    QHash<QUuid, qsizetype> indexById;
    for (const JobRecord &record : records.value()) {
        const auto it = indexById.constFind(record.id);
        if (it == indexById.constEnd()) {
            indexById.insert(record.id, kept.size());
            kept.append(record);
        } else {
            kept[it.value()] = record;
        }
    }

    QSaveFile file(m_path);
    if (!file.open(QIODevice::WriteOnly))
        return writeError();
    for (const JobRecord &record : kept) {
        const QByteArray line = lineFor(record);
        if (file.write(line) != line.size()) {
            file.cancelWriting();
            return writeError();
        }
    }
    if (!file.commit())
        return writeError();
    m_compactAfter = std::max(kCompactBytes, QFileInfo(m_path).size() + kCompactBytes);
    return Result<void>();
}

Result<void> JobJournal::appendIntent(const QUuid &id, const QString &queue,
                                      const QString &pdfSha256)
{
    JobRecord record;
    record.id = id;
    record.state = QStringLiteral("intent");
    record.queue = queue;
    record.pdfSha256 = pdfSha256;
    record.at = QDateTime::currentDateTimeUtc();
    return appendLine(record);
}

Result<void> JobJournal::appendOutcome(const QUuid &id, const QString &state, qint64 jobId,
                                       const QString &detail)
{
    JobRecord record;
    record.id = id;
    record.state = state;
    record.jobId = jobId;
    record.at = QDateTime::currentDateTimeUtc();
    record.detail = detail;
    return appendLine(record);
}

Result<QList<JobRecord>> JobJournal::readAll() const
{
    QList<JobRecord> records;
    QFile file(m_path);
    if (!file.exists())
        return records;
    if (!file.open(QIODevice::ReadOnly)) {
        return error(QStringLiteral("journal-read"),
                     QCoreApplication::translate("Printypo", "The print log cannot be read."));
    }
    while (!file.atEnd()) {
        const QByteArray line = file.readLine().trimmed();
        if (line.isEmpty())
            continue;
        QJsonParseError parseError;
        const QJsonDocument parsed = QJsonDocument::fromJson(line, &parseError);
        if (parseError.error != QJsonParseError::NoError || !parsed.isObject())
            continue;
        const QJsonObject object = parsed.object();
        const QString id = object.value(QStringLiteral("id")).toString();
        if (id.isEmpty())
            continue;
        const QUuid parsedId(id);
        if (parsedId.isNull())
            continue;
        JobRecord record;
        record.id = parsedId;
        record.state = object.value(QStringLiteral("state")).toString();
        record.queue = object.value(QStringLiteral("queue")).toString();
        record.pdfSha256 = object.value(QStringLiteral("pdfSha256")).toString();
        record.jobId = object.value(QStringLiteral("jobId")).toInteger(-1);
        record.at =
            QDateTime::fromString(object.value(QStringLiteral("at")).toString(), Qt::ISODateWithMs);
        record.detail = object.value(QStringLiteral("detail")).toString();
        records.append(record);
    }
    return records;
}

QList<JobRecord> JobJournal::entries() const
{
    const auto records = readAll();
    return records ? records.value() : QList<JobRecord>{};
}

int JobJournal::uncertainCount() const
{
    const auto records = readAll();
    if (!records)
        return -1;

    QHash<QUuid, QString> lastState;
    for (const JobRecord &record : records.value())
        lastState.insert(record.id, record.state);
    int count = 0;
    for (const QString &state : lastState) {
        if (state == QLatin1String("uncertain") || state == QLatin1String("intent"))
            ++count;
    }
    return count;
}

}
