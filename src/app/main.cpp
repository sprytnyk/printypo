#include "AppSettings.h"
#include "ColorPipeline.h"
#include "Document.h"
#include "ImageSource.h"
#include "LayoutEngine.h"
#include "MainWindow.h"
#include "PageRenderer.h"
#include "PrintBackend.h"
#include "PrinterCatalog.h"
#include "ProjectRepository.h"
#include "Translation.h"
#include "Version.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileOpenEvent>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>
#include <exception>
#include <string_view>
#include <utility>

#if defined(Q_OS_MACOS)
#include <mach/mach.h>
#include <sys/resource.h>
#endif

namespace {

struct MemoryUsage {
    double rssMiB = -1;
    double peakMiB = -1;
};

MemoryUsage memoryUsage()
{
    MemoryUsage usage;
#if defined(Q_OS_MACOS)
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info),
                  &count) == KERN_SUCCESS)
        usage.rssMiB = double(info.resident_size) / (1024 * 1024);
    rusage resources{};
    if (getrusage(RUSAGE_SELF, &resources) == 0)
        usage.peakMiB = double(resources.ru_maxrss) / (1024 * 1024);
#elif defined(Q_OS_LINUX)
    QFile status(QStringLiteral("/proc/self/status"));
    if (status.open(QIODevice::ReadOnly)) {
        for (const QByteArray &line : status.readAll().split('\n')) {
            if (line.startsWith("VmRSS:"))
                usage.rssMiB = line.mid(6).trimmed().split(' ').first().toDouble() / 1024.0;
            if (line.startsWith("VmHWM:"))
                usage.peakMiB = line.mid(6).trimmed().split(' ').first().toDouble() / 1024.0;
        }
    }
#endif
    return usage;
}

void openFiles(const QStringList &paths, const std::shared_ptr<pp::PrintBackend> &backend,
               const std::shared_ptr<pp::ProjectRepository> &projects)
{
    const auto openWindow = [&backend, &projects] {
        auto *window = new pp::MainWindow(nullptr, backend, projects);
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->showMaximized();
        return window;
    };
    QStringList photos;
    for (const QString &path : paths) {
        if (path.endsWith(QStringLiteral(".ppj"), Qt::CaseInsensitive)) {
            if (!pp::MainWindow::activateOpenProject(path))
                openWindow()->openProject(path);
        } else {
            photos.append(path);
        }
    }
    if (!photos.isEmpty())
        openWindow()->addDroppedFiles(photos);
    else if (paths.isEmpty())
        openWindow();
}

class PrintypoApplication : public QApplication
{
public:
    using QApplication::QApplication;

    const std::shared_ptr<pp::PrintBackend> backend = pp::createPrintBackend();
    const std::shared_ptr<pp::ProjectRepository> projects = pp::createProjectRepository();

    void open(const QStringList &paths)
    {
        m_pending.append(paths);
        if (m_scheduled)
            return;
        m_scheduled = true;
        QTimer::singleShot(0, this, [this] {
            m_scheduled = false;
            openFiles(std::exchange(m_pending, {}), backend, projects);
        });
    }

protected:
    bool event(QEvent *event) override
    {
        if (event->type() != QEvent::FileOpen)
            return QApplication::event(event);
        const QString path = static_cast<QFileOpenEvent *>(event)->file();
        if (path.isEmpty())
            return false;
        open({path});
        return true;
    }

private:
    QStringList m_pending;
    bool m_scheduled = false;
};

}

