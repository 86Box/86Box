/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Combo box with elided text in its closed state.
 */
#include "qt_elidingcombobox.hpp"

#include <QAbstractItemView>
#include <QLineEdit>
#include <QScrollBar>
#include <QStyleOptionComboBox>
#include <QStyleOptionFrame>
#include <QStylePainter>

namespace {
class ElidingLineEdit : public QLineEdit {
public:
    using QLineEdit::QLineEdit;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        if (hasFocus() || text().isEmpty() || echoMode() != QLineEdit::Normal) {
            QLineEdit::paintEvent(event);
            return;
        }

        QStylePainter     painter(this);
        QStyleOptionFrame option;
        initStyleOption(&option);
        painter.drawPrimitive(QStyle::PE_PanelLineEdit, option);

        QRect rect = style()->subElementRect(QStyle::SE_LineEditContents, &option, this);
        const QMargins margins = textMargins();
        rect.adjust(margins.left() + 2, margins.top(), -margins.right() - 2, -margins.bottom());
        if (isClearButtonEnabled()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
            const int width = style()->pixelMetric(QStyle::PM_LineEditIconSize, nullptr, this) +
                              style()->pixelMetric(QStyle::PM_LineEditIconMargin, nullptr, this) + 6;
#else
            const int iconSize = style()->pixelMetric(QStyle::PM_SmallIconSize, nullptr, this);
            const int width = iconSize + (iconSize / 4) + 6;
#endif
            if (isLeftToRight())
                rect.adjust(0, 0, -width, 0);
            else
                rect.adjust(width, 0, 0, 0);
        }
        const QString label = fontMetrics().elidedText(text(), Qt::ElideRight, qMax(0, rect.width()));
        painter.drawItemText(rect, QStyle::visualAlignment(layoutDirection(), alignment()) | Qt::TextSingleLine,
                             palette(), isEnabled(), label, QPalette::Text);
    }
};
}

EditableElidingComboBox::EditableElidingComboBox(QWidget *parent)
    : ElidingComboBox(parent)
{
    setLineEdit(new ElidingLineEdit(this));
}

void
ElidingComboBox::showPopup()
{
    auto *popupView = view();
    popupView->setTextElideMode(Qt::ElideNone);

    QStyleOptionComboBox option;
    initStyleOption(&option);
    int width = 0;
    for (int row = 0; row < count(); row++) {
        const QVariant itemFont = itemData(row, Qt::FontRole);
        const QFontMetrics metrics(itemFont.isValid() ? qvariant_cast<QFont>(itemFont) : font());
        option.currentText = itemText(row);
        option.currentIcon = itemIcon(row);
        QSize size(metrics.horizontalAdvance(option.currentText), metrics.height());
        if (!option.currentIcon.isNull())
            size.rwidth() += iconSize().width() + 4;
        width = qMax(width, style()->sizeFromContents(QStyle::CT_ComboBox, &option, size, this).width());
    }
    popupView->setMinimumWidth(width + popupView->verticalScrollBar()->sizeHint().width() + (2 * popupView->frameWidth()));
    QComboBox::showPopup();
}

void
ElidingComboBox::paintEvent(QPaintEvent *event)
{
    if (isEditable()) {
        QComboBox::paintEvent(event);
        return;
    }

    QStylePainter        painter(this);
    QStyleOptionComboBox option;
    initStyleOption(&option);
    painter.drawComplexControl(QStyle::CC_ComboBox, option);

    const QRect textRect = style()->subControlRect(QStyle::CC_ComboBox, &option, QStyle::SC_ComboBoxEditField, this);
    int         width    = textRect.width() - 4;
    if (!option.currentIcon.isNull())
        width -= option.iconSize.width() + 4;
    option.currentText = option.fontMetrics.elidedText(option.currentText, Qt::ElideRight, qMax(0, width));
    painter.drawControl(QStyle::CE_ComboBoxLabel, option);
}
