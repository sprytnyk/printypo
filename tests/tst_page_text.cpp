#include "Document.h"
#include "MainWindow.h"
#include "PageRenderer.h"
#include "ProjectStore.h"
#include "RecoveryStore.h"
#include "TextDialog.h"
#include "Translation.h"

#include <QAction>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFontComboBox>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProcess>
#include <QPushButton>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QTimer>
#include <QWheelEvent>
#include <QtTest>

using namespace pp;

namespace {

QString evidenceDir()
{
#ifdef PRINTYPO_EVIDENCE_DIR
    const QString dir = QStringLiteral(PRINTYPO_EVIDENCE_DIR);
#else
    const QString dir = QDir::currentPath() + QStringLiteral("/build/evidence");
#endif
    QDir().mkpath(dir);
    return dir;
}

int channelDistance(QRgb a, QRgb b)
{
    return std::max({std::abs(qRed(a) - qRed(b)), std::abs(qGreen(a) - qGreen(b)),
                     std::abs(qBlue(a) - qBlue(b))});
}

QString describe(QRgb colour)
{
    return QStringLiteral("%1/%2/%3").arg(qRed(colour)).arg(qGreen(colour)).arg(qBlue(colour));
}

Page a4Page()
{
    Page page;
    page.id = QStringLiteral("page-text");
    page.paper.name = QStringLiteral("A4");
    page.paper.sheetWidthMm = 210.0;
    page.paper.sheetHeightMm = 297.0;
    return page;
}

TextItem makeText(const QString &text, double cx, double cy, double fontPt = 12.0, int z = 0)
{
    TextItem item;
    item.id = makeId(QStringLiteral("text"));
    item.text = text;
    item.cx = cx;
    item.cy = cy;
    item.fontPt = fontPt;
    item.z = z;
    return item;
}

DocumentSnapshot textDocument(const QList<TextItem> &texts)
{
    DocumentSnapshot document;
    Page page = a4Page();
    page.texts = texts;
    document.pages.append(page);
    document.currentPage = 0;
    return document;
}

QImage render(const DocumentSnapshot &document, double ppi = 150.0)
{
    ImageStore store;
    PageRenderer renderer(store);
    const auto rendered = renderer.renderPage(document, 0, ppi);
    if (!rendered)
        return {};
    return rendered.value();
}

QRgb probe(const QImage &image, double xMm, double yMm, double ppi = 150.0)
{
    const double pxPerMm = ppi / 25.4;
    const int x = std::clamp(qRound(xMm * pxPerMm), 0, image.width() - 1);
    const int y = std::clamp(qRound(yMm * pxPerMm), 0, image.height() - 1);
    return image.pixel(x, y);
}

QPoint solidInkPoint(const QImage &image)
{
    for (int y = 2; y < image.height() - 2; ++y) {
        for (int x = 2; x < image.width() - 2; ++x) {
            const QRgb centre = image.pixel(x, y);
            if (qRed(centre) + qGreen(centre) + qBlue(centre) > 600)
                continue;
            bool uniform = true;
            for (int dy = -2; dy <= 2 && uniform; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    if (channelDistance(image.pixel(x + dx, y + dy), centre) > 2) {
                        uniform = false;
                        break;
                    }
                }
            }
            if (uniform)
                return QPoint(x, y);
        }
    }
    return {};
}

int closestDistance(const QImage &image, QRgb expected)
{
    int best = 1000;
    for (int y = 0; y < image.height(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(image.constScanLine(y));
        for (int x = 0; x < image.width(); ++x)
            best = std::min(best, channelDistance(line[x], expected));
    }
    return best;
}

}

class TestPageText : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase() { QVERIFY(i18n::installLanguage(QStringLiteral("en"))); }
    void textCanBeAddedAndRemovedFromTheWindow();
    void addingTextKeepsPendingPhotoCrop();
    void arrowsMoveSelectedTextWithinThePage();
    void textDragIgnoresArrowKeys();
    void textRendersInThePickedColour();
    void lightTextHasAnOptionalOutline();
    void dialogAddsEditsAndRefusesEmpty();
    void persistenceRoundTrips();
    void outlineSurvivesPortableCopyAndRecovery();
    void printMatchesTheScreenRender();

