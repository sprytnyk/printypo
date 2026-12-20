#include "Document.h"
#include "ImageSource.h"
#include "MainWindow.h"
#include "ProjectStore.h"
#include "RecoveryStore.h"

#include <QApplication>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QImageWriter>
#include <QMessageBox>
#include <QSpinBox>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace pp;

namespace {

QImage solid(const QColor &colour)
{
    QImage image(120, 80, QImage::Format_RGB32);
    image.setColorSpace(QColorSpace(QColorSpace::SRgb));
    image.fill(colour);
    return image;
}

DocumentSnapshot documentWith(const SourceImage &source, double cx)
{
    DocumentSnapshot document;
    Page page;
    page.id = QStringLiteral("page");
    page.paper.name = QStringLiteral("A4");
    page.paper.sheetWidthMm = 210.0;
    page.paper.sheetHeightMm = 297.0;
    Frame frame;
    frame.id = QStringLiteral("frame");
    frame.sourcePath = source.path;
    frame.sourceSha256 = source.sha256;
    frame.cx = cx;
    frame.cy = 148.5;
    frame.width = 80.0;
    frame.height = 60.0;
    page.frames.append(frame);
    document.pages.append(page);
    return document;
}

}

class TestRecovery : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void simultaneousSessionsRecoverIndependently();
    void portableReplacementKeepsPhotosInOtherSessions();
    void failedCheckpointKeepsPreviousWork();
    void reopenUnsavedWorkAndSaveIt();
    void failedSaveKeepsWindowOpen();
    void failedSaveAsKeepsOriginalLockAndRecovery();
    void checkpointsReplaceEachOtherAtomically();
    void corruptNewestSlotFallsBackToTheOlderSnapshot();
    void restartDoesNotOverwriteTheNewestSlot();
    void oneSlotWithoutManifestUsesTheEmptySlot();
    void manifestCannotPointOutsideTheDirectory();
    void bothCorruptSlotsAreReported();
    void clearRemovesBothSlots();

private:
    QTemporaryDir m_dir;
    QString m_imagePath;
    QByteArray m_sha;
};

void TestRecovery::initTestCase()
{
    QVERIFY(m_dir.isValid());
    QVERIFY(qputenv("XDG_DATA_HOME", QFile::encodeName(m_dir.path())));
    QVERIFY(qunsetenv("PRINTYPO_NO_RECOVERY"));
    m_imagePath = m_dir.filePath(QStringLiteral("photo.png"));
    QImageWriter writer(m_imagePath, "png");
    QVERIFY(writer.write(solid(QColor(120, 60, 200))));
    m_sha = fileSha256(m_imagePath);
    QVERIFY(!m_sha.isEmpty());
}

void TestRecovery::failedCheckpointKeepsPreviousWork()
{
    ImageStore store;
    const auto photo = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(photo);
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RecoveryStore recovery(dir.path());
    QVERIFY(recovery.checkpoint(documentWith(photo.value(), 40)));
    const QString blocked = dir.filePath(QStringLiteral("recovery-b.json"));
    QVERIFY(QDir().mkdir(blocked));
    const auto edited = documentWith(photo.value(), 120);
    const auto failed = recovery.checkpoint(edited);
    QVERIFY(!failed);
    QCOMPARE(failed.error().code, QStringLiteral("project-write"));
    const auto previous = recovery.loadLatest();
    QVERIFY(previous);
    QCOMPARE(previous->document.pages.first().frames.first().cx, 40);
    QVERIFY(QDir().rmdir(blocked));
    QVERIFY(recovery.checkpoint(edited));
    const auto latest = recovery.loadLatest();
    QVERIFY(latest);
    QCOMPARE(latest->document.pages.first().frames.first().cx, 120);
}

