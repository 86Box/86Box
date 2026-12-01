/* SPDX-License-Identifier: GPL-2.0-or-later
 * Win95 guest Startup helper for the V2200. Reapply RendClk's saved low
 * setting after the display driver initializes. Build as a 32-bit Win32
 * executable with subsystem version 4.0 and without a modern CRT.
 */
#include <windows.h>

static DWORD port_read(WORD port)
{
    DWORD value;
    __asm__ volatile ("inl %w1, %0" : "=a"(value) : "Nd"(port));
    return value;
}

static void port_write(WORD port, DWORD value)
{
    __asm__ volatile ("outl %0, %w1" : : "a"(value), "Nd"(port));
}

/* The 86Box V2200 is a function-zero PCI device on the primary bus. */
static WORD clock_port(void)
{
    const DWORD saved = port_read(0xcf8);
    WORD port = 0;

    for (unsigned device = 0; device < 32; ++device) {
        const DWORD address = 0x80000000u | (device << 11);
        port_write(0xcf8, address);
        if (port_read(0xcfc) != 0x20001163u)
            continue;
        port_write(0xcf8, address | 4u);
        const DWORD command = port_read(0xcfc);
        port_write(0xcf8, address | 0x14u);
        const DWORD bar = port_read(0xcfc);
        if ((command & 1u) && (bar & 1u) && bar >= 0x101u && bar <= 0xff01u)
            port = (WORD)((bar & ~3u) + 0x68u);
        break;
    }
    port_write(0xcf8, saved);
    return port;
}

static unsigned restore_low_clock(void)
{
    const char *file = "verite.ini";
    const char *section = "Display";
    const unsigned m = GetPrivateProfileIntA(section, "M", 0, file);
    const unsigned n = GetPrivateProfileIntA(section, "N", 0, file);
    const unsigned s = GetPrivateProfileIntA(section, "SClkP", 0, file);
    const unsigned mem = GetPrivateProfileIntA(section, "MClkP", 0, file);

    if (!m || m > 511u || !n || n > 63u || !s || s > 15u || !mem || mem > s)
        return 1;

    /* Match the use case where v3.0b5 rejects a RendClk underclock. The
     * 30/60 preset rounds to 29.829/59.658 MHz. Leave other presets to
     * their driver, and reject damaged or unrelated INI settings. */
    const unsigned oscillator_khz = 14318u * m;
    if (oscillator_khz < 29000u * n * s || oscillator_khz < 59000u * n * mem ||
        oscillator_khz >= 70000u * n * mem)
        return 0;

    const WORD port = clock_port();
    if (!port)
        return 2;

    const DWORD pll = m | (s << 9) | (mem << 13) | (n << 17);
    if (port_read(port) != pll) {
        port_write(port, pll);
        port_write(port, pll | (1u << 25));
        port_write(port, pll);
    }
    return port_read(port) == pll ? 0 : 3;
}

void mainCRTStartup(void)
{
    /* Win9x reports bit 31 set. Never access PCI I/O on NT-based hosts. */
    if ((GetVersion() & 0x800000ffu) != 0x80000004u)
        ExitProcess(4);
    ExitProcess(restore_low_clock());
}
