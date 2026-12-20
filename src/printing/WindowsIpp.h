#pragma once

#include "PrintTicket.h"

#include <QUrl>

namespace pp::win {

QUrl ippEndpoint(const QString &port, const QString &location);
QList<LoadedPaper> ippPaper(const QByteArray &response, const QString &model);
QList<LoadedPaper> queryIppPaper(const QUrl &endpoint, const QString &model);

}
