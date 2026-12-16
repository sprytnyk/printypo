#pragma once

#include "Document.h"

#include <QList>
#include <QWidget>

#include <functional>

class QAction;
class QListWidget;
class QPushButton;

namespace pp {

/// Page selector and actions for the current page.
class PagesPanel : public QWidget
{
public:
    explicit PagesPanel(QWidget *parent = nullptr);

    void setPages(const QList<Page> &pages, int current);

    std::function<void(int)> onSelect;
    std::function<void()> onAdd;
    std::function<void()> onDuplicate;
    std::function<void()> onRemove;
    std::function<void(int)> onMove;

private:
    QListWidget *m_list = nullptr;
    QPushButton *m_duplicate = nullptr;
    QPushButton *m_remove = nullptr;
    QPushButton *m_previous = nullptr;
    QPushButton *m_next = nullptr;
    QAction *m_moveEarlier = nullptr;
    QAction *m_moveLater = nullptr;
};

} // namespace pp