private:
    QTemporaryDir m_dir;
};

void TestPageText::addingTextKeepsPendingPhotoCrop()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QImage image(600, 400, QImage::Format_RGB32);
    image.fill(Qt::red);
    const QString path = dir.filePath(QStringLiteral("photo.png"));
    QVERIFY(image.save(path));

    MainWindow window;
    window.show();
    window.activateWindow();
    QVERIFY(QTest::qWaitForWindowActive(&window));
    QVERIFY(QMetaObject::invokeMethod(&window, "addDroppedFiles",
                                      Q_ARG(QStringList, QStringList{path})));
    QVERIFY(window.waitForPreview());
    auto *view = window.findChild<PageView *>();
    auto *crop = window.findChild<QPushButton *>(QStringLiteral("cropButton"));
    QVERIFY(view && crop);
    crop->click();
    QVERIFY(view->cropMode());
    QVERIFY(view->hasFocus());
    const auto before = window.document();
    const QPointF centre = view->pageRect().center();
    QWheelEvent wheel(centre, view->mapToGlobal(centre), {}, QPoint(0, 120), Qt::NoButton,
                      Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view, &wheel);
    QCOMPARE(window.document(), before);

    double croppedZoom = 0.0;
    QTimer::singleShot(0, &window, [&] {
        auto *dialog = qobject_cast<TextDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        auto closeDialog = qScopeGuard([dialog] { dialog->reject(); });
        QTRY_VERIFY(window.document().pages.first().frames.first().zoom >
                    before.pages.first().frames.first().zoom);
        croppedZoom = window.document().pages.first().frames.first().zoom;
        dialog->findChild<QPlainTextEdit *>(QStringLiteral("textDialogEditor"))
            ->setPlainText(QStringLiteral("Caption"));
        closeDialog.dismiss();
        dialog->accept();
    });
    QTest::keyClick(view, Qt::Key_T, Qt::ControlModifier);
    const auto edited = window.document();
    QCOMPARE(edited.pages.first().texts.size(), 1);
    QVERIFY(croppedZoom > before.pages.first().frames.first().zoom);
    QCOMPARE(edited.pages.first().frames.first().zoom, croppedZoom);
    window.undoStackForTest()->undo();
    const auto withoutCaption = window.document();
    QVERIFY(withoutCaption.pages.first().texts.isEmpty());
    QCOMPARE(withoutCaption.pages.first().frames.first().zoom, croppedZoom);
}

void TestPageText::textCanBeAddedAndRemovedFromTheWindow()
{
    MainWindow window;
    window.show();
    QAction *add = nullptr;
    QAction *edit = nullptr;
    QAction *remove = nullptr;
    for (QAction *action : window.findChildren<QAction *>()) {
        if (action->text() == QStringLiteral("Add text"))
            add = action;
        if (action->text() == QStringLiteral("Edit selected text"))
            edit = action;
        if (action->text() == QStringLiteral("Delete text"))
            remove = action;
    }
    QVERIFY(add && edit && remove);
    QVERIFY(!edit->isEnabled());
    auto setDialogText = [&window](const QString &caption, bool enableOutline = false) {
        QTimer::singleShot(0, &window, [caption, enableOutline] {
            auto *dialog = qobject_cast<TextDialog *>(QApplication::activeModalWidget());
            if (!dialog) {
                if (auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                    modal->reject();
                return;
            }
            dialog->findChild<QPlainTextEdit *>(QStringLiteral("textDialogEditor"))
                ->setPlainText(caption);
            if (enableOutline) {
                auto *outline =
                    dialog->findChild<QComboBox *>(QStringLiteral("textDialogOutlineCombo"));
                if (outline)
                    outline->setCurrentIndex(outline->findData(int(TextOutline::On)));
            }
            dialog->accept();
        });
    };
    setDialogText(QStringLiteral("First caption"));
    add->trigger();
    QCOMPARE(window.document().pages.first().texts.size(), 1);
    QCOMPARE(window.document().pages.first().texts.first().text, QStringLiteral("First caption"));
    QVERIFY(edit->isEnabled());

    auto *view = window.findChild<PageView *>();
    QVERIFY(view);
    QCOMPARE(window.focusWidget(), view);
    const TextItem added = window.document().pages.first().texts.first();
    QCOMPARE(added.outline, TextOutline::Off);
    QTest::keyClick(view, Qt::Key_Right);
    QCOMPARE(window.document().pages.first().texts.first().cx, added.cx + 1.0);
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.first().texts.first(), added);

    setDialogText(QStringLiteral("Updated caption"), true);
    edit->trigger();
    QCOMPARE(window.document().pages.first().texts.first().text, QStringLiteral("Updated caption"));
    QCOMPARE(window.document().pages.first().texts.first().outline, TextOutline::On);
    remove->trigger();
    QVERIFY(window.document().pages.first().texts.isEmpty());
    window.undoStackForTest()->undo();
    QCOMPARE(window.document().pages.first().texts.first().text, QStringLiteral("Updated caption"));
}

