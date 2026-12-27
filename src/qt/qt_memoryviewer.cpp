/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Memory viewer and debugger window.
 *
 *          Everything it shows is read through the debugger core
 *          (debugger.c), which never calls a device's handlers: only the
 *          bytes on screen (and the page table entries that map them) are
 *          read, and memory only devices can answer for is shown, not read.
 *
 *          The hex pane omits addresses that are not mapped (classed
 *          DEBUGGER_MEM_UNMAPPED), presenting only the mapped regions
 *          contiguously.
 */
#include "qt_memoryviewer.hpp"
#include "qt_util.hpp"

#include <algorithm>

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QInputDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QProgressDialog>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QShortcut>
#include <QSpinBox>
#include <QSplitter>
#include <QStringBuilder>
#include <QTimer>
#include <QTreeWidget>
#include <QVBoxLayout>

extern "C" {
#include <86box/86box.h>
#include <86box/plat.h>
#include <86box/debugger.h>
#include <86box/mem.h>
#include <86box/io.h>

int startblit_timeout(int timeout_ms);
}

#include "qt_disasm.hpp"

/* Colours for the classes of memory. */
static const QColor romBg(0xff, 0xe0, 0x60);
static const QColor romFg(0x00, 0x00, 0x00);
static const QColor unmappedFg(0x90, 0x90, 0x90);
static const QColor inaccessibleBg(0xc0, 0x00, 0x00);
static const QColor inaccessibleFg(0xff, 0xff, 0xff);

#ifdef USE_DISASM
static constexpr int DISASM_LINES = 32;
#endif

static bool
readable(uint8_t cls)
{
    return (cls == DEBUGGER_MEM_RAM) || (cls == DEBUGGER_MEM_ROM) || (cls == DEBUGGER_MEM_VIDEO);
}

/* What the viewer may write: RAM, and video memory (debugger_mem_write()). */
static bool
writable(uint8_t cls)
{
    return (cls == DEBUGGER_MEM_RAM) || (cls == DEBUGGER_MEM_VIDEO);
}

/* Does the pattern match at this position? Every byte of the run must be
   readable, so a match never spans a mapped gap. */
static bool
matchAt(const char *data, const char *cls, int pos, const QByteArray &pattern)
{
    for (int i = 0; i < pattern.size(); i++) {
        if (!readable((uint8_t) cls[pos + i]) || (data[pos + i] != pattern[i]))
            return false;
    }
    return true;
}

static QFont
monoFont()
{
    QFont font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    font.setStyleHint(QFont::Monospace);
    return font;
}

/* ---- MemoryHexView ---- */

MemoryHexView::MemoryHexView(QWidget *parent)
    : QAbstractScrollArea(parent)
{
    setFont(monoFont());
    QFontMetrics fm(font());
    charW_ = fm.horizontalAdvance(QLatin1Char('0'));
    lineH_ = fm.height();

    setFocusPolicy(Qt::StrongFocus);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
    viewport()->setMouseTracking(true); /* for drag selection */
    /* address, 16 bytes with a gap after 8, the characters */
    setMinimumWidth(charW_ * (10 + (BYTES_PER_ROW * 3) + 1 + 1 + BYTES_PER_ROW + 2) + verticalScrollBar()->sizeHint().width());
    updateScrollBar();
    /* Seed the viewer's range read-out with the starting selection. */
    emit rangeReport(selectionText());
}

void
MemoryHexView::rebuildMappedRanges()
{
    mappedRanges_.clear();
    totalMappedBytes_ = 0;

    if (!MemoryViewer::lock())
        return;

    const uint32_t PAGE = 4096;

    if (space_ == DEBUGGER_SPACE_PHYSICAL) {
        /* Physical: a page is mapped when either the read or write mapping
           is present. Scanning the arrays is far cheaper than a million
           debugger_mem_read calls. */
        uint32_t rangeStart = 0;
        bool     inRange    = false;
        for (uint32_t g = 0; g < MEM_MAPPINGS_NO; g++) {
            const bool mapped = (read_mapping[g] != nullptr) || (write_mapping[g] != nullptr);
            const uint32_t page = g * PAGE;
            if (mapped) {
                if (!inRange) {
                    rangeStart = page;
                    inRange    = true;
                }
            } else if (inRange) {
                MappedRange r;
                r.start  = rangeStart;
                r.length = page - rangeStart;
                mappedRanges_.append(r);
                totalMappedBytes_ += r.length;
                inRange = false;
            }
        }
        if (inRange) {
            MappedRange r;
            r.start  = rangeStart;
            r.length = (uint32_t) (0x100000000ULL - rangeStart);
            mappedRanges_.append(r);
            totalMappedBytes_ += r.length;
        }
    } else {
        /* Linear: a page is mapped when the page walk succeeds and the
           resulting physical page is not UNMAPPED. */
        uint32_t rangeStart = 0;
        bool     inRange    = false;
        for (uint64_t page = 0; page < 0x100000000ULL; page += PAGE) {
            uint8_t data = 0;
            uint8_t cls  = DEBUGGER_MEM_UNMAPPED;
            debugger_mem_read(space_, (uint32_t) page, 1, &data, &cls);
            const bool mapped = (cls != DEBUGGER_MEM_UNMAPPED);
            if (mapped) {
                if (!inRange) {
                    rangeStart = (uint32_t) page;
                    inRange    = true;
                }
            } else if (inRange) {
                MappedRange r;
                r.start  = rangeStart;
                r.length = (uint32_t) page - rangeStart;
                mappedRanges_.append(r);
                totalMappedBytes_ += r.length;
                inRange = false;
            }
        }
        if (inRange) {
            MappedRange r;
            r.start  = rangeStart;
            r.length = (uint32_t) (0x100000000ULL - rangeStart);
            mappedRanges_.append(r);
            totalMappedBytes_ += r.length;
        }
    }

    MemoryViewer::unlock();
}

uint32_t
MemoryHexView::virtualRowToAddr(int64_t virtualRow) const
{
    if (mappedRanges_.isEmpty() || virtualRow < 0)
        return 0;

    uint64_t offset = (uint64_t) virtualRow * BYTES_PER_ROW;
    for (const auto &r : mappedRanges_) {
        if (offset < r.length) {
            return r.start + (uint32_t) offset;
        }
        offset -= r.length;
    }
    /* Past the end: return the end of the last range. */
    const auto &last = mappedRanges_.last();
    return last.start + last.length - 1;
}

int64_t
MemoryHexView::addrToVirtualRow(uint32_t addr) const
{
    uint64_t bytesBefore = 0;
    for (const auto &r : mappedRanges_) {
        if (addr >= r.start && addr < r.start + r.length) {
            uint64_t off = addr - r.start;
            return (int64_t) ((bytesBefore + off) / BYTES_PER_ROW);
        }
        bytesBefore += r.length;
    }
    return -1; /* unmapped */
}

uint32_t
MemoryHexView::topAddr() const
{
    return virtualRowToAddr(verticalScrollBar()->value());
}

int
MemoryHexView::visibleRows() const
{
    int rows = viewport()->height() / lineH_;
    return (rows < 1) ? 1 : rows;
}

void
MemoryHexView::updateScrollBar()
{
    const int64_t totalRows = (totalMappedBytes_ + BYTES_PER_ROW - 1) / BYTES_PER_ROW;
    const int     vis       = visibleRows();
    const int     maxVal    = (int) std::max<int64_t>(0, totalRows - vis);
    verticalScrollBar()->setRange(0, maxVal);
    verticalScrollBar()->setPageStep(vis);
    verticalScrollBar()->setSingleStep(1);

    const int width = charW_ * (10 + (BYTES_PER_ROW * 3) + 1 + 1 + BYTES_PER_ROW + 2);
    horizontalScrollBar()->setRange(0, qMax(0, width - viewport()->width()));
    horizontalScrollBar()->setPageStep(viewport()->width());
}

void
MemoryHexView::setSpace(int space)
{
    space_  = space;
    nibble_ = 0;
    rebuildMappedRanges();
    updateScrollBar();
    refresh();
}

void
MemoryHexView::goTo(uint32_t addr)
{
    sel_    = addr;
    anchor_ = addr;
    nibble_ = 0;
    int64_t vrow = addrToVirtualRow(addr);
    if (vrow < 0) {
        /* Unmapped; stay put or go to nearest? For now just select. */
        refresh();
        emit rangeReport(selectionText());
        return;
    }
    /* Put the address a few rows down from the top, for context. */
    int64_t top = vrow - 2;
    verticalScrollBar()->setValue((int) std::clamp<int64_t>(top, 0, verticalScrollBar()->maximum()));
    refresh();
    emit rangeReport(selectionText());
}

void
MemoryHexView::ensureVisible(uint32_t addr)
{
    int64_t vrow = addrToVirtualRow(addr);
    if (vrow < 0)
        return;
    const int64_t top = verticalScrollBar()->value();
    if (vrow < top)
        verticalScrollBar()->setValue((int) vrow);
    else if (vrow >= (top + visibleRows()))
        verticalScrollBar()->setValue((int) std::min<int64_t>(vrow - visibleRows() + 1, verticalScrollBar()->maximum()));
}

void
MemoryHexView::refresh()
{
    /* Safety net: if ranges were never built (or the lock failed earlier),
       build them now so rows do not all collapse to address 0. */
    if (mappedRanges_.isEmpty())
        rebuildMappedRanges();

    const int64_t vtop = verticalScrollBar()->value();
    const int     rows = visibleRows();

    QVector<uint8_t> data;
    QVector<uint8_t> cls;
    data.reserve(rows * BYTES_PER_ROW);
    cls.reserve(rows * BYTES_PER_ROW);

    if (!MemoryViewer::lock()) {
        emit status(tr("The emulator is busy; the memory view was not updated."));
        return;
    }

    uint32_t firstAddr = 0;
    bool haveFirst = false;
    for (int r = 0; r < rows; r++) {
        uint32_t rowAddr = virtualRowToAddr(vtop + r);
        if (!haveFirst) {
            firstAddr = rowAddr;
            haveFirst = true;
        }
        /* Read the 16 bytes of this row. */
        uint8_t rowData[BYTES_PER_ROW];
        uint8_t rowCls[BYTES_PER_ROW];
        debugger_mem_read(space_, rowAddr, BYTES_PER_ROW, rowData, rowCls);
        for (int i = 0; i < BYTES_PER_ROW; i++) {
            data.append(rowData[i]);
            cls.append(rowCls[i]);
        }
    }

    MemoryViewer::unlock();

    cacheAddr_ = firstAddr;
    data_      = data;
    cls_       = cls;
    viewport()->update();
}

/* Length of the multi-cell selection, from the anchor to the cursor. */
uint64_t
MemoryHexView::selectionLen() const
{
    return (uint64_t) selectionEnd() - (uint64_t) selectionStart() + 1ULL;
}

/* The selection, for the status bar. */
QString
MemoryHexView::selectionText() const
{
    if (sel_ == anchor_)
        return QString::asprintf("%08X", sel_);
    return QString::asprintf("%08X-%08X (%llu bytes)", selectionStart(), selectionEnd(), (unsigned long long) selectionLen());
}

