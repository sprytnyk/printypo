#include "PagesPanel.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QListWidget>
#include <QPushButton>
#include <QScrollArea>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSizePolicy>

namespace pp {

namespace {

constexpr int kPageStripHeight = 40;

class PageActionsScrollArea : public QScrollArea
{
public:
    using QScrollArea::QScrollArea;

    QSize sizeHint() const override
    {
        QSize size = QScrollArea::sizeHint();
        // Measure the current buttons after the theme and translations are applied.
        if (widget())
            size.setWidth(widget()->sizeHint().width());
        return size;
    }
};

} // namespace

PagesPanel::PagesPanel(QWidget *parent) : QWidget(parent)
{
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("pageList"));
    m_list->setProperty("compactScrollBars", true);
    m_list->setFlow(QListView::LeftToRight);
    m_list->setWrapping(false);
    m_list->setFixedHeight(kPageStripHeight);
    m_list->setSelectionMode(QAbstractItemView::SingleSelection);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    m_list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    layout->addWidget(m_list, 1);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row >= 0 && onSelect)
            onSelect(row);
    });

    auto *actionsScroll = new PageActionsScrollArea(this);
    actionsScroll->setObjectName(QStringLiteral("pageActionsScroll"));
    actionsScroll->setProperty("compactScrollBars", true);
    actionsScroll->setFrameShape(QFrame::NoFrame);
    actionsScroll->setFixedHeight(kPageStripHeight);
    actionsScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    actionsScroll->setWidgetResizable(true);
    auto *actions = new QWidget;
    auto *actionsLayout = new QHBoxLayout(actions);
    actionsLayout->setContentsMargins(0, 0, 0, 0);
    actionsLayout->setSpacing(6);
    actionsScroll->setWidget(actions);
    actionsScroll->viewport()->setAutoFillBackground(false);
    actions->setAutoFillBackground(false);
    layout->addWidget(actionsScroll);

    const auto makeButton = [actions, actionsLayout](const QString &text) {
        auto *button = new QPushButton(text, actions);
        button->setMinimumHeight(28);
        // Keep the visible buttons in place as page actions appear or disappear.
        QSizePolicy policy = button->sizePolicy();
        policy.setRetainSizeWhenHidden(true);
        button->setSizePolicy(policy);
        actionsLayout->addWidget(button);
        return button;
    };
    auto *addButton = makeButton(QCoreApplication::translate("Printypo", "New page"));
    addButton->setToolTip(addButton->text());
    m_duplicate = makeButton(QCoreApplication::translate("Printypo", "Copy"));
    m_duplicate->setToolTip(QCoreApplication::translate("Printypo", "Copy the page"));
    m_remove = makeButton(QCoreApplication::translate("Printypo", "Delete"));
    m_left = makeButton(QStringLiteral("‹"));
    m_left->setToolTip(QCoreApplication::translate("Printypo", "Move the page earlier"));
    m_right = makeButton(QStringLiteral("›"));
    m_right->setToolTip(QCoreApplication::translate("Printypo", "Move the page later"));

    const auto bindButtonShortcut = [](QPushButton *button, const QKeySequence &key,
                                       const QString &description) {
        auto *shortcut = new QShortcut(key, button, button, &QPushButton::click);
        shortcut->setWhatsThis(description);
        shortcut->setAutoRepeat(false);
    };
    bindButtonShortcut(addButton, Qt::CTRL | Qt::Key_N, addButton->text());
    bindButtonShortcut(m_duplicate, Qt::CTRL | Qt::SHIFT | Qt::Key_C, m_duplicate->toolTip());
    bindButtonShortcut(m_remove, Qt::CTRL | Qt::Key_D,
                       QCoreApplication::translate("Printypo", "Delete page"));

    const auto bindPageNavigation = [this](int offset, const QKeySequence &key,
                                           const QString &description) {
        auto *shortcut = new QShortcut(key, m_list);
        shortcut->setWhatsThis(description);
        shortcut->setAutoRepeat(false);
        connect(shortcut, &QShortcut::activated, this, [this, offset] {
            const int row = m_list->currentRow() + offset;
            // The document finishes the current edit before updating the list selection.
            if (m_list->item(row) && onSelect)
                onSelect(row);
        });
    };
    bindPageNavigation(-1, Qt::CTRL | Qt::Key_Left,
                       QCoreApplication::translate("Printypo", "Previous page"));
    bindPageNavigation(1, Qt::CTRL | Qt::Key_Right,
                       QCoreApplication::translate("Printypo", "Next page"));

    connect(addButton, &QPushButton::clicked, this, [this] {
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
        auto *item = new QListWidgetItem(QString::number(i + 1));
        item->setTextAlignment(Qt::AlignCenter);
        item->setSizeHint(QSize(34, 30));
        item->setToolTip(
            QCoreApplication::translate("Printypo", "%1 · %n photo", nullptr, page.frames.size())
                .arg(page.paper.name));
        m_list->addItem(item);
    }
    const bool hasMultiplePages = pages.size() > 1;
    const bool hasPages = !pages.isEmpty();
    m_list->setVisible(hasPages);
    if (auto *item = m_list->item(current)) {
        m_list->setCurrentItem(item);
        m_list->scrollToItem(item);
    }
    m_duplicate->setVisible(hasPages);
    m_remove->setVisible(hasMultiplePages);
    m_left->setVisible(hasMultiplePages);
    m_right->setVisible(hasMultiplePages);
    m_remove->setEnabled(hasMultiplePages);
    m_duplicate->setEnabled(hasPages);
    m_left->setEnabled(current > 0);
    m_right->setEnabled(current >= 0 && current < pages.size() - 1);
}

} // namespace pp
