#include "DesktopPortal.h"

#include <QDBusConnection>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusVariant>
#include <QDesktopServices>
#include <QGuiApplication>
#include <QPalette>
#include <QStyleHints>
#include <QUrl>

namespace pp {

namespace {

const QString service = QStringLiteral("org.freedesktop.portal.Desktop");
const QString path = QStringLiteral("/org/freedesktop/portal/desktop");
const QString appearance = QStringLiteral("org.freedesktop.appearance");
const QString colorScheme = QStringLiteral("color-scheme");

}

void DesktopPortal::openLink(const QString &link)
{
    auto request = QDBusMessage::createMethodCall(
        service, path, QStringLiteral("org.freedesktop.portal.OpenURI"), QStringLiteral("OpenURI"));
    request << QString() << link << QVariantMap{};
    const auto call = QDBusConnection::sessionBus().asyncCall(request);
    if (call.isError()) {
        QDesktopServices::openUrl(QUrl(link));
        return;
    }
    auto *watcher = new QDBusPendingCallWatcher(call, qApp);
    connect(watcher, &QDBusPendingCallWatcher::finished, watcher, [watcher, link] {
        watcher->deleteLater();
        if (watcher->isError())
            QDesktopServices::openUrl(QUrl(link));
    });
}

DesktopPortal::DesktopPortal()
{
    if (!qEnvironmentVariableIsEmpty("PRINTYPO_THEME"))
        return;

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged, this,
            &DesktopPortal::themeChanged);
#endif
    auto bus = QDBusConnection::sessionBus();
    const QString settings = QStringLiteral("org.freedesktop.portal.Settings");
    bus.connect(service, path, settings, QStringLiteral("SettingChanged"), this,
                SLOT(settingChanged(QString, QString, QDBusVariant)));
    auto request = QDBusMessage::createMethodCall(service, path, settings, QStringLiteral("Read"));
    request << appearance << colorScheme;
    auto *watcher = new QDBusPendingCallWatcher(bus.asyncCall(request), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this, [this, watcher] {
        watcher->deleteLater();
        const QDBusPendingReply<QDBusVariant> reply = *watcher;
        if (reply.isError()) {
            qDebug() << "Desktop color scheme unavailable" << reply.error().name();
            return;
        }
        QVariant scheme = reply.value().variant();
        if (scheme.metaType() == QMetaType::fromType<QDBusVariant>())
            scheme = scheme.value<QDBusVariant>().variant();
        setScheme(scheme.toUInt());
    });
}

void DesktopPortal::settingChanged(const QString &group, const QString &key,
                                   const QDBusVariant &value)
{
    if (group == appearance && key == colorScheme)
        setScheme(value.variant().toUInt());
}

void DesktopPortal::setScheme(uint scheme)
{
    std::optional<bool> prefersDark;
    if (scheme == 1 || scheme == 2)
        prefersDark = scheme == 1;
    if (m_prefersDark == prefersDark)
        return;
    m_prefersDark = prefersDark;
    emit themeChanged();
}

bool DesktopPortal::isDark() const
{
    const QString override = qEnvironmentVariable("PRINTYPO_THEME");
    if (!override.isEmpty())
        return override == QLatin1String("dark");
    if (m_prefersDark)
        return *m_prefersDark;
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
    return QGuiApplication::palette().color(QPalette::Window).lightness() < 128;
#endif
}

}
