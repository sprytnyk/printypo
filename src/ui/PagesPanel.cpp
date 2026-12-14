#include "PagesPanel.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPushButton>
#include <QSignalBlocker>

namespace pp {

PagesPanel::PagesPanel(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("pageList"));
    m_list->setFlow(QListView::LeftToRight);
    m_list->setWrapping(false);
    m_list->setFixedHeight(40);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    layout->addWidget(m_list, 1);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && onSelect)
            onSelect(row);
    });

    auto makeButton = [this, layout](const QString &text) {
        auto *button = new QPushButton(text, this);
        button->setMinimumHeight(28);
        layout->addWidget(button);
        return button;
    };
    m_add = makeButton(QCoreApplication::translate("Printypo", "New page"));
    m_add->setToolTip(QCoreApplication::translate("Printypo", "New page"));
    m_duplicate = makeButton(QCoreApplication::translate("Printypo", "Copy"));
    m_duplicate->setToolTip(QCoreApplication::translate("Printypo", "Copy the page"));
    m_remove = makeButton(QCoreApplication::translate("Printypo", "Delete"));
    m_left = makeButton(QStringLiteral("‹"));
    m_left->setToolTip(QCoreApplication::translate("Printypo", "Move the page earlier"));
    m_right = makeButton(QStringLiteral("›"));
    m_right->setToolTip(QCoreApplication::translate("Printypo", "Move the page later"));

    connect(m_add, &QPushButton::clicked, this, [this] {
        if (onAdd)
            onAdd();
    });
    connect(m_duplicate, &QPushButton::clicked, this, [this] {
        if (onDuplicate)
            onDuplicate();
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        if (onRemove)
            onRemove();
    });
    connect(m_left, &QPushButton::clicked, this, [this] {
        if (onMove)
            onMove(-1);
    });
    connect(m_right, &QPushButton::clicked, this, [this] {
        if (onMove)
            onMove(1);
    });
}

void PagesPanel::setPages(const QList<Page> &pages, int current)
{
    const QSignalBlocker blocker(m_list);
    m_list->clear();
    for (int i = 0; i < pages.size(); ++i) {
        const Page &page = pages.at(i);
        auto *item = new QListWidgetItem(QStringLiteral("%1").arg(i + 1));
        item->setTextAlignment(Qt::AlignCenter);
        item->setSizeHint(QSize(34, 30));
        item->setToolTip(
            QCoreApplication::translate("Printypo", "%1 · %n photo", nullptr, page.frames.size())
                .arg(page.paper.name));
        m_list->addItem(item);
    }
    // One page has no ordering or removal to offer, but it can still be
    // duplicated, so the copy button follows "has pages", not "has many".
    const bool many = pages.size() > 1;
    const bool hasPages = !pages.isEmpty();
    m_list->setVisible(many);
    if (auto *item = m_list->item(current)) {
        m_list->setCurrentItem(item);
        if (many)
            m_list->scrollToItem(item);
    }
    m_duplicate->setVisible(hasPages);
    m_remove->setVisible(many);
    m_left->setVisible(many);
    m_right->setVisible(many);
    m_remove->setEnabled(many);
    m_duplicate->setEnabled(hasPages);
    m_left->setEnabled(current > 0);
    m_right->setEnabled(current >= 0 && current < pages.size() - 1);
}

} // namespace pp
