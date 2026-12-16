#pragma once

#include "Document.h"
#include "Result.h"

#include <QList>
#include <QString>

class QDir;

namespace pp {

enum class SaveMode { Normal, Portable };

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

class ProjectStore
{
public:
    static constexpr int kFormatVersion = 2;

    Result<void> save(const QString &path, const DocumentSnapshot &document, SaveMode mode);
    Result<LoadedProject> load(const QString &path);

    static QByteArray serialize(const DocumentSnapshot &document, const QDir &projectDir,
                                const QString &portableDir = QString());
    static Result<DocumentSnapshot> deserialize(const QByteArray &json);
};

}
