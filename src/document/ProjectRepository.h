#pragma once

#include "Document.h"
#include "Result.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

#include <memory>

class QLockFile;

namespace pp {

enum class ProjectAccess { Open, Save };
enum class SaveMode { Normal, Portable, Recovery };

struct SourceIssue {
    QString frameId;
    QString path;
    QString refusedPath;
    QByteArray expectedSha256;
    bool missing = false;
    bool changed = false;
    bool blocked = false;
};

struct LoadedProject {
    DocumentSnapshot document;
    QList<SourceIssue> issues;
    QString path;
};

class ProjectRepository
{
public:
    virtual ~ProjectRepository() = default;
    virtual Result<std::shared_ptr<QLockFile>> lock(const QString &path, ProjectAccess access) = 0;
    virtual Result<QHash<QString, QString>> save(const QString &path,
                                                 const DocumentSnapshot &document, SaveMode mode,
                                                 const QSet<QString> &retainedPaths = {}) = 0;
    virtual Result<LoadedProject> load(const QString &path) = 0;
    virtual QSet<QString> originalPhotoPaths(const QString &path) const = 0;
};

std::shared_ptr<ProjectRepository> createProjectRepository();

}
