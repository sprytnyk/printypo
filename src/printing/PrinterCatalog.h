#pragma once

#include "PrintTicket.h"
#include "Result.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <stop_token>

namespace pp {

enum class LookupAnswer { Printers, NoPrinters, Unavailable };

enum class PrinterConnection { Connected, MatchingUsbPrinter, NotDetected, Unknown };

LookupAnswer classifyDestinationLookup(int count, int lastError);

void clearCupsError();

class PrinterCatalog
{
public:
    Result<QList<PrinterCapabilities>> refresh(const std::stop_token &token = {}) const;

    static PrinterConnection checkConnection(const QString &queue);
    static QList<QSizeF> readyPaperSizes(const PrinterCapabilities &printer);
    static PrinterConnection checkUsbConnection(const QString &deviceUri,
                                                const QStringList &printerNames,
                                                const QString &devicesPath);

    static Result<PrinterCapabilities> fromPpdText(const QString &queueName, const QByteArray &ppd);
    static Result<PrinterCapabilities> fromPpdFile(const QString &queueName, const QString &path);
};

QJsonObject capabilitiesToJson(const PrinterCapabilities &capabilities);
PrinterCapabilities capabilitiesFromJson(const QJsonObject &object);

}