void TestPageText::arrowsMoveSelectedTextWithinThePage()
{
    const TextItem item = makeText(QStringLiteral("Caption"), 0.5, 10.0);
    Frame photo;
    photo.id = QStringLiteral("photo");
    photo.cx = 20.0;
    photo.cy = 10.0;
    photo.width = 40.0;
    photo.height = 20.0;
    DocumentSnapshot document = textDocument({item});
    document.pages.first().frames.append(photo);

    PageView view;
    view.resize(700, 900);
    view.setDocument(document);
    view.setSelectedFrame(photo.id);
    view.show();
    QList<TextItem> moves;
    view.onTextMoved = [&](const TextItem &moved) { moves.append(moved); };
    view.onFrameCommitted = [](const Frame &) { QFAIL("Moving the caption moved the photo"); };

    const QRectF page = view.pageRect();
    const double pixelsPerMm = page.width() / view.pageMm().width();
    const QPointF caption = page.topLeft() + QPointF(item.cx, item.cy) * pixelsPerMm;
    QTest::mouseClick(&view, Qt::LeftButton, Qt::NoModifier, caption.toPoint());
    QCOMPARE(view.selectedText(), item.id);
    QVERIFY(view.selectedFrame().isEmpty());

    QTest::keyPress(&view, Qt::Key_Space);
    QTest::keyClick(&view, Qt::Key_Right);
    QTest::keyRelease(&view, Qt::Key_Space);
    QVERIFY(moves.isEmpty());

    QTest::keyClick(&view, Qt::Key_Up);
    QTest::keyClick(&view, Qt::Key_Down, Qt::ShiftModifier);
    QTest::keyClick(&view, Qt::Key_Right, Qt::ShiftModifier);
    QCOMPARE(moves.size(), 3);
    QCOMPARE(moves.at(0).cy, 9.0);
    QCOMPARE(moves.at(1).cy, 9.1);
    QCOMPARE(moves.at(2).cx, 0.6);

    QTest::keyClick(&view, Qt::Key_Left);
    QTest::keyClick(&view, Qt::Key_Left);
    QCOMPARE(moves.size(), 4);
    QCOMPARE(moves.last().cx, 0.0);
    QCOMPARE(moves.last().cy, 9.1);
    QCOMPARE(view.selectedText(), item.id);
}

void TestPageText::textDragIgnoresArrowKeys()
{
    MainWindow window;
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *view = window.findChild<PageView *>();
    QVERIFY(view);

    const QSizeF sheet = view->pageMm();
    const TextItem caption =
        makeText(QStringLiteral("Caption"), sheet.width() / 2, sheet.height() / 2, 24);
    PageLayout page;
    page.pageIndex = 0;
    page.texts = QList<TextItem>{caption};
    ApplyLayoutEdit edit;
    edit.pages.append(page);
    QVERIFY(window.applySheetEdit(edit).ok());

    auto *history = window.undoStackForTest();
    const int beforeDrag = history->index();
    const QRectF paper = view->pageRect();
    const QPoint start = paper.center().toPoint();
    constexpr int dragPixels = 30;
    const QPoint end = start + QPoint(0, dragPixels);

    QTest::mousePress(view, Qt::LeftButton, Qt::NoModifier, start);
    QCOMPARE(view->selectedText(), caption.id);
    QTest::mouseMove(view, start + QPoint(0, dragPixels / 2));
    QTest::keyClick(view, Qt::Key_Right);
    QCOMPARE(history->index(), beforeDrag);
    QTest::mouseMove(view, end);
    QTest::keyClick(view, Qt::Key_Right, Qt::ShiftModifier);
    QTest::mouseRelease(view, Qt::LeftButton, Qt::NoModifier, end);

    QCOMPARE(history->index(), beforeDrag + 1);
    const TextItem moved = window.document().pages.first().texts.first();
    QCOMPARE(moved.cx, caption.cx);
    QCOMPARE(moved.cy, caption.cy + dragPixels * sheet.height() / paper.height());

    history->undo();
    QCOMPARE(window.document().pages.first().texts.first(), caption);

    QTest::keyClick(view, Qt::Key_Right);
    QCOMPARE(window.document().pages.first().texts.first().cx, caption.cx + 1.0);
}

