#include "ActionIcons.h"

#include <QCoreApplication>
#include <QIconEngine>
#include <QPainter>
#include <QPointer>
#include <QPushButton>

namespace pp {

namespace {

QPixmap glyph(const QString &name)
{
    return QPixmap(QStringLiteral(":/menu-icons/%1.png").arg(name));
}

QPixmap tinted(QPixmap icon, const QColor &color)
{
    if (icon.isNull())
        return {};
    QPainter painter(&icon);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(icon.rect(), color);
    painter.end();
    return icon;
}

class ButtonIcon final : public QIconEngine
{
public:
    ButtonIcon(QPushButton *button, const QPixmap &glyph) : m_button(button), m_glyph(glyph) {}

    QIconEngine *clone() const override { return new ButtonIcon(m_button, m_glyph); }

    void paint(QPainter *painter, const QRect &rect, QIcon::Mode mode, QIcon::State) override
    {
        if (!m_button)
            return;
        const QPalette palette = m_button->palette();
        const bool disabled = mode == QIcon::Disabled || !m_button->isEnabled();
        const QColor color =
            palette.color(disabled ? QPalette::Disabled : QPalette::Active, QPalette::ButtonText);
        painter->drawPixmap(rect, tinted(m_glyph, color));
    }

    QPixmap pixmap(const QSize &size, QIcon::Mode mode, QIcon::State state) override
    {
        QPixmap result(size);
        result.fill(Qt::transparent);
        QPainter painter(&result);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        paint(&painter, result.rect(), mode, state);
        return result;
    }

private:
    QPointer<QPushButton> m_button;
    QPixmap m_glyph;
};

}

QIcon menuIcon(const QString &name, const QColor &color)
{
    const QPixmap image = tinted(glyph(name), color);
    QIcon icon(image);
    icon.addPixmap(image, QIcon::Active);
    icon.addPixmap(image, QIcon::Selected);
    return icon;
}

void setButtonIcon(QPushButton *button, const QString &name)
{
    const QPixmap image = glyph(name);
    if (button && !image.isNull()) {
        button->setIcon(QIcon(new ButtonIcon(button, image)));
        button->setIconSize(QSize(16, 16));
    }
}

QMessageBox::StandardButton askQuestion(QWidget *parent, const QString &title, const QString &text,
                                        QMessageBox::StandardButtons buttons,
                                        QMessageBox::StandardButton defaultButton)
{
    QMessageBox box(QMessageBox::NoIcon, title, text, buttons, parent);
    box.setAttribute(Qt::WA_WindowPropagation);
    box.setTextFormat(Qt::PlainText);
    if (defaultButton != QMessageBox::NoButton)
        box.setDefaultButton(defaultButton);
    if (auto *yes = box.button(QMessageBox::Yes))
        yes->setText(QCoreApplication::translate("Printypo", "&Yes"));
    if (auto *no = box.button(QMessageBox::No))
        no->setText(QCoreApplication::translate("Printypo", "&No"));
    if (auto *save = box.button(QMessageBox::Save))
        save->setText(QCoreApplication::translate("Printypo", "Save"));
    if (auto *discard = box.button(QMessageBox::Discard))
        discard->setText(QCoreApplication::translate("Printypo", "Close without saving"));
    if (auto *cancel = box.button(QMessageBox::Cancel))
        cancel->setText(QCoreApplication::translate("Printypo", "Cancel"));
    return static_cast<QMessageBox::StandardButton>(box.exec());
}

void showWarning(QWidget *parent, const QString &title, const QString &text)
{
    QMessageBox box(QMessageBox::NoIcon, title, text, QMessageBox::Ok, parent);
    box.setAttribute(Qt::WA_WindowPropagation);
    box.exec();
}

}
