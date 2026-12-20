#pragma once

#include "ProjectRepository.h"
#include "Result.h"

#include <QLockFile>
#include <QSet>
#include <QString>

#include <memory>

namespace pp {

class RecoveryStore
{
public:
    explicit RecoveryStore(QString directory = {},
                           std::shared_ptr<ProjectRepository> projects = createProjectRepository());

    bool beginSession();
    bool hasSession() const { return bool(m_lock); }

    Result<void> checkpoint(const DocumentSnapshot &document);
    Result<LoadedProject> loadLatest();

    [[nodiscard]] Result<void> clear();

    QString directory() const { return m_directory; }
    static QString defaultDirectory();
    QSet<QString> checkpointPhotoPaths() const;

private:
    QString slotName(int index) const;
    QString manifestName() const;
    int nextSlotFromDisk() const;

    std::shared_ptr<ProjectRepository> m_projects;
    QString m_root;
    QString m_directory;
    std::unique_ptr<QLockFile> m_lock;
    int m_nextSlot = 0;
};

}
