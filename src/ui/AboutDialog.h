#pragma once

#include <QDialog>

class QLabel;
class QNetworkAccessManager;
class QPushButton;
class QShowEvent;

namespace pp {

/// Modal About window: the application icon, the version from CMake, the
/// licence and the third-party credits. Every label carries an accessible name
/// so a screen reader can walk it in order.
class AboutDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AboutDialog(QWidget *parent = nullptr, QNetworkAccessManager *network = nullptr);

    /// The version string this build was compiled with, without decorations.
    static QString versionString();

    QPushButton *closeButton() const { return m_closeButton; }

protected:
    void showEvent(QShowEvent *event) override;

private:
    void checkForUpdates();

    QNetworkAccessManager *m_network;
    QLabel *m_updateStatus = nullptr;
    QWidget *m_spinner = nullptr;
    QPushButton *m_closeButton = nullptr;
    bool m_checkStarted = false;
};

} // namespace pp
