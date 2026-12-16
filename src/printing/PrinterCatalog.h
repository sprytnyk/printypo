#pragma once

#include "PrintTicket.h"
#include "Result.h"

#include <QJsonObject>
#include <QList>
#include <QString>
#include <QStringList>

#include <stop_token>

namespace pp {

/// CUPS can return zero destinations when the scheduler is empty or unreachable.
enum class LookupAnswer {
    Printers,   ///< the returned list is usable
    NoPrinters, ///< a reachable scheduler with nothing configured
    Unavailable ///< the lookup itself failed
};

enum class PrinterConnection { Connected, MatchingUsbPrinter, NotDetected, Unknown };

/// Takes the count from cupsGetDests() and the status from cupsLastError()
/// immediately after the lookup. Tests can pass both without a scheduler.
LookupAnswer classifyDestinationLookup(int count, int lastError);

/// Clears the error left by an earlier CUPS call if libcups exports its setter.
void clearCupsError();

class PrinterCatalog
{
public:
    /// Read-only discovery through the local CUPS scheduler. Never changes
    /// system configuration and never prints.
    Result<QList<PrinterCapabilities>> refresh(const std::stop_token &token = {}) const;

    /// Checks for the selected queue's USB printer.
    static PrinterConnection checkConnection(const QString &queue);
    static PrinterConnection checkUsbConnection(const QString &deviceUri,
                                                const QStringList &printerNames,
                                                const QString &devicesPath);

    /// Parse a PPD that was captured earlier (tests, offline reference).
    static Result<PrinterCapabilities> fromPpdText(const QString &queueName, const QByteArray &ppd);
    static Result<PrinterCapabilities> fromPpdFile(const QString &queueName, const QString &path);
};

QJsonObject capabilitiesToJson(const PrinterCapabilities &capabilities);
PrinterCapabilities capabilitiesFromJson(const QJsonObject &object);

} // namespace pp