void
MemoryHexView::setSelection(uint32_t addr, bool extend)
{
    if (!extend)
        anchor_ = addr;
    sel_    = addr;
    nibble_ = 0;
    emit rangeReport(selectionText());
    viewport()->update();
}

/* Select a run of bytes and scroll it into view: its middle row at
   mid-screen when the run fits down the screen, its start near the top
   when it is longer. The cursor lands at one end of it, so repeating a
   search moves on instead of finding the same run again. The ends are
   placed on a mapped row only after the run has been located there: if
   the first byte is not on a mapped row, nothing changes at all. */
void
MemoryHexView::selectRange(uint32_t start, uint32_t len, bool cursorAtEnd)
{
    const uint32_t sel    = cursorAtEnd ? (start + (len - 1)) : start;
    const uint32_t anchor = cursorAtEnd ? start : (start + (len - 1));

    /* The rows the selection's two ends live on, checked before anything
       moves: a match should not be on unmapped memory, but if it somehow
       is, the selection and the view stay where they were. */
    const int64_t vrowS = addrToVirtualRow(qMin(sel, anchor));
    const int64_t vrowE = addrToVirtualRow(qMax(sel, anchor));
    if (vrowS < 0 || vrowE < 0) {
        emit status(tr("The match is not on mapped memory; the selection and the view did not move."));
        return;
    }

    sel_    = sel;
    anchor_ = anchor;
    nibble_ = 0;

    /* Fit the scrollbar to the map as it is now: its range comes from the
       mapped rows, which may have moved since it was last sized, and a
       stale one clamps the jump away from the match. */
    updateScrollBar();

    const int     vis   = visibleRows();
    const int64_t run   = (vrowE > vrowS) ? (vrowE - vrowS + 1) : 1;
    const int64_t first = (run <= vis) ? ((vrowS + vrowE + 1) / 2 - (vis / 2)) : (vrowS - (vis / 4));
    verticalScrollBar()->setValue((int) std::clamp<int64_t>(first, 0, verticalScrollBar()->maximum()));

    emit rangeReport(selectionText());
    refresh();
    /* Straight away, rather than at the mercy of the event queue, so the
       found run is on screen as the search answers. */
    viewport()->repaint();
}

void
MemoryHexView::resizeEvent(QResizeEvent *event)
{
    QAbstractScrollArea::resizeEvent(event);
    updateScrollBar();
    refresh();
}

void
MemoryHexView::scrollContentsBy(int, int)
{
    refresh();
}

void
MemoryHexView::paintEvent(QPaintEvent *)
{
    QPainter p(viewport());
    const QPalette &pal = palette();
    const int       xoff = -horizontalScrollBar()->value();
    const int       rows = visibleRows();
    const int       hexX = xoff + charW_ * 10;
    const int       ascX = hexX + charW_ * ((BYTES_PER_ROW * 3) + 2);
    const int       ascent = QFontMetrics(font()).ascent();

    p.fillRect(viewport()->rect(), pal.color(QPalette::Base));
    p.setFont(font());

    const int64_t vtop = verticalScrollBar()->value();

    for (int r = 0; r < rows; r++) {
        const uint32_t rowAddr = virtualRowToAddr(vtop + r);
        const int      y       = r * lineH_;

        p.setPen(pal.color(QPalette::Text));
        p.drawText(xoff, y + ascent, QString::asprintf("%08X", rowAddr));

        for (int i = 0; i < BYTES_PER_ROW; i++) {
            const uint32_t idx = (uint32_t) (r * BYTES_PER_ROW + i);
            if (idx >= (uint32_t) data_.size())
                break;

            const uint8_t cls  = cls_[idx];
            const uint8_t val  = data_[idx];
            const int     hx   = hexX + charW_ * (i * 3 + ((i >= 8) ? 1 : 0));
            const int     ax   = ascX + charW_ * i;
            const QRect   hexRect(hx, y, charW_ * 2, lineH_);
            const QRect   ascRect(ax, y, charW_, lineH_);
            QString       hexText;
            QChar         ascChar;
            QColor        fg = pal.color(QPalette::Text);

            switch (cls) {
                case DEBUGGER_MEM_RAM:
                case DEBUGGER_MEM_ROM:
                case DEBUGGER_MEM_VIDEO:
                    hexText = QString::asprintf("%02X", val);
                    ascChar = ((val >= 0x20) && (val < 0x7f)) ? QChar(val) : QChar('.');
                    /* Video memory is mapped, not RAM: yellow as well. */
                    if (cls != DEBUGGER_MEM_RAM) {
                        p.fillRect(hexRect.adjusted(0, 0, (i == 7) ? charW_ * 2 : charW_, 0), romBg);
                        p.fillRect(ascRect, romBg);
                        fg = romFg;
                    }
                    break;
                case DEBUGGER_MEM_INACCESSIBLE:
                    hexText = QStringLiteral("??");
                    ascChar = QChar('?');
                    p.fillRect(hexRect.adjusted(0, 0, (i == 7) ? charW_ * 2 : charW_, 0), inaccessibleBg);
                    p.fillRect(ascRect, inaccessibleBg);
                    fg = inaccessibleFg;
                    break;
                default:
                    hexText = QStringLiteral("--");
                    ascChar = QChar(' ');
                    fg      = unmappedFg;
                    break;
            }

            const uint32_t addr = rowAddr + i;
            if (addr >= selectionStart() && addr <= selectionEnd()) {
                /* A translucent highlight, over whatever class was drawn. */
                QColor selBg = pal.color(QPalette::Highlight);
                selBg.setAlpha(120);
                p.fillRect(hexRect.adjusted(0, 0, (i == 7) ? charW_ * 2 : charW_, 0), selBg);
                p.fillRect(ascRect, selBg);
            }
            if (addr == sel_) {
                QPen pen(pal.color(QPalette::Highlight));
                pen.setWidth(2);
                p.setPen(pen);
                p.drawRect(hexRect.adjusted(-1, 0, 0, -1));
                p.drawRect(ascRect.adjusted(-1, 0, 0, -1));
                if (nibble_)
                    hexText = QString::asprintf("%X_", editVal_ >> 4);
            }

            p.setPen(fg);
            p.drawText(hx, y + ascent, hexText);
            p.drawText(ax, y + ascent, QString(ascChar));
        }
    }
}

int
MemoryHexView::hitTest(const QPoint &pos, uint32_t *addr) const
{
    const int xoff = -horizontalScrollBar()->value();
    const int hexX = xoff + charW_ * 10;
    const int ascX = hexX + charW_ * ((BYTES_PER_ROW * 3) + 2);
    const int row  = pos.y() / lineH_;
    int       col  = -1;

    if ((pos.x() >= hexX) && (pos.x() < (ascX - charW_ * 2))) {
        int c = (pos.x() - hexX) / charW_;
        if (c >= 25) /* the gap after the eighth byte */
            c--;
        col = qMin(c / 3, BYTES_PER_ROW - 1);
    } else if ((pos.x() >= ascX) && (pos.x() < (ascX + charW_ * BYTES_PER_ROW)))
        col = (pos.x() - ascX) / charW_;

    if (col < 0)
        return 0;

    const int64_t vtop = verticalScrollBar()->value();
    const uint32_t rowAddr = virtualRowToAddr(vtop + row);
    *addr = rowAddr + col;
    return 1;
}

