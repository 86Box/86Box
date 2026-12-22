/* SPDX-License-Identifier: BSD-3-Clause
 * Win32 MME driver probe for an isolated Windows 98 guest. No C runtime.
 * Writes A:\DSPWIN.TXT and raw capture files, using only Kernel32/WinMM.
 * Host controller must inject ADC input before running this program.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>

static HANDLE report;
static unsigned failures, skips;
static char report_buffer[32768];
static unsigned report_used;
static BYTE samples[4][44100];
static BYTE capture[176400];
static WAVEHDR headers[4];
static HMIDIOUT midi;
static UINT output_id = (UINT)-1, input_id = (UINT)-1;

static void zero(void *p, unsigned n) { BYTE *b = p; while (n--) *b++ = 0; }
static void flush(void) {
    DWORD done;
    if (report_used && (!WriteFile(report, report_buffer, report_used, &done, 0) || done != report_used)) ExitProcess(3);
    report_used = 0;
    FlushFileBuffers(report);
}
static void text(const char *s) {
    while (*s) {
        if (report_used == sizeof(report_buffer)) flush();
        report_buffer[report_used++] = *s++;
    }
}
static void number(DWORD n) {
    char s[12]; unsigned i = sizeof(s); s[--i] = 0;
    do { s[--i] = '0' + n % 10; n /= 10; } while (n);
    text(s + i);
}
static int check(const char *name, MMRESULT result) {
    text(result ? "FAIL " : "PASS "); text(name); text(" result="); number(result); text("\r\n");
    if (result) failures++;
    if (result) flush();
    return result == 0;
}
static void condition(const char *name, int passed) { check(name, passed ? 0 : 1); }
static DWORD position(HWAVEOUT out) {
    MMTIME t; zero(&t, sizeof(t)); t.wType = TIME_SAMPLES;
    if (!check("waveOutGetPosition", waveOutGetPosition(out, &t, sizeof(t)))) return 0;
    condition("position uses samples", t.wType == TIME_SAMPLES);
    return t.u.sample;
}
static void format(WAVEFORMATEX *f, unsigned rate, unsigned bits, unsigned channels) {
    zero(f, sizeof(*f)); f->wFormatTag = WAVE_FORMAT_PCM; f->nChannels = channels;
    f->nSamplesPerSec = rate; f->wBitsPerSample = bits;
    f->nBlockAlign = channels * bits / 8; f->nAvgBytesPerSec = rate * f->nBlockAlign;
}
static void playback(unsigned rate, unsigned bits, unsigned channels) {
    WAVEFORMATEX f; HWAVEOUT out; unsigned bytes, frames, i, j, k; DWORD start, before, after;
    text("PLAY rate="); number(rate); text(" bits="); number(bits); text(" channels="); number(channels); text("\r\n");
    flush();
    format(&f, rate, bits, channels); frames = rate / 4; bytes = frames * f.nBlockAlign;
    if (!check("waveOutOpen", waveOutOpen(&out, output_id, &f, 0, 0, CALLBACK_NULL))) return;
    check("waveOutSetVolume", waveOutSetVolume(out, 0xffffffff));
    zero(headers, sizeof(headers));
    for (i = 0; i < 4; i++) {
        for (j = 0; j < frames; j++) {
            int value = ((j * 1000 / rate) & 1) ? 8192 : -8192;
            for (k = 0; k < channels; k++) {
                unsigned n = j * f.nBlockAlign + k * (bits / 8);
                if (bits == 8) samples[i][n] = 128 + value / 256;
                else { samples[i][n] = (BYTE)value; samples[i][n+1] = (BYTE)(value >> 8); }
            }
        }
        headers[i].lpData = (LPSTR)samples[i]; headers[i].dwBufferLength = bytes;
        check("waveOutPrepareHeader", waveOutPrepareHeader(out, &headers[i], sizeof(WAVEHDR)));
        check("waveOutWrite", waveOutWrite(out, &headers[i], sizeof(WAVEHDR)));
    }
    Sleep(50);
    check("waveOutPause", waveOutPause(out)); before = position(out); Sleep(100); after = position(out);
    text("PAUSE before="); number(before); text(" after="); number(after); text("\r\n");
    condition("paused sample position", after >= before && after - before <= 128);
    check("waveOutRestart", waveOutRestart(out));
    if (midi) {
        for (i = 0; i < 16; i++) {
            check("MIDI note on", midiOutShortMsg(midi, 0x00600091 | ((48 + i) << 8)));
            Sleep(5);
            check("MIDI note off", midiOutShortMsg(midi, 0x00000081 | ((48 + i) << 8)));
        }
    }
    start = GetTickCount();
    while (!(headers[3].dwFlags & WHDR_DONE) && GetTickCount() - start < 4000) Sleep(10);
    for (i = 0; i < 4; i++) condition("queued playback completed", !!(headers[i].dwFlags & WHDR_DONE));
    condition("playback sample count", position(out) >= frames * 4);
    check("waveOutReset", waveOutReset(out));
    for (i = 0; i < 4; i++) check("waveOutUnprepareHeader", waveOutUnprepareHeader(out, &headers[i], sizeof(WAVEHDR)));
    check("waveOutClose", waveOutClose(out));
    /* Reopening and resetting a live buffer exercises abort and resource reuse. */
    if (check("waveOut reopen", waveOutOpen(&out, output_id, &f, 0, 0, CALLBACK_NULL))) {
        zero(headers, sizeof(headers)); headers[0].lpData = (LPSTR)samples[0]; headers[0].dwBufferLength = bytes;
        check("reopen prepare", waveOutPrepareHeader(out, headers, sizeof(WAVEHDR)));
        check("reopen write", waveOutWrite(out, headers, sizeof(WAVEHDR))); Sleep(25);
        check("reset pending buffer", waveOutReset(out));
        condition("reset returns pending buffer", !!(headers[0].dwFlags & WHDR_DONE));
        check("reopen unprepare", waveOutUnprepareHeader(out, headers, sizeof(WAVEHDR)));
        check("reopen close", waveOutClose(out));
    }
    flush();
}
static void recording(unsigned rate, unsigned bits, unsigned channels, const char *file) {
    WAVEFORMATEX f; HWAVEIN in; WAVEHDR h; DWORD start, written; HANDLE data;
    format(&f, rate, bits, channels);
    text("RECORD rate="); number(rate); text(" bits="); number(bits); text(" channels="); number(channels); text("\r\n");
    flush();
    if (!check("waveInOpen", waveInOpen(&in, input_id, &f, 0, 0, CALLBACK_NULL))) return;
    zero(&h, sizeof(h)); zero(capture, sizeof(capture)); h.lpData = (LPSTR)capture; h.dwBufferLength = f.nAvgBytesPerSec;
    check("waveInPrepareHeader", waveInPrepareHeader(in, &h, sizeof(h)));
    check("waveInAddBuffer", waveInAddBuffer(in, &h, sizeof(h)));
    check("waveInStart", waveInStart(in)); start = GetTickCount();
    while (!(h.dwFlags & WHDR_DONE) && GetTickCount() - start < 4000) Sleep(10);
    condition("capture completed", !!(h.dwFlags & WHDR_DONE));
    condition("capture byte count", h.dwBytesRecorded == h.dwBufferLength);
    text("CAPTURE bytes="); number(h.dwBytesRecorded); text("\r\n");
    check("waveInStop", waveInStop(in)); check("waveInReset", waveInReset(in));
    data = CreateFileA(file, GENERIC_WRITE, 0, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    condition("create capture file", data != INVALID_HANDLE_VALUE);
    if (data != INVALID_HANDLE_VALUE) { condition("write capture file", WriteFile(data, capture, h.dwBytesRecorded, &written, 0) && written == h.dwBytesRecorded); CloseHandle(data); }
    check("waveInUnprepareHeader", waveInUnprepareHeader(in, &h, sizeof(h))); check("waveInClose", waveInClose(in));
    flush();
}
void entry(void) {
    UINT i, n; MIDIOUTCAPSA mc; WAVEOUTCAPSA wc; WAVEINCAPSA ic;
    report = CreateFileA("A:\\DSPWIN.TXT", GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (report == INVALID_HANDLE_VALUE) ExitProcess(2);
    text("86Box original-DSP Windows MME probe 2\r\n");
    n = waveOutGetNumDevs(); text("waveOut devices="); number(n); text("\r\n"); condition("waveOut present", n != 0);
    for (i = 0; i < n; i++) { if (!waveOutGetDevCapsA(i, &wc, sizeof(wc))) { text("OUTPUT vendor="); number(wc.wMid); text(" "); text(wc.szPname); text("\r\n"); if (output_id == (UINT)-1 && wc.wMid == MM_CREATIVE) output_id = i; } }
    n = waveInGetNumDevs(); text("waveIn devices="); number(n); text("\r\n"); condition("waveIn present", n != 0);
    for (i = 0; i < n; i++) { if (!waveInGetDevCapsA(i, &ic, sizeof(ic))) { text("INPUT vendor="); number(ic.wMid); text(" "); text(ic.szPname); text("\r\n"); if (input_id == (UINT)-1 && ic.wMid == MM_CREATIVE) input_id = i; } }
    n = midiOutGetNumDevs();
    for (i = 0; i < n; i++) {
        if (!midiOutGetDevCapsA(i, &mc, sizeof(mc))) {
            text("MIDI "); number(i); text(" technology="); number(mc.wTechnology); text(" vendor="); number(mc.wMid); text(" "); text(mc.szPname); text("\r\n");
            if (!midi && mc.wTechnology == MOD_MIDIPORT && mc.wMid == MM_CREATIVE) check("midiOutOpen external port", midiOutOpen(&midi, i, 0, 0, CALLBACK_NULL));
        }
    }
    if (!midi) { text("SKIP no external MIDI output\r\n"); skips++; }
    condition("Creative waveOut present", output_id != (UINT)-1);
    condition("Creative waveIn present", input_id != (UINT)-1);
    if (output_id != (UINT)-1) {
        playback(11025, 8, 1); playback(22050, 8, 1); playback(44100, 8, 1);
        playback(11025, 16, 2); playback(22050, 16, 2); playback(44100, 16, 2);
    }
    if (input_id != (UINT)-1) {
        recording(11025, 8, 1, "A:\\CAP0.PCM"); recording(22050, 16, 1, "A:\\CAP1.PCM"); recording(44100, 16, 2, "A:\\CAP2.PCM");
    }
    if (midi) check("midiOutClose", midiOutClose(midi));
    text("COMPLETE failures="); number(failures); text(" skips="); number(skips); text("\r\n");
    flush(); CloseHandle(report); ExitProcess(failures ? 1 : 0);
}
