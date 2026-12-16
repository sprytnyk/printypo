#include "ShortcutsDialog.h"

#include <QAction>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QIcon>
#include <QKeySequence>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QStyleOptionViewItem>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace pp {

namespace {

constexpr int kShortcutTextInset = 12;

class ShortcutRowDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    void paint(QPainter *painter, const QStyleOptionViewItem &option,
               const QModelIndex &index) const override
    {
        QStyleOptionViewItem row = option;
        row.rect.adjust(kShortcutTextInset, 0, -kShortcutTextInset, 0);
        row.state &= ~(QStyle::State_HasFocus | QStyle::State_MouseOver | QStyle::State_Selected);
        QStyledItemDelegate::paint(painter, row, index);
    }

    QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        return QStyledItemDelegate::sizeHint(option, index) + QSize(2 * kShortcutTextInset, 0);
    }
};

struct ShortcutRow {
    QString action;
    QString keys;
    QIcon icon;
};

QString keyText(const QList<QKeySequence> &sequences)
{
    QStringList keys;
    for (const QKeySequence &sequence : sequences) {
        if (!sequence.isEmpty())
            keys.append(sequence.toString(QKeySequence::NativeText));
    }
    return keys.join(QStringLiteral(", "));
}

QString standardKeys(QKeySequence::StandardKey key)
{
    return keyText(QKeySequence::keyBindings(key));
}

QList<ShortcutRow> boundShortcuts(const QObject &owner,
                                  Qt::FindChildOptions options = Qt::FindChildrenRecursively)
{
    QList<ShortcutRow> rows;
    for (const QShortcut *shortcut : owner.findChildren<QShortcut *>(QString(), options)) {
        const QString label = shortcut->whatsThis();
        if (!label.isEmpty())
            rows.append({label, keyText(shortcut->keys()), {}});
    }
    return rows;
}

void addSection(QTreeWidget &tree, const QString &title, const QList<ShortcutRow> &rows)
{
    if (rows.isEmpty())
        return;
    auto *heading = new QTreeWidgetItem(&tree, QStringList{title});
    QFont font = tree.font();
    font.setBold(true);
    heading->setFont(0, font);
    heading->setSizeHint(0, QSize(0, tree.fontMetrics().height() + 18));
    heading->setTextAlignment(0, Qt::AlignLeading | Qt::AlignBottom);
    heading->setFirstColumnSpanned(true);
    for (const ShortcutRow &row : rows) {
        auto *item = new QTreeWidgetItem(&tree, QStringList{row.action, row.keys});
        item->setIcon(0, row.icon);
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        item->setToolTip(0, row.action);
    }
}

QString actionLabel(const QAction &action)
{
    QString label = action.text().section(QLatin1Char('\t'), 0, 0);
    return label.remove(QLatin1Char('&'));
}

void addMenuSections(QTreeWidget &tree, const QMenuBar &menuBar)
{
    for (const QAction *menuAction : menuBar.actions()) {
        const QMenu *menu = menuAction->menu();
        if (!menu)
            continue;

        QList<ShortcutRow> rows;
        for (const QAction *action : menu->actions()) {
            const QString keys = keyText(action->shortcuts());
            if (action->isVisible() && !keys.isEmpty())
                rows.append({actionLabel(*action), keys, action->icon()});
        }
        addSection(tree, actionLabel(*menuAction), rows);
    }
}

} // namespace

