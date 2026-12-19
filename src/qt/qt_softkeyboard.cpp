/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Button-based software keyboard window supporting all emulated
 *          keyboards.
 */
#include "qt_softkeyboard.hpp"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QLabel>
#include <QMenu>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QScreen>
#include <QShowEvent>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStylePainter>
#include <QVBoxLayout>

#include <algorithm>
#include <cstring>

extern "C" {
#include <86box/86box.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/machine.h>
}

#define SOFT_KBD_SECTION "Software Keyboard"

namespace {

static QString
escapeButtonText(const char *utf8)
{
    if (!utf8 || (utf8[0] == '\0'))
        return QString();
    return QString::fromUtf8(utf8).replace(QLatin1Char('&'), QStringLiteral("&&"));
}

/* Fonts that CJK legends fall back to ahead of the system's own font fallback.
   Left alone, Qt on Windows picks a fallback per glyph, which can mix typefaces
   and draw Japanese kanji with Chinese glyph forms. The UI font stays first so
   Latin legends match the other layouts; a CJK font first would also draw the
   backslash as a yen or won sign, which is wrong on these keycaps. */
static QStringList
scriptFontFamilies(SoftKeyScript script)
{
#ifdef Q_OS_WINDOWS
    switch (script) {
        case SoftKeyScript::Japanese:
            return { QStringLiteral("Meiryo UI"), QStringLiteral("Yu Gothic UI"), QStringLiteral("MS UI Gothic") };
        case SoftKeyScript::Korean:
            return { QStringLiteral("Malgun Gothic"), QStringLiteral("Gulim") };
        default:
            break;
    }
#else
    (void) script;
#endif
    return {};
}

static QFont
fontForScript(const QFont &base, SoftKeyScript script)
{
    const QStringList fallbacks = scriptFontFamilies(script);
    if (fallbacks.isEmpty())
        return base;

    QFont f(base);
    f.setFamilies(QStringList { base.family() } + fallbacks);
    return f;
}

static QLabel *
makeLedLabel(const QString &text, QWidget *parent)
{
    auto *lbl = new QLabel(text, parent);
    lbl->setFrameStyle(QFrame::StyledPanel | QFrame::Sunken);
    lbl->setAlignment(Qt::AlignCenter);
    lbl->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Preferred);
    return lbl;
}

static void
styleLedLabel(QLabel *lbl, bool lit)
{
    if (lit) {
        lbl->setStyleSheet(QStringLiteral(
            "QLabel { background-color: #2ea043; color: #ffffff; font-weight: bold; padding: 2px 6px; border-radius: 3px; }"));
    } else {
        lbl->setStyleSheet(QStringLiteral(
            "QLabel { color: palette(mid); padding: 2px 6px; border-radius: 3px; }"));
    }
}

} // namespace

