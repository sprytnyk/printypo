#include "AboutDialog.h"
#include "DesktopPortal.h"
#include "MainWindow.h"

#include <QDBusConnection>
#include <QDBusObjectPath>
#include <QDBusVariant>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QProcess>
#include <QScopeGuard>
#include <QtTest>

class SettingsPortal : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.Settings")

public slots:
    QDBusVariant Read(const QString &group, const QString &key)
    {
        const uint scheme = group == "org.freedesktop.appearance" && key == "color-scheme" ? 1 : 0;
        return QDBusVariant(QVariant::fromValue(QDBusVariant(scheme)));
    }

signals:
    void SettingChanged(const QString &group, const QString &key, const QDBusVariant &value);
};

class OpenUriPortal : public QObject
{
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.freedesktop.portal.OpenURI")

public:
    QString opened;

    Q_INVOKABLE QDBusObjectPath OpenURI(const QString &, const QString &uri, const QVariantMap &)
    {
        opened = uri;
        return QDBusObjectPath("/org/freedesktop/portal/desktop/request/test/link");
    }
};

class TestDesktopPortal : public QObject
{
    Q_OBJECT

    QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "test-portal");
    const QString path = QStringLiteral("/org/freedesktop/portal/desktop");

signals:
    void urlRequested(const QUrl &url);

private slots:
    void initTestCase()
    {
        QVERIFY(qEnvironmentVariableIsSet("PRINTYPO_TEST_PORTAL"));
        QVERIFY(bus.registerService("org.freedesktop.portal.Desktop"));
    }

    void linkFallsBackToQtWithoutOpenUri()
    {
        QSignalSpy requested(this, &TestDesktopPortal::urlRequested);
        QDesktopServices::setUrlHandler("https", this, "urlRequested");
        const auto restore = qScopeGuard([] { QDesktopServices::unsetUrlHandler("https"); });
        const QString link = QStringLiteral("https://sprytnyk.dev/");
        pp::DesktopPortal::openLink(link);
        QTRY_COMPARE(requested.size(), 1);
        QCOMPARE(requested.first().first().toUrl(), QUrl(link));
    }

    void aboutLinkReachesDesktopPortal()
    {
        OpenUriPortal portal;
        QVERIFY(bus.registerObject(path, &portal, QDBusConnection::ExportAllInvokables));
        pp::AboutDialog dialog;
        dialog.show();
        auto *details = dialog.findChild<QLabel *>("aboutText");
        QVERIFY(details);
        QSignalSpy hover(details, &QLabel::linkHovered);
        for (int y = details->height() - 1; y > 0; --y) {
            const QPoint point(8, y);
            QTest::mouseMove(details, point);
            if (!hover.isEmpty() && hover.last().first().toString() == "https://sprytnyk.dev/") {
                QTest::mouseClick(details, Qt::LeftButton, Qt::NoModifier, point);
                break;
            }
        }
        QVERIFY(!hover.isEmpty());
        QTRY_COMPARE_WITH_TIMEOUT(portal.opened, QStringLiteral("https://sprytnyk.dev/"), 1000);
    }

    void startsWithDesktopPreference_data()
    {
        QTest::addColumn<QByteArray>("theme");
        QTest::addColumn<bool>("dark");
        QTest::newRow("desktop") << QByteArray() << true;
        QTest::newRow("override") << QByteArray("light") << false;
    }

    void startsWithDesktopPreference()
    {
        QFETCH(QByteArray, theme);
        QFETCH(bool, dark);
        SettingsPortal portal;
        QVERIFY(bus.registerObject(path, &portal, QDBusConnection::ExportAllSlots));
        qputenv("PRINTYPO_THEME", theme);
        QProcess app;
        app.start(QStringLiteral(PRINTYPO_BINARY), {QStringLiteral("--startup-probe")});
        QVERIFY(app.waitForStarted());
        QTRY_COMPARE(app.state(), QProcess::NotRunning);
        QCOMPARE(app.exitCode(), 0);
        const auto probe = QJsonDocument::fromJson(app.readAllStandardOutput()).object();
        QCOMPARE(probe.value("darkTheme"), QJsonValue(dark));
    }

    void followsDesktopWithLightQtPalette()
    {
        SettingsPortal portal;
        QVERIFY(bus.registerObject(
            path, &portal, QDBusConnection::ExportAllSlots | QDBusConnection::ExportAllSignals));

        qunsetenv("PRINTYPO_THEME");
        QPalette light;
        light.setColor(QPalette::Window, Qt::white);
        QApplication::setPalette(light);
        pp::MainWindow window;
        window.show();
        const auto isDark = [&] {
            return window.palette().color(QPalette::Window).lightness() < 128;
        };
        QTRY_VERIFY(isDark());
        emit portal.SettingChanged("org.freedesktop.appearance", "color-scheme", QDBusVariant(2u));
        QTRY_VERIFY(!isDark());
        emit portal.SettingChanged("org.freedesktop.appearance", "color-scheme", QDBusVariant(1u));
        QTRY_VERIFY(isDark());
        emit portal.SettingChanged("org.freedesktop.appearance", "color-scheme", QDBusVariant(0u));
        QTRY_VERIFY(!isDark());
    }
};

QTEST_MAIN(TestDesktopPortal)
#include "tst_desktop_portal.moc"
