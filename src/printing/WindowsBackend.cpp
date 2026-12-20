#include "WindowsBackend.h"

#include "PageRenderer.h"
#include "WindowsIpp.h"
#include "WindowsPrintSchema.h"

#include <QCoreApplication>
#include <QFile>
#include <QScopeGuard>
#include <QUuid>

#include <bidispl.h>
#include <objidl.h>
#include <prntvpt.h>
#include <winspool.h>

#include <algorithm>
#include <vector>

namespace pp::win {

namespace {

Error unavailable()
{
    return error("printer-unavailable",
                 QCoreApplication::translate("Printypo", "Printer unavailable."));
}

struct Printer {
    HANDLE handle = nullptr;
    HPTPROVIDER provider = nullptr;
    QByteArray buffer;
    PRINTER_INFO_2W *info = nullptr;
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);

    explicit Printer(const QString &queue)
    {
        auto name = queue.toStdWString();
        if (name.empty() || !OpenPrinterW(name.data(), &handle, nullptr))
            return;
        DWORD bytes = 0;
        GetPrinterW(handle, 2, nullptr, 0, &bytes);
        if (!bytes)
            return;
        buffer.resize(bytes);
        if (!GetPrinterW(handle, 2, reinterpret_cast<BYTE *>(buffer.data()), bytes, &bytes))
            return;
        info = reinterpret_cast<PRINTER_INFO_2W *>(buffer.data());
    }

    Printer(const Printer &) = delete;
    Printer &operator=(const Printer &) = delete;

    ~Printer()
    {
        if (provider)
            PTCloseProvider(provider);
        if (handle)
            ClosePrinter(handle);
        if (SUCCEEDED(com))
            CoUninitialize();
    }

    bool openProvider()
    {
        return info && SUCCEEDED(PTOpenProvider(info->pPrinterName, 1, &provider));
    }

    bool online() const
    {
        return info &&
               !(info->Status & (PRINTER_STATUS_OFFLINE | PRINTER_STATUS_PENDING_DELETION)) &&
               !(info->Attributes & PRINTER_ATTRIBUTE_WORK_OFFLINE);
    }

    QList<QSizeF> forms() const
    {
        const auto query = [&](POINT *sizes) {
            return DeviceCapabilitiesW(info->pPrinterName, info->pPortName, DC_PAPERSIZE,
                                       reinterpret_cast<wchar_t *>(sizes), nullptr);
        };
        const int count = query(nullptr);
        if (count <= 0)
            return {};
        std::vector<POINT> sizes(count);
        if (query(sizes.data()) != count)
            return {};
        QList<QSizeF> result;
        for (const auto &size : sizes)
            result.append(QSizeF(size.x / 10.0, size.y / 10.0));
        return result;
    }
};

QList<LoadedPaper> readTrays(const wchar_t *queue)
{
    const QUuid providerClass("2a614240-a4c5-4c33-bd87-1bc709331639");
    const QUuid providerId("d580dc0e-de39-4649-baa8-bf0b85a03a97");
    const QUuid requestClass("b9162a23-45f9-47cc-80f5-fe0fe9b9e1a2");
    const QUuid requestId("8f348bd7-4b47-4755-8a9d-0f422df3dc89");
    IBidiSpl *provider = nullptr;
    if (FAILED(CoCreateInstance(providerClass, nullptr, CLSCTX_INPROC_SERVER, providerId,
                                reinterpret_cast<void **>(&provider))))
        return {};
    const auto releaseProvider = qScopeGuard([&] { provider->Release(); });
    if (provider->BindDevice(queue, BIDI_ACCESS_USER) != S_OK)
        return {};
    const auto unbind = qScopeGuard([&] { provider->UnbindDevice(); });
    IBidiRequest *request = nullptr;
    if (FAILED(CoCreateInstance(requestClass, nullptr, CLSCTX_INPROC_SERVER, requestId,
                                reinterpret_cast<void **>(&request))))
        return {};
    const auto releaseRequest = qScopeGuard([&] { request->Release(); });
    HRESULT result = E_FAIL;
    DWORD count = 0;
    if (request->SetSchema(L"\\Printer.Layout.InputBins") != S_OK ||
        provider->SendRecv(BIDI_ACTION_GET_ALL, request) != S_OK ||
        request->GetResult(&result) != S_OK || result != S_OK ||
        request->GetEnumCount(&count) != S_OK)
        return {};

    QMap<QString, QString> values;
    for (DWORD i = 0; i < count; ++i) {
        LPWSTR name = nullptr;
        DWORD type = 0;
        BYTE *data = nullptr;
        ULONG size = 0;
        const auto freeData = qScopeGuard([&] {
            CoTaskMemFree(name);
            CoTaskMemFree(data);
        });
        if (request->GetOutputData(i, &name, &type, &data, &size) != S_OK || !name || !data)
            continue;
        const QString key = QString::fromWCharArray(name);
        if (type == BIDI_STRING || type == BIDI_ENUM || type == BIDI_TEXT) {
            const auto *text = reinterpret_cast<const wchar_t *>(data);
            const auto end = std::find(text, text + size / sizeof(wchar_t), L'\0');
            values.insert(key, QString::fromWCharArray(text, end - text));
        } else if ((type == BIDI_BOOL || type == BIDI_INT) && size == sizeof(int)) {
            values.insert(key, QString::number(*reinterpret_cast<const int *>(data)));
        }
    }
    return trayPaper(values);
}

class Stream
{
public:
    IStream *stream = nullptr;

