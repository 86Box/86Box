/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Style override class.
 *
 * Authors: Teemu Korhonen
 *
 *          Copyright 2022 Teemu Korhonen
 */
#include "qt_styleoverride.hpp"
#include "qt_util.hpp"

#include <QComboBox>
#include <QLineEdit>
#include <QAbstractItemView>
#include <QPixmap>
#include <QIcon>
#include <QStyleOption>
#include <QMainWindow>
#include <QPainter>
#include <QToolBar>
#include <QApplication>
#include <QStyleHints>

extern "C" {
#include <86box/86box.h>
#include <86box/plat.h>
}

int
StyleOverride::styleHint(
    StyleHint           hint,
    const QStyleOption *option,
    const QWidget      *widget,
    QStyleHintReturn   *returnData) const
{
    /* Keep Alt in the guest while it is running and accepting keyboard input. */
    if (!start_vmm && !dopause && (!kbd_req_capture || mouse_capture) && (hint == QStyle::SH_MenuBar_AltKeyNavigation))
        return 0;

    return QProxyStyle::styleHint(hint, option, widget, returnData);
}

void
StyleOverride::polish(QWidget *widget)
{
    QProxyStyle::polish(widget);
    /* Disable title bar context help buttons globally as they are unused. */
    if (widget->isWindow()) {
        if (widget->layout() && widget->minimumSize() == widget->maximumSize()) {
            if (widget->minimumSize().width() < widget->minimumSizeHint().width()
                || widget->minimumSize().height() < widget->minimumSizeHint().height()) {
                widget->setFixedSize(QSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX));
                widget->layout()->setSizeConstraint(QLayout::SetFixedSize);
            }
            if (qobject_cast<QMainWindow *>(widget)) {
                widget->setWindowFlag(Qt::MSWindowsFixedSizeDialogHint, vid_resize != 1);
                widget->setWindowFlag(Qt::WindowMaximizeButtonHint, vid_resize == 1);
            } else if (!widget->isVisible()) {
                /* Changing window flags during a theme refresh hides a visible dialog. */
                widget->setWindowFlag(Qt::MSWindowsFixedSizeDialogHint, true);
            }
        }
        widget->setWindowFlag(Qt::WindowContextHelpButtonHint, false);
    }

    if (qobject_cast<QComboBox *>(widget)) {
        qobject_cast<QComboBox *>(widget)->view()->setMinimumWidth(widget->minimumSizeHint().width());
    }

#ifdef Q_OS_WINDOWS
    /* Fill toolbars in the color of the menu bar, which the windows11 style
       draws in the window color and the others in the base color. */
    if (qobject_cast<QToolBar *>(widget))
        widget->setBackgroundRole(isWindows11Style() ? QPalette::Window : QPalette::Base);
#endif
}

void
StyleOverride::drawPrimitive(PrimitiveElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const
{
#ifdef NEUTRAL_DARK_ACCENT
    /* Windows fills checkboxes and radio buttons with the accent color in dark mode,
       draw them with the plain base colors of the application instead */
    if (((element == PE_IndicatorCheckBox) || (element == PE_IndicatorRadioButton)) && util::neutralDarkAccent(baseStyle())) {
        const auto group = option->palette.currentColorGroup();
        const auto app   = QApplication::palette();
        auto       neutral = [&](QStyleOption &opt) {
            opt.palette.setColor(group, QPalette::Base, app.color(group, QPalette::Base));
            opt.palette.setColor(group, QPalette::Button, app.color(group, QPalette::Button));
        };

        if (const auto *button = qstyleoption_cast<const QStyleOptionButton *>(option)) {
            QStyleOptionButton opt(*button);
            neutral(opt);
            QProxyStyle::drawPrimitive(element, &opt, painter, widget);
        } else {
            QStyleOption opt(*option);
            neutral(opt);
            QProxyStyle::drawPrimitive(element, &opt, painter, widget);
        }
        return;
    }
#endif

    /* The windows11 style draws hovered toolbar buttons as a framed control,
       draw them with the filled highlight of menu bar items instead. */
    if ((element == PE_PanelButtonTool) && widget && qobject_cast<QToolBar *>(widget->parentWidget()) && isWindows11Style()) {
        QStyleOptionMenuItem menuItem;
        menuItem.QStyleOption::operator=(*option);
        /* Menu bar items keep 5px clear on either side of the highlight */
        menuItem.rect.adjust(-5, 0, 5, 0);
        /* The style's own high contrast highlight has no checked state */
        if ((option->state & State_On) && isHighContrast())
            menuItem.state |= State_Sunken;

        proxy()->drawControl(CE_MenuBarItem, &menuItem, painter, widget);
        return;
    }

    QProxyStyle::drawPrimitive(element, option, painter, widget);
}

bool
StyleOverride::isWindows11Style() const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    return !baseStyle()->name().compare("windows11", Qt::CaseInsensitive);
#else
    return false;
#endif
}

bool
StyleOverride::isHighContrast() const
{
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    /* The windows11 style switches to its high contrast look when the
       system reports no color scheme. */
    return QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Unknown;
#else
    return false;
#endif
}

