#pragma once

#include <QObject>

#include <optional>

class QDBusVariant;

namespace pp {

class DesktopPortal : public QObject
{
    Q_OBJECT

public:
    DesktopPortal();
    bool isDark() const;

signals:
    void themeChanged();

private slots:
    void settingChanged(const QString &group, const QString &key, const QDBusVariant &value);

private:
    void setScheme(uint scheme);

    std::optional<bool> m_prefersDark;
};

}