SoftKeyButton::SoftKeyButton(int keyIndex, SoftKeyboardWindow *owner, QWidget *parent)
    : QPushButton(parent)
    , index(keyIndex)
    , window(owner)
{
    setFocusPolicy(Qt::NoFocus);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

QSize
SoftKeyButton::sizeHint() const
{
    return QSize(16, 16);
}

QSize
SoftKeyButton::minimumSizeHint() const
{
    return QSize(16, 16);
}

/* The area the label is fitted into and drawn in. The label is drawn by
   paintEvent() rather than the style, because some styles (e.g. Qt 6's
   windows11) draw it in a narrower rect than SE_PushButtonContents, which
   would clip the fitted text. */
QRect
SoftKeyButton::labelRect() const
{
    QStyleOptionButton opt;
    initStyleOption(&opt);
    QRect r = style()->subElementRect(QStyle::SE_PushButtonContents, &opt, this);
    const int shiftX = style()->pixelMetric(QStyle::PM_ButtonShiftHorizontal, &opt, this);
    const int shiftY = style()->pixelMetric(QStyle::PM_ButtonShiftVertical, &opt, this);
    /* Keep clear of the bevel, and leave room for the pressed-state shift */
    r.adjust(3, 1, -3 - std::max(0, shiftX), -1 - std::max(0, shiftY));
    return r;
}

void
SoftKeyButton::fitFont(int basePixelSize, bool bold)
{
    lastBasePx = std::max(6, basePixelSize);
    lastBold   = bold;

    QFont f = font();
    f.setBold(bold);

    const QString txt = text();
    const QRect   avail = labelRect();
    if (txt.isEmpty() || (avail.width() <= 4) || (avail.height() <= 4)) {
        if (font().bold() != bold)
            setFont(f);
        return;
    }

    QString measure = txt;
    measure.replace(QStringLiteral("&&"), QStringLiteral("&"));

    int px = lastBasePx;
    while (px > 6) {
        f.setPixelSize(px);
        const QFontMetrics fm(f);
        const QRect        br = fm.boundingRect(QRect(0, 0, 10000, 10000), Qt::AlignCenter, measure);
        if ((br.width() <= avail.width()) && (br.height() <= avail.height()))
            break;
        px--;
    }
    f.setPixelSize(px);
    if ((font().pixelSize() != px) || (font().bold() != bold))
        setFont(f);
}

void
SoftKeyButton::paintEvent(QPaintEvent *)
{
    QStylePainter      p(this);
    QStyleOptionButton opt;
    initStyleOption(&opt);

    const QString label = opt.text;
    opt.text.clear();
    p.drawControl(QStyle::CE_PushButton, opt);

    if (label.isEmpty())
        return;

    QRect r = labelRect();
    if (opt.state & (QStyle::State_Sunken | QStyle::State_On))
        r.translate(style()->pixelMetric(QStyle::PM_ButtonShiftHorizontal, &opt, this),
                    style()->pixelMetric(QStyle::PM_ButtonShiftVertical, &opt, this));
    p.drawItemText(r, Qt::AlignCenter | Qt::TextShowMnemonic, opt.palette,
                   (opt.state & QStyle::State_Enabled) != 0, label, QPalette::ButtonText);
}

void
SoftKeyButton::resizeEvent(QResizeEvent *event)
{
    QPushButton::resizeEvent(event);
    fitFont(lastBasePx, lastBold);
}

void
SoftKeyButton::mousePressEvent(QMouseEvent *event)
{
    window->onKeyMousePress(index, event);
}

void
SoftKeyButton::mouseReleaseEvent(QMouseEvent *event)
{
    window->onKeyMouseRelease(index, event);
}

void
SoftKeyButton::mouseDoubleClickEvent(QMouseEvent *event)
{
    window->onKeyDoubleClick(index, event);
}

void
SoftKeyButton::contextMenuEvent(QContextMenuEvent *event)
{
    window->showContextMenu(event->globalPos(), index);
    event->accept();
}

SoftKeyboardWindow::SoftKeyboardWindow(QWidget *parent)
    : QWidget(parent, Qt::Window)
{
    setWindowTitle(tr("Software Keyboard"));
    setMinimumSize(560, 220);
    resize(980, 340);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);

    // Top control & LED bar
    auto *topBar = new QHBoxLayout();
    topBar->setSpacing(6);

    auto *layoutLbl = new QLabel(tr("Layout:"), this);
    layoutCombo     = new QComboBox(this);
    layoutCombo->setFocusPolicy(Qt::NoFocus);
    connect(layoutCombo, QOverload<int>::of(&QComboBox::activated), this, [this](int idx) {
        if (idx >= 0)
            setLayoutSelection(layoutCombo->itemData(idx).toInt());
    });

    releaseAllBtn = new QPushButton(tr("Release All"), this);
    releaseAllBtn->setFocusPolicy(Qt::NoFocus);
    releaseAllBtn->setEnabled(false);
    connect(releaseAllBtn, &QPushButton::clicked, this, &SoftKeyboardWindow::releaseAllKeys);

    ledNum    = makeLedLabel(QStringLiteral("NUM"), this);
    ledCaps   = makeLedLabel(QStringLiteral("CAPS"), this);
    ledScroll = makeLedLabel(QStringLiteral("SCRL"), this);
    ledKana   = makeLedLabel(QStringLiteral("KANA"), this);

    topBar->addWidget(layoutLbl);
    topBar->addWidget(layoutCombo);
    topBar->addWidget(releaseAllBtn);
    topBar->addStretch(1);
    topBar->addWidget(ledNum);
    topBar->addWidget(ledCaps);
    topBar->addWidget(ledScroll);
    topBar->addWidget(ledKana);
    root->addLayout(topBar);

    // Button grid container
    gridHost   = new QWidget(this);
    gridLayout = new QGridLayout(gridHost);
    gridLayout->setContentsMargins(0, 0, 0, 0);
    gridLayout->setSpacing(2);
    root->addWidget(gridHost, 1);

    const int savedLayout = config_get_int(SOFT_KBD_SECTION, "layout", KBD_SOFT_AUTO);
    if ((savedLayout >= KBD_SOFT_AUTO) && (savedLayout < KBD_SOFT_LAYOUT_COUNT))
        selectedLayout = savedLayout;

    if (window_remember) {
        const int w = config_get_int(SOFT_KBD_SECTION, "window_w", 0);
        const int h = config_get_int(SOFT_KBD_SECTION, "window_h", 0);
        if ((w > 0) && (h > 0)) {
            resize(w, h);
            hasSavedSize = true;
        }
        if (!QApplication::platformName().contains("wayland")
            && config_get_string(SOFT_KBD_SECTION, "window_x", nullptr)
            && config_get_string(SOFT_KBD_SECTION, "window_y", nullptr))
            move(config_get_int(SOFT_KBD_SECTION, "window_x", 0),
                 config_get_int(SOFT_KBD_SECTION, "window_y", 0));
    }

    onTop = config_get_int(SOFT_KBD_SECTION, "on_top", 0) != 0;
    setWindowFlag(Qt::WindowStaysOnTopHint, onTop);

    syncMachine();

    timer.setInterval(33);
    connect(&timer, &QTimer::timeout, this, &SoftKeyboardWindow::poll);
}

