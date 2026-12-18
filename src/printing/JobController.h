#pragma once

#include "Document.h"
#include "JobJournal.h"
#include "PageRenderer.h"
#include "PrintBackend.h"
#include "PrintTicket.h"
#include "Result.h"

#include <QMutex>
#include <QString>
#include <QUuid>

#include <atomic>
#include <memory>
#include <stop_token>

namespace pp {

struct JobConfig {
    QString workDir;
    QString journalPath;
};

struct JobResult {
    QUuid id;
    SubmitStatus status = SubmitStatus::Uncertain;
    QString message;
    QString pdfPath;
};

struct BorderlessPlacement {
    double scale = 1.0;
    QPointF offsetMm;
};

BorderlessPlacement borderlessPlacement(const QSizeF &sheetMm, const QSizeF &driverPageMm,
                                        const QPointF &originMm);
RenderOptions printRenderOptions(const PrintTicket &ticket);
QList<int> pagesOutsidePrintableArea(const DocumentSnapshot &document,
                                     const PaperGeometry &geometry);

class JobController
{
public:
    JobController(ImageStore &store, JobConfig config, PrintBackend *backend,
                  std::unique_ptr<JobJournal> journal = {});

    Result<JobResult> start(const DocumentSnapshot &document, const PrintTicket &ticket,
                            const std::stop_token &token = {});

    bool busy() const { return m_busy.load(std::memory_order_acquire); }
    QString lastManifestPath() const;
    QString lastPdfPath() const;

private:
    Result<void> writeManifest(const QString &path, const QUuid &id, const ExportArtifact &pdf,
                               const PrintTicket &ticket, const DocumentSnapshot &document) const;
    void clearArtifacts();

    ImageStore &m_store;
    JobConfig m_config;
    PrintBackend *m_backend;
    PageRenderer m_renderer;
    std::unique_ptr<JobJournal> m_journal;
    std::atomic<bool> m_busy{false};
    std::atomic<qint64> m_lastStartMsecs{0};
    mutable QMutex m_artifactMutex;
    QString m_lastManifest;
    QString m_lastPdf;
};

}
