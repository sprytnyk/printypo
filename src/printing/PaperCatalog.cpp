#include "PaperCatalog.h"

#include "AppSettings.h"
#include "PrintTicket.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QSettings>

#include <algorithm>
#include <cmath>
#include <memory>

namespace pp {

bool samePaperSize(double width, double height, double otherWidth, double otherHeight)
{
    const auto close = [](double a, double b) { return std::abs(a - b) <= kPaperSizeToleranceMm; };
    return (close(width, otherWidth) && close(height, otherHeight)) ||
           (close(width, otherHeight) && close(height, otherWidth));
}

namespace {

QString cm(double millimetres)
{
    QString text = QString::number(millimetres / 10.0, 'f', 2);
    while (text.endsWith(QLatin1Char('0')))
        text.chop(1);
    if (text.endsWith(QLatin1Char('.')))
        text.chop(1);
    text.replace(QLatin1Char('.'), QLatin1Char(','));
    return text;
}

PaperSpec photoPaper(const QString &name, const QSizeF &size)
{
    PaperSpec paper;
    paper.name = name;
    paper.sheetWidthMm = size.width();
    paper.sheetHeightMm = size.height();
    paper.driverPageWidthMm = size.width();
    paper.driverPageHeightMm = size.height();
    paper.type = PaperType::Glossy;
    paper.borderlessSupported = true;
    return paper;
}

void writeAll(QSettings &settings, const QList<PaperSpec> &papers)
{
    settings.remove(QStringLiteral("customPapers"));
    settings.beginWriteArray(QStringLiteral("customPapers"), int(papers.size()));
    for (int i = 0; i < papers.size(); ++i) {
        settings.setArrayIndex(i);
        const PaperSpec &paper = papers.at(i);
        settings.setValue(QStringLiteral("name"), paper.name);
        settings.setValue(QStringLiteral("widthMm"), paper.sheetWidthMm);
        settings.setValue(QStringLiteral("heightMm"), paper.sheetHeightMm);
        settings.setValue(QStringLiteral("logicalWidthMm"), paper.driverPageWidthMm);
        settings.setValue(QStringLiteral("logicalHeightMm"), paper.driverPageHeightMm);
        settings.setValue(QStringLiteral("type"), paperTypeKey(paper.type));
        settings.setValue(QStringLiteral("borderless"), paper.borderlessSupported);
        settings.setValue(QStringLiteral("hasCheckedOffset"), paper.hasCheckedOffset);
        settings.setValue(QStringLiteral("offsetXMm"), paper.offsetXMm);
        settings.setValue(QStringLiteral("offsetYMm"), paper.offsetYMm);
    }
    settings.endArray();
    settings.sync();
}

bool usableSheetMm(double value) { return std::isfinite(value) && value > 0.0; }

bool usableDriverPageMm(double value) { return std::isfinite(value) && value >= 0.0; }

bool isUsableStoredPaper(const PaperSpec &paper)
{
    return !paper.name.isEmpty() && usableSheetMm(paper.sheetWidthMm) &&
           usableSheetMm(paper.sheetHeightMm) && usableDriverPageMm(paper.driverPageWidthMm) &&
           usableDriverPageMm(paper.driverPageHeightMm) && std::isfinite(paper.offsetXMm) &&
           std::isfinite(paper.offsetYMm);
}

Result<QList<PaperSpec>> corruptPaperFile()
{
    return error(QStringLiteral("paper-corrupt"),
                 QCoreApplication::translate("Printypo", "The paper settings file is damaged."));
}

std::unique_ptr<QLockFile> acquireWriteLock(const QString &lockPath)
{
    if (!QDir().mkpath(QFileInfo(lockPath).absolutePath()))
        return nullptr;
    auto lock = std::make_unique<QLockFile>(lockPath);
    if (!lock->tryLock(250))
        return nullptr;
    return lock;
}

}

QList<PaperSpec> defaultPapers()
{
    PaperSpec a4;
    a4.name = QStringLiteral("A4");
    a4.sheetWidthMm = 210.0;
    a4.sheetHeightMm = 297.0;

    PaperSpec a5;
    a5.name = QStringLiteral("A5");
    a5.sheetWidthMm = 148.0;
    a5.sheetHeightMm = 210.0;

    PaperSpec a6;
    a6.name = QStringLiteral("A6");
    a6.sheetWidthMm = 105.0;
    a6.sheetHeightMm = 148.0;

    const QSizeF fourBySixSize(101.6, 152.4);
    PaperSpec tenByFifteen = photoPaper(QStringLiteral("10 × 15 cm"), QSizeF(100.0, 150.0));
    tenByFifteen.driverPageWidthMm = fourBySixSize.width();
    tenByFifteen.driverPageHeightMm = fourBySixSize.height();
    return {a4,
            a5,
            a6,
            photoPaper(QStringLiteral("9 × 13 cm"), QSizeF(88.9, 127.0)),
            tenByFifteen,
            photoPaper(sizeLabelCm(fourBySixSize.width(), fourBySixSize.height()), fourBySixSize),
            photoPaper(QStringLiteral("13 × 18 cm"), QSizeF(127.0, 177.8))};
}

QString paperLabel(const PaperSpec &paper, const QSizeF &sheetSize)
{
    const QString storedSize = sizeLabelCm(paper.sheetWidthMm, paper.sheetHeightMm);
    if (!paper.custom && paper.name == storedSize &&
        samePaperSize(paper.sheetWidthMm, paper.sheetHeightMm, 101.6, 152.4))
        return QStringLiteral("4 × 6 in");
    const bool showOrientedSize = sheetSize.isValid();
    const QString displaySize =
        showOrientedSize ? sizeLabelCm(sheetSize.width(), sheetSize.height()) : storedSize;
    if (paper.name.isEmpty() || paper.name == storedSize)
        return displaySize;
    if (paper.name == QLatin1String("A4") || paper.name == QLatin1String("A5") ||
        paper.name == QLatin1String("A6"))
        return QStringLiteral("%1 (%2)").arg(paper.name, displaySize);

    const QString sizeSuffix = QStringLiteral(" · ") + storedSize;
    if (paper.custom || !paper.name.endsWith(sizeSuffix)) {
        if (showOrientedSize)
            return QStringLiteral("%1 · %2").arg(paper.name, displaySize);
        return paper.name;
    }

    const QString formatName = paper.name.chopped(sizeSuffix.size());
    static const QRegularExpression sizeCodePrefix(
        QStringLiteral(R"(^(?:[a-z]+_[a-z0-9._-]+_)?\d+(?:[.,]\d+)?\s*[x×]\s*\d+)"),
        QRegularExpression::CaseInsensitiveOption);
    if (!sizeCodePrefix.match(formatName).hasMatch())
        return QStringLiteral("%1 (%2)").arg(formatName, displaySize);
    if (std::abs(paper.sheetWidthMm - paper.sheetHeightMm) < kPaperSizeToleranceMm)
        return QCoreApplication::translate("Printypo", "Square (%1)").arg(displaySize);
    return displaySize;
}

QString sizeLabelCm(double widthMm, double heightMm)
{
    return QStringLiteral("%1 × %2 cm").arg(cm(widthMm), cm(heightMm));
}

QString normalizePrinterModel(QString name)
{
    static const QRegularExpression driverSuffix(
        QStringLiteral(R"((?:,\s*driverless\b.*|[\s_-]+(?:\(USB\)|USB|IPP Everywhere))$)"),
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression separators(QStringLiteral(R"([^\p{L}\p{N}]+)"));
    name = name.trimmed();
    name.remove(driverSuffix);
    return name.remove(separators).toCaseFolded();
}

void completeIppPaperReport(QList<LoadedPaper> &papers, const QList<QSizeF> &sizes,
                            const QString &normalizedModel)
{
    for (const QSizeF &size : sizes) {
        const auto alreadyReported = [size](const LoadedPaper &paper) {
            return samePaperSize(size.width(), size.height(), paper.sizeMm.width(),
                                 paper.sizeMm.height());
        };
        if (!size.isEmpty() && std::none_of(papers.cbegin(), papers.cend(), alreadyReported))
            papers.append({size, {}});
    }
    if (normalizedModel != QLatin1String("canone3600series"))
        return;
    for (auto &paper : papers) {
        if (paper.mediaType == QLatin1String("com.canon-mtgr") &&
            samePaperSize(paper.sizeMm.width(), paper.sizeMm.height(), 101.6, 152.4))
            paper.alternateMediaType = QStringLiteral("com.canon-mtglossy");
    }
}

QString paperMismatchWarning(const PrintTicket &ticket, const QList<LoadedPaper> &ready)
{
    if (ready.isEmpty())
        return {};
    const auto &job = ticket.geometry;
    const auto withType = [](const QString &label, const QString &type) {
        if (type.isEmpty() || type == QLatin1String("auto"))
            return label;
        return QStringLiteral("%1 · %2").arg(label, printerMediaTypeLabel({type, {}}));
    };
    const QString &requested = ticket.driverIdentity == QLatin1String("ipp")
                                   ? ticket.mediaTypeOption
                                   : ticket.ippMediaType;
    QStringList labels;
    const auto papers = defaultPapers();
    for (const LoadedPaper &loaded : ready) {
        const QSizeF size = loaded.sizeMm;
        const auto matches = [&](const QSizeF &other) {
            return samePaperSize(size.width(), size.height(), other.width(), other.height());
        };
        const QString &type = loaded.mediaType;
        const bool typeMatches = requested.isEmpty() || requested == QLatin1String("auto") ||
                                 type.isEmpty() || type == QLatin1String("auto") ||
                                 type == requested || loaded.alternateMediaType == requested;
        if (typeMatches && (matches(job.sheetSizeMm()) || matches(job.driverPageSizeMm())))
            return {};
        QString label = sizeLabelCm(size.width(), size.height());
        for (const auto &paper : papers) {
            if (matches({paper.sheetWidthMm, paper.sheetHeightMm})) {
                label = paperLabel(paper);
                break;
            }
        }
        label = withType(label, type);
        if (!labels.contains(label))
            labels.append(label);
    }
    return QCoreApplication::translate("Printypo",
                                       "You selected %1. The printer reports %2. Print anyway?")
        .arg(withType(paperLabel(job.paper), requested), labels.join(QStringLiteral(", ")));
}

QString paperTypeLabel(PaperType type)
{
    switch (type) {
    case PaperType::Glossy:
        return QCoreApplication::translate("Printypo", "Glossy");
    case PaperType::Matte:
        return QCoreApplication::translate("Printypo", "Matte");
    case PaperType::Plain:
        break;
    }
    return QCoreApplication::translate("Printypo", "Normal");
}

QString printerMediaTypeLabel(const MediaTypeCapability &media)
{
    const QString &option = media.ippMediaType.isEmpty() ? media.option : media.ippMediaType;
    if (media.ippMediaType.isEmpty()) {
        const QString driverText = media.displayName.trimmed();
        if (!driverText.isEmpty() && driverText.compare(option, Qt::CaseInsensitive) != 0)
            return driverText;
    }

    if (option == QLatin1String("photographic-glossy"))
        return paperTypeLabel(PaperType::Glossy);
    if (option == QLatin1String("photographic-matte"))
        return paperTypeLabel(PaperType::Matte);

    static constexpr struct {
        const char *option;
        const char *label;
    } fallbackLabels[] = {
        {"com.canonmtgr", QT_TRANSLATE_NOOP("Printypo", "Photo Paper Plus Glossy II (PP-201)")},
        {"com.canonmtglossy", QT_TRANSLATE_NOOP("Printypo", "Glossy Photo Paper (GP-501)")},
        {"com.canonmthagakiglossy", QT_TRANSLATE_NOOP("Printypo", "Hagaki K")},
        {"com.canonmthagakiglossya", QT_TRANSLATE_NOOP("Printypo", "Hagaki K (A)")},
        {"com.canonmtinkjet", QT_TRANSLATE_NOOP("Printypo", "Ink Jet Hagaki")},
        {"com.canonmtinkjeta", QT_TRANSLATE_NOOP("Printypo", "Ink Jet Hagaki (A)")},
        {"com.canonmthagaki", QT_TRANSLATE_NOOP("Printypo", "Hagaki")},
        {"com.canonmthagakia", QT_TRANSLATE_NOOP("Printypo", "Hagaki (A)")},
        {"stationery", QT_TRANSLATE_NOOP("Printypo", "Plain paper")},
        {"envelope", QT_TRANSLATE_NOOP("Printypo", "Envelope")},
        {"labels", QT_TRANSLATE_NOOP("Printypo", "Labels")},
        {"transparency", QT_TRANSLATE_NOOP("Printypo", "Transparency")},
        {"photographic", QT_TRANSLATE_NOOP("Printypo", "Generic photo paper")},
        {"auto", QT_TRANSLATE_NOOP("Printypo", "Automatic selection")},
    };
    QString key = option.toLower();
    key.replace(QLatin1String("com.canon-"), QLatin1String("com.canon"));
    for (const auto &type : fallbackLabels) {
        if (key == QLatin1String(type.option))
            return QCoreApplication::translate("Printypo", type.label);
    }

    static const QRegularExpression keyword(QStringLiteral("^[A-Za-z]+(?:[-_][A-Za-z]+)*$"));
    if (!keyword.match(option).hasMatch())
        return option;

    static const QRegularExpression wordBreak(QStringLiteral("(?<=[a-z])(?=[A-Z])|[-_]"));
    QString label = option;
    label.replace(wordBreak, QStringLiteral(" "));
    label[0] = label.at(0).toUpper();
    return label;
}

QString paperTypeKey(PaperType type)
{
    switch (type) {
    case PaperType::Glossy:
        return QStringLiteral("glossy");
    case PaperType::Matte:
        return QStringLiteral("matte");
    case PaperType::Plain:
        break;
    }
    return QStringLiteral("plain");
}

PaperType paperTypeFromKey(const QString &key, bool legacyPhoto)
{
    if (key == QLatin1String("glossy"))
        return PaperType::Glossy;
    if (key == QLatin1String("matte"))
        return PaperType::Matte;
    if (key == QLatin1String("plain"))
        return PaperType::Plain;
    return legacyPhoto ? PaperType::Glossy : PaperType::Plain;
}

bool isFixedPhotoSize(const PaperSpec &paper)
{
    return samePaperSize(paper.sheetWidthMm, paper.sheetHeightMm, 88.9, 127.0) ||
           samePaperSize(paper.sheetWidthMm, paper.sheetHeightMm, 100.0, 150.0) ||
           samePaperSize(paper.sheetWidthMm, paper.sheetHeightMm, 101.6, 152.4) ||
           samePaperSize(paper.sheetWidthMm, paper.sheetHeightMm, 127.0, 177.8);
}

CustomPaperStore::CustomPaperStore(const QString &settingsFile) : m_settingsFile(settingsFile) {}

CustomPaperStore::~CustomPaperStore() = default;

std::unique_ptr<QSettings> CustomPaperStore::openSettings() const
{
    const QString path = m_settingsFile.isEmpty() ? settingsFilePath() : m_settingsFile;
    return std::make_unique<QSettings>(path, QSettings::IniFormat);
}

QString CustomPaperStore::writeLockPath() const
{
    const QString fileName = m_settingsFile.isEmpty() ? settingsFilePath() : m_settingsFile;
    return fileName + QStringLiteral(".papers.lock");
}

Result<QList<PaperSpec>> CustomPaperStore::readAll() const
{
    const std::unique_ptr<QSettings> settings = openSettings();
    QList<PaperSpec> papers;
    bool damaged = false;
    const int count = settings->beginReadArray(QStringLiteral("customPapers"));
    for (int i = 0; i < count; ++i) {
        settings->setArrayIndex(i);
        PaperSpec paper;
        paper.name = settings->value(QStringLiteral("name")).toString().trimmed();
        paper.sheetWidthMm = settings->value(QStringLiteral("widthMm")).toDouble();
        paper.sheetHeightMm = settings->value(QStringLiteral("heightMm")).toDouble();
        paper.driverPageWidthMm = settings->value(QStringLiteral("logicalWidthMm")).toDouble();
        paper.driverPageHeightMm = settings->value(QStringLiteral("logicalHeightMm")).toDouble();
        paper.type = paperTypeFromKey(settings->value(QStringLiteral("type")).toString());
        paper.borderlessSupported = settings->value(QStringLiteral("borderless")).toBool();
        paper.hasCheckedOffset = settings->value(QStringLiteral("hasCheckedOffset")).toBool();
        paper.offsetXMm = settings->value(QStringLiteral("offsetXMm")).toDouble();
        paper.offsetYMm = settings->value(QStringLiteral("offsetYMm")).toDouble();
        paper.custom = true;
        if (!isUsableStoredPaper(paper)) {
            damaged = true;
            break;
        }
        papers.append(paper);
    }
    settings->endArray();

    if (damaged)
        return corruptPaperFile();

    switch (settings->status()) {
    case QSettings::NoError:
        break;
    case QSettings::FormatError:
        return corruptPaperFile();
    case QSettings::AccessError:
        return error(QStringLiteral("paper-read"),
                     QCoreApplication::translate("Printypo", "The paper settings cannot be read."));
    }

    const QString prefix = QStringLiteral("customPapers/");
    for (const QString &key : settings->allKeys()) {
        if (!key.startsWith(prefix))
            continue;
        const QString rest = key.mid(prefix.size());
        if (rest == QLatin1String("size"))
            continue;
        const QStringList parts = rest.split(QLatin1Char('/'));
        if (parts.size() != 2 || parts.at(1).isEmpty())
            return corruptPaperFile();
        bool numeric = false;
        const int index = parts.first().toInt(&numeric);
        if (!numeric || parts.first() != QString::number(index) || index < 1 || index > count)
            return corruptPaperFile();
    }
    return papers;
}

QList<PaperSpec> CustomPaperStore::all() const
{
    const auto read = readAll();
    return read ? read.value() : QList<PaperSpec>{};
}

Result<void> CustomPaperStore::save(const PaperSpec &paper)
{
    PaperSpec stored = paper;
    stored.name = stored.name.trimmed();
    if (stored.name.isEmpty())
        return error(QStringLiteral("paper-name"),
                     QCoreApplication::translate("Printypo", "Give the paper a name."));
    if (!isUsableStoredPaper(stored))
        return error(QStringLiteral("paper-size"),
                     QCoreApplication::translate("Printypo", "The paper size is not valid."));

    const std::unique_ptr<QLockFile> lock = acquireWriteLock(writeLockPath());
    if (!lock)
        return error(QStringLiteral("paper-lock"),
                     QCoreApplication::translate("Printypo", "The paper could not be saved."));
    const std::unique_ptr<QSettings> settings = openSettings();

    const auto existing = readAll();
    if (!existing)
        return existing.error();
    QList<PaperSpec> papers = existing.value();
    for (qsizetype i = papers.size() - 1; i >= 0; --i) {
        if (papers.at(i).name.compare(stored.name, Qt::CaseInsensitive) == 0)
            papers.removeAt(i);
    }
    stored.custom = true;
    papers.append(stored);
    writeAll(*settings, papers);
    if (settings->status() != QSettings::NoError)
        return error(QStringLiteral("paper-write"),
                     QCoreApplication::translate("Printypo", "The paper could not be saved."));
    return Result<void>();
}

Result<void> CustomPaperStore::remove(const QString &name)
{
    const QString trimmed = name.trimmed();
    const std::unique_ptr<QLockFile> lock = acquireWriteLock(writeLockPath());
    if (!lock)
        return error(QStringLiteral("paper-lock"),
                     QCoreApplication::translate("Printypo", "The paper could not be deleted."));
    const std::unique_ptr<QSettings> settings = openSettings();

    const auto existing = readAll();
    if (!existing)
        return existing.error();
    QList<PaperSpec> papers = existing.value();
    bool matched = false;
    for (qsizetype i = papers.size() - 1; i >= 0; --i) {
        if (papers.at(i).name.compare(trimmed, Qt::CaseInsensitive) == 0) {
            papers.removeAt(i);
            matched = true;
        }
    }
    if (!matched) {
        return error(QStringLiteral("paper-missing"),
                     QCoreApplication::translate("Printypo", "We cannot find this paper."));
    }
    writeAll(*settings, papers);
    if (settings->status() != QSettings::NoError)
        return error(QStringLiteral("paper-write"),
                     QCoreApplication::translate("Printypo", "The paper could not be deleted."));
    return Result<void>();
}

}
