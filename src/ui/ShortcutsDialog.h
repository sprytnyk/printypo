#pragma once

class QMainWindow;
class QWidget;

namespace pp {

void showShortcutsDialog(QMainWindow &window, const QWidget &pages, const QWidget &canvas,
                         const QWidget &printButton);

} // namespace pp
