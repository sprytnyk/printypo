#pragma once

#include <QIcon>
#include <QMessageBox>

class QPushButton;

namespace pp {

QIcon menuIcon(const QString &name, const QColor &color);
void setButtonIcon(QPushButton *button, const QString &name);
void showWarning(QWidget *parent, const QString &title, const QString &text);
QMessageBox::StandardButton
askQuestion(QWidget *parent, const QString &title, const QString &text,
            QMessageBox::StandardButtons buttons = QMessageBox::Yes | QMessageBox::No,
            QMessageBox::StandardButton defaultButton = QMessageBox::NoButton);

} // namespace pp