void TestPageText::textRendersInThePickedColour()
{
    TextItem item = makeText(QStringLiteral("MMMM"), 105.0, 148.5, 60.0);
    item.color = qRgb(0xcc, 0x00, 0x00);
    const QImage page = render(textDocument({item}));
    QVERIFY(!page.isNull());
    const int distance = closestDistance(page, qRgb(0xcc, 0x00, 0x00));
    QVERIFY2(distance <= 2,
             qPrintable(QStringLiteral("closest pixel is %1/255 from #cc0000").arg(distance)));
}

void TestPageText::lightTextHasAnOptionalOutline()
{
    TextItem item = makeText(QStringLiteral("White text"), 105.0, 148.5, 40.0);
    item.color = qRgb(255, 255, 255);
    TextDialog dialog(item, true);
    auto *outline = dialog.findChild<QComboBox *>(QStringLiteral("textDialogOutlineCombo"));
    QVERIFY(outline);
    QCOMPARE(outline->count(), 2);
    QCOMPARE(dialog.item().outline, TextOutline::Off);
    const QImage unoutlined = render(textDocument({dialog.item()}));
    QVERIFY(!unoutlined.isNull());
    QImage blank(unoutlined.size(), unoutlined.format());
    blank.setColorSpace(unoutlined.colorSpace());
    blank.fill(Qt::white);
    QCOMPARE(unoutlined, blank);

    outline->setCurrentIndex(outline->findData(int(TextOutline::On)));
    QCOMPARE(dialog.item().outline, TextOutline::On);
    const QImage outlined = render(textDocument({dialog.item()}));
    QVERIFY(!outlined.isNull());
    QVERIFY(closestDistance(outlined, qRgb(38, 38, 38)) <= 4);
}

void TestPageText::dialogAddsEditsAndRefusesEmpty()
{
    TextItem item = makeText(QStringLiteral("Hello"), 105.0, 148.5, 12.0);
    item.bold = true;
    item.align = TextAlign::Left;

    {
        TextDialog dialog(item);
        dialog.show();
        QTest::qWait(50);
        auto *editor = dialog.findChild<QPlainTextEdit *>(QStringLiteral("textDialogEditor"));
        auto *size = dialog.findChild<QDoubleSpinBox *>(QStringLiteral("textDialogSizeSpin"));
        auto *spacing = dialog.findChild<QDoubleSpinBox *>(QStringLiteral("textDialogSpacingSpin"));
        auto *font = dialog.findChild<QFontComboBox *>(QStringLiteral("textDialogFontCombo"));
        QVERIFY(editor);
        QVERIFY(size);
        QVERIFY(spacing);
        QVERIFY(font);
        QVERIFY(!font->isEditable());
        editor->setPlainText(QStringLiteral("Nyár\n2026"));
        size->setValue(30.0);
        spacing->setValue(150.0);
        dialog.accept();
        QCOMPARE(dialog.result(), int(QDialog::Accepted));
        const TextItem result = dialog.item();
        QCOMPARE(result.text, QStringLiteral("Nyár\n2026"));
        QCOMPARE(result.fontPt, 30.0);
        QCOMPARE(result.lineSpacing, 1.5);
        QVERIFY(result.bold);
        QCOMPARE(result.align, TextAlign::Left);
        QCOMPARE(result.cx, item.cx);
        QCOMPARE(result.cy, item.cy);
        QCOMPARE(result.id, item.id);
    }

    {
        TextDialog dialog(item);
        dialog.show();
        QTest::qWait(50);
        auto *editor = dialog.findChild<QPlainTextEdit *>(QStringLiteral("textDialogEditor"));
        auto *hint = dialog.findChild<QLabel *>(QStringLiteral("textDialogEmptyHint"));
        QVERIFY(editor);
        QVERIFY(hint);
        editor->setPlainText(QStringLiteral("   \n\t"));
        dialog.accept();
        QVERIFY(dialog.isVisible());
        QVERIFY(dialog.result() != int(QDialog::Accepted));
        QVERIFY(hint->isVisible());
    }

    {
        TextDialog dialog(item);
        dialog.show();
        QTest::qWait(50);
        dialog.reject();
        QCOMPARE(dialog.result(), int(QDialog::Rejected));
    }

    {
        TextItem missing = item;
        missing.fontFamily = QStringLiteral("No Such Font 12345");
        TextDialog dialog(missing);
        dialog.show();
        QTest::qWait(50);
        auto *hint = dialog.findChild<QLabel *>(QStringLiteral("textDialogFontHint"));
        QVERIFY(hint);
        QVERIFY(hint->isVisible());
    }
}

