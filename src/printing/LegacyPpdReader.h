#pragma once

#include "PrintTicket.h"
#include "Result.h"

#include <QByteArray>
#include <QString>

class QFileInfo;

namespace pp {

class LegacyPpdReader
{
public:
    static Result<PrinterCapabilities> parse(const QByteArray &ppdText,
                                             const QString &queueName = QString());
    static Result<PrinterCapabilities> readFile(const QFileInfo &file,
                                                const QString &queueName = QString());
    static QString fingerprint(const QByteArray &ppdText);
};

}