void TestRecovery::reopenUnsavedWorkAndSaveIt()
{
    RecoveryStore recovery;
    {
        MainWindow window;
        QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                          Q_ARG(QStringList, QStringList{m_imagePath})));
        auto *copies = window.findChild<QSpinBox *>(QStringLiteral("printCopies"));
        QVERIFY(copies);
        copies->setValue(3);
        QTRY_VERIFY_WITH_TIMEOUT(recovery.loadLatest().ok(), 5000);
    }
    QTimer::singleShot(0, [] {
        if (auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            prompt->done(QMessageBox::Yes);
    });
    MainWindow reopened;
    QCOMPARE(reopened.windowTitle(), QStringLiteral("Untitled *"));
    const auto document = reopened.document();
    QCOMPARE(document.pages.first().frames.size(), 1);
    QCOMPARE(document.pages.first().frames.first().sourceSha256, m_sha);
    auto *copies = reopened.findChild<QSpinBox *>(QStringLiteral("printCopies"));
    QVERIFY(copies);
    QCOMPARE(copies->value(), 3);
    const QString other = m_dir.filePath(QStringLiteral("Other project.PPJ"));
    DocumentSnapshot blank;
    blank.pages.append(Page{});
    QVERIFY(ProjectStore().save(other, blank, SaveMode::Normal));
    QTimer::singleShot(0, [] {
        if (auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            prompt->done(QMessageBox::Cancel);
    });
    reopened.openProject(other);
    QCOMPARE(reopened.document(), document);
    const QString path = m_dir.filePath(QStringLiteral("rescued.ppj"));
    QVERIFY(QMetaObject::invokeMethod(&reopened, "saveProjectTo", Q_ARG(QString, path)));
    const auto saved = ProjectStore().load(path);
    QVERIFY(saved);
    QCOMPARE(saved->document, document);
    const auto cleared = recovery.loadLatest();
    QVERIFY(!cleared);
    QCOMPARE(cleared.error().code, QStringLiteral("recovery-empty"));
    QCOMPARE(reopened.windowTitle(), QStringLiteral("rescued"));
    reopened.openProject(other);
    QCOMPARE(reopened.windowTitle(), QStringLiteral("Other project"));
    QVERIFY(reopened.document().pages.first().frames.isEmpty());
}

void TestRecovery::failedSaveKeepsWindowOpen()
{
    MainWindow window;
    window.show();
    const QString path = m_dir.filePath(QStringLiteral("draft.ppj"));
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, path)));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QCOMPARE(window.document().pages.size(), 2);
    QVERIFY(QFile::remove(path));
    QVERIFY(QDir().mkdir(path));
    const auto chooseSave = [] {
        if (auto *prompt = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()))
            prompt->done(QMessageBox::Save);
    };
    QTimer::singleShot(0, &window, chooseSave);
    QVERIFY(!window.close());
    QVERIFY(window.isVisible());
    QCOMPARE(window.windowTitle(), QStringLiteral("draft *"));
    QCOMPARE(window.statusBar()->currentMessage(),
             QStringLiteral("The project could not be saved."));
    QVERIFY(QDir().rmdir(path));
    QTimer::singleShot(0, &window, chooseSave);
    QVERIFY(window.close());
    const auto saved = ProjectStore().load(path);
    QVERIFY(saved);
    QCOMPARE(saved->document.pages.size(), 2);
}

void TestRecovery::failedSaveAsKeepsOriginalLockAndRecovery()
{
    struct Projects : ProjectStore {
        QString rejectedPath;
        QString checkpoint;

        Result<QHash<QString, QString>> save(const QString &path, const DocumentSnapshot &document,
                                             SaveMode mode, const QSet<QString> &retained) override
        {
            if (path == rejectedPath)
                return error("project-write", "Save failed");
            if (mode == SaveMode::Recovery)
                checkpoint = path;
            return ProjectStore::save(path, document, mode, retained);
        }
    };

    auto projects = std::make_shared<Projects>();
    MainWindow window(nullptr, createPrintBackend(), projects);
    const QString original = m_dir.filePath("original.ppj");
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo", Q_ARG(QString, original)));
    QVERIFY(QMetaObject::invokeMethod(&window, "addPage"));
    QTRY_VERIFY_WITH_TIMEOUT(!projects->checkpoint.isEmpty(), 5000);

    projects->rejectedPath = m_dir.filePath("other.ppj");
    QVERIFY(QMetaObject::invokeMethod(&window, "saveProjectTo",
                                      Q_ARG(QString, projects->rejectedPath)));
    QCOMPARE(window.statusBar()->currentMessage(), QStringLiteral("Save failed"));
    QCOMPARE(window.windowTitle(), QStringLiteral("original *"));
    QVERIFY(!projects->lock(original, ProjectAccess::Open));
    QVERIFY(projects->lock(projects->rejectedPath, ProjectAccess::Save));
    const auto recovered = projects->load(projects->checkpoint);
    QVERIFY(recovered);
    QCOMPARE(recovered->document, window.document());

    QVERIFY(QMetaObject::invokeMethod(&window, "saveProject"));
    const auto saved = projects->load(original);
    QVERIFY(saved);
    QCOMPARE(saved->document, window.document());
    QVERIFY(!QFileInfo::exists(projects->checkpoint));
}

void TestRecovery::simultaneousSessionsRecoverIndependently()
{
    ImageStore store;
    const auto photo = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(photo);
    QTemporaryDir root;
    QVERIFY(root.isValid());
    {
        RecoveryStore first(root.path());
        QVERIFY(first.beginSession());
        QVERIFY(first.checkpoint(documentWith(photo.value(), 40.0)));
        RecoveryStore second(root.path());
        QVERIFY(second.beginSession());
        QVERIFY(!second.loadLatest());
        QVERIFY(second.checkpoint(documentWith(photo.value(), 100.0)));
        QVERIFY(second.clear());
        const auto saved = first.loadLatest();
        QVERIFY(saved);
        QCOMPARE(saved->document.pages.first().frames.first().cx, 40.0);
        QVERIFY(second.checkpoint(documentWith(photo.value(), 120.0)));
        QVERIFY(first.clear());
    }
    RecoveryStore reopened(root.path());
    QVERIFY(reopened.beginSession());
    const auto saved = reopened.loadLatest();
    QVERIFY(saved);
    QCOMPARE(saved->document.pages.first().frames.first().cx, 120.0);
}