void TestPageText::persistenceRoundTrips()
{
    DocumentSnapshot document;
    Page page = a4Page();
    TextItem first = makeText(QStringLiteral("Nyár 2026"), 75.0, 120.0, 19.0, 2);
    first.fontFamily = QStringLiteral("DejaVu Sans");
    first.color = qRgb(0xcc, 0x00, 0x00);
    first.bold = true;
    first.italic = true;
    first.underline = true;
    first.align = TextAlign::Right;
    first.lineSpacing = 1.4;
    first.outline = TextOutline::On;
    first.angleDeg = -12.5;
    first.opacity = 65;
    TextItem second = makeText(QStringLiteral("a\nb"), 40.0, 200.0, 12.0, 3);
    page.texts = {first, second};
    document.pages.append(page);
    document.currentPage = 0;

    const QString path = m_dir.filePath(QStringLiteral("round-trip.ppj"));
    ProjectStore store;
    const auto saved = store.save(path, document, SaveMode::Normal);
    if (!saved)
        QFAIL(qPrintable(saved.error().message));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
    file.close();
    const QJsonObject savedPage = root.value(QStringLiteral("pages")).toArray().first().toObject();
    const QJsonArray savedTexts = savedPage.value(QStringLiteral("texts")).toArray();
    QCOMPARE(savedTexts.size(), 2);
    QCOMPARE(savedTexts.at(0).toObject().value(QStringLiteral("outline")).toString(),
             QStringLiteral("on"));
    QCOMPARE(savedTexts.at(1).toObject().value(QStringLiteral("outline")).toString(),
             QStringLiteral("off"));
    const auto loaded = store.load(path);
    if (!loaded)
        QFAIL(qPrintable(loaded.error().message));
    QCOMPARE(loaded.value().document.pages.first().texts, page.texts);
    QVERIFY(loaded.value().issues.isEmpty());
}

void TestPageText::outlineSurvivesPortableCopyAndRecovery()
{
    TextItem outlined = makeText(QStringLiteral("Outlined"), 105.0, 100.0, 40.0);
    outlined.color = qRgb(255, 255, 255);
    outlined.outline = TextOutline::On;
    TextItem plain = makeText(QStringLiteral("Plain"), 105.0, 150.0, 40.0);
    plain.color = outlined.color;
    const DocumentSnapshot document = textDocument({outlined, plain});

    ProjectStore store;
    const QString path = m_dir.filePath(QStringLiteral("portable-text.ppj"));
    const auto saved = store.save(path, document, SaveMode::Portable);
    if (!saved)
        QFAIL(qPrintable(saved.error().message));
    const auto portable = store.load(path);
    if (!portable)
        QFAIL(qPrintable(portable.error().message));
    QCOMPARE(portable.value().document.pages.first().texts, document.pages.first().texts);

    const QString recoveryDirectory = m_dir.filePath(QStringLiteral("text-recovery"));
    RecoveryStore recovery(recoveryDirectory);
    const auto checkpoint = recovery.checkpoint(document);
    if (!checkpoint)
        QFAIL(qPrintable(checkpoint.error().message));
    const auto recovered = RecoveryStore(recoveryDirectory).loadLatest();
    if (!recovered)
        QFAIL(qPrintable(recovered.error().message));
    QCOMPARE(recovered.value().document.pages.first().texts, document.pages.first().texts);
}

