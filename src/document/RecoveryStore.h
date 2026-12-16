#pragma once

#include "ProjectStore.h"
#include "Result.h"

#include <QString>

namespace pp {

class RecoveryStore
{
public:
    explicit RecoveryStore(QString directory = QString());

    Result<void> checkpoint(const DocumentSnapshot &document);
    Result<LoadedProject> loadLatest();

    [[nodiscard]] Result<void> clear();

    QString directory() const { return m_directory; }
    static QString defaultDirectory();

private:
    QString slotName(int index) const;
    QString manifestName() const;
    int nextSlotFromDisk() const;

    QString m_directory;
    int m_nextSlot = 0;
};

}
