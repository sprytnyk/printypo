#include "PaperCatalog.h"

#include "AppSettings.h"
#include "PrintTicket.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QLockFile>
#include <QRegularExpression>
#include <QSettings>

#include <cmath>
#include <memory>

namespace pp {

namespace {

constexpr double kSizeTolerance = 0.45;

bool sameSize(double width, double height, double otherWidth, double otherHeight)
{
    const auto close = [](double a, double b) { return std::abs(a - b) <= kSizeTolerance; };
    return (close(width, otherWidth) && close(height, otherHeight)) ||
           (close(width, otherHeight) && close(height, otherWidth));
}

/// Centimetre text without trailing zeros: 210 -> "21", 297 -> "29,7".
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
    paper.physicalWidthMm = size.width();
    paper.physicalHeightMm = size.height();
    paper.logicalWidthMm = size.width();
    paper.logicalHeightMm = size.height();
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
        settings.setValue(QStringLiteral("widthMm"), paper.physicalWidthMm);
        settings.setValue(QStringLiteral("heightMm"), paper.physicalHeightMm);
        settings.setValue(QStringLiteral("logicalWidthMm"), paper.logicalWidthMm);
        settings.setValue(QStringLiteral("logicalHeightMm"), paper.logicalHeightMm);
        settings.setValue(QStringLiteral("type"), paperTypeKey(paper.type));
        settings.setValue(QStringLiteral("borderless"), paper.borderlessSupported);
        settings.setValue(QStringLiteral("hasCheckedOffset"), paper.hasCheckedOffset);
        settings.setValue(QStringLiteral("offsetXMm"), paper.offsetXMm);
        settings.setValue(QStringLiteral("offsetYMm"), paper.offsetYMm);
    }
    settings.endArray();
    settings.sync();
}

/// A millimetre value that can describe a real sheet. Infinite is excluded:
/// +inf passes a bare `> 0` test, then produces an empty or infinite rectangle
/// everywhere downstream.
bool usablePhysicalMm(double value) { return std::isfinite(value) && value > 0.0; }

/// A declared logical axis. Zero means "not declared" and is valid; anything
/// negative or non-finite is not a measurement.
bool usableLogicalMm(double value) { return std::isfinite(value) && value >= 0.0; }

/// A stored sheet. The offsets count too: they are added to the placement, so a
/// hand-edited NaN or infinity would travel through every page as a usable
/// paper. Any sign is a real correction; only a non-finite value is not.
bool isUsableStoredPaper(const PaperSpec &paper)
{
    return !paper.name.isEmpty() && usablePhysicalMm(paper.physicalWidthMm) &&
           usablePhysicalMm(paper.physicalHeightMm) && usableLogicalMm(paper.logicalWidthMm) &&
           usableLogicalMm(paper.logicalHeightMm) && std::isfinite(paper.offsetXMm) &&
           std::isfinite(paper.offsetYMm);
}

Result<QList<PaperSpec>> corruptPaperFile()
{
    return error(QStringLiteral("paper-corrupt"),
                 QCoreApplication::translate("Printypo", "The paper settings file is damaged."));
}

/// Write lock for one store file, shared by every instance (and every copy of
/// the app) that rewrites it. save() and remove() are read-modify-write cycles,
/// so without it two writers silently drop each other's papers.
///
/// The name is deliberately not "<file>.lock": QSettings takes that lock itself
/// while it syncs a file, so a lock of our own on the same name would wait for
/// the QSettings lock inside writeAll() and freeze the caller.
std::unique_ptr<QLockFile> acquireWriteLock(const QString &lockPath)
{
    if (!QDir().mkpath(QFileInfo(lockPath).absolutePath()))
        return nullptr;
    auto lock = std::make_unique<QLockFile>(lockPath);
    // Called on the GUI thread: fail fast with the real reason instead of
    // freezing the window behind another instance's lock.
    if (!lock->tryLock(250))
        return nullptr;
    return lock;
}

} // namespace