SoftKeyboardWindow::~SoftKeyboardWindow()
{
    releaseAllKeys();
}

void
SoftKeyboardWindow::saveSettings()
{
    config_set_int(SOFT_KBD_SECTION, "visible", isVisible() ? 1 : 0);
    config_set_int(SOFT_KBD_SECTION, "on_top", onTop ? 1 : 0);
    config_set_int(SOFT_KBD_SECTION, "layout", selectedLayout);
    if (window_remember) {
        config_set_int(SOFT_KBD_SECTION, "window_w", width());
        config_set_int(SOFT_KBD_SECTION, "window_h", height());
        if (!QApplication::platformName().contains("wayland")) {
            config_set_int(SOFT_KBD_SECTION, "window_x", x());
            config_set_int(SOFT_KBD_SECTION, "window_y", y());
        }
    }
}

bool
SoftKeyboardWindow::isPc98Machine() const
{
    return machine_has_bus(machine, MACHINE_PC98) > 0;
}

int
SoftKeyboardWindow::effectiveLayout() const
{
    if (pc98Mode) {
        if ((selectedLayout == KBD_SOFT_PC98_CLASSIC) || (selectedLayout == KBD_SOFT_PC98_EXTENDED))
            return selectedLayout;
        return pc98State.is_119 ? KBD_SOFT_PC98_EXTENDED : KBD_SOFT_PC98_CLASSIC;
    }
    if ((selectedLayout > KBD_SOFT_AUTO)
        && (selectedLayout < KBD_SOFT_PC98_CLASSIC))
        return selectedLayout;
    if ((kbdState.layout > KBD_SOFT_AUTO) && (kbdState.layout < KBD_SOFT_PC98_CLASSIC))
        return kbdState.layout;
    return KBD_SOFT_ANSI_104;
}

void
SoftKeyboardWindow::populateLayoutCombo()
{
    layoutCombo->blockSignals(true);
    layoutCombo->clear();
    layoutCombo->addItem(softKeyboardLayoutName(KBD_SOFT_AUTO), KBD_SOFT_AUTO);

    if (pc98Mode) {
        layoutCombo->addItem(softKeyboardLayoutName(KBD_SOFT_PC98_CLASSIC), KBD_SOFT_PC98_CLASSIC);
        layoutCombo->addItem(softKeyboardLayoutName(KBD_SOFT_PC98_EXTENDED), KBD_SOFT_PC98_EXTENDED);
    } else {
        for (int l = KBD_SOFT_XT_83; l < KBD_SOFT_PC98_CLASSIC; l++)
            layoutCombo->addItem(softKeyboardLayoutName(l), l);
    }

    int idx = layoutCombo->findData(selectedLayout);
    if (idx < 0)
        idx = 0;
    layoutCombo->setCurrentIndex(idx);
    layoutCombo->blockSignals(false);
}