    Stream() { CreateStreamOnHGlobal(nullptr, TRUE, &stream); }
    Stream(const Stream &) = delete;
    Stream &operator=(const Stream &) = delete;
    ~Stream()
    {
        if (stream)
            stream->Release();
    }

    bool rewind() const { return stream && SUCCEEDED(stream->Seek({}, STREAM_SEEK_SET, nullptr)); }

    bool write(const QByteArray &data)
    {
        return stream && SUCCEEDED(stream->Write(data.constData(), ULONG(data.size()), nullptr)) &&
               rewind();
    }

    QByteArray bytes() const
    {
        STATSTG stat{};
        if (!rewind() || FAILED(stream->Stat(&stat, STATFLAG_NONAME)) || stat.cbSize.HighPart)
            return {};
        QByteArray data(stat.cbSize.LowPart, Qt::Uninitialized);
        if (stream->Read(data.data(), stat.cbSize.LowPart, nullptr) != S_OK || !rewind())
            return {};
        return data;
    }
};

}

Result<PrinterCapabilities> inspectPrinter(const QString &queue)
{
    Printer printer(queue);
    Stream output;
    if (!printer.openProvider() || !output.stream ||
        FAILED(PTGetPrintCapabilities(printer.provider, nullptr, output.stream, nullptr)))
        return unavailable();
    const auto query = [&](const QByteArray &ticket) {
        Stream input;
        Stream response;
        if (!input.write(ticket) || !response.stream ||
            FAILED(
                PTGetPrintCapabilities(printer.provider, input.stream, response.stream, nullptr)))
            return QByteArray();
        return response.bytes();
    };
    auto result = capabilities(output.bytes(), printer.forms(), query);
    if (result.pageSizes.isEmpty() || result.mediaTypes.isEmpty() ||
        result.qualityOptions.isEmpty() || result.colorOptions.isEmpty())
        return unavailable();
    result.queueName = queue;
    result.displayName = queue;
    result.driverIdentity = QString::fromWCharArray(printer.info->pDriverName);
    result.online = printer.online();
    return result;
}