void TestRecovery::portableReplacementKeepsPhotosInOtherSessions()
{
    QTemporaryDir root;
    QVERIFY(root.isValid());
    RecoveryStore first(root.path());
    RecoveryStore second(root.path());
    QVERIFY(first.beginSession());
    QVERIFY(second.beginSession());
    ImageStore images;
    const auto photo = images.load(m_imagePath, ImportPolicy{});
    QVERIFY(photo);
    auto document = documentWith(photo.value(), 40);
    const QString spare = root.filePath(QStringLiteral("spare.png"));
    QVERIFY(QFile::copy(m_imagePath, spare));
    document.pages.first().unusedPhotos.append({spare, m_sha});
    const QString path = root.filePath(QStringLiteral("share.ppj"));
    ProjectStore store;
    QVERIFY(store.save(path, document, SaveMode::Portable));
    const auto bundle = store.load(path);
    QVERIFY(bundle);
    QVERIFY(second.checkpoint(bundle->document));
    DocumentSnapshot blank;
    blank.pages.append(Page{});
    QVERIFY(store.save(path, blank, SaveMode::Portable, first.checkpointPhotoPaths()));
    const auto recovered = second.loadLatest();
    QVERIFY(recovered && recovered->issues.isEmpty());
    const auto &unused = recovered->document.pages.first().unusedPhotos;
    QCOMPARE(unused.size(), 1);
    QCOMPARE(fileSha256(unused.first().path), m_sha);
    QVERIFY(second.clear());
    QVERIFY(second.checkpointPhotoPaths().isEmpty());
}

void TestRecovery::checkpointsReplaceEachOtherAtomically()
{
    ImageStore store;
    const auto loaded = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(loaded.ok());

    RecoveryStore recovery(m_dir.filePath(QStringLiteral("recovery")));
    DocumentSnapshot first = documentWith(loaded.value(), 40.0);
    QVERIFY(recovery.checkpoint(first).ok());
    DocumentSnapshot second = documentWith(loaded.value(), 120.0);
    QVERIFY(recovery.checkpoint(second).ok());

    const auto latest = recovery.loadLatest();
    if (!latest)
        QFAIL(qPrintable(latest.error().message));
    QCOMPARE(latest.value().document.pages.at(0).frames.at(0).cx, 120.0);
    QCOMPARE(fileSha256(m_imagePath), m_sha);
}

void TestRecovery::corruptNewestSlotFallsBackToTheOlderSnapshot()
{
    ImageStore store;
    const auto loaded = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(loaded.ok());

    const QString directory = m_dir.filePath(QStringLiteral("recovery2"));
    RecoveryStore recovery(directory);
    QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 50.0)).ok());
    QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 150.0)).ok());

    const QStringList slotNames = {QDir(directory).filePath(QStringLiteral("recovery-a.json")),
                                   QDir(directory).filePath(QStringLiteral("recovery-b.json"))};
    QFile::remove(slotNames.at(1));
    QFile broken(slotNames.at(1));
    QVERIFY(broken.open(QIODevice::WriteOnly));
    broken.write("{ broken midway");
    broken.close();

    const auto latest = recovery.loadLatest();
    if (!latest)
        QFAIL(qPrintable(latest.error().message));
    QCOMPARE(latest.value().document.pages.at(0).frames.at(0).cx, 50.0);
}

void TestRecovery::restartDoesNotOverwriteTheNewestSlot()
{
    ImageStore store;
    const auto loaded = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(loaded.ok());

    const QString directory = m_dir.filePath(QStringLiteral("recovery4"));
    {
        RecoveryStore recovery(directory);
        QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 25.0)).ok());
        QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 75.0)).ok());
    }

    RecoveryStore restarted(directory);
    QVERIFY(restarted.checkpoint(documentWith(loaded.value(), 95.0)).ok());

    QFile manifest(QDir(directory).filePath(QStringLiteral("latest.txt")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromLatin1(manifest.readAll()).trimmed(), QStringLiteral("recovery-a.json"));

    const auto latest = restarted.loadLatest();
    if (!latest)
        QFAIL(qPrintable(latest.error().message));
    QCOMPARE(latest.value().document.pages.at(0).frames.at(0).cx, 95.0);
}

