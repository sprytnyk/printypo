#pragma once

#include "Document.h"

#include <QVariantMap>

namespace pp {

struct PrinterPreset {
    ProjectPrintOptions options;
    PaperSpec paper;
    bool landscape = false;
    BorderlessOverride borderless = BorderlessOverride::Auto;
    bool fineQuality = true;
    bool draftQuality = false;
    bool grayscale = false;

    QString suggestedName(const QString &mediaLabel) const;
};

class PrinterPresetRepository
{
public:
    PrinterPresetRepository();
    explicit PrinterPresetRepository(QString settingsFile);

    QStringList names() const;
    PrinterPreset load(const QString &name) const;
    void save(const QString &name, const PrinterPreset &preset);
    void rename(const QString &oldName, const QString &newName);
    void remove(const QString &name);

private:
    QVariantMap readAll() const;
    void writeAll(const QVariantMap &presets);

    QString m_settingsFile;
    QVariantMap m_sessionPresets;
};

}
