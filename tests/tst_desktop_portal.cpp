#include "MainWindow.h"

#include <QDBusConnection>
#include <QDBusVariant>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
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

class TestDesktopPortal : public QObject
{
    Q_OBJECT

    QDBusConnection bus = QDBusConnection::connectToBus(QDBusConnection::SessionBus, "test-portal");
    const QString path = QStringLiteral("/org/freedesktop/portal/desktop");

private slots:
    void initTestCase()
    {
        QVERIFY(qEnvironmentVariableIsSet("PRINTYPO_TEST_PORTAL"));
        QVERIFY(bus.registerService("org.freedesktop.portal.Desktop"));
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
