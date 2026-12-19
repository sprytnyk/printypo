#pragma once

#include "ProjectStore.h"
#include "Result.h"

#include <QLockFile>
#include <QSet>
#include <QString>

#include <memory>

namespace pp {

class RecoveryStore
{
public:
    explicit RecoveryStore(QString directory = QString());

    bool beginSession();
    bool hasSession() const { return bool(m_lock); }

    Result<void> checkpoint(const DocumentSnapshot &document);
    Result<LoadedProject> loadLatest();

    [[nodiscard]] Result<void> clear();

    QString directory() const { return m_directory; }
    static QString defaultDirectory();
    static QSet<QString> checkpointPhotoPaths(const QString &directory);

private:
    QString slotName(int index) const;
    QString manifestName() const;
    int nextSlotFromDisk() const;

    QString m_directory;
    std::unique_ptr<QLockFile> m_lock;
    int m_nextSlot = 0;
};

}
