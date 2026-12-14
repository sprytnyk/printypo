#include "AboutDialog.h"
#include "MainWindow.h"

#include <QAccessible>
#include <QAction>
#include <QApplication>
#include <QDialog>
#include <QFile>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QTextDocument>
#include <QTimer>
#include <QtTest>

#include <algorithm>
#include <cstring>
#include <memory>

using namespace pp;

namespace {

QString textOf(QWidget *widget)
{
    QStringList parts;
    parts << widget->windowTitle();
    for (QLabel *label : widget->findChildren<QLabel *>())
        parts << label->text();
    return parts.join(QLatin1Char(' '));
}

QLabel *labelNamed(QWidget *parent, const QString &name)
{
    return parent->findChild<QLabel *>(name);
}

QString plainText(const QString &richText)
{
    QTextDocument document;
    document.setHtml(richText);
    return document.toPlainText();
}

class FixtureReply final : public QNetworkReply
{
public:
    FixtureReply(const QNetworkRequest &request, QByteArray body, bool unavailable, QObject *parent)
        : QNetworkReply(parent), m_body(std::move(body))
    {
        setUrl(request.url());
        setRequest(request);
        open(QIODevice::ReadOnly | QIODevice::Unbuffered);
        QTimer::singleShot(0, this, [this, unavailable] {
            if (unavailable)
                setError(QNetworkReply::ServiceUnavailableError,
                         QStringLiteral("Service unavailable"));
            setFinished(true);
            emit readyRead();
            emit finished();
        });
    }

    void abort() override {}

    qint64 bytesAvailable() const override
    {
        return m_body.size() - m_offset + QNetworkReply::bytesAvailable();
    }

protected:
    qint64 readData(char *data, qint64 maxLength) override
    {
        const qint64 length = std::min(maxLength, qint64(m_body.size() - m_offset));
        if (length <= 0)
            return -1;
        std::memcpy(data, m_body.constData() + m_offset, size_t(length));
        m_offset += length;
        return length;
    }

private:
    const QByteArray m_body;
    qint64 m_offset = 0;
};

class FixtureNetwork final : public QNetworkAccessManager
{
public:
    FixtureNetwork(QByteArray body, bool unavailable)
        : m_body(std::move(body)), m_unavailable(unavailable)
    {
    }