namespace {

Result<QByteArray> validatedMode(Printer &printer, const PrintTicket &ticket)
{
    if (!printer.online() || !printer.openProvider() ||
        ticket.driverIdentity != QString::fromWCharArray(printer.info->pDriverName))
        return unavailable();

    const auto properties = [&](DEVMODEW *out, DEVMODEW *in, DWORD flags) {
        return DocumentPropertiesW(nullptr, printer.handle, printer.info->pPrinterName, out, in,
                                   flags);
    };
    const LONG length = properties(nullptr, nullptr, 0);
    if (length < LONG(sizeof(DEVMODEW)))
        return unavailable();
    QByteArray data(length, Qt::Uninitialized);
    auto *mode = reinterpret_cast<DEVMODEW *>(data.data());
    Stream base;
    Stream delta;
    Stream merged;
    if (properties(mode, nullptr, DM_OUT_BUFFER) != IDOK || !base.stream || !merged.stream ||
        FAILED(PTConvertDevModeToPrintTicket(printer.provider, mode->dmSize + mode->dmDriverExtra,
                                             mode, kPTJobScope, base.stream)) ||
        !base.rewind() || !delta.write(requestXml(ticket)) ||
        FAILED(PTMergeAndValidatePrintTicket(printer.provider, base.stream, delta.stream,
                                             kPTJobScope, merged.stream, nullptr)))
        return error("windows-merge", unavailable().message);
    const auto checked = checkSettings(ticket, merged.bytes());
    if (!checked)
        return checked.error();

    ULONG bytes = 0;
    DEVMODEW *converted = nullptr;
    if (FAILED(PTConvertPrintTicketToDevMode(printer.provider, merged.stream, kUserDefaultDevmode,
                                             kPTJobScope, &bytes, &converted, nullptr)))
        return error("windows-convert", unavailable().message);
    const auto release = qScopeGuard([&] { PTReleaseMemory(converted); });
    Stream effective;
    if (!effective.stream || properties(mode, converted, DM_IN_BUFFER | DM_OUT_BUFFER) != IDOK ||
        FAILED(PTConvertDevModeToPrintTicket(printer.provider, mode->dmSize + mode->dmDriverExtra,
                                             mode, kPTJobScope, effective.stream)))
        return error("windows-devmode", unavailable().message);
    const auto result = checkSettings(ticket, effective.bytes());
    if (!result)
        return result.error();
    if (((mode->dmFields & DM_COPIES) && mode->dmCopies != 1) ||
        ((mode->dmFields & DM_SCALE) && mode->dmScale != 100) ||
        ((mode->dmFields & DM_DUPLEX) && mode->dmDuplex != DMDUP_SIMPLEX))
        return error("windows-layout", unavailable().message);
    return data;
}

struct Device {
    HDC dc = nullptr;
    int dpiX = 0;
    int dpiY = 0;
    int x = 0;
    int y = 0;
    QRectF printable;

    Device() = default;
    Device(const Device &) = delete;
    Device &operator=(const Device &) = delete;
    ~Device()
    {
        if (dc)
            DeleteDC(dc);
    }

    Result<void> open(const PrintTicket &ticket)
    {
        Printer printer(ticket.queueName);
        const auto mode = validatedMode(printer, ticket);
        if (!mode)
            return mode.error();
        dc = CreateDCW(L"WINSPOOL", printer.info->pPrinterName, nullptr,
                       reinterpret_cast<const DEVMODEW *>(mode->constData()));
        if (!dc)
            return unavailable();
        dpiX = GetDeviceCaps(dc, LOGPIXELSX);
        dpiY = GetDeviceCaps(dc, LOGPIXELSY);
        if (dpiX <= 0 || dpiY <= 0)
            return unavailable();
        x = GetDeviceCaps(dc, PHYSICALOFFSETX);
        y = GetDeviceCaps(dc, PHYSICALOFFSETY);
        printable =
            QRectF(x * 25.4 / dpiX, y * 25.4 / dpiY, GetDeviceCaps(dc, HORZRES) * 25.4 / dpiX,
                   GetDeviceCaps(dc, VERTRES) * 25.4 / dpiY);
        const QSizeF size = ticket.geometry.driverPageSizeMm();
        if (!printable.isValid() ||
            std::abs(GetDeviceCaps(dc, PHYSICALWIDTH) * 25.4 / dpiX - size.width()) > 0.45 ||
            std::abs(GetDeviceCaps(dc, PHYSICALHEIGHT) * 25.4 / dpiY - size.height()) > 0.45)
            return error("windows-paper",
                         QCoreApplication::translate(
                             "Printypo", "We cannot print on this paper. Choose another paper."));
        if (ticket.geometry.borderless &&
            !printable.adjusted(-0.1, -0.1, 0.1, 0.1).contains(QRectF(QPointF(), size)))
            return error("borderless-unsupported",
                         QCoreApplication::translate(
                             "Printypo",
                             "The printer could not confirm borderless printing for this paper."));
        return {};
    }
};

}

bool drawPage(HDC dc, const QImage &page, const QRectF &placementMm, QSize dpi, QPoint offset)
{
    const double x = dpi.width() / 25.4;
    const double y = dpi.height() / 25.4;
    const QRect target(qRound(placementMm.left() * x) - offset.x(),
                       qRound(placementMm.top() * y) - offset.y(), qRound(placementMm.width() * x),
                       qRound(placementMm.height() * y));
    BITMAPINFO bitmap{};
    bitmap.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmap.bmiHeader.biWidth = page.width();
    bitmap.bmiHeader.biHeight = -page.height();
    bitmap.bmiHeader.biPlanes = 1;
    bitmap.bmiHeader.biBitCount = 32;
    bitmap.bmiHeader.biCompression = BI_RGB;
    return StretchDIBits(dc, target.x(), target.y(), target.width(), target.height(), 0, 0,
                         page.width(), page.height(), page.constBits(), &bitmap, DIB_RGB_COLORS,
                         SRCCOPY) > 0;
}

