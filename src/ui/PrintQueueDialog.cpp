#include "PrintQueueDialog.h"
#include "ActionIcons.h"

#include "CupsBackend.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrentRun>

namespace pp {

namespace {

QString stateLabel(QueuedPrintJob::State state)
{
    using State = QueuedPrintJob::State;
    switch (state) {
    case State::Waiting:
        return QCoreApplication::translate("PhotoPrint", "Waiting");
    case State::Held:
        return QCoreApplication::translate("PhotoPrint", "Held");
    case State::Printing:
        return QCoreApplication::translate("PhotoPrint", "Printing");
    case State::Stopped:
        return QCoreApplication::translate("PhotoPrint", "Stopped");
    case State::Other:
        return QCoreApplication::translate("PhotoPrint", "Unknown");
    }
    return {};
}

} // namespace

void showPrintQueue(const QString &queue, QWidget *parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(QCoreApplication::translate("PhotoPrint", "Print queue"));
    dialog.resize(500, 300);
    auto *layout = new QVBoxLayout(&dialog);
    auto *label = new QLabel(queue, &dialog);
    label->setTextFormat(Qt::PlainText);
    layout->addWidget(label);
    auto *jobs = new QListWidget(&dialog);
    jobs->setAccessibleName(QCoreApplication::translate("PhotoPrint", "Print queue"));
    layout->addWidget(jobs, 1);
    auto *status = new QLabel(QCoreApplication::translate("PhotoPrint", "Processing…"), &dialog);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    auto *cancel = buttons->addButton(QCoreApplication::translate("PhotoPrint", "Cancel print job"),
                                      QDialogButtonBox::ActionRole);
    cancel->setEnabled(false);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);

    QFutureWatcher<Result<QList<QueuedPrintJob>>> listWatcher;
    QFutureWatcher<Result<void>> cancelWatcher;
    auto refresh = [&] {
        if (!listWatcher.isRunning() && !cancelWatcher.isRunning()) {
            listWatcher.setFuture(
                QtConcurrent::run([queue] { return RealCupsBackend::activeJobs(queue); }));
        }
    };
    auto syncCancel = [&] {
        cancel->setEnabled(jobs->currentItem() && !cancelWatcher.isRunning());
    };
    QObject::connect(jobs, &QListWidget::itemSelectionChanged, &dialog, syncCancel);
    QObject::connect(&listWatcher, &QFutureWatcherBase::finished, &dialog, [&] {
        const auto result = listWatcher.result();
        const auto *previous = jobs->currentItem();
        const int selected = previous ? previous->data(Qt::UserRole).toInt() : -1;
        jobs->clear();
        if (!result) {
            status->setText(result.error().message);
        } else {
            for (const QueuedPrintJob &job : result.value()) {
                auto *row = new QListWidgetItem(
                    QStringLiteral("%1  %2 · %3").arg(job.id).arg(job.title, stateLabel(job.state)),
                    jobs);
                row->setData(Qt::UserRole, job.id);
                if (job.id == selected)
                    jobs->setCurrentItem(row);
            }
            status->setText(jobs->count() == 0
                                ? QCoreApplication::translate("PhotoPrint", "No active print jobs.")
                                : QString());
        }
        syncCancel();
    });
    QObject::connect(cancel, &QPushButton::clicked, &dialog, [&] {
        const auto *item = jobs->currentItem();
        if (!item || cancelWatcher.isRunning())
            return;
        const int id = item->data(Qt::UserRole).toInt();
        const auto answer =
            askQuestion(&dialog, dialog.windowTitle(),
                        QCoreApplication::translate("PhotoPrint", "Cancel print job %1?").arg(id));
        if (answer != QMessageBox::Yes)
            return;
        cancel->setEnabled(false);
        cancelWatcher.setFuture(
            QtConcurrent::run([queue, id] { return RealCupsBackend::cancelJob(queue, id); }));
    });
    QObject::connect(&cancelWatcher, &QFutureWatcherBase::finished, &dialog, [&] {
        const auto result = cancelWatcher.result();
        if (!result)
            showWarning(&dialog, dialog.windowTitle(), result.error().message);
        refresh();
    });
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &dialog, refresh);
    timer.start(2500);
    refresh();
    dialog.exec();
}

} // namespace pp