    QUrl requestedUrl;

protected:
    QNetworkReply *createRequest(Operation, const QNetworkRequest &request, QIODevice *) override
    {
        requestedUrl = request.url();
        return new FixtureReply(request, m_body, m_unavailable, this);
    }

private:
    const QByteArray m_body;
    const bool m_unavailable;
};

/// The version the build was configured with, read from the same declaration
/// that feeds the compile definition, so a stale binary is caught.
QString cmakeProjectVersion()
{
    QFile file(QStringLiteral(PHOTOPRINT_SOURCE_DIR "/CMakeLists.txt"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    static const QRegularExpression pattern(
        QStringLiteral("^project\\(Printypo VERSION ([0-9][0-9.]*)"),
        QRegularExpression::MultilineOption);
    const QRegularExpressionMatch match = pattern.match(QString::fromUtf8(file.readAll()));
    return match.hasMatch() ? match.captured(1) : QString();
}

} // namespace

class TestAboutDialog : public QObject
{
    Q_OBJECT

private slots:
    void showsApplicationIdentity();
    void versionComesFromTheBuild();
    void labelsAreAccessible();
    void helpMenuOpensTheDialog();
    void releaseCheckReportsTheOutcome_data();
    void releaseCheckReportsTheOutcome();
};

void TestAboutDialog::releaseCheckReportsTheOutcome_data()
{
    QTest::addColumn<bool>("unavailable");
    QTest::addColumn<QByteArray>("body");
    QTest::addColumn<QString>("expected");
    QTest::newRow("update") << false << QByteArray(R"({"tag_name":"v999.2.3"})")
                            << QStringLiteral("Printypo 999.2.3 is available on GitHub.");
    QTest::newRow("current") << false << QByteArray(R"({"tag_name":"v0.1.0"})")
                             << QStringLiteral("Printypo is up to date.");
    QTest::newRow("invalid version") << false << QByteArray(R"({"tag_name":"v999.2.3-invalid"})")
                                     << QStringLiteral("Could not check for updates.");
    QTest::newRow("unavailable") << true << QByteArray("{}")
                                 << QStringLiteral("Could not check for updates.");
}

void TestAboutDialog::releaseCheckReportsTheOutcome()
{
    QFETCH(bool, unavailable);
    QFETCH(QByteArray, body);
    QFETCH(QString, expected);

    FixtureNetwork network(body, unavailable);
    AboutDialog dialog(nullptr, &network);
    auto *status = labelNamed(&dialog, QStringLiteral("aboutUpdateStatus"));
    auto *spinner = dialog.findChild<QWidget *>(QStringLiteral("aboutUpdateSpinner"));
    QVERIFY(status && spinner);
    QVERIFY(network.requestedUrl.isEmpty());
    dialog.show();
    QCOMPARE(
        network.requestedUrl,
        QUrl(QStringLiteral("https://api.github.com/repos/sprytnyk/printypo/releases/latest")));
    QVERIFY(spinner->isVisible());
    QTRY_COMPARE(plainText(status->text()), expected);
    QVERIFY(!spinner->isVisible());
    if (expected.contains(QStringLiteral("999.2.3")))
        QVERIFY(status->text().contains(
            QStringLiteral("https://github.com/sprytnyk/printypo/releases/tag/v999.2.3")));
}

void TestAboutDialog::showsApplicationIdentity()
{
    AboutDialog dialog;

    QLabel *icon = labelNamed(&dialog, QStringLiteral("aboutIcon"));
    QVERIFY(icon);
    const QPixmap displayed = icon->pixmap();
    QVERIFY(!displayed.isNull());
    const QIcon source(QStringLiteral(PHOTOPRINT_SOURCE_DIR "/resources/photoprint-256.png"));
    const QPixmap expected = source.pixmap(QSize(64, 64), dialog.devicePixelRatioF());
    QCOMPARE(displayed.toImage(), expected.toImage());

    QLabel *details = labelNamed(&dialog, QStringLiteral("aboutText"));
    QVERIFY(details);
    const QString text = plainText(details->text());
    QVERIFY(text.startsWith(QStringLiteral("Printypo ")));
    QVERIFY(text.contains(QStringLiteral("© 2026 Sprytnyk")));
    QVERIFY(text.contains(QStringLiteral("CUPS")));
    QVERIFY(text.contains(QStringLiteral("Phosphor Icons")));
    QVERIFY(text.contains(QStringLiteral("MIT License")));
    QVERIFY(details->text().contains(QStringLiteral("https://sprytnyk.dev/")));

    // The dialog points at the shipped licence file, so the file has to be the
    // MIT licence it claims to be.
    QFile license(QStringLiteral(PHOTOPRINT_SOURCE_DIR "/LICENSE"));
    QVERIFY2(license.open(QIODevice::ReadOnly | QIODevice::Text), "LICENSE is missing");
    const QString licenseText = QString::fromUtf8(license.readAll());
    QVERIFY2(licenseText.contains(QStringLiteral("MIT License")), "LICENSE is not MIT");
    QVERIFY2(licenseText.contains(QStringLiteral("Permission is hereby granted")),
             "LICENSE has no MIT grant");

    QVERIFY(!dialog.windowTitle().isEmpty());

    QPushButton *close = dialog.findChild<QPushButton *>(QStringLiteral("aboutCloseButton"));
    QVERIFY2(close, "the close button is missing");
    QCOMPARE(dialog.closeButton(), close);
    QVERIFY(!close->text().isEmpty());
    QVERIFY(close->isEnabled());
}

void TestAboutDialog::versionComesFromTheBuild()
{
    // The version is a compile definition from CMake's PROJECT_VERSION.
    const QString expected = cmakeProjectVersion();
    QVERIFY2(!expected.isEmpty(), "CMakeLists.txt does not declare project(Printypo VERSION ...)");
    QCOMPARE(AboutDialog::versionString(), expected);
    // Only the shape is checked: any digit group count is legitimate, so a 1.0
    // or 1.0.0.1 bump does not have to touch this test.
    QVERIFY2(QRegularExpression(QStringLiteral("^\\d+(?:\\.\\d+)*$"))
                 .match(AboutDialog::versionString())
                 .hasMatch(),
             qPrintable(AboutDialog::versionString()));

    AboutDialog dialog;
    QLabel *details = labelNamed(&dialog, QStringLiteral("aboutText"));
    QVERIFY(details);
    QVERIFY(plainText(details->text()).startsWith(QStringLiteral("Printypo %1").arg(expected)));
}

void TestAboutDialog::labelsAreAccessible()
{
    AboutDialog dialog;
    const QStringList names = {
        QStringLiteral("aboutIcon"),
        QStringLiteral("aboutText"),
        QStringLiteral("aboutCloseButton"),
    };
    for (const QString &name : names) {
        QWidget *widget = dialog.findChild<QWidget *>(name);
        QVERIFY2(widget, qPrintable(QStringLiteral("%1 is missing").arg(name)));
        QAccessibleInterface *accessible = QAccessible::queryAccessibleInterface(widget);
        QVERIFY2(accessible && !accessible->text(QAccessible::Name).isEmpty(),
                 qPrintable(QStringLiteral("%1 has no accessible name").arg(name)));
    }
    QVERIFY(!dialog.accessibleName().isEmpty());
}

void TestAboutDialog::helpMenuOpensTheDialog()
{
    MainWindow window;
    window.show();
    QTest::qWait(50);

    QAction *about = nullptr;
    for (QAction *top : window.menuBar()->actions()) {
        if (!top->menu())
            continue;
        for (QAction *action : top->menu()->actions()) {
            if (action->text() == QStringLiteral("About"))
                about = action;
        }
    }
    QVERIFY2(about, "Súgó -> Névjegy is missing");

    // The probe runs inside the modal event loop. Its state lives on the heap
    // and is captured by value, so nothing dangles if the timer outlives this
    // stack frame.
    struct Probe {
        bool opened = false;
        bool modal = false;
        QString text;
    };
    auto probe = std::make_shared<Probe>();
    QTimer::singleShot(0, qApp, [probe] {
        auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
        if (!dialog)
            return;
        probe->opened = true;
        probe->modal = dialog->isModal();
        probe->text = textOf(dialog);
        dialog->close();
    });
    about->trigger();

    QVERIFY2(probe->opened, "the menu entry did not open a modal dialog");
    QVERIFY(probe->modal);
    QVERIFY2(probe->text.contains(QStringLiteral("Printypo")), qPrintable(probe->text));
    QVERIFY2(probe->text.contains(AboutDialog::versionString()), qPrintable(probe->text));
}

QTEST_MAIN(TestAboutDialog)
#include "tst_about_dialog.moc"