int main(int argc, char *argv[])
try {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::puts("printypo " PRINTYPO_VERSION);
        return 0;
    }

    PrintypoApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Printypo"));
    QApplication::setOrganizationName(QStringLiteral("Printypo"));
    QApplication::setDesktopFileName(QStringLiteral("printypo"));
    QApplication::setApplicationVersion(QStringLiteral(PRINTYPO_VERSION));
    QIcon launcherIcon(QStringLiteral(":/icons/printypo-256.png"));
    launcherIcon.addFile(QStringLiteral(":/icons/printypo-32.png"), QSize(32, 32));
    QApplication::setWindowIcon(launcherIcon);
    pp::configureSettings();

    pp::i18n::installLanguage(pp::i18n::selectedLanguage());

    const QStringList arguments = app.arguments();

    if (arguments.contains(QStringLiteral("--startup-probe"))) {
        pp::MainWindow window(nullptr, app.backend, app.projects);
        window.showMaximized();
        QTimer::singleShot(350, &window, [&window] {
            QJsonObject result;
            result.insert(QStringLiteral("ready"), true);
            result.insert(QStringLiteral("maximized"), window.isMaximized());
            result.insert(QStringLiteral("darkTheme"),
                          window.palette().color(QPalette::Window).lightness() < 128);
            result.insert(QStringLiteral("rssMiB"), memoryUsage().rssMiB);
            fprintf(stdout, "%s\n",
                    QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
            fflush(stdout);
            QCoreApplication::quit();
        });
        return app.exec();
    }

    if (arguments.contains(QStringLiteral("--benchmark"))) {
        const qsizetype index = arguments.indexOf(QStringLiteral("--benchmark"));
        QString photo = index + 1 < arguments.size() ? arguments.at(index + 1) : QString();
        if (photo.isEmpty())
            photo = qEnvironmentVariable("PRINTYPO_TEST_PHOTO",
                                         QStringLiteral("/tmp/printypo-test-photo.jpg"));

        QElapsedTimer timer;
        timer.start();
        pp::ImageStore store;
        const auto source = store.load(photo, pp::ImportPolicy{});
        if (!source) {
            qCritical().noquote() << source.error().message;
            return 1;
        }
        const QImage preview = pp::ColorPipeline::toSrgb(source.value(), pp::ColorRecipe{}, 1000);
        const qint64 previewMs = timer.restart();
        if (preview.isNull())
            return 1;

        pp::DocumentSnapshot document;
        pp::Page page;
        page.id = pp::makeId(QStringLiteral("page"));
        page.paper.name = QStringLiteral("A4");
        page.paper.sheetWidthMm = 210.0;
        page.paper.sheetHeightMm = 297.0;
        pp::Frame frame;
        frame.id = pp::makeId(QStringLiteral("frame"));
        frame.sourcePath = source.value().path;
        frame.sourceSha256 = source.value().sha256;
        frame.cx = 105.0;
        frame.cy = 148.5;
        frame.width = 150.0;
        frame.height = 100.0;
        frame.fit = pp::FitMode::Full;
        page.frames.append(frame);
        document.pages.append(page);

        pp::PageRenderer renderer(store);
        const QString pdfPath = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation))
                                    .filePath(QStringLiteral("printypo-benchmark.pdf"));
        const auto removePdf = qScopeGuard([&pdfPath] { QFile::remove(pdfPath); });
        const auto artifact = renderer.writePdf(document, pdfPath, {}, pp::RenderOptions{});
        const qint64 exportMs = timer.elapsed();
        if (!artifact) {
            qCritical().noquote() << artifact.error().message;
            return 1;
        }

        const auto memory = memoryUsage();
        QJsonObject result;
        result.insert(QStringLiteral("firstPreviewMs"), double(previewMs));
        result.insert(QStringLiteral("a4ExportMs"), double(exportMs));
        result.insert(QStringLiteral("rssMiB"), memory.rssMiB);
        result.insert(QStringLiteral("peakMiB"), memory.peakMiB);
        result.insert(QStringLiteral("sourcePixels"),
                      double(source.value().size().width() * source.value().size().height()));
        fprintf(stdout, "%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
        fflush(stdout);
        return 0;
    }

    if (arguments.contains(QStringLiteral("--printers"))) {
        const auto result = app.backend->refresh();
        if (!result) {
            qCritical().noquote() << result.error().message;
            return 1;
        }
        for (const pp::PrinterCapabilities &capabilities : result.value()) {
            const QJsonDocument document(pp::capabilitiesToJson(capabilities));
            fprintf(stdout, "%s\n", document.toJson(QJsonDocument::Compact).constData());
        }
        return 0;
    }

    app.open(arguments.sliced(1));
    return app.exec();
} catch (const std::exception &failure) {
    fprintf(stderr, "%s\n", failure.what());
    return 1;
} catch (...) {
    fputs("Printypo stopped after an unexpected error.\n", stderr);
    return 1;
}