QList<PaperSpec> defaultPapers()
{
    PaperSpec a4;
    a4.name = QStringLiteral("A4");
    a4.physicalWidthMm = 210.0;
    a4.physicalHeightMm = 297.0;

    PaperSpec a5;
    a5.name = QStringLiteral("A5");
    a5.physicalWidthMm = 148.0;
    a5.physicalHeightMm = 210.0;

    PaperSpec a6;
    a6.name = QStringLiteral("A6");
    a6.physicalWidthMm = 105.0;
    a6.physicalHeightMm = 148.0;

    // 10 × 15 cm paper uses the driver's 4 × 6 in mode.
    const QSizeF fourBySixSize(101.6, 152.4);
    PaperSpec tenByFifteen = photoPaper(QStringLiteral("10 × 15 cm"), QSizeF(100.0, 150.0));
    tenByFifteen.logicalWidthMm = fourBySixSize.width();
    tenByFifteen.logicalHeightMm = fourBySixSize.height();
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
    const QString storedSize = sizeLabelCm(paper.physicalWidthMm, paper.physicalHeightMm);
    if (!paper.custom && paper.name == storedSize &&
        sameSize(paper.physicalWidthMm, paper.physicalHeightMm, 101.6, 152.4))
        return QStringLiteral("4 × 6 in");
    const bool showPageSize = sheetSize.isValid();
    QString displaySize =
        showPageSize ? sizeLabelCm(sheetSize.width(), sheetSize.height()) : storedSize;
    if (paper.name.isEmpty() || paper.name == storedSize)
        return displaySize;
    if (paper.name == QLatin1String("A4") || paper.name == QLatin1String("A5") ||
        paper.name == QLatin1String("A6"))
        return QStringLiteral("%1 (%2)").arg(paper.name, displaySize);

    // Projects and presets store printer paper names as "name · size".
    const QString sizeSuffix = QStringLiteral(" · ") + storedSize;
    if (paper.custom || !paper.name.endsWith(sizeSuffix)) {
        if (showPageSize)
            return QStringLiteral("%1 · %2").arg(paper.name, displaySize);
        return paper.name;
    }

    const QString formatName = paper.name.chopped(sizeSuffix.size());
    // Drivers can append suffixes to size codes. The dimensions come from the paper entry.
    static const QRegularExpression sizeCodePrefix(
        QStringLiteral(R"(^(?:[a-z]+_[a-z0-9._-]+_)?\d+(?:[.,]\d+)?\s*[x×]\s*\d+)"),
        QRegularExpression::CaseInsensitiveOption);
    if (!sizeCodePrefix.match(formatName).hasMatch())
        return QStringLiteral("%1 (%2)").arg(formatName, displaySize);
    if (std::abs(paper.physicalWidthMm - paper.physicalHeightMm) < kSizeTolerance)
        return QCoreApplication::translate("Printypo", "Square (%1)").arg(displaySize);
    return displaySize;
}

QString sizeLabelCm(double widthMm, double heightMm)
{
    return QStringLiteral("%1 × %2 cm").arg(cm(widthMm), cm(heightMm));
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
    const QString &option = media.option;
    QString driverText = media.displayName.trimmed();
    if (!driverText.isEmpty() && driverText.compare(option, Qt::CaseInsensitive) != 0)
        return driverText;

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
        {"photographic", QT_TRANSLATE_NOOP("Printypo", "Generic photo paper")},
        {"auto", QT_TRANSLATE_NOOP("Printypo", "Automatic selection")},
    };
    const QString key = option.toLower();
    for (const auto &type : fallbackLabels) {
        if (key == QLatin1String(type.option))
            return QCoreApplication::translate("Printypo", type.label);
    }

    // Dots and digits can be part of a vendor code.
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
    return sameSize(paper.physicalWidthMm, paper.physicalHeightMm, 88.9, 127.0) ||
           sameSize(paper.physicalWidthMm, paper.physicalHeightMm, 100.0, 150.0) ||
           sameSize(paper.physicalWidthMm, paper.physicalHeightMm, 101.6, 152.4) ||
           sameSize(paper.physicalWidthMm, paper.physicalHeightMm, 127.0, 177.8);
}