void
SoftKeyboardWindow::syncMachine()
{
    releaseAllKeys();
    pc98Mode = isPc98Machine();
    if (pc98Mode)
        pc98_kbd_get_state(&pc98State);
    else
        keyboard_soft_get_state(&kbdState);

    populateLayoutCombo();
    rebuildButtons();
    updateLedLabels();
    updateButtonStates();
}

void
SoftKeyboardWindow::rebuildButtons()
{
    const int layout = effectiveLayout();
    builtLayout      = layout;

    for (SoftKeyButton *btn : buttons) {
        gridLayout->removeWidget(btn);
        btn->deleteLater();
    }
    buttons.clear();

    // Clear old stretches / spacer items
    while (QLayoutItem *item = gridLayout->takeAt(0))
        delete item;

    buildSoftKeyboardLayout(layout, spec);

    QFont keyFont = fontForScript(font(), spec.script);
    if (keyFont.pointSize() > 8)
        keyFont.setPointSize(8);

    buttons.reserve(spec.keys.size());
    int maxRow = 0;
    for (int i = 0; i < spec.keys.size(); i++) {
        const SoftKeySpec &k   = spec.keys[i];
        auto              *btn = new SoftKeyButton(i, this, gridHost);
        btn->setFont(keyFont);
        btn->setText(escapeButtonText(k.label));
        btn->setToolTip(QString::fromUtf8(k.name));
        btn->setCheckable(true);
        gridLayout->addWidget(btn, k.row, k.col, k.rowSpan, k.colSpan);
        buttons.push_back(btn);
        if (k.row + k.rowSpan > maxRow)
            maxRow = k.row + k.rowSpan;
    }

    for (int c = 0; c < spec.totalCols; c++)
        gridLayout->setColumnStretch(c, 1);

    keyRowCount = 0;
    for (int r = 0; r < maxRow; r++) {
        if (r == spec.gapRow) {
            gridLayout->setRowStretch(r, 0);
            gridLayout->setRowMinimumHeight(r, 8);
        } else {
            gridLayout->setRowStretch(r, 1);
            gridLayout->setRowMinimumHeight(r, 12);
            keyRowCount++;
        }
    }
    keyRowCount = std::max(1, keyRowCount / 2);

    const int minW = std::max(640, spec.totalCols * 4);
    const int minH = std::max(260, keyRowCount * 40 + 52);
    setMinimumSize(minW, minH);
    if (!hasSavedSize) {
        int prefW = static_cast<int>(spec.totalCols * 6.5);
        int prefH = keyRowCount * 48 + 56;
        if (QScreen *scr = QGuiApplication::primaryScreen()) {
            const QRect avail = scr->availableGeometry();
            prefW             = std::min(prefW, static_cast<int>(avail.width() * 0.92));
            prefH             = std::min(prefH, static_cast<int>(avail.height() * 0.85));
        }
        resize(std::max(minW, prefW), std::max(minH, prefH));
    }

    ledNum->setVisible(((spec.ledMask & SoftLedNum) != 0) || (pc98Mode && (pc98State.is_486 != 0)));
    ledCaps->setVisible((spec.ledMask & SoftLedCaps) != 0);
    ledScroll->setVisible((spec.ledMask & SoftLedScroll) != 0);
    ledKana->setVisible((spec.ledMask & SoftLedKana) != 0);
    if (spec.ledMask & SoftLedKana) {
        ledKana->setFont(fontForScript(font(), SoftKeyScript::Japanese));
        ledKana->setText(spec.kanaKatakana ? QStringLiteral("\u30ab\u30ca") : QStringLiteral("\u304b\u306a"));
    }

    QTimer::singleShot(0, this, &SoftKeyboardWindow::updateButtonFonts);
}

int
SoftKeyboardWindow::computeBaseFontPx() const
{
    const int h = gridHost ? gridHost->height() : height();
    if ((h <= 0) || (keyRowCount <= 0))
        return 11;
    const int rowPx = h / keyRowCount;
    return std::clamp((rowPx * 30) / 100, 8, 15);
}