void TestRecovery::oneSlotWithoutManifestUsesTheEmptySlot()
{
    ImageStore store;
    const auto loaded = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(loaded.ok());

    const QString directory = m_dir.filePath(QStringLiteral("recovery7"));
    {
        RecoveryStore recovery(directory);
        QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 15.0)).ok());
    }
    QVERIFY(QFile::remove(QDir(directory).filePath(QStringLiteral("latest.txt"))));

    ProjectStore projects;
    {
        RecoveryStore restarted(directory);
        QVERIFY(restarted.checkpoint(documentWith(loaded.value(), 65.0)).ok());
    }

    QFile manifest(QDir(directory).filePath(QStringLiteral("latest.txt")));
    QVERIFY(manifest.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromLatin1(manifest.readAll()).trimmed(), QStringLiteral("recovery-b.json"));
    manifest.close();

    const auto first = projects.load(QDir(directory).filePath(QStringLiteral("recovery-a.json")));
    if (!first)
        QFAIL(qPrintable(first.error().message));
    QCOMPARE(first.value().document.pages.at(0).frames.at(0).cx, 15.0);

    const auto second = projects.load(QDir(directory).filePath(QStringLiteral("recovery-b.json")));
    if (!second)
        QFAIL(qPrintable(second.error().message));
    QCOMPARE(second.value().document.pages.at(0).frames.at(0).cx, 65.0);

    const QString mirrored = m_dir.filePath(QStringLiteral("recovery8"));
    QVERIFY(QDir().mkpath(mirrored));
    QVERIFY(QFile::copy(QDir(directory).filePath(QStringLiteral("recovery-a.json")),
                        QDir(mirrored).filePath(QStringLiteral("recovery-b.json"))));
    RecoveryStore mirroredStore(mirrored);
    QVERIFY(mirroredStore.checkpoint(documentWith(loaded.value(), 35.0)).ok());

    QFile mirroredManifest(QDir(mirrored).filePath(QStringLiteral("latest.txt")));
    QVERIFY(mirroredManifest.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromLatin1(mirroredManifest.readAll()).trimmed(),
             QStringLiteral("recovery-a.json"));
    mirroredManifest.close();

    const auto spare = projects.load(QDir(mirrored).filePath(QStringLiteral("recovery-b.json")));
    if (!spare)
        QFAIL(qPrintable(spare.error().message));
    QCOMPARE(spare.value().document.pages.at(0).frames.at(0).cx, 15.0);
}

void TestRecovery::manifestCannotPointOutsideTheDirectory()
{
    ImageStore store;
    const auto loaded = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(loaded.ok());

    const QString directory = m_dir.filePath(QStringLiteral("recovery5"));
    QVERIFY(QDir().mkpath(directory));
    RecoveryStore recovery(directory);
    QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 45.0)).ok());

    const QString outside = m_dir.filePath(QStringLiteral("outside.ppj"));
    ProjectStore projects;
    QVERIFY(projects.save(outside, documentWith(loaded.value(), 999.0), SaveMode::Normal).ok());
    QFile manifest(QDir(directory).filePath(QStringLiteral("latest.txt")));
    QVERIFY(manifest.open(QIODevice::WriteOnly | QIODevice::Truncate));
    manifest.write("../outside.ppj");
    manifest.close();

    const auto latest = recovery.loadLatest();
    if (!latest)
        QFAIL(qPrintable(latest.error().message));
    QCOMPARE(latest.value().document.pages.at(0).frames.at(0).cx, 45.0);
}

void TestRecovery::bothCorruptSlotsAreReported()
{
    const QString directory = m_dir.filePath(QStringLiteral("recovery6"));
    QVERIFY(QDir().mkpath(directory));
    for (const QString &name :
         {QStringLiteral("recovery-a.json"), QStringLiteral("recovery-b.json")}) {
        QFile file(QDir(directory).filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("{ not a project");
        file.close();
    }
    RecoveryStore recovery(directory);
    const auto latest = recovery.loadLatest();
    QVERIFY(!latest.ok());
    QCOMPARE(latest.error().code, QStringLiteral("recovery-corrupt"));
}

void TestRecovery::clearRemovesBothSlots()
{
    ImageStore store;
    const auto loaded = store.load(m_imagePath, ImportPolicy{});
    QVERIFY(loaded.ok());
    const QString directory = m_dir.filePath(QStringLiteral("recovery3"));
    RecoveryStore recovery(directory);
    QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 30.0)).ok());
    QVERIFY(recovery.checkpoint(documentWith(loaded.value(), 60.0)).ok());
    QVERIFY(recovery.clear().ok());
    const auto latest = recovery.loadLatest();
    QVERIFY(!latest.ok());
    QCOMPARE(latest.error().code, QStringLiteral("recovery-empty"));
}

QTEST_MAIN(TestRecovery)
#include "tst_recovery.moc"