void showShortcutsDialog(QMainWindow &window, const QWidget &pages, const QWidget &canvas,
                         const QWidget &printButton)
{
    QDialog dialog(&window);
    dialog.setAttribute(Qt::WA_WindowPropagation);
    dialog.setObjectName(QStringLiteral("keyboardShortcutsDialog"));
    dialog.setWindowTitle(QCoreApplication::translate("Printypo", "Keyboard shortcuts"));

    auto *layout = new QVBoxLayout(&dialog);
    layout->setContentsMargins(20, 20, 20, 16);
    layout->setSpacing(14);
    // Set the scrollbar property before the layout gives the tree a parent and a stylesheet.
    auto *tree = new QTreeWidget;
    tree->setObjectName(QStringLiteral("keyboardShortcutsList"));
    tree->setProperty("compactScrollBars", true);
    layout->addWidget(tree);
    tree->setColumnCount(2);
    tree->setHeaderLabels({QCoreApplication::translate("Printypo", "Action"),
                           QCoreApplication::translate("Printypo", "Shortcut")});
    tree->headerItem()->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    tree->setRootIsDecorated(false);
    tree->setSelectionMode(QAbstractItemView::NoSelection);
    tree->setFocusPolicy(Qt::NoFocus);
    tree->verticalScrollBar()->setFocusPolicy(Qt::TabFocus);
    tree->setIconSize(QSize(16, 16));
    tree->setItemDelegate(new ShortcutRowDelegate(tree));
    QHeaderView *header = tree->header();
    header->setStretchLastSection(false);
    addMenuSections(*tree, *window.menuBar());

    QList<ShortcutRow> printRows = boundShortcuts(window, Qt::FindDirectChildrenOnly);
    printRows.append(boundShortcuts(printButton));
    addSection(*tree, QCoreApplication::translate("Printypo", "Print"), printRows);
    addSection(*tree, QCoreApplication::translate("Printypo", "Page"), boundShortcuts(pages));

    const QString arrows = keyText({Qt::Key_Left, Qt::Key_Right, Qt::Key_Up, Qt::Key_Down});
    const QString shiftArrows = keyText({Qt::SHIFT | Qt::Key_Left, Qt::SHIFT | Qt::Key_Right,
                                         Qt::SHIFT | Qt::Key_Up, Qt::SHIFT | Qt::Key_Down});
    const QString enter = keyText({Qt::Key_Return, Qt::Key_Enter});
    const QString selectAll = standardKeys(QKeySequence::SelectAll);
    const QString space = keyText({Qt::Key_Space});
    const QString panKeys = QCoreApplication::translate("Printypo", "%1 + arrow keys").arg(space);
    const QString panDrag = QCoreApplication::translate("Printypo", "%1 + drag").arg(space);
    QList<ShortcutRow> canvasRows = boundShortcuts(canvas);
    canvasRows.append({
        {QCoreApplication::translate("Printypo", "Move the zoomed page"),
         panKeys + QStringLiteral(", ") + panDrag,
         {}},
        {QCoreApplication::translate("Printypo", "Select all"), selectAll, {}},
        {QCoreApplication::translate("Printypo", "Copy"), standardKeys(QKeySequence::Copy), {}},
        {QCoreApplication::translate("Printypo", "Paste"), standardKeys(QKeySequence::Paste), {}},
        {QCoreApplication::translate("Printypo", "Remove selected element"),
         keyText({Qt::Key_Delete, Qt::Key_Backspace}),
         {}},
        {QCoreApplication::translate("Printypo", "Move photo or text"), arrows, {}},
        {QCoreApplication::translate("Printypo", "Move photo or text by 0.1 mm"), shiftArrows, {}},
        {QCoreApplication::translate("Printypo", "Clear selection or exit crop"),
         keyText({Qt::Key_Escape}),
         {}},
        {QCoreApplication::translate("Printypo", "Edit selected text or exit crop"), enter, {}},
    });
    addSection(*tree, QCoreApplication::translate("Printypo", "Canvas"), canvasRows);
    addSection(
        *tree, QCoreApplication::translate("Printypo", "Photos"),
        {{QCoreApplication::translate("Printypo", "Select all"), selectAll, {}},
         {QCoreApplication::translate("Printypo", "Add selected photos to the page"), enter, {}},
         {QCoreApplication::translate("Printypo", "Delete"),
          standardKeys(QKeySequence::Delete),
          {}}});
    addSection(*tree, QCoreApplication::translate("Printypo", "Templates"),
               {{QCoreApplication::translate("Printypo", "Change photo count"), arrows, {}}});

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    buttons->button(QDialogButtonBox::Close)->setFocus();

    tree->ensurePolished();
    tree->resizeColumnToContents(0);
    tree->resizeColumnToContents(1);
    const QMargins margins = layout->contentsMargins();
    const int columnWidth = tree->columnWidth(0) + tree->columnWidth(1);
    const int scrollbarWidth = tree->verticalScrollBar()->sizeHint().width();
    const int preferredWidth =
        columnWidth + scrollbarWidth + 2 * tree->frameWidth() + margins.left() + margins.right();
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    dialog.resize(std::clamp(preferredWidth, 540, 680), 680);
    dialog.exec();
}

} // namespace pp