void
MemoryHexView::mousePressEvent(QMouseEvent *event)
{
    uint32_t addr;
    setFocus(Qt::MouseFocusReason);
    if (event->button() == Qt::LeftButton && hitTest(event->pos(), &addr)) {
        dragging_ = true;
        setSelection(addr, event->modifiers().testFlag(Qt::ShiftModifier));
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void
MemoryHexView::mouseMoveEvent(QMouseEvent *event)
{
    /* Extend the selection while the left button is held. */
    if (dragging_ && (event->buttons() & Qt::LeftButton)) {
        uint32_t addr;
        if (hitTest(event->pos(), &addr) && (addr != sel_))
            setSelection(addr, true);
    }
    QAbstractScrollArea::mouseMoveEvent(event);
}

void
MemoryHexView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        dragging_ = false;
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void
MemoryHexView::moveSelection(int64_t delta, bool extend)
{
    /* Move in the dense virtual address space so navigation skips unmapped. */
    int64_t vrow = addrToVirtualRow(sel_);
    int     col  = sel_ % BYTES_PER_ROW;
    if (vrow < 0) {
        /* Currently on unmapped; snap to nearest mapped or stay. */
        setSelection(sel_, extend);
        return;
    }
    int64_t voff = vrow * BYTES_PER_ROW + col + delta;
    if (voff < 0)
        voff = 0;
    uint64_t maxOff = totalMappedBytes_ - 1;
    if ((uint64_t) voff > maxOff)
        voff = (int64_t) maxOff;

    int64_t newVrow = voff / BYTES_PER_ROW;
    int     newCol  = (int) (voff % BYTES_PER_ROW);
    uint32_t newAddr = virtualRowToAddr(newVrow) + newCol;
    setSelection(newAddr, extend);
    ensureVisible(newAddr);
}

void
MemoryHexView::keyPressEvent(QKeyEvent *event)
{
    const bool extend = event->modifiers().testFlag(Qt::ShiftModifier);
    switch (event->key()) {
        case Qt::Key_Left:
            moveSelection(-1, extend);
            return;
        case Qt::Key_Right:
            moveSelection(1, extend);
            return;
        case Qt::Key_Up:
            moveSelection(-BYTES_PER_ROW, extend);
            return;
        case Qt::Key_Down:
            moveSelection(BYTES_PER_ROW, extend);
            return;
        case Qt::Key_PageUp:
            moveSelection(-(int64_t) visibleRows() * BYTES_PER_ROW, extend);
            return;
        case Qt::Key_PageDown:
            moveSelection((int64_t) visibleRows() * BYTES_PER_ROW, extend);
            return;
        case Qt::Key_Home:
            moveSelection(-(int64_t) (sel_ % BYTES_PER_ROW), extend);
            return;
        case Qt::Key_End:
            moveSelection(BYTES_PER_ROW - 1 - (sel_ % BYTES_PER_ROW), extend);
            return;
        case Qt::Key_C:
            if (event->modifiers() & Qt::ControlModifier) {
                copySelection(event->modifiers() & Qt::ShiftModifier);
                return;
            }
            break;
        case Qt::Key_Escape:
            if (nibble_) {
                nibble_ = 0;
                viewport()->update();
                return;
            }
            if (sel_ != anchor_) {
                anchor_ = sel_;
                emit rangeReport(selectionText());
                viewport()->update();
                return;
            }
            break;
        default:
            break;
    }

    bool      ok    = false;
    const int digit = event->text().toInt(&ok, 16);
    if (!ok || (event->text().size() != 1) || (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) {
        QAbstractScrollArea::keyPressEvent(event);
        return;
    }

    /* Only RAM and video memory can be written; the cached class is what
       is on screen. */
    const uint32_t idx = sel_ - cacheAddr_;
    if ((idx >= (uint32_t) cls_.size()) || !writable(cls_[idx])) {
        QApplication::beep();
        emit status(tr("Only RAM and video memory can be written."));
        return;
    }

    if (!nibble_) {
        editVal_ = (uint8_t) (digit << 4);
        nibble_  = 1;
        viewport()->update();
        return;
    }

    editVal_ |= (uint8_t) digit;
    nibble_ = 0;
    if (writeByte(sel_, editVal_))
        moveSelection(1, false);
}

bool
MemoryHexView::writeByte(uint32_t addr, uint8_t val)
{
    int written = 0;
    if (MemoryViewer::lock()) {
        written = debugger_mem_write(space_, addr, val);
        MemoryViewer::unlock();
    }
    if (!written) {
        QApplication::beep();
        emit status(QString::asprintf("%08X: ", addr) + tr("not written (not writable RAM or video memory, or the emulator is busy)."));
    } else
        emit memoryWritten();
    refresh();
    return written != 0;
}

/* Write a byte over a range; returns how many made it through. A page at a
   time, letting the emulator run in between, so a large fill does not
   hold it up for long. */
uint64_t
MemoryHexView::writeRange(uint32_t start, uint64_t len, uint8_t val)
{
    uint64_t written = 0;
    uint64_t done    = 0;
    while (done < len) {
        const uint64_t addr = (uint64_t) start + done;
        const uint64_t n    = std::min<uint64_t>(len - done, 0x1000 - (addr & 0xfff));
        if (!MemoryViewer::lock()) {
            QApplication::beep();
            emit status(tr("The emulator is busy; try again."));
            break;
        }
        for (uint64_t i = 0; i < n; i++)
            written += debugger_mem_write(space_, (uint32_t) (addr + i), val);
        MemoryViewer::unlock();
        done += n;
    }
    if (written > 0)
        emit memoryWritten();
    refresh();
    return written;
}

/* Copy the selected bytes to the clipboard, as hex or ASCII. */
void
MemoryHexView::copySelection(bool ascii)
{
    /* A selection the whole address space would not fit; cap the copy. */
    const uint64_t selLen = selectionLen();
    const uint64_t count  = std::min<uint64_t>(selLen, 0x1000000ULL);
    const uint64_t start  = selectionStart();
    QString        text;
    uint64_t       unreadable = 0;

    /* A chunk at a time, letting the emulator run in between. */
    constexpr uint32_t chunk = 0x10000;
    QVector<uint8_t>   data(chunk);
    QVector<uint8_t>   cls(chunk);
    uint64_t           done = 0;
    while (done < count) {
        const uint32_t n = (uint32_t) std::min<uint64_t>(chunk, count - done);
        if (!MemoryViewer::lock()) {
            emit status(tr("The emulator is busy; try again."));
            return;
        }
        debugger_mem_read(space_, (uint32_t) (start + done), n, data.data(), cls.data());
        MemoryViewer::unlock();
        for (uint32_t i = 0; i < n; i++) {
            const uint8_t c = cls[i];
            if (ascii) {
                const uint8_t v = data[i];
                text += (readable(c) && (v >= 0x20) && (v < 0x7f)) ? QChar(v) : QChar('.');
                if (!readable(c))
                    unreadable++;
            } else {
                text += readable(c) ? QString::asprintf("%02X ", data[i]) : QStringLiteral("-- ");
                if (!readable(c))
                    unreadable++;
            }
        }
        done += n;
    }

    if (!ascii && text.endsWith(QLatin1Char(' ')))
        text.chop(1);
    QApplication::clipboard()->setText(text);

    QString msg = tr("Copied %1 bytes from %2 to the clipboard").arg(count).arg(QString::asprintf("%08X", (uint32_t) start));
    if (unreadable)
        msg += tr(" (%1 could not be read)").arg(unreadable);
    if (count < selLen)
        msg += tr(" of a %1 byte selection").arg(selLen);
    emit status(msg + QLatin1Char('.'));
}

/* Search mapped memory for a run of bytes. Forward scans the bytes after
   the cursor onward (wrapping); backward scans the runs whose last byte
   lies before the cursor, then wraps. From and to bound the scan to an
   address range (both inclusive). A chunk at a time, letting the
   emulator run in between, with an edge of already-read bytes kept so a
   match crossing the border between two chunks is still seen. Only a hit
   calls selectRange(), so a search that fails — nothing to scan, the
   emulator busy, a cancel, or no match — leaves the selection and the
   view exactly where they were. */
bool
MemoryHexView::find(const QByteArray &pattern, bool forward, uint32_t from, uint32_t to)
{
    const int plen = pattern.size();
    if (!plen || searching_)
        return false;

    /* The ranges to scan: the mapped ones, clipped to the wanted span. */
    QVector<MappedRange> scan;
    const bool full = (from == 0) && (to == 0xffffffffU);
    for (const auto &r : mappedRanges_) {
        const uint64_t start = std::max<uint64_t>(r.start, from);
        const uint64_t last  = std::min<uint64_t>((uint64_t) r.start + r.length - 1, to);
        if (last >= start)
            scan.append(MappedRange{(uint32_t) start, (uint32_t) (last - start + 1)});
    }

    if (scan.isEmpty()) {
        emit status(full ? tr("There is no mapped memory to search.")
                         : tr("There is no mapped memory in the requested range."));
        return false;
    }
    if (plen > 0x10000) {
        emit status(tr("The search is limited to %1 bytes.").arg(0x10000));
        return false;
    }

    searching_ = true;

    uint64_t scanTotal = 0;
    for (const auto &r : scan)
        scanTotal += r.length;
    const int nr = (int) scan.size();

    /* The range and address where the scan starts. Forward starts at the
       first scanned byte after the cursor (the cursor usually sits on the
       match just found, and the next one is wanted), backward before it;
       past either end, wrap round. */
    int      startIdx = -1;
    uint32_t startPos = 0;
    if (forward) {
        const uint32_t from = sel_ + 1;
        for (int i = 0; i < nr; i++) {
            const auto &r = scan[i];
            if ((uint64_t) from < (uint64_t) r.start) {
                startIdx = i;
                startPos = r.start;
                break;
            }
            if ((uint64_t) r.start + r.length > (uint64_t) from) {
                startIdx = i;
                startPos = from;
                break;
            }
        }
        if (startIdx < 0) { /* at or past the last scanned byte */
            startIdx = 0;
            startPos = scan[0].start;
        }
    } else {
        const uint32_t limit = sel_ - 1; /* matches end before the cursor */
        for (int i = nr - 1; i >= 0; i--) {
            const auto &r = scan[i];
            if (((uint64_t) limit >= (uint64_t) r.start) && ((uint64_t) limit < ((uint64_t) r.start + r.length))) {
                startIdx = i;
                startPos = limit;
                break;
            }
        }
        if (startIdx < 0) { /* before the first scanned byte */
            startIdx = nr - 1;
            startPos = (uint32_t) ((uint64_t) scan[nr - 1].start + scan[nr - 1].length - 1);
        }
    }

    QVector<uint8_t> rdata(0x10000), rcls(0x10000);
    QByteArray       buf, clsBuf;
    uint32_t         bufBase = 0; /* the address of buf[0] */
    const int        keep    = plen - 1;

    QProgressDialog progress(tr("Searching memory…"), tr("Cancel"), 0,
                             (int) qMin<uint64_t>(0x7fffffff, (scanTotal + 0xffff) / 0x10000), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);

    int  chunkNo = 0;
    bool found   = false;

    /* Through the ranges once, in the scan's direction: from the cursor to
       the end of the range, then the beginning. The first range is cut to
       the scan's side of the cursor, so no match reaches across it. */
    for (int k = 0; !found && (k < nr); k++) {
        const int   idx = forward ? ((startIdx + k) % nr) : ((startIdx - k + nr) % nr);
        const auto &range = scan[idx];
        uint64_t    lo    = (uint64_t) range.start;
        uint64_t    hi    = (uint64_t) range.start + range.length;

        if (k == 0) {
            if (forward)
                lo = qMax<uint64_t>(lo, startPos);
            else
                hi = qMin<uint64_t>(hi, (uint64_t) startPos + 1);
        }

        if (hi <= lo)
            continue;

        buf.clear();
        clsBuf.clear();
        bufBase = (uint32_t) lo;

        if (forward) {
            for (uint64_t pos = lo; pos < hi;) {
                const uint32_t n = (uint32_t) std::min<uint64_t>(hi - pos, 0x10000ULL);
                if (!MemoryViewer::lock()) {
                    emit status(tr("The emulator is busy; try again."));
                    searching_ = false;
                    return false;
                }
                debugger_mem_read(space_, (uint32_t) pos, n, rdata.data(), rcls.data());
                MemoryViewer::unlock();
                buf.append((const char *) rdata.constData(), n);
                clsBuf.append((const char *) rcls.constData(), n);
                progress.setValue(qMin(++chunkNo, progress.maximum()));
                if (progress.wasCanceled()) {
                    emit status(tr("The search was cancelled. The selection did not move."));
                    searching_ = false;
                    return false;
                }

                int hit = -1;
                for (int p = 0; (p + plen) <= buf.size(); p++) {
                    if (matchAt(buf.constData(), clsBuf.constData(), p, pattern)) {
                        hit = p;
                        break;
                    }
                }
                if (hit >= 0) {
                    const uint32_t at = bufBase + (uint32_t) hit;
                    selectRange(at, (uint32_t) plen, true);
                    emit status(tr("Found at %1.").arg(QString::asprintf("%08X", at)));
                    found = true;
                    break;
                }

                if (buf.size() > keep) {
                    const int drop = buf.size() - keep;
                    buf.remove(0, drop);
                    clsBuf.remove(0, drop);
                    bufBase += (uint32_t) drop;
                }
                pos += n;
            }
        } else {
            for (uint64_t top = hi; top > lo;) {
                const uint32_t n = (uint32_t) std::min<uint64_t>(top - lo, 0x10000ULL);
                top -= n;
                if (!MemoryViewer::lock()) {
                    emit status(tr("The emulator is busy; try again."));
                    searching_ = false;
                    return false;
                }
                debugger_mem_read(space_, (uint32_t) top, n, rdata.data(), rcls.data());
                MemoryViewer::unlock();
                buf.prepend((const char *) rdata.constData(), n);
                clsBuf.prepend((const char *) rcls.constData(), n);
                bufBase = (uint32_t) top;
                progress.setValue(qMin(++chunkNo, progress.maximum()));
                if (progress.wasCanceled()) {
                    emit status(tr("The search was cancelled. The selection did not move."));
                    searching_ = false;
                    return false;
                }

                int hit = -1;
                for (int p = buf.size() - plen; p >= 0; p--) {
                    if (matchAt(buf.constData(), clsBuf.constData(), p, pattern)) {
                        hit = p;
                        break;
                    }
                }
                if (hit >= 0) {
                    const uint32_t at = bufBase + (uint32_t) hit;
                    selectRange(at, (uint32_t) plen, false);
                    emit status(tr("Found at %1.").arg(QString::asprintf("%08X", at)));
                    found = true;
                    break;
                }

                if (buf.size() > keep) {
                    buf.truncate(keep);
                    clsBuf.truncate(keep);
                }
            }
        }
    }

    searching_ = false;
    if (!found) {
        emit status(tr("Not found. The selection did not move."));
        return false;
    }
    return found;
}

/* Fill the selected bytes with one value. */
void
MemoryHexView::fillSelection()
{
    const uint64_t selLen = selectionLen();
    const uint64_t count  = std::min<uint64_t>(selLen, 0x1000000ULL);
    const uint32_t start  = selectionStart();

    bool          ok   = false;
    const QString text = QInputDialog::getText(this, tr("Fill selection"),
                                               tr("Fill %1 bytes from %2 with (hex):")
                                                   .arg(count)
                                                   .arg(QString::asprintf("%08X", start)),
                                               QLineEdit::Normal, QStringLiteral("00"), &ok);
    if (!ok)
        return;
    const uint32_t val = text.trimmed().toUInt(&ok, 16);
    if (!ok || (val > 0xff)) {
        emit status(tr("Enter a hex byte from 00 to FF."));
        return;
    }

    const uint64_t written = writeRange(start, count, (uint8_t) val);
    QString        msg = tr("Filled %1 of %2 bytes with %3 (%4 were not writable RAM or video memory).")
                          .arg(written)
                          .arg(count)
                          .arg(QString::asprintf("%02X", val))
                          .arg(count - written);
    if (count < selLen)
        msg += tr(" Selected: %1 bytes (%2 were skipped).").arg(selLen).arg(selLen - count);
    emit status(msg);
}

void
MemoryHexView::mouseDoubleClickEvent(QMouseEvent *event)
{
    uint32_t addr;
    if (!hitTest(event->pos(), &addr))
        return;
    setSelection(addr, false);

    const uint32_t idx = addr - cacheAddr_;
    if ((idx >= (uint32_t) cls_.size()) || !writable(cls_[idx])) {
        QApplication::beep();
        emit status(tr("Only RAM and video memory can be written."));
        return;
    }

    bool          ok   = false;
    const QString text = QInputDialog::getText(this, tr("Edit byte"), QString::asprintf("%08X:", addr), QLineEdit::Normal,
                                               QString::asprintf("%02X", data_[idx]), &ok);
    if (!ok)
        return;
    const uint32_t val = text.trimmed().toUInt(&ok, 16);
    if (!ok || (val > 0xff)) {
        emit status(tr("Enter a hex byte from 00 to FF."));
        return;
    }
    writeByte(addr, (uint8_t) val);
}

void
MemoryHexView::contextMenuEvent(QContextMenuEvent *event)
{
    uint32_t addr;
    /* Clicking outside the selection starts a new one; inside keeps it. */
    if (hitTest(event->pos(), &addr) && ((addr < selectionStart()) || (addr > selectionEnd())))
        setSelection(addr, false);

    QMenu    menu(this);
    QAction *copy    = menu.addAction(tr("Copy selection (hex)"));
    QAction *copyAsc = menu.addAction(tr("Copy selection (ASCII)"));
    QAction *fill = menu.addAction(tr("Fill selection…"));
    menu.addSeparator();
    QAction *addrAct = menu.addAction(tr("Copy address"));
    QAction *dis     = menu.addAction(tr("Disassemble here"));
    QAction *dump    = menu.addAction(tr("Dump memory from here…"));
    dis->setEnabled(space_ == DEBUGGER_SPACE_LINEAR);

    QAction *chosen = menu.exec(event->globalPos());
    if (chosen == copy)
        copySelection(false);
    else if (chosen == copyAsc)
        copySelection(true);
    else if (chosen == fill)
        fillSelection();
    else if (chosen == addrAct)
        QApplication::clipboard()->setText(QString::asprintf("%08X", sel_));
    else if (chosen == dis)
        emit disassembleRequested(sel_);
    else if (chosen == dump)
        emit dumpRequested(selectionStart(), selectionLen());
}

/* ---- MemoryViewer ---- */

/* Nested locks only count: a refresh takes the lock once for all its
   parts, so it waits for the emulator at most once. */
static int lockDepth = 0;

bool
MemoryViewer::lock()
{
    if (lockDepth > 0) {
        lockDepth++;
        return true;
    }
    if (!startblit_timeout(250))
        return false;
    /* A hard reset is freeing the memory this would read. */
    if (debugger_resetting()) {
        endblit();
        return false;
    }
    lockDepth = 1;
    return true;
}

void
MemoryViewer::unlock()
{
    if (--lockDepth == 0)
        endblit();
}

MemoryViewer::MemoryViewer(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Memory viewer"));
    setWindowFlags(windowFlags() | Qt::WindowMinMaxButtonsHint);
    setAttribute(Qt::WA_DeleteOnClose);

    /* A single toggle button, matching the main toolbar: raised with the
       pause icon while the guest is running, depressed with the play
       (run) icon while it is paused. */
    runBtn_ = new QPushButton(this);
    runBtn_->setCheckable(true);
    runBtn_->setShortcut(QKeySequence(Qt::Key_F5));
    runBtn_->setAccessibleName(tr("Pause / Resume"));
    /* Icon and tooltip are set from the state in updateRunButton(). */

    auto *stepBtn = new QPushButton(this);
    stepBtn->setIcon(QIcon(":/settings/qt/icons/fast_forward.ico"));
    stepBtn->setAccessibleName(tr("Step"));
    stepBtn->setShortcut(QKeySequence(Qt::Key_F11));
    stepBtn->setToolTip(tr("Run the given number of instructions (F11)"));
    stepCount_ = new QSpinBox(this);
    stepCount_->setRange(1, 1000000);
    stepCount_->setValue(1);
    stepCount_->setToolTip(tr("Instructions per step"));

    spaceBox_ = new QComboBox(this);
    spaceBox_->addItem(tr("Physical"), DEBUGGER_SPACE_PHYSICAL);
    spaceBox_->addItem(tr("Linear"), DEBUGGER_SPACE_LINEAR);
    addrEdit_ = new QLineEdit(this);
    addrEdit_->setPlaceholderText(tr("Address, register or seg:off"));
    auto *goBtn = new QPushButton(tr("Go"), this);
    liveBox_    = new QCheckBox(tr("Live update"), this);
    liveBox_->setChecked(true);
    auto *dumpBtn = new QPushButton(tr("Dump…"), this);
    auto *commandsBtn = new QPushButton(tr("Commands"), this);
    commandsBtn->setCheckable(true);
    commandsBtn->setChecked(true);
    commandsBtn->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
    commandsBtn->setToolTip(tr("Show or hide debugger commands (%1)").arg(QKeySequence(QStringLiteral("Ctrl+D")).toString(QKeySequence::NativeText)));

    auto *bar = new QHBoxLayout;
    bar->addWidget(runBtn_);
    bar->addWidget(stepBtn);
    bar->addWidget(stepCount_);
    bar->addSpacing(12);
    bar->addWidget(spaceBox_);
    bar->addWidget(addrEdit_, 1);
    bar->addWidget(goBtn);
    bar->addWidget(liveBox_);
    bar->addWidget(dumpBtn);
    bar->addWidget(commandsBtn);

    hex_ = new MemoryHexView(this);

    /* The search bar. Bytes can be given as raw hex pairs, as text, or as
       a byte, word or dword value in the guest's little-endian order. */
    searchTypeBox_ = new QComboBox(this);
    searchTypeBox_->addItem(tr("Hex bytes"), QStringLiteral("hex"));
    searchTypeBox_->addItem(tr("ASCII text"), QStringLiteral("ascii"));
    searchTypeBox_->addItem(tr("Value, byte"), QStringLiteral("b"));
    searchTypeBox_->addItem(tr("Value, word"), QStringLiteral("w"));
    searchTypeBox_->addItem(tr("Value, dword"), QStringLiteral("d"));
    searchTypeBox_->setToolTip(tr("What to look for: raw hex bytes, text, or a hex value stored little-endian, as in the hex view."));
    searchEdit_ = new QLineEdit(this);
    searchEdit_->setClearButtonEnabled(true);
    searchEdit_->setPlaceholderText(tr("Search"));
    searchEdit_->setAccessibleName(tr("Memory search"));
    searchEdit_->setToolTip(tr("%1 focuses this box; Enter or F3 finds the next match, %2 the previous.").arg(QKeySequence(QKeySequence::Find).toString(QKeySequence::NativeText), QKeySequence(QStringLiteral("Shift+F3")).toString(QKeySequence::NativeText)));
    auto *searchPrevBtn = new QPushButton(tr("Find previous"), this);
    searchPrevBtn->setToolTip(tr("Search upwards from the selection (%1)").arg(QKeySequence(QStringLiteral("Shift+F3")).toString(QKeySequence::NativeText)));
    searchPrevBtn->setShortcut(QKeySequence(QStringLiteral("Shift+F3")));
    auto *searchNextBtn = new QPushButton(tr("Find next"), this);
    searchNextBtn->setToolTip(tr("Search downwards from the selection (F3)"));
    searchNextBtn->setShortcut(QKeySequence(Qt::Key_F3));
    auto *rangeBtn = new QPushButton(tr("Range…"), this);
    rangeBtn->setCheckable(true);
    rangeBtn->setToolTip(tr("Search within an address range instead of all memory"));
    rangeFromEdit_ = new QLineEdit(this);
    rangeFromEdit_->setPlaceholderText(tr("From"));
    rangeFromEdit_->setToolTip(tr("Where the search starts (hex, register or seg:off; empty means the first mapped byte; . means the selection start)."));
    rangeToEdit_ = new QLineEdit(this);
    rangeToEdit_->setPlaceholderText(tr("To (inclusive)"));
    rangeToEdit_->setToolTip(tr("Where the search ends, that address included (hex, register or seg:off; empty means the last mapped byte; . means the selection end)."));

    auto *rangeBar = new QWidget(this);
    auto *rangeLayout = new QHBoxLayout(rangeBar);
    rangeLayout->setContentsMargins(0, 0, 0, 0);
    rangeLayout->addWidget(new QLabel(tr("Range from"), this));
    rangeLayout->addWidget(rangeFromEdit_, 1);
    rangeLayout->addWidget(new QLabel(tr("to"), this));
    rangeLayout->addWidget(rangeToEdit_, 1);
    rangeBar->setVisible(false);

    auto *searchBar = new QHBoxLayout;
    searchBar->addWidget(searchTypeBox_);
    searchBar->addWidget(searchEdit_, 1);
    searchBar->addWidget(rangeBtn);
    searchBar->addWidget(searchPrevBtn);
    searchBar->addWidget(searchNextBtn);

    /* The legend. */
    auto *legend = new QHBoxLayout;
    auto  swatch = [this, legend](const QString &text, const QString &style) {
        auto *l = new QLabel(text, this);
        l->setStyleSheet(style + QStringLiteral(" padding: 1px 6px; border: 1px solid palette(mid);"));
        legend->addWidget(l);
    };
    swatch(tr("RAM"), QStringLiteral(""));
    swatch(tr("Mapped, not RAM"), QStringLiteral("background-color: #ffe060; color: black;"));
    swatch(tr("Unmapped") + QStringLiteral(" (--)"), QStringLiteral("color: #909090;"));
    swatch(tr("Inaccessible") + QStringLiteral(" (?\?)"), QStringLiteral("background-color: #c00000; color: white;"));
    legend->addStretch(1);
    auto *legendNote = new QLabel(tr("Inaccessible: only device handlers answer there (reading would have side effects), or the linear page is not present."), this);
    legendNote->setWordWrap(true);
    legendNote->setStyleSheet(QStringLiteral("color: palette(dark);"));

    auto *left       = new QWidget(this);
    auto *leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->addLayout(searchBar);
    leftLayout->addWidget(rangeBar);
    leftLayout->addWidget(hex_, 1);
    leftLayout->addLayout(legend);
    leftLayout->addWidget(legendNote);

    cpuText_ = new QPlainTextEdit(this);
    cpuText_->setReadOnly(true);
    cpuText_->setFont(monoFont());
    cpuText_->setLineWrapMode(QPlainTextEdit::NoWrap);
    auto *cpuBox    = new QGroupBox(tr("Processor"), this);
    auto *cpuLayout = new QVBoxLayout(cpuBox);
    cpuLayout->addWidget(cpuText_);

    disasmEdit_ = new QLineEdit(this);
    disasmEdit_->setPlaceholderText(tr("Linear address, register or seg:off"));
    followBox_ = new QCheckBox(tr("Follow CS:IP"), this);
    followBox_->setChecked(true);
    auto *disGo = new QPushButton(tr("Go"), this);
    disasm_     = new QTreeWidget(this);
    disasm_->setColumnCount(5);
    disasm_->setHeaderLabels({ QString(), tr("Address"), tr("Bytes"), tr("Instruction"), tr("Note") });
    disasm_->setRootIsDecorated(false);
    disasm_->setUniformRowHeights(true);
    disasm_->setFont(monoFont());
    disasm_->setToolTip(tr("Double-click a line to set or clear a breakpoint there"));
    auto *disBox    = new QGroupBox(tr("Disassembly"), this);
    auto *disLayout = new QVBoxLayout(disBox);
    auto *disBar    = new QHBoxLayout;
    disBar->addWidget(disasmEdit_, 1);
    disBar->addWidget(disGo);
    disBar->addWidget(followBox_);
    disLayout->addLayout(disBar);
    disLayout->addWidget(disasm_, 1);
#ifndef USE_DISASM
    disBox->setEnabled(false);
    disBox->setTitle(tr("Disassembly (not available in this build)"));
#endif

    auto *right = new QSplitter(Qt::Vertical, this);
    right->addWidget(cpuBox);
    right->addWidget(disBox);
    right->setStretchFactor(1, 1);

    auto *split = new QSplitter(Qt::Horizontal, this);
    split->addWidget(left);
    split->addWidget(right);
    split->setStretchFactor(0, 0);
    split->setStretchFactor(1, 1);
    split->setSizes({ hex_->minimumWidth(), hex_->minimumWidth() });
    right->setSizes({ 360, 440 });

    /* The status row: the guest's state at the left; at the right, the
       latest message (an error, warning or result) then the selection's
       range at the corner. Only the message may not push the window
       wider with long text: it is clipped, and the tooltip carries it
       whole. The range is short, so it stays sized to its text. */
    statusLabel_  = new QLabel(this);
    messageLabel_ = new QLabel(this);
    rangeLabel_   = new QLabel(this);
    messageLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    rangeLabel_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    messageLabel_->setAccessibleName(tr("Viewer message"));
    rangeLabel_->setAccessibleName(tr("Selected range"));

    auto *commandBox = new QGroupBox(tr("Debugger commands"), this);
    auto *commandLayout = new QVBoxLayout(commandBox);
    commandOutput_ = new QPlainTextEdit(commandBox);
    commandOutput_->setObjectName(QStringLiteral("debuggerCommandOutput"));
    commandOutput_->setReadOnly(true);
    commandOutput_->setFont(monoFont());
    commandOutput_->setLineWrapMode(QPlainTextEdit::NoWrap);
    commandOutput_->setMaximumBlockCount(4096);
    commandOutput_->setAccessibleName(tr("Debugger command output"));
    commandInput_ = new QLineEdit(commandBox);
    commandInput_->setObjectName(QStringLiteral("debuggerCommandInput"));
    commandInput_->setFont(monoFont());
    commandInput_->setAccessibleName(tr("Debugger command"));
    commandInput_->setPlaceholderText(tr("help — commands; Up/Down — history; . — selected address"));
    commandInput_->installEventFilter(this);
    commandLayout->addWidget(commandOutput_, 1);
    commandLayout->addWidget(commandInput_);
    commandOutput_->appendPlainText(tr("Commands share the memory viewer's address space and selection. Type help for commands."));
    auto *panes = new QSplitter(Qt::Vertical, this);
    panes->addWidget(split);
    panes->addWidget(commandBox);
    panes->setStretchFactor(0, 1);
    panes->setSizes({ 580, 180 });
    connect(commandInput_, &QLineEdit::returnPressed, this, &MemoryViewer::executeCommand);
    connect(commandsBtn, &QPushButton::toggled, this, [this, commandBox](bool visible) {
        commandBox->setVisible(visible);
        if (visible)
            commandInput_->setFocus();
    });

    auto *statusRow = new QHBoxLayout;
    statusRow->addWidget(statusLabel_);
    /* The message takes the middle with stretch 1: spare width goes to
       it, so the range at the right keeps its end of the row. Its
       Ignored policy means it is allotted none of it when the row is
       tight, and what does not fit is clipped. */
    statusRow->addWidget(messageLabel_, 1);
    statusRow->addSpacing(12);
    statusRow->addWidget(rangeLabel_);

    auto *layout = new QVBoxLayout(this);
    layout->addLayout(bar);
    layout->addWidget(panes, 1);
    layout->addLayout(statusRow);

    // Return in an editor must not also activate a dialog default button.
    for (auto *button : findChildren<QPushButton *>())
        button->setAutoDefault(false);

    resize(1400, 820);

    connect(runBtn_, &QPushButton::clicked, this, &MemoryViewer::onRunToggle);
    connect(stepBtn, &QPushButton::clicked, this, &MemoryViewer::onStep);
    connect(goBtn, &QPushButton::clicked, this, &MemoryViewer::onGo);
    connect(addrEdit_, &QLineEdit::returnPressed, this, &MemoryViewer::onGo);
    connect(spaceBox_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &MemoryViewer::onSpaceChanged);
    connect(dumpBtn, &QPushButton::clicked, this, [this]() { onDump(hex_->selectionStart(), hex_->selectionLen()); });
    connect(disGo, &QPushButton::clicked, this, &MemoryViewer::onDisasmGo);
    connect(disasmEdit_, &QLineEdit::returnPressed, this, &MemoryViewer::onDisasmGo);
    connect(followBox_, &QCheckBox::toggled, this, [this](bool) { refreshDisasm(); });
    connect(disasm_, &QTreeWidget::itemDoubleClicked, this, &MemoryViewer::onDisasmItemActivated);
    connect(hex_, &MemoryHexView::status, this, &MemoryViewer::notice);
    connect(hex_, &MemoryHexView::rangeReport, this, [this](const QString &text) {
        rangeLabel_->setText(text);
        rangeLabel_->setToolTip(text);
    });
    connect(hex_, &MemoryHexView::dumpRequested, this, &MemoryViewer::onDump);
    connect(hex_, &MemoryHexView::memoryWritten, this, &MemoryViewer::refreshDisasm);
    connect(hex_, &MemoryHexView::disassembleRequested, this, [this](uint32_t addr) {
        followBox_->setChecked(false);
        disasmAddr_ = addr;
        disasmEdit_->setText(QString::asprintf("%08X", addr));
        refreshDisasm();
    });
    auto *findShortcut = new QShortcut(QKeySequence::Find, this);
    findShortcut->setContext(Qt::WidgetWithChildrenShortcut);
    connect(findShortcut, &QShortcut::activated, this, [this]() {
        searchEdit_->setFocus();
        searchEdit_->selectAll();
    });
    connect(searchEdit_, &QLineEdit::returnPressed, this, [this]() { onSearch(true); });
    connect(rangeBtn, &QPushButton::toggled, this, [this, rangeBar](bool visible) {
        rangeBar->setVisible(visible);
        if (visible)
            rangeFromEdit_->setFocus();
    });
    connect(searchNextBtn, &QPushButton::clicked, this, [this]() { onSearch(true); });
    connect(searchPrevBtn, &QPushButton::clicked, this, [this]() { onSearch(false); });

    /* Attaching turns off the recompiler for as long as the window is open. */
    debugger_attach(1);
    lastStops_ = debugger_stop_count();

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &MemoryViewer::onPoll);
    timer_->start(100);

    /* Build the mapped-range list for the initial (Physical) space before
       the first goTo/refresh, otherwise every row collapses to address 0. */
    hex_->setSpace(spaceBox_->itemData(0).toInt());
    hex_->goTo(0);
    refreshAll();
}

MemoryViewer::~MemoryViewer()
{
    debugger_attach(0);
}

void
MemoryViewer::closeEvent(QCloseEvent *event)
{
    timer_->stop();
    debugger_attach(0);
    QDialog::closeEvent(event);
}

void
MemoryViewer::onRunToggle()
{
    /* Toggle based on the current debugger state, not the button's
       checked property (which the click has already flipped). */
    if (debugger_get_state() == DEBUGGER_BREAK)
        debugger_continue();
    else
        debugger_pause();
    updateStatus();
}

void
MemoryViewer::onStep()
{
    debugger_step(stepCount_->value());
    updateStatus();
}

/* Raised with the pause icon while running; depressed with the play
   icon while paused, matching the main window toolbar. */
void
MemoryViewer::updateRunButton()
{
    const bool stopped = (debugger_get_state() == DEBUGGER_BREAK);
    runBtn_->setChecked(stopped);
    if (stopped) {
        runBtn_->setIcon(QIcon(":/menuicons/qt/icons/run.ico"));
        runBtn_->setToolTip(tr("Let the processor run (F5)"));
    } else {
        runBtn_->setIcon(QIcon(":/menuicons/qt/icons/pause.ico"));
        runBtn_->setToolTip(tr("Stop the processor at the next instruction (F5)"));
    }
}

void
MemoryViewer::onSpaceChanged(int index)
{
    hex_->setSpace(spaceBox_->itemData(index).toInt());
}

void
MemoryViewer::onGo()
{
    uint32_t addr;
    QString  err;
    if (!parseAddress(addrEdit_->text(), hex_->space(), &addr, &err)) {
        notice(err);
        return;
    }
    hex_->goTo(addr);
}

void
MemoryViewer::onDisasmGo()
{
    uint32_t addr;
    QString  err;
    if (!parseAddress(disasmEdit_->text(), DEBUGGER_SPACE_LINEAR, &addr, &err)) {
        notice(err);
        return;
    }
    followBox_->setChecked(false);
    disasmAddr_ = addr;
    refreshDisasm();
}

void
MemoryViewer::onDisasmItemActivated(QTreeWidgetItem *item, int)
{
    if (!item)
        return;
    const uint32_t addr = item->data(1, Qt::UserRole).toUInt();
    if (debugger_breakpoint_toggle(addr) < 0)
        notice(tr("Too many breakpoints."));
    refreshDisasm();
}

void
MemoryViewer::onPoll()
{
    const int      state = debugger_get_state();
    const uint32_t stops = debugger_stop_count();

    if ((state != lastState_) || (stops != lastStops_)) {
        const bool stopped = (stops != lastStops_);
        lastState_         = state;
        lastStops_         = stops;
        updateStatus();
        if (stopped) {
            refreshAll();
            commandOutput_->appendPlainText(tr("Stopped: %1").arg(statusLabel_->text()));
            if (debugger_stop_reason() == DEBUGGER_STOP_BREAKPOINT) {
                raise();
                activateWindow();
            }
        }
        return;
    }

    if ((state != DEBUGGER_BREAK) && liveBox_->isChecked() && (++liveTicks_ >= 5)) {
        liveTicks_ = 0;
        refreshAll();
    }
}

/* What the disassembly shows, read under the lock. */
struct MemoryViewer::DisasmView {
    debugger_cpu_info_t info {};
    QVector<DisasmInsn> lines;
    QVector<bool>       bps;
    uint32_t            segBase = 0;
};

void
MemoryViewer::refreshAll()
{
    QString    cpu;
    DisasmView view;
    bool       haveCpu;
    bool       haveDisasm;

    /* One lock for every part, so they agree with each other; the widgets
       are updated after it, as the emulator waits for as long as it is
       held. */
    if (!lock()) {
        notice(tr("The emulator is busy; the view was not updated."));
        return;
    }
    hex_->refresh();
    haveCpu    = readCpu(&cpu);
    haveDisasm = readDisasm(&view);
    unlock();

    if (haveCpu)
        showCpu(cpu);
    if (haveDisasm)
        showDisasm(view);
    updateStatus();
}

/* A transient message — an error, warning or result — goes to the lower
   right of the status row, next to the selected range. */
void
MemoryViewer::notice(const QString &text)
{
    messageLabel_->setText(text);
    messageLabel_->setToolTip(text);
}

void
MemoryViewer::updateStatus()
{
    QString text;

    switch (debugger_get_state()) {
        case DEBUGGER_BREAK:
            switch (debugger_stop_reason()) {
                case DEBUGGER_STOP_BREAKPOINT:
                    text = tr("Stopped at a breakpoint.");
                    break;
                case DEBUGGER_STOP_STEP:
                    text = tr("Stopped after stepping.");
                    break;
                default:
                    text = tr("Stopped.");
                    break;
            }
            break;
        case DEBUGGER_STEP:
            text = tr("Stepping…");
            break;
        default:
            text = tr("Running.");
            break;
    }

    if (dopause)
        text += QStringLiteral(" ") + tr("The emulator is paused; resume it to run or step.");
    text += QStringLiteral(" ") + tr("The dynamic recompiler is off while this window is open.");
    statusLabel_->setText(text);
    updateRunButton();
}

bool
MemoryViewer::readCpu(QString *text)
{
    QByteArray buf(4096, '\0');

    if (!lock())
        return false;
    debugger_cpu_format(buf.data(), buf.size());
    unlock();

    *text = QString::fromLatin1(buf.constData());
    return true;
}

void
MemoryViewer::showCpu(const QString &text)
{
    const int pos = cpuText_->verticalScrollBar()->value();
    cpuText_->setPlainText(text);
    cpuText_->verticalScrollBar()->setValue(pos);
}

void
MemoryViewer::refreshCpu()
{
    QString text;

    if (readCpu(&text))
        showCpu(text);
}

bool
MemoryViewer::readDisasm(DisasmView *view)
{
#ifdef USE_DISASM
    if (!lock())
        return false;
    debugger_cpu_info(&view->info);
    {
        Disassembler dis;
        uint32_t     ip = followBox_->isChecked() ? view->info.ip : (disasmAddr_ - dis.csBase());
        if (!followBox_->isChecked() && dis.wraps() && (ip > 0xffff)) {
            /* Out of CS's reach where IP wraps at 64 KB: decode in the
               segment the address starts. */
            dis.setBase(disasmAddr_ & ~0x0f);
            ip = disasmAddr_ & 0x0f;
        }
        view->segBase = dis.csBase();
        for (int i = 0; i < DISASM_LINES; i++) {
            /* The instruction at CS:IP may already be in the prefetch queue. */
            DisasmInsn d = dis.decode(ip, (dis.csBase() == view->info.cs_base) && (ip == view->info.ip));
            view->bps.append(debugger_breakpoint_present(d.lin));
            view->lines.append(d);
            /* Past something unreadable, go on at the next byte. */
            ip = dis.next(ip, d.len);
        }
    }
    unlock();
    return true;
#else
    (void) view;
    return false;
#endif
}

void
MemoryViewer::showDisasm(const DisasmView &view)
{
    const debugger_cpu_info_t &info = view.info;

    if (followBox_->isChecked())
        disasmEdit_->setText(QString::asprintf("%04X:%0*X", info.cs_sel, info.code32 ? 8 : 4, info.ip));

    /* The rows are kept and rewritten, not made anew: a live update between
       the two clicks of a double-click (a breakpoint) would otherwise take
       the row it started on away, and the double-click with it. Each cell
       is set once, to what it shows: an unchanged value is not set again,
       and so neither repaints nor resizes anything. */
    while (disasm_->topLevelItemCount() > view.lines.size())
        delete disasm_->takeTopLevelItem(disasm_->topLevelItemCount() - 1);
    while (disasm_->topLevelItemCount() < view.lines.size())
        new QTreeWidgetItem(disasm_);

    QTreeWidgetItem *current = nullptr;
    for (int n = 0; n < view.lines.size(); n++) {
        const DisasmInsn &l         = view.lines[n];
        QTreeWidgetItem  *item      = disasm_->topLevelItem(n);
        const bool        isCurrent = (l.lin == info.pc_linear);
        QString           bytes;
        for (int i = 0; (i < l.len) && (i < 16); i++)
            bytes += QString::asprintf("%02X", l.bytes[i]);

        item->setText(0, view.bps[n] ? QStringLiteral("\u25cf") : QString());
        item->setForeground(0, QBrush(Qt::red));
        item->setBackground(0, QBrush());
        if (view.segBase == info.cs_base)
            item->setText(1, QString::asprintf("%08X  %04X:%0*X", l.lin, info.cs_sel, info.code32 ? 8 : 4, info.code32 ? l.ip : (l.ip & 0xffff)));
        else if (!info.protected_mode)
            item->setText(1, QString::asprintf("%08X  %04X:%04X", l.lin, view.segBase >> 4, l.ip & 0xffff));
        else
            item->setText(1, QString::asprintf("%08X", l.lin));
        item->setData(1, Qt::UserRole, l.lin);
        item->setText(2, bytes);
        item->setText(3, l.text);
        item->setText(4, l.note);
        item->setToolTip(3, l.note);
        item->setToolTip(4, l.note);
        for (int c = 1; c < 5; c++) {
            QBrush fg;
            if (isCurrent)
                fg = palette().brush(QPalette::HighlightedText);
            else if ((c == 3) && (l.len <= 0))
                fg = QBrush(unmappedFg);
            else if ((c == 3) && l.invalid)
                fg = QBrush(inaccessibleBg);
            item->setForeground(c, fg);
            item->setBackground(c, isCurrent ? palette().brush(QPalette::Highlight) : QBrush());
        }
        if (isCurrent)
            current = item;
    }

    /* Fitted once here, not by the header resizing to the contents: that
       measures each column over all the rows again for every cell set
       above, and took most of a second. */
    for (int c = 0; c < disasm_->columnCount(); c++)
        disasm_->resizeColumnToContents(c);
    if (current)
        disasm_->scrollToItem(current);
}

void
MemoryViewer::refreshDisasm()
{
    DisasmView view;

    if (readDisasm(&view))
        showDisasm(view);
}

/* Hex number, with an optional 0x prefix or h suffix. */
static QString
hexDigits(const QString &text)
{
    QString t = text.trimmed();
    if (t.startsWith(QStringLiteral("0x"), Qt::CaseInsensitive))
        t = t.mid(2);
    else if (t.endsWith(QLatin1Char('h'), Qt::CaseInsensitive))
        t.chop(1);
    return t;
}

static bool
parseHex(const QString &text, uint32_t *val)
{
    const QString t = hexDigits(text);
    if (t.isEmpty() || (t.size() > 8))
        return false;
    bool ok = false;
    *val    = t.toUInt(&ok, 16);
    return ok;
}

bool
MemoryViewer::parseAddress(const QString &text, int space, uint32_t *addr, QString *err)
{
    const QString t   = text.trimmed().toLower();
    const int     sep = t.indexOf(QLatin1Char(':'));
    bool          ret = false;
    uint32_t      val;

    if (t.isEmpty()) {
        *err = tr("Enter an address.");
        return false;
    }

    if (!lock()) {
        *err = tr("The emulator is busy; try again.");
        return false;
    }

    if (sep >= 0) {
        const QByteArray segName = t.left(sep).trimmed().toLatin1();
        const QByteArray offName = t.mid(sep + 1).trimmed().toLatin1();
        uint32_t         base    = 0;
        uint32_t         off     = 0;
        uint32_t         sel;

        if (debugger_register(segName.constData(), &sel, &base) && (segName.size() == 2) && (segName[1] == 's'))
            ret = true;
        else if (parseHex(QString::fromLatin1(segName), &sel) && (sel <= 0xffff)) {
            ret = debugger_selector_base((uint16_t) sel, &base);
            if (!ret)
                *err = tr("The selector cannot be looked up.");
        } else
            *err = tr("Unknown segment \"%1\".").arg(QString::fromLatin1(segName));

        if (ret) {
            if (!debugger_register(offName.constData(), &off, nullptr) && !parseHex(QString::fromLatin1(offName), &off)) {
                *err = tr("Unknown offset \"%1\".").arg(QString::fromLatin1(offName));
                ret  = false;
            }
        }

        /* seg:off is linear; the physical view wants where that is now. */
        val = base + off;
        if (ret && (space == DEBUGGER_SPACE_PHYSICAL) && !debugger_translate(val, &val)) {
            *err = tr("The linear address is not mapped to physical memory.");
            ret  = false;
        }
    } else {
        const QByteArray name = t.toLatin1();
        ret                   = debugger_register(name.constData(), &val, nullptr) || parseHex(t, &val);
        if (!ret)
            *err = tr("\"%1\" is not an address or a register.").arg(text.trimmed());
    }
    unlock();

    if (ret)
        *addr = val;
    return ret;
}

bool
MemoryViewer::eventFilter(QObject *object, QEvent *event)
{
    if (object == commandInput_ && event->type() == QEvent::KeyPress) {
        auto *key = static_cast<QKeyEvent *>(event);
        if (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down) {
            if (historyIndex_ == commandHistory_.size())
                commandDraft_ = commandInput_->text();
            historyIndex_ = qBound(0, historyIndex_ + (key->key() == Qt::Key_Up ? -1 : 1),
                                   int(commandHistory_.size()));
            commandInput_->setText(historyIndex_ == commandHistory_.size()
                                       ? commandDraft_ : commandHistory_.at(historyIndex_));
            return true;
        }
    }
    return QDialog::eventFilter(object, event);
}

void
MemoryViewer::refreshMappings()
{
    const uint32_t selected = hex_->selection();
    hex_->setSpace(hex_->space());
    hex_->goTo(selected);
    refreshAll();
}

void
MemoryViewer::executeCommand()
{
    const QString line = commandInput_->text().trimmed();
    if (line.isEmpty())
        return;
    commandInput_->clear();
    if (commandHistory_.isEmpty() || commandHistory_.last() != line)
        commandHistory_.append(line);
    if (commandHistory_.size() > 200)
        commandHistory_.removeFirst();
    historyIndex_ = commandHistory_.size();
    commandDraft_.clear();
    auto print = [this](const QString &text) { commandOutput_->appendPlainText(text); };
    print(QStringLiteral("[%1:%2] > %3").arg(spaceBox_->currentText(),
          QString::asprintf("%08X", hex_->selection()), line));
    const QStringList args = line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
    const QString cmd = args.first().toLower();
    const int n = args.size() - 1;
    auto usage = [&print](const QString &text) { print(tr("Usage: %1").arg(text)); };
    auto address = [this, &print](const QString &text, int space, uint32_t *value) {
        if (text == QStringLiteral(".")) {
            if (space != hex_->space()) {
                print(tr("The selection is physical; use a linear address or switch to linear space."));
                return false;
            }
            *value = hex_->selection();
            return true;
        }
        QString error;
        if (parseAddress(text, space, value, &error))
            return true;
        print(error);
        return false;
    };
    // Never hold the emulator lock while updating widgets or opening a dialog.
    auto acquire = [&print]() {
        if (lock())
            return true;
        print(tr("The emulator is busy; try again."));
        return false;
    };

    if (cmd == QStringLiteral("help") && n == 1 && args[1].toLower() == QStringLiteral("registers")) {
        print(tr("r name [hex-value]: read or edit a register supported by the current processor.\n"
                 "EAX ECX EDX EBX ESP EBP ESI EDI; AX CX DX BX SP BP SI DI; AL CL DL BL AH CH DH BH\n"
                 "IP EIP FLAGS EFLAGS; CS SS DS ES FS GS; MSW CR0 CR2 CR3 CR4; DR0..DR7\n"
                 "GDTR.base GDTR.limit IDTR.base IDTR.limit LDTR TR\n"
                 "CS/SS/DS/ES/FS/GS/LDTR/TR: .base .limit .access .flags (hidden descriptor cache)\n"
                 "Selectors load descriptors without executing guest instructions; cache fields are literal edits.\n"
                 "Writes require pause at a complete instruction boundary. NEC 8080-mode register edits are unavailable."));
    } else if (cmd == QStringLiteral("help") && !n) {
        print(tr("Numbers are hexadecimal; step counts are decimal. Addresses accept registers and seg:off.\n"
                 ". means the hex selection; omitted memory addresses use it.\n"
                 "help | clear | refresh | regs\n"
                 "run | pause | step [count]\n"
                 "space physical|linear | goto address | db [address [length]] (max 1000 hex bytes)\n"
                 "write address byte [byte ...] | dump (opens selection export)\n"
                 "dbio [address [length]] | writeio address byte [byte ...] (device side effects; requires pause)\n"
                 "u address (linear disassembly) | follow on|off\n"
                 "bp address | bc address|all | bl (linear breakpoints)\n"
                 "r [register [value]] (read/set; values are hex); help registers lists names\n"
                 "peek port [b|w|d] | poke port value [b|w|d]\n"
                 "Register/memory writes and I/O require pause. I/O invokes device handlers, including read side effects."));
    } else if (cmd == QStringLiteral("clear") && !n) {
        commandOutput_->clear();
    } else if (cmd == QStringLiteral("refresh") && !n) {
        refreshMappings();
    } else if ((cmd == QStringLiteral("regs") || cmd == QStringLiteral("r")) && !n) {
        QString text;
        if (readCpu(&text)) {
            showCpu(text);
            print(text);
        } else
            print(tr("The emulator is busy; try again."));
    } else if (cmd == QStringLiteral("r") && (n == 1 || n == 2)) {
        uint32_t value = 0;
        if (n == 2 && !parseHex(args[2], &value)) {
            usage(QStringLiteral("r register hexadecimal-value"));
            return;
        }
        if (!acquire())
            return;
        const QByteArray name = args[1].toLower().toLatin1();
        const int result = n == 2 ? debugger_register_write(name.constData(), value)
                                  : debugger_register(name.constData(), &value, nullptr);
        if (result > 0 && n == 2)
            debugger_register(name.constData(), &value, nullptr);
        unlock();
        if (result > 0) {
            print(QStringLiteral("%1 = %2").arg(args[1].toUpper(), QString::asprintf("%08X", value)));
            if (n == 2)
                refreshMappings();
        } else
            print(tr("Register unavailable, value invalid, or processor not paused at a complete instruction boundary."));
    } else if ((cmd == QStringLiteral("run") || cmd == QStringLiteral("pause")) && !n) {
        if (cmd == QStringLiteral("run"))
            debugger_continue();
        else
            debugger_pause();
        updateStatus();
        print(statusLabel_->text());
    } else if (cmd == QStringLiteral("step") && n <= 1) {
        bool ok = true;
        int count = n ? args[1].toInt(&ok, 10) : 1;
        if (!ok || count < 1 || count > stepCount_->maximum()) {
            usage(QStringLiteral("step [1..1000000] (decimal)"));
            return;
        }
        stepCount_->setValue(count);
        onStep();
    } else if (cmd == QStringLiteral("space") && n == 1) {
        const QString space = args[1].toLower();
        if (space != QStringLiteral("physical") && space != QStringLiteral("linear")) {
            usage(QStringLiteral("space physical|linear"));
            return;
        }
        spaceBox_->setCurrentIndex(space == QStringLiteral("physical") ? 0 : 1);
    } else if (cmd == QStringLiteral("goto") && n == 1) {
        uint32_t addr;
        if (address(args[1], hex_->space(), &addr)) {
            addrEdit_->setText(QString::asprintf("%08X", addr));
            hex_->goTo(addr);
        }
    } else if ((cmd == QStringLiteral("db") || cmd == QStringLiteral("dbio")) && n <= 2) {
        uint32_t addr = hex_->selection(), len = 0x80;
        if (n && !address(args[1], hex_->space(), &addr))
            return;
        if ((n == 2 && !parseHex(args[2], &len)) || !len || len > 0x1000 || uint64_t(addr) + len > 0x100000000ULL) {
            usage(QStringLiteral("db [address [length]] (1..1000 hex bytes; no address wrap)"));
            return;
        }
        QVector<uint8_t> data(len), cls(len);
        if (!acquire())
            return;
        if (cmd == QStringLiteral("dbio")) {
            if (!debugger_stopped()) {
                unlock();
                print(tr("Pause the processor before side-effecting memory access."));
                return;
            }
            for (uint32_t i = 0; i < len; i++) {
                uint32_t physical = addr + i;
                const bool mapped = hex_->space() == DEBUGGER_SPACE_PHYSICAL || debugger_translate(physical, &physical);
                cls[i] = mapped ? DEBUGGER_MEM_RAM : DEBUGGER_MEM_INACCESSIBLE;
                data[i] = mapped ? uint8_t(mem_view_read(MEM_VIEW_CPU, physical, 1)) : 0;
            }
        } else
            debugger_mem_read(hex_->space(), addr, len, data.data(), cls.data());
        unlock();
        for (uint32_t offset = 0; offset < len; offset += 16) {
            QString row = QString::asprintf("%08X  ", addr + offset), ascii;
            for (uint32_t i = offset; i < offset + 16; i++) {
                if (i >= len) {
                    row += QStringLiteral("   ");
                    continue;
                }
                row += readable(cls[i]) ? QString::asprintf("%02X ", data[i])
                     : cls[i] == DEBUGGER_MEM_UNMAPPED ? QStringLiteral("-- ") : QStringLiteral("?? ");
                ascii += readable(cls[i]) && data[i] >= 32 && data[i] < 127 ? QChar(data[i]) : QLatin1Char('.');
            }
            print(row + QStringLiteral(" ") + ascii);
        }
        addrEdit_->setText(QString::asprintf("%08X", addr));
        hex_->goTo(addr);
        if (cmd == QStringLiteral("dbio"))
            refreshMappings();
    } else if ((cmd == QStringLiteral("write") || cmd == QStringLiteral("writeio")) && n >= 2) {
        uint32_t addr;
        if (!address(args[1], hex_->space(), &addr))
            return;
        QVector<uint8_t> bytes;
        for (int i = 2; i < args.size(); i++) {
            uint32_t byte;
            if (!parseHex(args[i], &byte) || byte > 0xff) {
                usage(QStringLiteral("write address byte [byte ...] (bytes 00..FF)"));
                return;
            }
            bytes.append(uint8_t(byte));
        }
        if (bytes.size() > 4096 || uint64_t(addr) + bytes.size() > 0x100000000ULL) {
            print(tr("Write exceeds 4096 bytes or wraps the address space."));
            return;
        }
        if (!acquire())
            return;
        int written = 0;
        const bool stopped = debugger_stopped();
        if (stopped) {
            for (int i = 0; i < bytes.size(); i++) {
                if (cmd == QStringLiteral("writeio")) {
                    uint32_t physical = addr + i;
                    if (hex_->space() == DEBUGGER_SPACE_PHYSICAL || debugger_translate(physical, &physical)) {
                        mem_view_write(MEM_VIEW_CPU, physical, bytes[i], 1);
                        written++;
                    }
                } else
                    written += !!debugger_mem_write(hex_->space(), addr + i, bytes[i]);
            }
        }
        unlock();
        if (!stopped)
            print(tr("Pause the processor before writing memory."));
        else {
            print(cmd == QStringLiteral("writeio")
                      ? tr("Issued %1 of %2 byte writes; devices may ignore writes. Untranslated addresses are skipped.").arg(written).arg(bytes.size())
                      : tr("Wrote %1 of %2 bytes; read-only or inaccessible bytes are skipped.").arg(written).arg(bytes.size()));
            refreshMappings();
        }
    } else if (cmd == QStringLiteral("dump") && !n) {
        onDump(hex_->selectionStart(), hex_->selectionLen());
    } else if (cmd == QStringLiteral("u") && n == 1) {
#ifdef USE_DISASM
        uint32_t addr;
        if (address(args[1], DEBUGGER_SPACE_LINEAR, &addr)) {
            followBox_->setChecked(false);
            disasmAddr_ = addr;
            disasmEdit_->setText(QString::asprintf("%08X", addr));
            refreshDisasm();
        }
#else
        print(tr("Disassembly is not available in this build."));
#endif
    } else if (cmd == QStringLiteral("follow") && n == 1 &&
               (args[1].toLower() == QStringLiteral("on") || args[1].toLower() == QStringLiteral("off"))) {
        followBox_->setChecked(args[1].toLower() == QStringLiteral("on"));
    } else if ((cmd == QStringLiteral("bp") || cmd == QStringLiteral("bc")) && n == 1) {
        if (cmd == QStringLiteral("bc") && args[1].toLower() == QStringLiteral("all")) {
            debugger_breakpoints_clear();
        } else {
            uint32_t addr;
            if (!address(args[1], DEBUGGER_SPACE_LINEAR, &addr))
                return;
            const bool wanted = cmd == QStringLiteral("bp");
            if (!!debugger_breakpoint_present(addr) != wanted && debugger_breakpoint_toggle(addr) < 0) {
                print(tr("Too many breakpoints."));
                return;
            }
            print(tr("Breakpoint %1 at %2.").arg(wanted ? tr("set") : tr("cleared"), QString::asprintf("%08X", addr)));
        }
        refreshDisasm();
    } else if (cmd == QStringLiteral("bl") && !n) {
        uint32_t list[DEBUGGER_MAX_BREAKPOINTS];
        const int count = debugger_breakpoints(list, DEBUGGER_MAX_BREAKPOINTS);
        print(tr("%n breakpoint(s), linear addresses:", "", count));
        for (int i = 0; i < count; i++)
            print(QString::asprintf("%08X", list[i]));
    } else if ((cmd == QStringLiteral("peek") && (n == 1 || n == 2)) ||
               (cmd == QStringLiteral("poke") && (n == 2 || n == 3))) {
        const bool write = cmd == QStringLiteral("poke");
        const int widthIndex = write ? 3 : 2;
        const QString width = n == widthIndex ? args[widthIndex].toLower() : QStringLiteral("b");
        uint32_t port, value = 0;
        const uint32_t max = width == QStringLiteral("b") ? 0xff : width == QStringLiteral("w") ? 0xffff : UINT32_MAX;
        if (!parseHex(args[1], &port) || port > 0xffff ||
            (width != QStringLiteral("b") && width != QStringLiteral("w") && width != QStringLiteral("d")) ||
            (write && (!parseHex(args[2], &value) || value > max))) {
            usage(write ? QStringLiteral("poke port value [b|w|d]") : QStringLiteral("peek port [b|w|d]"));
            return;
        }
        if (!acquire())
            return;
        if (!debugger_stopped()) {
            unlock();
            print(tr("Pause the processor before accessing I/O ports."));
            return;
        }
        if (write) {
            if (width == QStringLiteral("b")) outb(uint16_t(port), uint8_t(value));
            else if (width == QStringLiteral("w")) outw(uint16_t(port), uint16_t(value));
            else outl(uint16_t(port), value);
        } else {
            if (width == QStringLiteral("b")) value = inb(uint16_t(port));
            else if (width == QStringLiteral("w")) value = inw(uint16_t(port));
            else value = inl(uint16_t(port));
        }
        unlock();
        print(QStringLiteral("I/O %1 %2 %3 (%4)").arg(QString::asprintf("%04X", port),
              write ? QStringLiteral("<-") : QStringLiteral("->"), QString::asprintf("%08X", value), width));
        refreshMappings();
    } else {
        print(tr("Unknown command or invalid arguments. Type help for syntax."));
    }
}

void
MemoryViewer::onDump(uint32_t start, uint64_t len)
{
    constexpr uint64_t addressSpaceSize = 0x100000000ULL;
    QDialog dlg(this);
    dlg.setWindowTitle(tr("Dump memory"));

    auto *startEdit = new QLineEdit(QString::asprintf("%08X", start), &dlg);
    auto *lenEdit   = new QLineEdit(len ? QString::number((qulonglong) len, 16).toUpper() : QStringLiteral("10000"), &dlg);
    auto *space     = new QComboBox(&dlg);
    space->addItem(tr("Physical"), DEBUGGER_SPACE_PHYSICAL);
    space->addItem(tr("Linear"), DEBUGGER_SPACE_LINEAR);
    space->setCurrentIndex(space->findData(hex_->space()));
    auto *fillEdit = new QLineEdit(QStringLiteral("FF"), &dlg);
    fillEdit->setMaxLength(2);
    auto *fileEdit = new QLineEdit(&dlg);
    auto *browse   = new QPushButton(tr("Browse…"), &dlg);
    auto *fileRow  = new QHBoxLayout;
    fileRow->addWidget(fileEdit, 1);
    fileRow->addWidget(browse);

    auto *form = new QFormLayout;
    util::setupFormLayout(form);
    form->addRow(tr("Start (hex, register or seg:off):"), startEdit);
    form->addRow(tr("Length (hex bytes, up to 4 GiB):"), lenEdit);
    form->addRow(tr("Address space:"), space);
    form->addRow(tr("Fill byte for memory that cannot be read:"), fillEdit);
    form->addRow(tr("File:"), fileRow);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dlg);
    auto *layout  = new QVBoxLayout(&dlg);
    layout->addLayout(form);
    auto *note = new QLabel(tr("Only RAM and other directly mapped memory is read. Unmapped and inaccessible bytes are not read; the fill byte is written in their place."), &dlg);
    note->setWordWrap(true);
    layout->addWidget(note);
    layout->addWidget(buttons);

    connect(browse, &QPushButton::clicked, &dlg, [&dlg, fileEdit]() {
        const QString name = QFileDialog::getSaveFileName(&dlg, tr("Dump memory"), fileEdit->text(), tr("Binary files") % util::DlgFilter({ "bin" }) % tr("All files") % util::DlgFilter({ "*" }, true));
        if (!name.isEmpty())
            fileEdit->setText(name);
    });
    connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);

    uint32_t addr;
    uint64_t dumpLen;
    uint32_t fill;
    int      sp;
    for (;;) {
        if (dlg.exec() != QDialog::Accepted)
            return;

        QString err;
        sp = space->currentData().toInt();
        if (!parseAddress(startEdit->text(), sp, &addr, &err)) {
            QMessageBox::warning(&dlg, tr("Dump memory"), err);
            continue;
        }
        bool ok;
        dumpLen = hexDigits(lenEdit->text()).toULongLong(&ok, 16);
        if (!ok || !dumpLen || dumpLen > addressSpaceSize) {
            QMessageBox::warning(&dlg, tr("Dump memory"), tr("The length must be a hex number from 1 to 100000000."));
            continue;
        }
        dumpLen = std::min(dumpLen, addressSpaceSize - addr);
        if (!parseHex(fillEdit->text(), &fill) || (fill > 0xff)) {
            QMessageBox::warning(&dlg, tr("Dump memory"), tr("The fill byte must be a hex number from 00 to FF."));
            continue;
        }
        if (fileEdit->text().isEmpty()) {
            const QString name = QFileDialog::getSaveFileName(&dlg, tr("Dump memory"), QString::asprintf("mem_%08X.bin", addr), tr("Binary files") % util::DlgFilter({ "bin" }) % tr("All files") % util::DlgFilter({ "*" }, true));
            if (name.isEmpty())
                continue;
            fileEdit->setText(name);
        }
        break;
    }

    QFile file(fileEdit->text());
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        QMessageBox::critical(this, tr("Dump memory"), tr("Could not open %1 for writing.").arg(file.fileName()));
        return;
    }

    constexpr uint32_t chunk = 0x10000;
    QVector<uint8_t>   data(chunk);
    QVector<uint8_t>   cls(chunk);
    uint64_t           unreadable = 0;
    uint64_t           done       = 0;
    QProgressDialog    progress(tr("Dumping memory…"), tr("Cancel"), 0, (int) ((dumpLen + chunk - 1) / chunk), this);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(500);

    while (done < dumpLen) {
        const uint32_t n = (uint32_t) std::min<uint64_t>(chunk, dumpLen - done);
        if (!lock()) {
            /* A reset is under way; it ends, or the dump can be cancelled. */
            QApplication::processEvents();
            if (progress.wasCanceled())
                break;
            continue;
        }
        debugger_mem_read(sp, addr + (uint32_t) done, n, data.data(), cls.data());
        unlock();

        for (uint32_t i = 0; i < n; i++) {
            if (!readable(cls[i])) {
                data[i] = (uint8_t) fill;
                unreadable++;
            }
        }
        if (file.write((const char *) data.constData(), n) != n) {
            QMessageBox::critical(this, tr("Dump memory"), tr("Could not write to %1.").arg(file.fileName()));
            return;
        }
        done += n;
        progress.setValue((int) ((done + chunk - 1) / chunk));
        if (progress.wasCanceled())
            break;
    }
    file.close();

    notice(tr("Dumped %1 bytes from %2 to %3 (%4 bytes could not be read and were filled).")
                              .arg(done)
                              .arg(QString::asprintf("%08X", addr))
                              .arg(file.fileName())
                              .arg(unreadable));
}