void
SoftKeyboardWindow::updateButtonFonts()
{
    const int basePx = computeBaseFontPx();
    for (int i = 0; i < buttons.size(); i++)
        buttons[i]->fitFont(basePx, lockedKeys.contains(i));
}

void
SoftKeyboardWindow::updateLedLabels()
{
    bool numOn    = false;
    bool capsOn   = false;
    bool scrollOn = false;
    bool kanaOn   = false;

    if (pc98Mode) {
        numOn  = (pc98State.leds & 0x01u) != 0;
        capsOn = (pc98State.leds & 0x04u) != 0;
        kanaOn = (pc98State.leds & 0x08u) != 0;
    } else {
        numOn    = kbdState.num_lock != 0;
        capsOn   = kbdState.caps_lock != 0;
        scrollOn = kbdState.scroll_lock != 0;
        kanaOn   = kbdState.kana_lock != 0;
    }

    styleLedLabel(ledNum, numOn);
    styleLedLabel(ledCaps, capsOn);
    styleLedLabel(ledScroll, scrollOn);
    styleLedLabel(ledKana, kanaOn);
}

void
SoftKeyboardWindow::updateButtonStates()
{
    for (int i = 0; i < buttons.size(); i++) {
        const SoftKeySpec &k        = spec.keys[i];
        SoftKeyButton     *btn      = buttons[i];
        const bool         isLocked = lockedKeys.contains(i);
        const bool         isSticky = stickyKeys.contains(i);
        bool               isHostDn = false;
        if (!k.isDuplicateVisual) {
            if (pc98Mode)
                isHostDn = (k.scan < 128u) && (pc98State.host_down[k.scan] != 0);
            else
                isHostDn = (k.scan < 512u) && (kbdState.host_down[k.scan] != 0);
        }

        bool lockLedOn = false;
        if (k.kind == SoftKeyKind::MomentaryLock) {
            if (k.scan == 0x03a)
                lockLedOn = (kbdState.caps_lock != 0);
            else if (k.scan == 0x045)
                lockLedOn = (kbdState.num_lock != 0);
            else if (k.scan == 0x046)
                lockLedOn = (kbdState.scroll_lock != 0);
            else if (k.scan == 0x070)
                lockLedOn = (kbdState.kana_lock != 0);
        } else if (pc98Mode && (k.kind == SoftKeyKind::Lock)) {
            if (k.scan == 0x71)
                lockLedOn = (pc98State.leds & 0x04u) != 0;
            else if (k.scan == 0x72)
                lockLedOn = (pc98State.leds & 0x08u) != 0;
        }

        const bool checked = isLocked || isSticky || lockLedOn;
        const bool down    = (pressedKey == i) || isHostDn;
        if (btn->isChecked() != checked)
            btn->setChecked(checked);
        if (btn->isDown() != down)
            btn->setDown(down);

        const bool bold = isLocked || lockLedOn;
        if (btn->font().bold() != bold)
            btn->fitFont(computeBaseFontPx(), bold);
    }

    releaseAllBtn->setEnabled((pressedKey >= 0) || !stickyKeys.isEmpty() || !lockedKeys.isEmpty());
}

void
SoftKeyboardWindow::releaseAllKeys()
{
    pressedKey = -1;
    stickyKeys.clear();
    lockedKeys.clear();
    if (pc98Mode) {
        pc98_kbd_soft_release_all();
        pc98_kbd_get_state(&pc98State);
    } else {
        keyboard_soft_release_all();
        keyboard_soft_get_state(&kbdState);
    }
    updateLedLabels();
    updateButtonStates();
}

void
SoftKeyboardWindow::sendKeyDown(int index)
{
    if ((index < 0) || (index >= spec.keys.size()))
        return;
    const uint16_t scan = spec.keys[index].scan;
    if (pc98Mode)
        pc98_kbd_soft_key(static_cast<uint8_t>(scan), 1);
    else
        keyboard_soft_key(scan, 1);
}

void
SoftKeyboardWindow::sendKeyUp(int index)
{
    if ((index < 0) || (index >= spec.keys.size()))
        return;
    const uint16_t scan = spec.keys[index].scan;
    if (pc98Mode)
        pc98_kbd_soft_key(static_cast<uint8_t>(scan), 0);
    else
        keyboard_soft_key(scan, 0);
}

