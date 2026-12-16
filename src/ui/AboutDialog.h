#pragma once

#include <QDialog>

class QLabel;
class QNetworkAccessManager;
class QPushButton;
class QShowEvent;

namespace pp {

class AboutDialog : public QDialog
{
    Q_OBJECT

public:
    explicit AboutDialog(QWidget *parent = nullptr, QNetworkAccessManager *network = nullptr);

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

}
