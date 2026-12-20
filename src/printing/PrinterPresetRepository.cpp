#include "PrinterPresetRepository.h"

#include "AppSettings.h"
#include "PaperCatalog.h"

#include <QRegularExpression>
#include <QSettings>

#include <algorithm>
#include <utility>

namespace pp {

namespace {

const QString kPresets = QStringLiteral("printer/presets");

QString paperCode(const PaperSpec &paper)
{
    if (paper.name == "A4" || paper.name == "A5" || paper.name == "A6")
        return paper.name;
    if (!paper.custom && isFixedPhotoSize(paper)) {
        QString label = paperLabel(paper);
        return label.remove(" cm").replace(" × ", "x").remove(' ');
    }
    return QStringLiteral("%1x%2").arg(paper.sheetWidthMm / 10).arg(paper.sheetHeightMm / 10);
}

QString mediaCode(const QString &option, QString label)
{
    if (option.isEmpty())
        return QStringLiteral("Auto");
    if (option.compare("stationery", Qt::CaseInsensitive) == 0)
        return QStringLiteral("Plain");
    static const QRegularExpression model(QStringLiteral(R"(\b([A-Z]+)-?(\d+[A-Z]*)\b)"));
    const auto match = model.match(label);
    if (match.hasMatch())
        return match.captured(1) + match.captured(2);
    return label.remove(' ').remove('-');
}

}

QString PrinterPreset::suggestedName(const QString &mediaLabel) const
{
    QString orientation = landscape ? "L" : "P";
    if (options.automaticOrientation)
        orientation = "Auto";
    const QString media = mediaCode(options.mediaType, mediaLabel);
    QString borders = "Auto";
    if (borderless == BorderlessOverride::Off)
        borders = "B";
    else if (borderless == BorderlessOverride::On)
        borders = "BL";
    QString quality = fineQuality ? "B" : "N";
    if (draftQuality)
        quality = "D";
    return QStringList{paperCode(paper), orientation, media,
                       borders,          quality,     grayscale ? "G" : "C"}
        .join('-');
}

PrinterPresetRepository::PrinterPresetRepository()
{
    if (!qEnvironmentVariableIsSet("PRINTYPO_NO_SETTINGS"))
        m_settingsFile = settingsFilePath();
}

PrinterPresetRepository::PrinterPresetRepository(QString settingsFile)
    : m_settingsFile(std::move(settingsFile))
{
}

QVariantMap PrinterPresetRepository::readAll() const
{
    if (m_settingsFile.isEmpty())
        return m_sessionPresets;
    return QSettings(m_settingsFile, QSettings::IniFormat).value(kPresets).toMap();
}

void PrinterPresetRepository::writeAll(const QVariantMap &presets)
{
    if (m_settingsFile.isEmpty())
        m_sessionPresets = presets;
    else
        QSettings(m_settingsFile, QSettings::IniFormat).setValue(kPresets, presets);
}

QStringList PrinterPresetRepository::names() const { return readAll().keys(); }

PrinterPreset PrinterPresetRepository::load(const QString &name) const
{
    const QVariantMap data = readAll().value(name).toMap();
    PrinterPreset preset;
    preset.options.queueName = data.value("queue").toString();
    preset.options.mediaType = data.value("media").toString();
    preset.options.copies = data.value("copies", 1).toInt();
    preset.options.automaticOrientation = data.value("automaticOrientation").toBool();
    preset.paper.name = data.value("paper").toString();
    preset.paper.sheetWidthMm = data.value("width").toDouble();
    preset.paper.sheetHeightMm = data.value("height").toDouble();
    preset.landscape = data.value("landscape").toBool();
    preset.borderless =
        static_cast<BorderlessOverride>(std::clamp(data.value("borderless").toInt(), 0, 2));
    const int quality = std::clamp(data.value("quality").toInt(), 0, 2);
    preset.fineQuality = quality == 0;
    preset.draftQuality = quality == 2;
    preset.grayscale = data.value("grey").toBool();
    return preset;
}

void PrinterPresetRepository::save(const QString &name, const PrinterPreset &preset)
{
    QVariantMap presets = readAll();
    int quality = preset.fineQuality ? 0 : 1;
    if (preset.draftQuality)
        quality = 2;
    presets.insert(name, QVariantMap{
                             {"queue", preset.options.queueName},
                             {"media", preset.options.mediaType},
                             {"copies", preset.options.copies},
                             {"automaticOrientation", preset.options.automaticOrientation},
                             {"paper", preset.paper.name},
                             {"width", preset.paper.sheetWidthMm},
                             {"height", preset.paper.sheetHeightMm},
                             {"landscape", preset.landscape},
                             {"borderless", int(preset.borderless)},
                             {"quality", quality},
                             {"grey", preset.grayscale},
                         });
    writeAll(presets);
}

void PrinterPresetRepository::rename(const QString &oldName, const QString &newName)
{
    QVariantMap presets = readAll();
    if (!presets.contains(oldName) || oldName == newName)
        return;
    presets.insert(newName, presets.take(oldName));
    writeAll(presets);
}

void PrinterPresetRepository::remove(const QString &name)
{
    QVariantMap presets = readAll();
    presets.remove(name);
    writeAll(presets);
}

}