void
SoftKeyboardWindow::releaseStickyModifiers()
{
    if (stickyKeys.isEmpty())
        return;
    const QSet<int> toRelease = stickyKeys;
    stickyKeys.clear();
    for (int idx : toRelease) {
        if (!lockedKeys.contains(idx) && (pressedKey != idx))
            sendKeyUp(idx);
    }
}

void
SoftKeyboardWindow::toggleKeyLock(int index)
{
    if ((index < 0) || (index >= spec.keys.size()))
        return;
    if (spec.keys[index].kind == SoftKeyKind::MomentaryLock)
        return;
    if (lockedKeys.contains(index)) {
        lockedKeys.remove(index);
        stickyKeys.remove(index);
        if (pressedKey != index)
            sendKeyUp(index);
    } else {
        stickyKeys.remove(index);
        lockedKeys.insert(index);
        sendKeyDown(index);
    }
    if (pc98Mode)
        pc98_kbd_get_state(&pc98State);
    else
        keyboard_soft_get_state(&kbdState);
    updateLedLabels();
    updateButtonStates();
}

void
SoftKeyboardWindow::onKeyMousePress(int index, QMouseEvent *event)
{
    if ((index < 0) || (index >= spec.keys.size()))
        return;

    if (event->button() == Qt::MiddleButton) {
        toggleKeyLock(index);
        event->accept();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        event->ignore();
        return;
    }

    const SoftKeySpec &k = spec.keys[index];
    if (k.kind == SoftKeyKind::Lock) {
        toggleKeyLock(index);
        event->accept();
        return;
    }
    if (k.kind == SoftKeyKind::Modifier) {
        if (lockedKeys.contains(index)) {
            lockedKeys.remove(index);
            sendKeyUp(index);
        } else if (stickyKeys.contains(index)) {
            stickyKeys.remove(index);
            sendKeyUp(index);
        } else {
            stickyKeys.insert(index);
            sendKeyDown(index);
        }
        updateButtonStates();
        event->accept();
        return;
    }

    // Normal key
    if (lockedKeys.contains(index)) {
        lockedKeys.remove(index);
        sendKeyUp(index);
        updateButtonStates();
        event->accept();
        return;
    }

    if (pressedKey >= 0)
        sendKeyUp(pressedKey);
    pressedKey = index;
    sendKeyDown(index);
    updateButtonStates();
    event->accept();
}

void
SoftKeyboardWindow::onKeyDoubleClick(int index, QMouseEvent *event)
{
    if ((event->button() == Qt::LeftButton) && (index >= 0) && (index < spec.keys.size())
        && (spec.keys[index].kind == SoftKeyKind::Modifier)) {
        stickyKeys.remove(index);
        lockedKeys.insert(index);
        sendKeyDown(index);
        updateButtonStates();
        event->accept();
        return;
    }
    onKeyMousePress(index, event);
}

void
SoftKeyboardWindow::onKeyMouseRelease(int index, QMouseEvent *event)
{
    (void) index;
    if ((event->button() == Qt::LeftButton) && (pressedKey >= 0)) {
        const int idx = pressedKey;
        pressedKey    = -1;
        if (!lockedKeys.contains(idx))
            sendKeyUp(idx);
        releaseStickyModifiers();
        updateButtonStates();
        event->accept();
        return;
    }
    event->ignore();
}

void
SoftKeyboardWindow::poll()
{
    const bool nowPc98 = isPc98Machine();
    if (nowPc98 != pc98Mode) {
        syncMachine();
        return;
    }

    bool changed    = false;
    bool genChanged = false;
    if (pc98Mode) {
        pc98_kbd_state_t next {};
        pc98_kbd_get_state(&next);
        genChanged = (next.generation != pc98State.generation);
        changed    = (memcmp(&next, &pc98State, sizeof(pc98State)) != 0);
        if (changed)
            pc98State = next;
    } else {
        keyboard_soft_state_t next {};
        keyboard_soft_get_state(&next);
        genChanged = (next.generation != kbdState.generation);
        changed    = (memcmp(&next, &kbdState, sizeof(kbdState)) != 0);
        if (changed)
            kbdState = next;
    }

    if (!changed)
        return;

    if (genChanged) {
        pressedKey = -1;
        stickyKeys.clear();
        lockedKeys.clear();
    }
    if (effectiveLayout() != builtLayout) {
        releaseAllKeys();
        rebuildButtons();
    }
    updateLedLabels();
    updateButtonStates();
}

