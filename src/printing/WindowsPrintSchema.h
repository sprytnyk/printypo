#pragma once

#include "PrintTicket.h"

#include <functional>

namespace pp::win {

using QueryCapabilities = std::function<QByteArray(const QByteArray &)>;

PrinterCapabilities capabilities(const QByteArray &xml, const QList<QSizeF> &forms,
                                 const QueryCapabilities &query = {});
QSizeF pwgSize(const QString &keyword);
QList<LoadedPaper> trayPaper(const QMap<QString, QString> &values);
Result<PrintTicket> select(const PrinterCapabilities &printer, const PrintSelection &selection);
QByteArray requestXml(const PrintTicket &ticket);
Result<void> checkSettings(const PrintTicket &ticket, const QByteArray &xml);

}
