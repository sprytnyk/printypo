#pragma once

#include "PrintBackend.h"
#include "Result.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

namespace pp {

enum class LookupAnswer { Printers, NoPrinters, Unavailable };

LookupAnswer classifyDestinationLookup(int count, int lastError);

#if defined(Q_OS_LINUX)
void clearCupsError();
#endif

class PrinterCatalog
{
public:
    static PrinterConnection checkUsbConnection(const QString &deviceUri,
                                                const QStringList &printerNames,
                                                const QString &devicesPath);

    static Result<PrinterCapabilities> fromPpdText(const QString &queueName, const QByteArray &ppd);
    static Result<PrinterCapabilities> fromPpdFile(const QString &queueName, const QString &path);
};

QJsonObject capabilitiesToJson(const PrinterCapabilities &capabilities);
PrinterCapabilities capabilitiesFromJson(const QJsonObject &object);

}