class WindowsBackend final : public PrintBackend
{
public:
    Result<QList<PrinterCapabilities>> refresh(const std::stop_token &token) const override
    {
        const DWORD flags = PRINTER_ENUM_LOCAL | PRINTER_ENUM_CONNECTIONS;
        DWORD bytes = 0;
        DWORD count = 0;
        EnumPrintersW(flags, nullptr, 4, nullptr, 0, &bytes, &count);
        QByteArray buffer(bytes, Qt::Uninitialized);
        if (!EnumPrintersW(flags, nullptr, 4, reinterpret_cast<BYTE *>(buffer.data()), bytes,
                           &bytes, &count))
            return unavailable();
        const auto *queues = reinterpret_cast<const PRINTER_INFO_4W *>(buffer.constData());
        QList<PrinterCapabilities> printers;
        for (DWORD i = 0; i < count; ++i) {
            if (token.stop_requested())
                return error("cancelled", QCoreApplication::translate(
                                              "Printypo", "The operation was cancelled."));
            const auto printer = inspectPrinter(QString::fromWCharArray(queues[i].pPrinterName));
            if (printer)
                printers.append(printer.value());
        }
        return printers;
    }

    PrinterConnection checkConnection(const PrinterCapabilities &printer) const override
    {
        Printer device(printer.queueName);
        return device.online() ? PrinterConnection::Unknown : PrinterConnection::NotDetected;
    }

    QList<LoadedPaper> loadedPaper(const PrinterCapabilities &printer) const override
    {
        Printer device(printer.queueName);
        if (!device.online())
            return {};
        const auto trays = readTrays(device.info->pPrinterName);
        if (!trays.isEmpty())
            return trays;
        const auto endpoint = ippEndpoint(QString::fromWCharArray(device.info->pPortName),
                                          QString::fromWCharArray(device.info->pLocation));
        return queryIppPaper(endpoint, printer.driverIdentity);
    }

    Result<PrintTicket> resolve(const PrinterCapabilities &printer,
                                const PrintSelection &selection) const override
    {
        auto ticket = win::select(printer, selection);
        if (!ticket)
            return ticket.error();
        Device device;
        const auto opened = device.open(ticket.value());
        if (!opened)
            return opened.error();
        ticket->geometry.imageableMm = device.printable;
        ticket->geometry.imageableKnown = true;
        ticket->printResolutionDpi = std::min(device.dpiX, device.dpiY);
        ticket->valid = true;
        return ticket;
    }

    SubmitOutcome submit(const QString &queue, const ExportArtifact &artifact,
                         const PrintTicket &ticket) override
    {
        QFile file(artifact.path);
        if (!ticket.valid || queue != ticket.queueName || artifact.rasters.isEmpty() ||
            artifact.rasters.size() != artifact.pageCount || !file.open(QIODevice::ReadOnly))
            return {SubmitStatus::Rejected, -1, "windows-spool", {}};
        Device device;
        const auto opened = device.open(ticket);
        if (!opened)
            return {SubmitStatus::Rejected, -1, opened.error().code, opened.error().message};
        if (device.printable != ticket.geometry.imageableMm)
            return {SubmitStatus::Rejected, -1, "windows-margins-changed", {}};
        DOCINFOW doc{};
        doc.cbSize = sizeof(doc);
        doc.lpszDocName = L"Printypo";
        const int id = StartDocW(device.dc, &doc);
        if (id <= 0)
            return {SubmitStatus::Rejected, -1, "StartDoc", {}};
        for (int copy = 0; copy < ticket.copies; ++copy) {
            for (const auto &raster : artifact.rasters) {
                const QImage page = raster.read(file);
                if (page.isNull() || StartPage(device.dc) <= 0 ||
                    !drawPage(device.dc, page, raster.placementMm, {device.dpiX, device.dpiY},
                              {device.x, device.y}) ||
                    EndPage(device.dc) <= 0) {
                    AbortDoc(device.dc);
                    return {SubmitStatus::Uncertain, id, "windows-page", {}};
                }
            }
        }
        if (EndDoc(device.dc) <= 0)
            return {SubmitStatus::Uncertain, id, "EndDoc", {}};
        return {SubmitStatus::KnownJob, id, {}, {}};
    }
};

}

namespace pp {

std::shared_ptr<PrintBackend> createPrintBackend()
{
    return std::make_shared<win::WindowsBackend>();
}

}