/* Build the bytes to look for from the search box: raw hex pairs, a line
   of text, or a hex value in the guest's little-endian byte order. */
QByteArray
MemoryViewer::searchPattern(QString *err) const
{
    const QString type = searchTypeBox_->currentData().toString();
    const QString text = searchEdit_->text().trimmed();

    if (type == QStringLiteral("ascii"))
        return text.toLatin1();

    if (type == QStringLiteral("hex")) {
        QString t = text;
        t.remove(QLatin1Char(' '));
        t.remove(QLatin1Char(','));
        if (t.isEmpty() || (t.size() & 1)) {
            *err = tr("Enter hex bytes in pairs, e.g. \"8B 44 24 08\".");
            return QByteArray();
        }
        for (const QChar c : t) {
            const char ch = c.toUpper().toLatin1();
            if (!(((ch >= '0') && (ch <= '9')) || ((ch >= 'A') && (ch <= 'F')))) {
                *err = tr("\"%1\" is not made of hex bytes.").arg(text);
                return QByteArray();
            }
        }
        return QByteArray::fromHex(t.toLatin1());
    }

    /* A byte, word or dword value, stored little-endian like the hex pane. */
    const int      width = (type == QStringLiteral("b")) ? 1 : (type == QStringLiteral("w")) ? 2 : 4;
    const uint32_t max   = (width == 1) ? 0xff : (width == 2) ? 0xffff : UINT32_MAX;
    uint32_t       value;
    if (!parseHex(text, &value)) {
        *err = tr("Enter a hex value from 0 to %1.").arg(QString::asprintf("%X", max));
        return QByteArray();
    }
    if (value > max) {
        *err = tr("The value is too large for %1 bytes.").arg(width);
        return QByteArray();
    }
    QByteArray bytes(width, Qt::Uninitialized);
    for (int i = 0; i < width; i++)
        bytes[i] = (char) ((value >> (i * 8)) & 0xff);
    return bytes;
}

