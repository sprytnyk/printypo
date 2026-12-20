#pragma once

#include "ProjectRepository.h"

class QDir;

namespace pp {

class ProjectStore : public ProjectRepository
{
public:
    static constexpr int kFormatVersion = 2;

    Result<std::shared_ptr<QLockFile>> lock(const QString &path, ProjectAccess access) override;
    Result<QHash<QString, QString>> save(const QString &path, const DocumentSnapshot &document,
                                         SaveMode mode,
                                         const QSet<QString> &retainedPaths = {}) override;
    Result<LoadedProject> load(const QString &path) override;
    QSet<QString> originalPhotoPaths(const QString &path) const override;

    static QByteArray serialize(const DocumentSnapshot &document, const QDir &projectDir,
                                const QString &portableDir = QString());
    static Result<DocumentSnapshot> deserialize(const QByteArray &json);
};

}
