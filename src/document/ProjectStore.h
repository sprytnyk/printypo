#pragma once

#include "Document.h"
#include "Result.h"

#include <QHash>
#include <QList>
#include <QSet>
#include <QString>

class QDir;

namespace pp {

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

class ProjectStore
{
public:
    static constexpr int kFormatVersion = 2;

    Result<QHash<QString, QString>> save(const QString &path, const DocumentSnapshot &document,
                                         SaveMode mode, const QSet<QString> &retainedPaths = {});
    Result<LoadedProject> load(const QString &path);
    static QSet<QString> originalPhotoPaths(const QString &path);

    static QByteArray serialize(const DocumentSnapshot &document, const QDir &projectDir,
                                const QString &portableDir = QString());
    static Result<DocumentSnapshot> deserialize(const QByteArray &json);
};

}