void
MemoryViewer::onSearch(bool forward)
{
    QString          err;
    const QByteArray pattern = searchPattern(&err);

    if (pattern.isEmpty()) {
        notice(err.isEmpty() ? tr("Enter something to search for.") : err);
        return;
    }
    if (pattern.size() > 4096) {
        notice(tr("The search is limited to %1 bytes.").arg(4096));
        return;
    }

    /* An optional range, in whatever form the Go field takes. The ends
       left empty mean the whole space; . means the selection. */
    uint32_t from = 0, to = 0xffffffffU;
    if (rangeFromEdit_->isVisibleTo(this) || rangeToEdit_->isVisibleTo(this)) {
        const QString fromText = rangeFromEdit_->text().trimmed();
        const QString toText   = rangeToEdit_->text().trimmed();
        if (!fromText.isEmpty()) {
            if (fromText == QStringLiteral("."))
                from = hex_->selectionStart();
            else if (!parseAddress(fromText, hex_->space(), &from, &err)) {
                notice(err);
                return;
            }
        }
        if (!toText.isEmpty()) {
            if (toText == QStringLiteral("."))
                to = hex_->selectionEnd();
            else if (!parseAddress(toText, hex_->space(), &to, &err)) {
                notice(err);
                return;
            }
        }
        if (from > to) {
            notice(tr("The range ends before it starts."));
            return;
        }
    }

    hex_->find(pattern, forward, from, to);
}