CustomPaperStore::CustomPaperStore(const QString &settingsFile) : m_settingsFile(settingsFile) {}

CustomPaperStore::~CustomPaperStore() = default;

std::unique_ptr<QSettings> CustomPaperStore::openSettings() const
{
    // A new object per operation, on purpose: see the header. Constructing it is
    // cheap and does not read the file until the first value access.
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
        paper.physicalWidthMm = settings->value(QStringLiteral("widthMm")).toDouble();
        paper.physicalHeightMm = settings->value(QStringLiteral("heightMm")).toDouble();
        // A missing logical size means "same as the physical size".
        paper.logicalWidthMm = settings->value(QStringLiteral("logicalWidthMm")).toDouble();
        paper.logicalHeightMm = settings->value(QStringLiteral("logicalHeightMm")).toDouble();
        paper.type = paperTypeFromKey(settings->value(QStringLiteral("type")).toString());
        paper.borderlessSupported = settings->value(QStringLiteral("borderless")).toBool();
        paper.hasCheckedOffset = settings->value(QStringLiteral("hasCheckedOffset")).toBool();
        paper.offsetXMm = settings->value(QStringLiteral("offsetXMm")).toDouble();
        paper.offsetYMm = settings->value(QStringLiteral("offsetYMm")).toDouble();
        // Everything in this store was defined by the user: the flag follows
        // from the store, it is not a second piece of information to keep.
        paper.custom = true;
        // An entry the app would never write (no name, no usable size) is
        // damage, not a paper to drop quietly: the array still claims it exists.
        if (!isUsableStoredPaper(paper)) {
            damaged = true;
            break;
        }
        papers.append(paper);
    }
    settings->endArray();

    if (damaged)
        return corruptPaperFile();

    // A list rebuilt from a half-read file would be written straight back by the
    // next save(), and every paper the file still held would be gone. Report the
    // damage instead of pretending the user has no papers.
    switch (settings->status()) {
    case QSettings::NoError:
        break;
    case QSettings::FormatError:
        return corruptPaperFile();
    case QSettings::AccessError:
        return error(QStringLiteral("paper-read"),
                     QCoreApplication::translate("Printypo", "The paper settings cannot be read."));
    }

    // QSettings reads an unparsable array count as "no entries" without any
    // error, which looks exactly like an empty store. The count key is written
    // by every save, so entries without it can only come from a damaged file.
    //
    // A count that is merely too small is the same loss, only harder to notice:
    // a file with `size=1` but entries 1 and 2 is read as one paper, and the
    // next save rewrites it from the shorter list. Every key under the prefix is
    // therefore checked against the count. QSettings numbers array entries from
    // 1, so the only scalar key allowed there is `size`; an index below 1 or
    // above the count, or a key that is not exactly "<index>/<field>", is
    // damage.
    //
    // The index must be the canonical spelling as well. QSettings resolves the
    // array entry `1/name` and nothing else, so a key such as `01/name` or
    // `+1/name` is an entry this store would read, but never write or look up
    // again: the paper would be silently dropped on the next save.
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
    // A size that cannot describe a sheet (zero, negative, infinite, NaN) is
    // rejected here, so the file never holds a paper no geometry can draw.
    if (!isUsableStoredPaper(stored))
        return error(QStringLiteral("paper-size"),
                     QCoreApplication::translate("Printypo", "The paper size is not valid."));

    // The lock comes first: the settings object below is created after it, so
    // the read-modify-write cannot be based on a snapshot taken before another
    // writer finished.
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

} // namespace pp
