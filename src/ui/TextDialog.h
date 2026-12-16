#pragma once

#include "Document.h"

#include <QDialog>

class QComboBox;
class QDoubleSpinBox;
class QFontComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

namespace pp {

class TextDialog : public QDialog
{
    Q_OBJECT

public:
    explicit TextDialog(const TextItem &item, bool editing = false, QWidget *parent = nullptr);

    TextItem item() const;

    bool textIsEmpty() const;

public slots:
    void accept() override;

private:
    void updatePreview();
    void updateFontHint();
    void chooseColor();
    void syncStyleButtons();

    TextItem m_item;
    QString m_requestedFamily;
    QPlainTextEdit *m_editor = nullptr;
    QFontComboBox *m_fontCombo = nullptr;
    QDoubleSpinBox *m_sizeSpin = nullptr;
    QToolButton *m_boldButton = nullptr;
    QToolButton *m_italicButton = nullptr;
    QToolButton *m_underlineButton = nullptr;
    QComboBox *m_alignCombo = nullptr;
    QComboBox *m_outlineCombo = nullptr;
    QPushButton *m_colorButton = nullptr;
    QDoubleSpinBox *m_spacingSpin = nullptr;
    QLabel *m_preview = nullptr;
    QLabel *m_fontHint = nullptr;
    QLabel *m_emptyHint = nullptr;
};

}
