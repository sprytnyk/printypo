#include "AboutDialog.h"
#include "DesktopPortal.h"

#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QIcon>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QVersionNumber>

#include <algorithm>
#include <cmath>

namespace pp {

namespace {

constexpr int kIconSize = 64;
constexpr qint64 kMaxReleaseBytes = 1'000'000;

class ReleaseSpinner final : public QWidget
{
public:
    explicit ReleaseSpinner(QWidget *parent) : QWidget(parent)
    {
        setFixedSize(18, 18);
        m_timer.setInterval(16);
        connect(&m_timer, &QTimer::timeout, this, qOverload<>(&QWidget::update));
    }

protected:
    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        m_elapsed.start();
        m_timer.start();
    }

    void hideEvent(QHideEvent *event) override
    {
        m_timer.stop();
        QWidget::hideEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        const double elapsed = m_elapsed.isValid() ? double(m_elapsed.elapsed()) : 0.0;
        const double cycle = elapsed / 1333.0;
        const double phase = cycle - std::floor(cycle);
        const auto ease = [](double value) { return value * value * (3.0 - 2.0 * value); };
        const double head = 250.0 * ease(std::min(2.0 * phase, 1.0));
        const double tail = 250.0 * ease(std::max(2.0 * phase - 1.0, 0.0));
        const double start = elapsed * 360.0 / 1568.0 + tail + std::floor(cycle) * 250.0;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(palette().color(QPalette::Link), 2.0, Qt::SolidLine, Qt::RoundCap));
        painter.drawArc(QRectF(rect()).adjusted(2, 2, -2, -2), int(-start * 16.0),
                        int(-(head - tail + 20.0) * 16.0));
    }

private:
    QElapsedTimer m_elapsed;
    QTimer m_timer;
};

QString aboutText()
{
    const QString version = QCoreApplication::applicationVersion();
    const QString description =
        QCoreApplication::translate("Printypo", "Crop and adjust photos in the print preview.");
#if defined(Q_OS_WIN)
    const QString printing = QStringLiteral("Windows GDI");
#else
    const QString printing = PRINTYPO_WITH_CUPS ? QStringLiteral("CUPS") : QStringLiteral("PDF");
#endif
    return QStringLiteral("<h2>Printypo %1</h2><p>%2</p>"
                          "<p>Qt 6 · LittleCMS2 · %3 · Phosphor Icons<br>© 2026 Sprytnyk</p>"
                          "<p><a href='https://sprytnyk.dev/'>sprytnyk.dev</a> · MIT License</p>")
        .arg(version.toHtmlEscaped(), description.toHtmlEscaped(), printing);
}

}

AboutDialog::AboutDialog(QWidget *parent, QNetworkAccessManager *network)
    : QDialog(parent), m_network(network)
{
    setObjectName(QStringLiteral("aboutDialog"));
    setWindowTitle(QCoreApplication::translate("Printypo", "About"));
    setAccessibleName(windowTitle());
    setModal(true);
    setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    setAttribute(Qt::WA_WindowPropagation);

    auto *picture = new QLabel(this);
    picture->setObjectName(QStringLiteral("aboutIcon"));
    picture->setAccessibleName(QStringLiteral("Printypo"));
    picture->setPixmap(QIcon(QStringLiteral(":/icons/printypo.png"))
                           .pixmap(QSize(kIconSize, kIconSize), devicePixelRatioF()));
    picture->setAlignment(Qt::AlignTop);

    auto *details = new QLabel(this);
    details->setObjectName(QStringLiteral("aboutText"));
    details->setTextFormat(Qt::RichText);
    details->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(details, &QLabel::linkActivated, this, &DesktopPortal::openLink);
    details->setText(aboutText());

    m_spinner = new ReleaseSpinner(this);
    m_spinner->setObjectName(QStringLiteral("aboutUpdateSpinner"));
    m_spinner->hide();
    m_updateStatus = new QLabel(this);
    m_updateStatus->setObjectName(QStringLiteral("aboutUpdateStatus"));
    m_updateStatus->setTextFormat(Qt::RichText);
    m_updateStatus->setTextInteractionFlags(Qt::TextBrowserInteraction);
    connect(m_updateStatus, &QLabel::linkActivated, this, &DesktopPortal::openLink);
    m_updateStatus->hide();

    auto *statusRow = new QHBoxLayout;
    statusRow->addWidget(m_spinner);
    statusRow->addWidget(m_updateStatus, 1);
    auto *right = new QVBoxLayout;
    right->addWidget(details);
    right->addLayout(statusRow);
    auto *top = new QHBoxLayout;
    top->addWidget(picture);
    top->addLayout(right, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok, this);
    m_closeButton = buttons->button(QDialogButtonBox::Ok);
    m_closeButton->setObjectName(QStringLiteral("aboutCloseButton"));
    m_closeButton->setAccessibleName(m_closeButton->text());
    m_closeButton->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(top);
    layout->addWidget(buttons);
}

void AboutDialog::showEvent(QShowEvent *event)
{
    QDialog::showEvent(event);
    if (!m_checkStarted && (m_network || !qEnvironmentVariableIsSet("PRINTYPO_NO_UPDATE_CHECK"))) {
        m_checkStarted = true;
        checkForUpdates();
    }
}

void AboutDialog::checkForUpdates()
{
    const auto installed = QVersionNumber::fromString(QCoreApplication::applicationVersion());
    if (installed.isNull())
        return;

    if (!m_network)
        m_network = new QNetworkAccessManager(this);
    m_updateStatus->setText(
        QCoreApplication::translate("Printypo", "Checking for updates…").toHtmlEscaped());
    m_updateStatus->show();
    m_spinner->show();

    QNetworkRequest request(
        QUrl(QStringLiteral("https://api.github.com/repos/sprytnyk/printypo/releases/latest")));
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setHeader(QNetworkRequest::UserAgentHeader,
                      QStringLiteral("Printypo/%1").arg(installed.toString()));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::SameOriginRedirectPolicy);
    request.setTransferTimeout(15000);
    auto *reply = m_network->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply, installed] {
        reply->deleteLater();
        m_spinner->hide();
        const QByteArray body = reply->read(kMaxReleaseBytes + 1);
        const QString releaseTag =
            QJsonDocument::fromJson(body).object().value(QStringLiteral("tag_name")).toString();
        QString version = releaseTag;
        if (version.startsWith(QLatin1Char('v'), Qt::CaseInsensitive))
            version.remove(0, 1);
        qsizetype suffix = 0;
        const QVersionNumber latest = QVersionNumber::fromString(version, &suffix);
        if (reply->error() != QNetworkReply::NoError || body.size() > kMaxReleaseBytes ||
            latest.isNull() || suffix != version.size()) {
            m_updateStatus->setText(
                QCoreApplication::translate("Printypo", "Could not check for updates.")
                    .toHtmlEscaped());
            return;
        }
        if (latest.normalized() > installed.normalized()) {
            const QString label =
                QCoreApplication::translate("Printypo", "Printypo %1 is available on GitHub.")
                    .arg(latest.toString());
            m_updateStatus->setText(
                QStringLiteral(
                    "<a href='https://github.com/sprytnyk/printypo/releases/tag/%1'>%2</a>")
                    .arg(releaseTag.toHtmlEscaped(), label.toHtmlEscaped()));
        } else {
            const QString label =
                QCoreApplication::translate("Printypo", "Printypo is up to date.");
            m_updateStatus->setText(
                QStringLiteral("<span style='color:%1'>%2</span>")
                    .arg(palette().color(QPalette::Link).name(), label.toHtmlEscaped()));
        }
    });
}

}