void
SoftKeyboardWindow::setOnTop(bool enable)
{
    onTop = enable;
    setWindowFlag(Qt::WindowStaysOnTopHint, onTop);
    show();
    saveSettings();
}

void
SoftKeyboardWindow::setLayoutSelection(int layout)
{
    if (selectedLayout == layout)
        return;
    selectedLayout = layout;
    const int idx  = layoutCombo->findData(selectedLayout);
    if (idx >= 0) {
        layoutCombo->blockSignals(true);
        layoutCombo->setCurrentIndex(idx);
        layoutCombo->blockSignals(false);
    }
    if (effectiveLayout() != builtLayout) {
        releaseAllKeys();
        rebuildButtons();
        updateLedLabels();
        updateButtonStates();
    }
    saveSettings();
}

void
SoftKeyboardWindow::showEvent(QShowEvent *event)
{
    poll();
    timer.start();
    QTimer::singleShot(0, this, &SoftKeyboardWindow::updateButtonFonts);
    if (!event->spontaneous())
        emit visibilityChanged(true);
}

void
SoftKeyboardWindow::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    updateButtonFonts();
}

void
SoftKeyboardWindow::hideEvent(QHideEvent *event)
{
    timer.stop();
    releaseAllKeys();
    if (!event->spontaneous())
        emit visibilityChanged(false);
}

void
SoftKeyboardWindow::contextMenuEvent(QContextMenuEvent *event)
{
    showContextMenu(event->globalPos(), -1);
    event->accept();
}

void
SoftKeyboardWindow::showContextMenu(const QPoint &globalPos, int keyIndex)
{
    QMenu menu(this);

    if ((keyIndex >= 0) && (keyIndex < spec.keys.size())
        && (spec.keys[keyIndex].kind != SoftKeyKind::MomentaryLock)) {
        QAction *holdAct = menu.addAction(
            tr("Hold \"%1\" down").arg(QString::fromUtf8(spec.keys[keyIndex].name)));
        holdAct->setCheckable(true);
        holdAct->setChecked(lockedKeys.contains(keyIndex));
        connect(holdAct, &QAction::triggered, this, [this, keyIndex]() {
            toggleKeyLock(keyIndex);
        });
        menu.addSeparator();
    }

    QMenu *layoutMenu  = menu.addMenu(tr("&Layout"));
    auto  *layoutGroup = new QActionGroup(layoutMenu);
    layoutGroup->setExclusive(true);

    auto addLayoutOpt = [&](int layout) {
        QAction *act = layoutMenu->addAction(softKeyboardLayoutName(layout));
        act->setCheckable(true);
        act->setChecked(selectedLayout == layout);
        layoutGroup->addAction(act);
        connect(act, &QAction::triggered, this, [this, layout]() {
            setLayoutSelection(layout);
        });
    };

    addLayoutOpt(KBD_SOFT_AUTO);
    layoutMenu->addSeparator();
    if (pc98Mode) {
        addLayoutOpt(KBD_SOFT_PC98_CLASSIC);
        addLayoutOpt(KBD_SOFT_PC98_EXTENDED);
    } else {
        for (int l = KBD_SOFT_XT_83; l < KBD_SOFT_PC98_CLASSIC; l++)
            addLayoutOpt(l);
    }

    QAction *relAct = menu.addAction(tr("&Release all held keys"), this, &SoftKeyboardWindow::releaseAllKeys);
    relAct->setEnabled((pressedKey >= 0) || !stickyKeys.isEmpty() || !lockedKeys.isEmpty());

    menu.addSeparator();

    QAction *topAct = menu.addAction(tr("Always on &top"));
    topAct->setCheckable(true);
    topAct->setChecked(onTop);
    connect(topAct, &QAction::toggled, this, &SoftKeyboardWindow::setOnTop);

    menu.addSeparator();
    menu.addAction(tr("&Close"), this, &QWidget::close);
    menu.exec(globalPos);
}
