#include "WindowsIpp.h"

#include "PaperCatalog.h"
#include "WindowsPrintSchema.h"

#include <QEventLoop>
#include <QHostAddress>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QNetworkReply>
#include <QTimer>
#include <QtEndian>

#include <algorithm>

namespace pp::win {

QUrl ippEndpoint(const QString &port, const QString &location)
{
    const QUrl url(location, QUrl::StrictMode);
    if (!port.startsWith("WSD-", Qt::CaseInsensitive) || !url.isValid() || url.scheme() != "http" ||
        !url.userInfo().isEmpty() ||
        url.path().section('/', 1, 1).compare("wsd", Qt::CaseInsensitive) != 0)
        return {};
    const QHostAddress host(url.host());
    if (host.protocol() != QAbstractSocket::IPv4Protocol ||
        !(host.isInSubnet(QHostAddress("10.0.0.0"), 8) ||
          host.isInSubnet(QHostAddress("172.16.0.0"), 12) ||
          host.isInSubnet(QHostAddress("192.168.0.0"), 16) || host.isLinkLocal()))
        return {};
    return QUrl("http://" + host.toString() + ":631/ipp/print");
}

namespace {

QByteArray paperRequest(QUrl endpoint)
{
    endpoint.setScheme("ipp");
    QByteArray packet = QByteArray::fromHex("0200000b0000000101");
    const auto field = [&](char tag, QByteArrayView name, QByteArrayView value) {
        packet += tag;
        for (auto part : {name, value}) {
            packet += char(part.size() >> 8);
            packet += char(part.size());
            packet.append(part.data(), part.size());
        }
    };
    field(0x47, "attributes-charset", "utf-8");
    field(0x48, "attributes-natural-language", "en");
    field(0x45, "printer-uri", endpoint.toEncoded());
    field(0x44, "requested-attributes", "media-col-ready");
    field(0x44, {}, "media-ready");
    field(0x44, {}, "printer-make-and-model");
    packet += '\x03';
    return packet;
}

bool readString(QByteArrayView &data, QByteArrayView &part)
{
    if (data.size() < 2)
        return false;
    const auto length = qFromBigEndian<quint16>(data.data());
    if (data.size() < 2 + length)
        return false;
    part = data.sliced(2, length);
    data = data.sliced(2 + length);
    return true;
}

}

QList<LoadedPaper> ippPaper(const QByteArray &response, const QString &model)
{
    if (response.size() < 9 || !response.startsWith(QByteArray::fromHex("0200000000000001")) ||
        model.isEmpty())
        return {};
    QByteArrayView data = QByteArrayView(response).sliced(8);
    QList<LoadedPaper> ready;
    QList<QSizeF> sizes;
    QByteArrayView attribute, member;
    LoadedPaper tray;
    QString printer;
    int group = 0;
    int depth = 0;
    bool inSize = false;
    while (!data.isEmpty()) {
        const auto tag = quint8(data.front());
        data = data.sliced(1);
        if (tag == 0x03) {
            const auto reported = normalizePrinterModel(printer);
            if (depth || !data.isEmpty() || reported.isEmpty() ||
                reported != normalizePrinterModel(model))
                return {};
            completeIppPaperReport(ready, sizes, reported);
            return ready;
        }
        if (tag < 0x10) {
            if (depth)
                return {};
            group = tag;
            attribute = {};
            continue;
        }
        QByteArrayView name, value;
        if (!readString(data, name) || !readString(data, value))
            return {};
        if (group != 0x04)
            continue;
        if (!name.isEmpty()) {
            if (depth)
                return {};
            attribute = name;
        }
        if (attribute == "printer-make-and-model" && tag == 0x41)
            printer = QString::fromUtf8(value).trimmed();
        if (attribute == "media-ready" && (tag == 0x44 || tag == 0x42))
            sizes.append(pwgSize(QString::fromLatin1(value)));
        if (attribute != "media-col-ready")
            continue;
        if (tag == 0x34) {
            if (++depth == 1)
                tray = {};
            if (depth == 2)
                inSize = member == "media-size";
            member = {};
        } else if (tag == 0x37) {
            if (--depth < 0)
                return {};
            if (depth == 0 && !tray.sizeMm.isEmpty()) {
                const auto same = [&](const LoadedPaper &p) {
                    return p.sizeMm == tray.sizeMm && p.mediaType == tray.mediaType;
                };
                if (std::none_of(ready.cbegin(), ready.cend(), same))
                    ready.append(tray);
            }
            member = {};
        } else if (tag == 0x4a) {
            member = value;
        } else if (depth == 2 && inSize && tag == 0x21 && value.size() == 4) {
            const double mm = qFromBigEndian<qint32>(value.data()) / 100.0;
            if (member == "x-dimension")
                tray.sizeMm.setWidth(mm);
            if (member == "y-dimension")
                tray.sizeMm.setHeight(mm);
        } else if (depth == 1 && tag == 0x44) {
            if (member == "media-type" && value.size() <= 255)
                tray.mediaType = QString::fromLatin1(value);
            if (member == "media-size-name" && tray.sizeMm.isEmpty())
                tray.sizeMm = pwgSize(QString::fromLatin1(value));
        }
    }
    return {};
}

QList<LoadedPaper> queryIppPaper(const QUrl &endpoint, const QString &model)
{
    if (endpoint.isEmpty() || model.isEmpty())
        return {};
    QNetworkAccessManager manager;
    manager.setProxy(QNetworkProxy::NoProxy);
    QNetworkRequest request(endpoint);
    request.setRawHeader("Content-Type", "application/ipp");
    request.setRawHeader("Accept-Encoding", "identity");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::ManualRedirectPolicy);
    auto *reply = manager.post(request, paperRequest(endpoint));
    constexpr int limit = 65536;
    reply->setReadBufferSize(limit + 1);
    QEventLoop loop;
    QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QTimer::singleShot(2500, &loop, &QEventLoop::quit);
    if (!reply->isFinished())
        loop.exec();
    if (!reply->isFinished() || reply->error() != QNetworkReply::NoError ||
        reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
        reply->rawHeader("Content-Type").toLower() != "application/ipp" ||
        reply->bytesAvailable() > limit)
        return {};
    return ippPaper(reply->readAll(), model);
}

}
