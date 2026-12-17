#include "AppSettings.h"
#include "ColorPipeline.h"
#include "Document.h"
#include "ImageSource.h"
#include "LayoutEngine.h"
#include "MainWindow.h"
#include "PageRenderer.h"
#include "PrinterCatalog.h"
#include "Translation.h"
#include "Version.h"

#include <QApplication>
#include <QDebug>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTimer>

#include <cstdio>
#include <exception>
#include <string_view>

int main(int argc, char *argv[])
try {
    if (argc == 2 && std::string_view(argv[1]) == "--version") {
        std::puts("printypo " PRINTYPO_VERSION);
        return 0;
    }

    QApplication app(argc, argv);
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
        pp::MainWindow window;
        window.showMaximized();
        QTimer::singleShot(350, &window, [&window] {
            QFile status(QStringLiteral("/proc/self/status"));
            double rssMiB = -1.0;
            if (status.open(QIODevice::ReadOnly)) {
                for (const QByteArray &line : status.readAll().split('\n')) {
                    if (line.startsWith("VmRSS:")) {
                        rssMiB = line.mid(6).trimmed().split(' ').first().toDouble() / 1024.0;
                        break;
                    }
                }
            }
            QJsonObject result;
            result.insert(QStringLiteral("ready"), true);
            result.insert(QStringLiteral("maximized"), window.isMaximized());
            result.insert(QStringLiteral("darkTheme"),
                          window.palette().color(QPalette::Window).lightness() < 128);
            result.insert(QStringLiteral("rssMiB"), rssMiB);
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

        double rssMiB = -1.0;
        double peakMiB = -1.0;
        QFile status(QStringLiteral("/proc/self/status"));
        if (status.open(QIODevice::ReadOnly)) {
            for (const QByteArray &line : status.readAll().split('\n')) {
                if (line.startsWith("VmRSS:"))
                    rssMiB = line.mid(6).trimmed().split(' ').first().toDouble() / 1024.0;
                if (line.startsWith("VmHWM:"))
                    peakMiB = line.mid(6).trimmed().split(' ').first().toDouble() / 1024.0;
            }
        }

        QJsonObject result;
        result.insert(QStringLiteral("firstPreviewMs"), double(previewMs));
        result.insert(QStringLiteral("a4ExportMs"), double(exportMs));
        result.insert(QStringLiteral("rssMiB"), rssMiB);
        result.insert(QStringLiteral("peakMiB"), peakMiB);
        result.insert(QStringLiteral("sourcePixels"),
                      double(source.value().size().width() * source.value().size().height()));
        fprintf(stdout, "%s\n", QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
        fflush(stdout);
        return 0;
    }

    if (arguments.contains(QStringLiteral("--printers"))) {
        pp::PrinterCatalog catalog;
        const auto result = catalog.refresh();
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

    const auto openWindow = [] {
        auto *window = new pp::MainWindow;
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->showMaximized();
        return window;
    };
    QStringList photos;
    for (const QString &path : arguments.sliced(1)) {
        if (path.endsWith(QStringLiteral(".ppj"), Qt::CaseInsensitive))
            openWindow()->openProject(path);
        else
            photos.append(path);
    }
    if (!photos.isEmpty())
        openWindow()->addDroppedFiles(photos);
    else if (arguments.size() == 1)
        openWindow();
    return app.exec();
} catch (const std::exception &failure) {
    fprintf(stderr, "%s\n", failure.what());
    return 1;
} catch (...) {
    fputs("Printypo stopped after an unexpected error.\n", stderr);
    return 1;
}
