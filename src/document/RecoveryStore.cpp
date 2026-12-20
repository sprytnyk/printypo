#include "RecoveryStore.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>

#include <algorithm>

namespace pp {

namespace {

const QString kSlotA = QStringLiteral("recovery-a.json");
const QString kSlotB = QStringLiteral("recovery-b.json");
const QString kManifest = QStringLiteral("latest.txt");

bool isSlotName(const QString &name) { return name == kSlotA || name == kSlotB; }

QStringList sessionDirectories(const QDir &root)
{
    QStringList directories{root.path()};
    for (const QString &name :
         root.entryList({QStringLiteral("session-*")}, QDir::Dirs | QDir::NoSymLinks))
        directories.append(root.filePath(name));
    return directories;
}
}

QString RecoveryStore::defaultDirectory()
{
    const QString base = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    return QDir(base).filePath(QStringLiteral("recovery"));
}

RecoveryStore::RecoveryStore(QString directory, std::shared_ptr<ProjectRepository> projects)
    : m_projects(std::move(projects)),
      m_root(directory.isEmpty() ? defaultDirectory() : std::move(directory)), m_directory(m_root)
{
    m_nextSlot = nextSlotFromDisk();
}

QSet<QString> RecoveryStore::checkpointPhotoPaths() const
{
    QSet<QString> paths;
    for (const QString &session : sessionDirectories(QDir(m_root))) {
        const QDir dir(session);
        for (const auto &slot : {kSlotA, kSlotB})
            paths.unite(m_projects->originalPhotoPaths(dir.filePath(slot)));
    }
    return paths;
}

bool RecoveryStore::beginSession()
{
    if (m_lock)
        return true;
    const QDir root(m_directory);
    if (!root.mkpath(QStringLiteral(".")))
        return false;
    const auto candidates = sessionDirectories(root);
    const auto claim = [this](const QString &path) {
        auto lock =
            std::make_unique<QLockFile>(QDir(path).filePath(QStringLiteral("session.lock")));
        lock->setStaleLockTime(0);
        if (!lock->tryLock())
            return false;
        m_lock = std::move(lock);
        m_directory = path;
        m_nextSlot = nextSlotFromDisk();
        return true;
    };
    for (const QString &path : candidates) {
        const QDir dir(path);
        if ((dir.exists(kSlotA) || dir.exists(kSlotB)) && claim(path))
            return true;
    }
    for (const QString &path : candidates) {
        if (claim(path))
            return true;
    }
    const QString path = root.filePath(QStringLiteral("session-") +
                                       QUuid::createUuid().toString(QUuid::WithoutBraces));
    return root.mkdir(path) && claim(path);
}

QString RecoveryStore::slotName(int index) const { return index % 2 == 0 ? kSlotA : kSlotB; }

QString RecoveryStore::manifestName() const
{
    QFile manifest(QDir(m_directory).filePath(kManifest));
    if (!manifest.open(QIODevice::ReadOnly))
        return QString();
    const QString name = QString::fromLatin1(manifest.readAll()).trimmed();
    return isSlotName(name) ? name : QString();
}

int RecoveryStore::nextSlotFromDisk() const
{
    const QString latest = manifestName();
    if (latest == kSlotA)
        return 1;
    if (latest == kSlotB)
        return 0;

    const QFileInfo a(QDir(m_directory).filePath(kSlotA));
    const QFileInfo b(QDir(m_directory).filePath(kSlotB));
    if (!a.exists())
        return 0;
    if (!b.exists())
        return 1;
    return a.lastModified() <= b.lastModified() ? 0 : 1;
}

Result<void> RecoveryStore::checkpoint(const DocumentSnapshot &document)
{
    if (!QDir().mkpath(m_directory)) {
        return error(QStringLiteral("recovery-dir"),
                     QCoreApplication::translate("Printypo", "The session could not be saved."));
    }

    const int index = m_nextSlot;
    const QString slot = slotName(index);
    const auto saved =
        m_projects->save(QDir(m_directory).filePath(slot), document, SaveMode::Recovery);
    if (!saved)
        return saved.error();

    QSaveFile manifest(QDir(m_directory).filePath(kManifest));
    if (!manifest.open(QIODevice::WriteOnly)) {
        return error(QStringLiteral("recovery-manifest"),
                     QCoreApplication::translate("Printypo", "The session could not be saved."));
    }
    const QByteArray name = slot.toLatin1();
    if (manifest.write(name) != name.size()) {
        manifest.cancelWriting();
        return error(QStringLiteral("recovery-manifest"),
                     QCoreApplication::translate("Printypo", "The session could not be saved."));
    }
    if (!manifest.commit()) {
        return error(QStringLiteral("recovery-manifest"),
                     QCoreApplication::translate("Printypo", "The session could not be saved."));
    }

    m_nextSlot = (index + 1) % 2;
    return Result<void>();
}

Result<LoadedProject> RecoveryStore::loadLatest()
{
    struct Candidate {
        QFileInfo info;
        bool preferred = false;
    };

    const QString preferredName = manifestName();
    QList<Candidate> candidates;
    for (const QString &name : {kSlotA, kSlotB}) {
        const QFileInfo info(QDir(m_directory).filePath(name));
        if (info.exists() && info.isFile())
            candidates.append({info, name == preferredName});
    }
    if (candidates.isEmpty()) {
        return error(QStringLiteral("recovery-empty"),
                     QCoreApplication::translate("Printypo", "There is no work to continue."));
    }

    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const Candidate &left, const Candidate &right) {
                         if (left.info.lastModified() != right.info.lastModified())
                             return left.info.lastModified() > right.info.lastModified();
                         if (left.preferred != right.preferred)
                             return left.preferred;
                         return left.info.fileName() < right.info.fileName();
                     });

    for (const Candidate &candidate : candidates) {
        const auto loaded = m_projects->load(candidate.info.absoluteFilePath());
        if (loaded)
            return loaded;
    }
    return error(QStringLiteral("recovery-corrupt"),
                 QCoreApplication::translate("Printypo", "The earlier work cannot be opened."));
}

Result<void> RecoveryStore::clear()
{
    for (const QString &name : {kSlotA, kSlotB, kManifest}) {
        const QString path = QDir(m_directory).filePath(name);
        if (!QFileInfo::exists(path))
            continue;
        if (!QFile::remove(path)) {
            return error(
                QStringLiteral("recovery-clear"),
                QCoreApplication::translate("Printypo", "The saved session could not be deleted."));
        }
    }
    m_nextSlot = 0;
    return Result<void>();
}

}
