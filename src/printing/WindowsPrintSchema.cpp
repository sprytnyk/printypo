#include "WindowsPrintSchema.h"

#include "PaperCatalog.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>

#include <algorithm>

namespace pp::win {

namespace {

const QString keywords =
    QStringLiteral("http://schemas.microsoft.com/windows/2003/08/printing/printschemakeywords");
const QString framework =
    QStringLiteral("http://schemas.microsoft.com/windows/2003/08/printing/printschemaframework");
const QString jobLayout = QStringLiteral("JobNUpAllDocumentsContiguously");

struct Option {
    QString name;
    QMap<QString, QString> properties;
};

struct Schema {
    QMap<QString, QList<Option>> features;
    int copies = 0;

    QString choice(const QString &feature) const { return features.value(feature).value(0).name; }

    QStringList names(const QString &feature) const
    {
        QStringList result;
        for (const auto &option : features.value(feature))
            result.append(option.name);
        return result;
    }

    QStringList outputSizes() const
    {
        QStringList sizes;
        for (auto it = features.cbegin(); it != features.cend(); ++it) {
            if (it.key().section('#', -1) == "PageOutputMediaSize") {
                for (const auto &option : it.value())
                    sizes.append(option.name.section('#', -1));
            }
        }
        return sizes;
    }
};

Schema parse(const QByteArray &xml, bool skipConstrained = false)
{
    QXmlStreamReader reader(xml);
    Schema schema;
    if (!reader.readNextStartElement() || reader.namespaceUri() != framework)
        return {};
    QMap<QString, QString> namespaces;
    for (const auto &ns : reader.namespaceDeclarations())
        namespaces.insert(ns.prefix().toString(), ns.namespaceUri().toString());
    const auto name = [&] {
        const QString key = reader.attributes().value("name").toString();
        const QString uri = namespaces.value(key.section(':', 0, 0));
        const QString local = key.section(':', 1);
        if (uri.isEmpty() || local.isEmpty())
            return QString();
        return uri == keywords ? local : uri + '#' + local;
    };
    while (reader.readNextStartElement()) {
        const QString feature = name();
        if (reader.name() == u"ParameterInit" && feature == "JobCopiesAllDocuments") {
            schema.copies = reader.readElementText(QXmlStreamReader::IncludeChildElements).toInt();
            continue;
        }
        if (reader.name() != u"Feature" || feature.isEmpty()) {
            reader.skipCurrentElement();
            continue;
        }
        while (reader.readNextStartElement()) {
            if (reader.name() != u"Option" || (feature != jobLayout && name().isEmpty())) {
                reader.skipCurrentElement();
                continue;
            }
            if (skipConstrained) {
                const QString constraint =
                    reader.attributes().value("constrained").toString().section(':', -1);
                if (!constraint.isEmpty() && constraint != "None") {
                    reader.skipCurrentElement();
                    continue;
                }
            }
            Option option{name(), {}};
            while (reader.readNextStartElement()) {
                const QString property = name().section('#', -1);
                const QString value =
                    reader.readElementText(QXmlStreamReader::IncludeChildElements);
                option.properties.insert(property, value.trimmed());
            }
            schema.features[feature].append(option);
        }
    }
    return reader.hasError() ? Schema{} : schema;
}

QMap<QString, QString> requestedFeatures(const PrintTicket &ticket)
{
    QMap<QString, QString> choices{
        {"PageMediaSize", ticket.driverPageSizeOption},
        {"PageMediaType", ticket.mediaTypeOption},
        {"PageOrientation", "Portrait"},
        {"PageOutputQuality", ticket.qualityOption},
        {"PageOutputColor", ticket.colorOption},
        {"PageBorderless", ticket.geometry.borderless ? "Borderless" : "None"},
        {"PageScaling", "None"},
    };
    if (!ticket.duplexOption.isEmpty())
        choices.insert("JobDuplexAllDocumentsContiguously", ticket.duplexOption);
    return choices;
}

QString ippMediaType(const QString &option)
{
    static const QString canon = "http://www.canon.com/ns/printschema/inkjet/v100#";
    static const QMap<QString, QString> types{
        {"Plain", "stationery"},
        {"Photographic", "photographic"},
        {"PhotographicGlossy", "photographic-glossy"},
        {"PhotographicMatte", "photographic-matte"},
        {"Envelope", "envelope"},
        {"Labels", "labels"},
        {"Transparency", "transparency"},
        {canon + "PhotoPaperPlusGlossy2", "com.canon-mtgr"},
        {canon + "GlossyPaperStandard", "com.canon-mtglossy"},
        {canon + "JapaneseInkjetPostcard", "com.canon-mtinkjet"},
        {canon + "JapaneseInkjetPostcardA", "com.canon-mtinkjeta"},
        {canon + "ContentsGlossy", "com.canon-mthagakiglossy"},
        {canon + "ContentsGlossyA", "com.canon-mthagakiglossya"},
        {canon + "JapanesePostcard", "com.canon-mthagaki"},
        {canon + "JapanesePostcardA", "com.canon-mthagakia"},
    };
    return types.value(option);
}

QByteArray ticketXml(QMap<QString, QString> features)
{
    QByteArray xml;
    QXmlStreamWriter writer(&xml);
    writer.writeStartDocument();
    writer.writeStartElement("psf:PrintTicket");
    writer.writeNamespace(framework, "psf");
    writer.writeNamespace(keywords, "psk");
    writer.writeNamespace("http://www.w3.org/2001/XMLSchema-instance", "xsi");
    writer.writeNamespace("http://www.w3.org/2001/XMLSchema", "xsd");
    writer.writeAttribute("version", "1");
    QMap<QString, QString> prefixes;
    for (QString &value : features) {
        const qsizetype separator = value.lastIndexOf('#');
        if (separator < 0) {
            value.prepend("psk:");
            continue;
        }
        const QString uri = value.left(separator);
        if (!prefixes.contains(uri)) {
            const QString prefix = "v" + QString::number(prefixes.size());
            writer.writeNamespace(uri, prefix);
            prefixes.insert(uri, prefix);
        }
        value = prefixes.value(uri) + ':' + value.mid(separator + 1);
    }
    for (auto it = features.cbegin(); it != features.cend(); ++it) {
        writer.writeStartElement("psf:Feature");
        writer.writeAttribute("name", "psk:" + it.key());
        writer.writeEmptyElement("psf:Option");
        writer.writeAttribute("name", it.value());
        writer.writeEndElement();
    }
    writer.writeStartElement("psf:ParameterInit");
    writer.writeAttribute("name", "psk:JobCopiesAllDocuments");
    writer.writeStartElement("psf:Value");
    writer.writeAttribute("xsi:type", "xsd:integer");
    writer.writeCharacters("1");
    writer.writeEndDocument();
    return xml;
}

Error unsupported(const QString &feature)
{
    if (feature == "PageOutputQuality")
        return error("quality-unsupported",
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support the selected print quality."));
    if (feature == "PageOutputColor")
        return error("color-unsupported",
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support the selected colour mode."));
    if (feature == "PageMediaType")
        return error("media-unsupported",
                     QCoreApplication::translate(
                         "Printypo", "This printer does not support the selected paper type."));
    if (feature == "PageBorderless")
        return error(
            "borderless-unsupported",
            QCoreApplication::translate(
                "Printypo", "The printer could not confirm borderless printing for this paper."));
    return error("windows-" + feature,
                 QCoreApplication::translate("Printypo", "The printer did not accept the job."));
}

}

PrinterCapabilities capabilities(const QByteArray &xml, const QList<QSizeF> &forms,
                                 const QueryCapabilities &query)
{
    const Schema schema = parse(xml);
    PrinterCapabilities printer;
    printer.customMediaRangesMm.emplace();
    printer.automaticMedia.emplace();
    printer.qualityOptions = schema.names("PageOutputQuality");
    printer.draftMediaTypes.emplace();
    printer.colorOptions = schema.names("PageOutputColor");
    printer.duplexOptions = schema.names("JobDuplexAllDocumentsContiguously");
    const bool borderless = schema.names("PageBorderless").contains("Borderless");
    QMap<QString, QStringList> borderlessTypes;
    for (const auto &option : schema.features.value("PageMediaType")) {
        const QString key = option.name.section('#', -1);
        const QString display = option.properties.value("DisplayName", key);
        const bool glossy = key.contains("Glossy", Qt::CaseInsensitive) || key == "Photographic";
        printer.mediaTypes.append({option.name, display, glossy, ippMediaType(option.name)});
        if (printer.qualityOptions.contains("Draft")) {
            const auto allowed =
                query ? parse(query(ticketXml({{"PageMediaType", option.name}})), true) : schema;
            if (allowed.names("PageOutputQuality").contains("Draft"))
                printer.draftMediaTypes->append(option.name);
        }
        if (key == "Plain")
            printer.automaticMedia->insert(PaperType::Plain, option.name);
        if (key == "PhotographicMatte" || key == "Matte")
            printer.automaticMedia->insert(PaperType::Matte, option.name);
        if (glossy && !printer.automaticMedia->contains(PaperType::Glossy))
            printer.automaticMedia->insert(PaperType::Glossy, option.name);
        if (!borderless || !query || option.properties.value("BorderlessPrinting") == "None")
            continue;
        const auto ticket =
            ticketXml({{"PageMediaType", option.name}, {"PageBorderless", "Borderless"}});
        const auto allowed = parse(query(ticket), true);
        if (!allowed.names("PageBorderless").contains("Borderless"))
            continue;
        for (const auto &size : allowed.names("PageMediaSize"))
            borderlessTypes[size].append(option.name);
    }
    const auto output = schema.outputSizes();
    for (const auto &option : schema.features.value("PageMediaSize")) {
        if (!output.isEmpty() && !output.contains(option.name.section('#', -1)))
            continue;
        const double width = option.properties.value("MediaSizeWidth").toDouble() / 1000;
        const double height = option.properties.value("MediaSizeHeight").toDouble() / 1000;
        if (width <= 0 || height <= 0 || width > height)
            continue;
        if (!forms.isEmpty() && std::none_of(forms.begin(), forms.end(), [&](QSizeF form) {
                return samePaperSize(width, height, form.width(), form.height());
            }))
            continue;
        PageSizeCapability page;
        page.option = option.name;
        page.displayName = option.properties.value("DisplayName");
        page.widthMm = width;
        page.heightMm = height;
        printer.pageSizes.append(page);
        if (borderlessTypes.contains(page.option)) {
            page.borderless = true;
            page.borderlessMediaTypes = borderlessTypes.value(page.option);
            printer.pageSizes.append(page);
        }
    }
    return printer;
}

QSizeF pwgSize(const QString &keyword)
{
    static const QRegularExpression dimensions(
        QStringLiteral(R"(_(\d+(?:\.\d+)?)x(\d+(?:\.\d+)?)(mm|in)$)"));
    const auto match = dimensions.match(keyword);
    if (!match.hasMatch())
        return {};
    const double scale = match.capturedView(3) == u"in" ? 25.4 : 1.0;
    return {match.captured(1).toDouble() * scale, match.captured(2).toDouble() * scale};
}

QList<LoadedPaper> trayPaper(const QMap<QString, QString> &values)
{
    QList<LoadedPaper> result;
    for (auto it = values.cbegin(); it != values.cend(); ++it) {
        if (!it.key().startsWith("\\Printer.Layout.InputBins.") || !it.key().endsWith(":MediaSize"))
            continue;
        const QString tray = it.key().section(':', 0, 0);
        if (values.value(tray + ":Installed") == "0" || values.value(tray + ":Level") == "0")
            continue;
        const QSizeF size = pwgSize(it.value());
        if (!size.isEmpty())
            result.append({size, values.value(tray + ":MediaType")});
    }
    return result;
}

Result<PrintTicket> select(const PrinterCapabilities &printer, const PrintSelection &selection)
{
    if (!selection.queueName.isEmpty() && selection.queueName != printer.queueName)
        return error("queue", QCoreApplication::translate("Printypo", "Choose a printer."));
    PrintSelection feed = selection;
    feed.landscape = false;
    auto ticket = PrinterAdapter::resolvePaper(printer, feed);
    if (!ticket)
        return ticket.error();
    if (ticket->mediaTypeOption.isEmpty())
        return unsupported("PageMediaType");
    ticket->ippMediaType = ippMediaType(ticket->mediaTypeOption);
    switch (ticket->quality) {
    case PrintQuality::Draft:
        if (!PrinterAdapter::supportsDraft(printer, selection.paper, ticket->mediaTypeOption))
            return unsupported("PageOutputQuality");
        ticket->qualityOption = "Draft";
        break;
    case PrintQuality::Normal:
        ticket->qualityOption = "Normal";
        break;
    case PrintQuality::Fine:
        ticket->qualityOption = "High";
        break;
    }
    if (!printer.qualityOptions.contains(ticket->qualityOption))
        return unsupported("PageOutputQuality");
    ticket->colorOption = selection.color ? "Color" : "Monochrome";
    if (!selection.color && printer.colorOptions.contains("Grayscale"))
        ticket->colorOption = "Grayscale";
    if (!printer.colorOptions.contains(ticket->colorOption))
        return unsupported("PageOutputColor");
    if (!printer.duplexOptions.isEmpty()) {
        if (!printer.duplexOptions.contains("OneSided"))
            return error("single-sided-unsupported",
                         QCoreApplication::translate(
                             "Printypo", "This printer does not support single-sided printing."));
        ticket->duplexOption = "OneSided";
    }
    return ticket;
}

QByteArray requestXml(const PrintTicket &ticket) { return ticketXml(requestedFeatures(ticket)); }

Result<void> checkSettings(const PrintTicket &ticket, const QByteArray &xml)
{
    const Schema schema = parse(xml);
    const auto features = requestedFeatures(ticket);
    for (auto it = features.cbegin(); it != features.cend(); ++it) {
        const QString actual = schema.choice(it.key());
        if (actual.isEmpty() && it.value() == "None")
            continue;
        if (actual != it.value())
            return unsupported(it.key());
    }
    for (const auto &option : schema.features.value(jobLayout)) {
        const QString layout = option.name.section('#', -1);
        if (!layout.isEmpty() && layout != "None" && layout != "PagesPerSheet_1")
            return unsupported("layout");
        if (option.properties.value("PagesPerSheet", "1").toInt() != 1)
            return unsupported("layout");
    }
    if (schema.copies != 1)
        return unsupported("copies");
    return {};
}

}