void TestPageText::printMatchesTheScreenRender()
{
    TextItem item = makeText(QStringLiteral("Nyár 2026"), 105.0, 148.5, 40.0);
    item.color = qRgb(0xcc, 0x00, 0x00);
    item.angleDeg = 20.0;
    item.opacity = 80;
    TextItem outlined = makeText(QStringLiteral("White text"), 105.0, 200.0, 40.0, 1);
    outlined.color = qRgb(255, 255, 255);
    outlined.outline = TextOutline::On;
    TextItem plain = makeText(QStringLiteral("White text"), 105.0, 250.0, 40.0, 2);
    plain.color = outlined.color;
    const DocumentSnapshot document = textDocument({item, outlined, plain});

    const double ppi = 300.0;
    ImageStore store;
    PageRenderer renderer(store);
    const auto rendered = renderer.renderPage(document, 0, ppi);
    if (!rendered)
        QFAIL(qPrintable(rendered.error().message));

    const QString pdfPath = evidenceDir() + QStringLiteral("/text-print.pdf");
    RenderOptions options;
    options.printPpi = ppi;
    const auto artifact = renderer.writePdf(document, pdfPath, {}, options);
    if (!artifact)
        QFAIL(qPrintable(artifact.error().message));

    QProcess process;
    const QString base = evidenceDir() + QStringLiteral("/text-print");
    process.start(QStringLiteral("pdftoppm"),
                  {QStringLiteral("-r"), QString::number(ppi), QStringLiteral("-png"),
                   QStringLiteral("-singlefile"), pdfPath, base});
    QVERIFY(process.waitForFinished(60000));
    QCOMPARE(process.exitCode(), 0);
    const QImage pdfPage(base + QStringLiteral(".png"));
    QVERIFY(!pdfPage.isNull());

    const QPoint ink = solidInkPoint(rendered.value());
    QVERIFY(!ink.isNull());
    QVERIFY2(
        channelDistance(pdfPage.pixel(ink), rendered.value().pixel(ink)) <= 2,
        qPrintable(QStringLiteral("PDF ink %1 vs render %2")
                       .arg(describe(pdfPage.pixel(ink)), describe(rendered.value().pixel(ink)))));
    const QRect outlineArea(0, qRound(185.0 * ppi / 25.4), rendered.value().width(),
                            qRound(30.0 * ppi / 25.4));
    const QImage outlineRender = rendered.value().copy(outlineArea);
    const QImage outlinePdf = pdfPage.copy(outlineArea);
    QVERIFY(closestDistance(outlineRender, qRgb(38, 38, 38)) <= 4);
    QVERIFY(closestDistance(outlinePdf, qRgb(38, 38, 38)) <= 4);
    const QRect plainArea = outlineArea.translated(0, qRound(50.0 * ppi / 25.4));
    const QImage plainPdf = pdfPage.copy(plainArea);
    QImage blank(plainPdf.size(), plainPdf.format());
    blank.setColorSpace(plainPdf.colorSpace());
    blank.fill(Qt::white);
    QCOMPARE(plainPdf, blank);
    for (const QPointF &point : {QPointF(5.0, 5.0), QPointF(200.0, 290.0)}) {
        const QRgb fromRender = probe(rendered.value(), point.x(), point.y(), ppi);
        const QRgb fromPdf = probe(pdfPage, point.x(), point.y(), ppi);
        QVERIFY2(channelDistance(fromRender, fromPdf) <= 2,
                 qPrintable(QStringLiteral("PDF vs render at %1,%2 differs: %3 vs %4")
                                .arg(point.x())
                                .arg(point.y())
                                .arg(describe(fromRender), describe(fromPdf))));
    }
}

QTEST_MAIN(TestPageText)
#include "tst_page_text.moc"