void
StyleOverride::drawMenuBarItemHighlight(const QStyleOptionMenuItem *option, QPainter *painter) const
{
    /* The windows11 style has no checked state for menu bar items, so fill
       checked ones (toolbar buttons) the way WinUI fills a checked
       AppBarToggleButton and the style fills its own checked buttons: the
       accent color, at 90% when hovered and 80% when pressed. */
    QColor fill;
    if (!(option->state & State_Enabled)) {
        /* AccentFillColorDisabled */
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
        const bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
#else
        const bool dark = false;
#endif
        fill = dark ? QColor(0xff, 0xff, 0xff, 0x28) : QColor(0x00, 0x00, 0x00, 0x37);
    } else {
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        fill = option->palette.color(QPalette::Accent);
#else
        fill = option->palette.color(QPalette::Highlight);
#endif
        if (option->state & State_Sunken)
            fill.setAlpha(0xcc);
        else if (option->state & State_MouseOver)
            fill.setAlpha(0xe6);
    }

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setPen(Qt::NoPen);
    painter->setBrush(fill);
    /* Same 5px side margins and 4px corner radius as the style */
    painter->drawRoundedRect(option->rect.marginsRemoved(QMargins(5, 0, 5, 0)), 4, 4);
    painter->restore();
}

void
StyleOverride::drawControl(ControlElement element, const QStyleOption *option, QPainter *painter, const QWidget *widget) const
{
    if ((element == CE_MenuBarItem) && isWindows11Style()) {
        const auto *menuItem = qstyleoption_cast<const QStyleOptionMenuItem *>(option);

        /* The windows11 style draws menu bar items with a hardcoded 10pt font,
           so mark them for drawItemText() to bring the text back to 9pt. */
        drawingMenuBarItem = true;
        if (!menuItem || isHighContrast())
            QProxyStyle::drawControl(element, option, painter, widget);
        else if (menuItem->state & State_On) {
            drawMenuBarItemHighlight(menuItem, painter);

            /* Have the style draw only the content over the accent fill,
               without its own hover and pressed fills */
            QStyleOptionMenuItem content(*menuItem);
            content.state &= ~(State_MouseOver | State_Sunken | State_Selected);
            QProxyStyle::drawControl(element, &content, painter, widget);
        } else if ((menuItem->state & State_Selected) && !(menuItem->state & State_MouseOver)) {
            /* The style only highlights hovered items, give items selected
               with the keyboard the hover fill as well, like Fluent does */
#if QT_VERSION >= QT_VERSION_CHECK(6, 11, 0)
            if (const auto *v2 = qstyleoption_cast<const QStyleOptionMenuItemV2 *>(option)) {
                QStyleOptionMenuItemV2 selected(*v2);
                selected.state |= State_MouseOver;
                QProxyStyle::drawControl(element, &selected, painter, widget);
            } else
#endif
            {
                QStyleOptionMenuItem selected(*menuItem);
                selected.state |= State_MouseOver;
                QProxyStyle::drawControl(element, &selected, painter, widget);
            }
        } else
            QProxyStyle::drawControl(element, option, painter, widget);
        drawingMenuBarItem = false;
        return;
    }

    QProxyStyle::drawControl(element, option, painter, widget);
}

QSize
StyleOverride::sizeFromContents(ContentsType type, const QStyleOption *option, const QSize &size, const QWidget *widget) const
{
    QSize ret = QProxyStyle::sizeFromContents(type, option, size, widget);

    /* QComboBox does not include its line edit's clear button in its size hint. */
    if (type == CT_ComboBox) {
        const auto *combo = qobject_cast<const QComboBox *>(widget);
        const auto *edit  = combo ? combo->lineEdit() : nullptr;
        if (edit && edit->isClearButtonEnabled()) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
            ret.rwidth() += edit->style()->pixelMetric(PM_LineEditIconSize, nullptr, edit) +
                            edit->style()->pixelMetric(PM_LineEditIconMargin, nullptr, edit) + 6;
#else
            const int iconSize = edit->style()->pixelMetric(PM_SmallIconSize, nullptr, edit);
            ret.rwidth() += iconSize + (iconSize / 4) + 6;
#endif
        }
    }

    /* The windows11 style pads menu bar items by 17px on each side and makes
       them 32px tall, tighten that up */
    if ((type == CT_MenuBarItem) && option && !ret.isEmpty() && isWindows11Style()) {
        ret.rwidth() -= 16;
        ret.setHeight(option->fontMetrics.height() + 8);
    }

    return ret;
}

void
StyleOverride::drawItemText(QPainter *painter, const QRect &rect, int flags, const QPalette &pal, bool enabled,
                            const QString &text, QPalette::ColorRole textRole) const
{
    if (drawingMenuBarItem) {
        QFont font = painter->font();
        font.setPointSize(9);

        painter->save();
        painter->setFont(font);
        QProxyStyle::drawItemText(painter, rect, flags, pal, enabled, text, textRole);
        painter->restore();
        return;
    }

    QProxyStyle::drawItemText(painter, rect, flags, pal, enabled, text, textRole);
}

QPixmap
StyleOverride::generatedIconPixmap(QIcon::Mode iconMode, const QPixmap &pixmap, const QStyleOption *option) const
{
    if (iconMode != QIcon::Disabled) {
        return QProxyStyle::generatedIconPixmap(iconMode, pixmap, option);
    }

    auto        image = pixmap.toImage();
    const qreal dpr   = pixmap.devicePixelRatio();

    // Use logical pixels so downscaling to a 1x screen cannot sample only transparent cells.
    for (int y = 0; y < image.height(); y++) {
        const int row = int((y + 0.5) / dpr);
        for (int x = 0; x < image.width(); x++) {
            const int column = int((x + 0.5) / dpr);
            if (((column ^ row) & 1) == 0) {
                image.setPixelColor(x, y, Qt::transparent);
                continue;
            }

            auto color = image.pixelColor(x, y);

            // convert to grayscale using the NTSC formula
            auto avg = 0.0;
            avg += color.blueF() * 0.114;
            avg += color.greenF() * 0.587;
            avg += color.redF() * 0.299;

            color.setRedF(avg);
            color.setGreenF(avg);
            color.setBlueF(avg);

            image.setPixelColor(x, y, color);
        }
    }

    return QPixmap::fromImage(image);
}
