/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Common platform functions.
 *
 * Authors: Joakim L. Gilje <jgilje@jgilje.net>
 *          Cacodemon345
 *          Teemu Korhonen
 *          gdwnldsKSC
 *
 *          Copyright 2021 Joakim L. Gilje
 *          Copyright 2021-2022 Cacodemon345
 *          Copyright 2021-2022 Teemu Korhonen
 *          Copyright 2026 gdwnldsKSC
 */
#ifdef __HAIKU__
#    include <OS.h>
#endif

#include <cstdio>
#include <cstring>

#include <atomic>
#include <mutex>
#include <chrono>
#include <thread>
#include <memory>
#include <algorithm>
#include <map>

#include <QLocale>
#include <QDebug>

#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QMimeData>
#include <QTemporaryFile>
#include <QStandardPaths>
#include <QCoreApplication>
#include <QDateTime>
#include <QLocalSocket>
#include <QTimer>
#include <QProcess>
#include <QRegularExpression>
#include <QKeySequence>

#include <QLibrary>
#include <QElapsedTimer>

#include <QScreen>

#include "qt_rendererstack.hpp"
#include "qt_mainwindow.hpp"
#include "qt_mediamenu.hpp"
#include "qt_preferences.hpp"
#include "qt_util.hpp"

#ifndef Q_OS_WINDOWS
#    include <signal.h>
#endif

#ifdef Q_OS_UNIX
#    include <pthread.h>
#    include <sys/mman.h>
#    include <fcntl.h>
#    include <unistd.h>
#    include <sys/ioctl.h>
#    ifdef Q_OS_LINUX
#        include <linux/fs.h>
#        include <gamemode_client.h>
#    endif
#    ifdef Q_OS_MACOS
#        include <sys/disk.h>
#    endif
#    if defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD) || defined(Q_OS_NETBSD)
#        include <sys/disk.h>
#        include <sys/disklabel.h>
#    endif
#    ifdef Q_OS_OPENBSD
#        include <sys/dkio.h>
#    endif
#endif

#ifdef Q_OS_WINDOWS
#    include <io.h>
#    include <fcntl.h>
#    ifndef NOMINMAX
#        define NOMINMAX
#    endif
#    include <windows.h>
#    include <winioctl.h>
#endif

#include <sys/stat.h>

#ifdef Q_OS_OPENBSD
#    include <pthread_np.h>
#endif

#if 0
static QByteArray buf;
#endif
extern QElapsedTimer elapsed_timer;
extern MainWindow   *main_window;
QElapsedTimer        elapsed_timer;

static std::atomic_int      blitmx_contention = 0;
static std::recursive_mutex blitmx;

class CharPointer {
public:
    CharPointer(char *buf, int size)
        : b(buf)
        , s(size)
    {
    }
    CharPointer &operator=(const QByteArray &ba)
    {
        if (s > 0) {
            // If the size is known, copy up to s - 1 bytes
            // and null-terminate the string.
            strncpy(b, ba.data(), s - 1);
            b[s - 1] = 0;
        } else if (ba.size() > 0) {
            // If the size is unknown, copy the whole QByteArray
            strcpy(b, ba.data());
        }
        return *this;
    }

private:
    char *b;
    int   s;
};

#ifdef Q_OS_MACOS
extern void exit_pause(void);
extern void enter_pause(void);
#endif

extern "C" {
#ifdef Q_OS_WINDOWS
#    include <86box/win.h>
#else
#    include <strings.h>
#endif
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/gameport.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/path.h>
#include <86box/plat_dynld.h>
#include <86box/mem.h>
#include <86box/rom.h>
#include <86box/config.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/ui.h>
#include <86box/runctl.h>
#ifdef PHYSICAL_STORAGE
extern "C" {
#    include <86box/storage_physics.h>
}
#endif

#include <86box/plat.h>

extern "C" {
extern void x86_sub_cycles(int cycs);
}

volatile int cpu_thread_run  = 1;
int          mouse_capture   = 0;
int          fixed_size_x    = 640;
int          fixed_size_y    = 480;
int          rctrl_is_lalt   = 0;
int          update_icons    = 1;
int          usb_activity    = 1;
int          kbd_req_capture = 0;
int          hide_status_bar = 0;
int          hide_tool_bar   = 0;

int
stricmp(const char *s1, const char *s2)
{
#ifdef Q_OS_WINDOWS
    return _stricmp(s1, s2);
#else
    return strcasecmp(s1, s2);
#endif
}

int
strnicmp(const char *s1, const char *s2, size_t n)
{
#ifdef Q_OS_WINDOWS
    return _strnicmp(s1, s2, n);
#else
    return strncasecmp(s1, s2, n);
#endif
}

void
do_start(void)
{
    //
}

void
do_stop(void)
{
    runctl_request_stop();
#if 0
    main_window->close();
#endif
}

extern bool acp_utf8;
void
plat_get_exe_name(char *s, int size)
{
#ifdef Q_OS_WINDOWS
    wchar_t *temp;

    if (acp_utf8)
        GetModuleFileNameA(NULL, s, size);
    else {
        temp = (wchar_t *) calloc(size, sizeof(wchar_t));
        GetModuleFileNameW(NULL, temp, size);
        c16stombs(s, (uint16_t *) temp, size);
        free(temp);
    }
#else
    QByteArray exepath_temp = QCoreApplication::applicationDirPath().toLocal8Bit();

    memcpy(s, exepath_temp.data(), std::min((qsizetype) exepath_temp.size(), (qsizetype) size));

    path_slash(s);
#endif
}

uint32_t
plat_get_ticks(void)
{
    return elapsed_timer.elapsed();
}

uint64_t
plat_get_ns(void)
{
    return elapsed_timer.nsecsElapsed();
}

uint64_t
plat_timer_read(void)
{
    return elapsed_timer.elapsed();
}

FILE *
plat_fopen(const char *path, const char *mode)
{
#if defined(Q_OS_MACOS) or defined(Q_OS_LINUX)
    QFileInfo fi(path);
    QString   filename = (fi.isRelative() && !fi.filePath().isEmpty()) ? usr_path + fi.filePath() : fi.filePath();
    return fopen(filename.toUtf8().constData(), mode);
#else
#    ifdef Q_OS_WINDOWS
    /* The legacy Windows CRT used by some MinGW builds rejects fopen's
     * C11 "x" mode. Preserve exclusive creation with the descriptor API. */
    if (std::strchr(mode, 'x')) {
        const QString filename = QString::fromUtf8(path);
        const int     access   = std::strchr(mode, '+') ? _O_RDWR : _O_WRONLY;
        const int     fd       = _wopen(reinterpret_cast<const wchar_t *>(filename.utf16()),
                                        _O_CREAT | _O_EXCL | _O_BINARY | access,
                                        _S_IREAD | _S_IWRITE);
        if (fd < 0)
            return nullptr;
        char   stream_mode[16] = { 0 };
        size_t n               = 0;
        for (const char *p = mode; *p && n + 1 < sizeof(stream_mode); ++p)
            if (*p != 'x')
                stream_mode[n++] = *p;
        FILE *stream = _fdopen(fd, stream_mode);
        if (!stream)
            _close(fd);
        return stream;
    }
#    endif
    return fopen(QString::fromUtf8(path).toLocal8Bit(), mode);
#endif
}

FILE *
plat_fopen64(const char *path, const char *mode)
{
#if defined(Q_OS_MACOS) or defined(Q_OS_LINUX)
    QFileInfo fi(path);
    QString   filename = (fi.isRelative() && !fi.filePath().isEmpty()) ? usr_path + fi.filePath() : fi.filePath();
    return fopen(filename.toUtf8().constData(), mode);
#else
    return fopen(QString::fromUtf8(path).toLocal8Bit(), mode);
#endif
}

int
plat_dir_create(char *path)
{
    return QDir().mkdir(path) ? 0 : -1;
}

int
plat_dir_check(char *path)
{
    QFileInfo fi(path);
    return fi.isDir() ? 1 : 0;
}

int
plat_file_check(const char *path)
{
#ifdef _WIN32
    auto data = QString::fromUtf8(path).toStdWString();
    auto res  = GetFileAttributesW(data.c_str());
    return (res != INVALID_FILE_ATTRIBUTES) && !(res & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat stats;
    if (stat(path, &stats) < 0)
        return 0;
    return !S_ISDIR(stats.st_mode);
#endif
}

void
plat_unlock_volumes(plat_device_vol_locked_t* vol)
{
#ifdef _WIN32
    DWORD bytesRet = 0;
    for (uintptr_t i = 0; i < vol->vol_nums; i++) {
        if (vol->handles_vols[i] != ((uintptr_t) (intptr_t) -1)) {
            DeviceIoControl((HANDLE)vol->handles_vols[i], FSCTL_DISMOUNT_VOLUME, 0, 0, 0, 0, &bytesRet, nullptr);
            DeviceIoControl((HANDLE)vol->handles_vols[i], FSCTL_UNLOCK_VOLUME, 0, 0, 0, 0, &bytesRet, nullptr);
        }
    }
    DeviceIoControl((HANDLE)vol->handle_disk, IOCTL_DISK_UPDATE_PROPERTIES, 0, 0, 0, 0, &bytesRet, nullptr);
    (void)GetLogicalDrives();
    for (uintptr_t i = 0; i < vol->vol_nums; i++) {
        if (vol->handles_vols[i] != ((uintptr_t) (intptr_t) -1)) {
            CloseHandle((HANDLE)vol->handles_vols[i]);
        }
    }
    free(vol);
#endif
}

plat_device_vol_locked_t*
plat_lock_volumes(FILE* file)
{
#ifndef _WIN32
    return NULL;
#else
    HANDLE filehandle = (HANDLE)_get_osfhandle(fileno(file));
    if (filehandle == INVALID_HANDLE_VALUE) {
        return nullptr;
    }
    DWORD bytesRet = 0;

    STORAGE_DEVICE_NUMBER storage_num;
    if (!DeviceIoControl(filehandle, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &storage_num, sizeof(STORAGE_DEVICE_NUMBER), &bytesRet, nullptr)) {
        return 0;
    }

    // Excessive, but needed.
    DRIVE_LAYOUT_INFORMATION* layout_info = (DRIVE_LAYOUT_INFORMATION*)calloc(81920, 1);
    if (DeviceIoControl(filehandle, IOCTL_DISK_GET_DRIVE_LAYOUT, nullptr, 0, layout_info, 81920, &bytesRet, nullptr)) {
        //auto partCount = layout_info->PartitionCount;
        //layout_info = (DRIVE_LAYOUT_INFORMATION_EX*)realloc(layout_info, sizeof(PARTITION_INFORMATION_EX) * (partCount + 1) + sizeof(DRIVE_LAYOUT_INFORMATION_EX));
        plat_device_vol_locked_t* locked_list = (plat_device_vol_locked_t*)calloc(1, sizeof(plat_device_vol_locked_t) + layout_info->PartitionCount * sizeof(uintptr_t));
        if (locked_list) {
            locked_list->handle_disk = (uintptr_t)filehandle;
            locked_list->vol_nums = layout_info->PartitionCount;
            for (DWORD i = 0; i < layout_info->PartitionCount; i++) {
                char path_name[256] = { 0 };
                snprintf(path_name, sizeof(path_name) - 1, "\\\\?\\Harddisk%uPartition%lu", (unsigned int) storage_num.DeviceNumber, i);
                locked_list->handles_vols[i] = (uintptr_t)CreateFileA(path_name, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, 0);
                if (locked_list->handles_vols[i] != ((uintptr_t) (intptr_t) -1)) {
                    if (DeviceIoControl((HANDLE)locked_list->handles_vols[i], FSCTL_LOCK_VOLUME, 0, 0, 0, 0, &bytesRet, nullptr)) {
                    } else {
                        warning("Failed to lock partition %lu on disk %d.", i, (int) storage_num.DeviceNumber);
                    }
                }
            }
        }
    } else {
        pclog("Failed to get drive layout information (%ld).\n", GetLastError());
    }
    free(layout_info);
    return nullptr;
#endif
}

int
plat_is_block_device(const char *path)
{
#ifdef Q_OS_WINDOWS
    /* On Windows, check if path looks like a physical disk (e.g., \\.\PhysicalDrive0) */
    if (path == nullptr)
        return 0;
    QString p = QString::fromUtf8(path);
    if (p.startsWith("\\\\.\\PhysicalDrive", Qt::CaseInsensitive) ||
        p.startsWith("\\\\.\\Harddisk", Qt::CaseInsensitive) ||
        p.startsWith("\\\\?\\", Qt::CaseInsensitive))
        return 1;
    return 0;
#else
    struct stat stats;
    if (stat(path, &stats) < 0)
        return 0;
#if defined(Q_OS_FREEBSD) || defined(Q_OS_OPENBSD) || defined(Q_OS_NETBSD)
    /* BSD systems use character devices for disk access, not block devices */
    return S_ISCHR(stats.st_mode) ? 1 : 0;
#else
    return S_ISBLK(stats.st_mode) ? 1 : 0;
#endif
#endif
}

int64_t
plat_get_block_device_size(const char *path)
{
#ifdef Q_OS_WINDOWS
    HANDLE hDevice;
    DWORD  bytesReturned;
    GET_LENGTH_INFORMATION lengthInfo;

    auto widePath = QString::fromUtf8(path).toStdWString();
    hDevice = CreateFileW(widePath.c_str(), GENERIC_READ,
                          FILE_SHARE_READ | FILE_SHARE_WRITE,
                          NULL, OPEN_EXISTING, 0, NULL);
    if (hDevice == INVALID_HANDLE_VALUE)
        return -1;

    if (!DeviceIoControl(hDevice, IOCTL_DISK_GET_LENGTH_INFO,
                         NULL, 0, &lengthInfo, sizeof(lengthInfo),
                         &bytesReturned, NULL)) {
        CloseHandle(hDevice);
        return -1;
    }

    CloseHandle(hDevice);
    return (int64_t) lengthInfo.Length.QuadPart;

#elif defined(Q_OS_LINUX)
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;

    uint64_t size = 0;
    if (ioctl(fd, BLKGETSIZE64, &size) < 0) {
        close(fd);
        return -1;
    }
    close(fd);
    return (int64_t) size;

#elif defined(Q_OS_MACOS)
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;

    uint64_t block_count = 0;
    uint32_t block_size = 0;

    if (ioctl(fd, DKIOCGETBLOCKCOUNT, &block_count) < 0) {
        close(fd);
        return -1;
    }
    if (ioctl(fd, DKIOCGETBLOCKSIZE, &block_size) < 0) {
        close(fd);
        return -1;
    }

    close(fd);
    return (int64_t)(block_count * block_size);

#elif defined(Q_OS_OPENBSD)
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;

    struct disklabel dl;
    if (ioctl(fd, DIOCGPDINFO, &dl) < 0) {
        close(fd);
        return -1;
    }
    close(fd);
    return (int64_t) DL_GETDSIZE(&dl) * dl.d_secsize;

#elif defined(Q_OS_FREEBSD) || defined(Q_OS_NETBSD)
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return -1;

    off_t size = 0;
    if (ioctl(fd, DIOCGMEDIASIZE, &size) < 0) {
        close(fd);
        return -1;
    }
    close(fd);
    return (int64_t) size;

#else
    /* Unsupported platform */
    (void) path;
    return -1;
#endif
}

int
plat_getcwd(char *bufp, int max)
{
#ifdef __APPLE__
    /* Working directory for .app bundles is undefined. */
#    ifdef USE_EXE_PATH
    strncpy(bufp, exe_path, max);
#    else
    CharPointer(bufp, max) = QDir::homePath().toUtf8();
    path_append_filename(bufp, bufp, "Library/" EMU_NAME);
#    endif
#else
    CharPointer(bufp, max) = QDir::currentPath().toUtf8();
#endif
    return 0;
}

char *
path_get_basename(const char *path)
{
    return path_get_filename((char *) path);
}

void
path_get_dirname(char *dest, const char *path)
{
    QFileInfo fi(path);
    CharPointer(dest, -1) = fi.dir().path().toUtf8();
}

char *
path_get_extension(char *s)
{
    auto len = strlen(s);
    auto idx = QByteArray::fromRawData(s, len).lastIndexOf('.');
    if (idx >= 0) {
        return s + idx + 1;
    }
    return s + len;
}

char *
path_get_filename(char *s)
{
#ifdef Q_OS_WINDOWS
    int c = strlen(s) - 1;

    while (c > 0) {
        if (s[c] == '/' || s[c] == '\\')
            return (&s[c + 1]);
        c--;
    }

    return s;
#else
    auto idx = QByteArray::fromRawData(s, strlen(s)).lastIndexOf(QDir::separator().toLatin1());
    if (idx >= 0) {
        return s + idx + 1;
    }
    return s;
#endif
}

int
path_abs(char *path)
{
#ifdef Q_OS_WINDOWS
    if ((path[1] == ':') || (path[0] == '\\') || (path[0] == '/') || (strstr(path, "ioctl://") == path))
        return 1;

    return 0;
#else
    return path[0] == '/';
#endif
}

void
path_normalize(char *path)
{
#ifdef Q_OS_WINDOWS
    if (plat_is_block_device(path))
        return;
    if (strstr(path, "ioctl://") != path) {
        while (*path++ != 0) {
            if (*path == '\\')
                *path = '/';
        }
    } else
        path[8] = path[9] = path[11] = '\\';
#endif
}

void
path_slash(char *path)
{
    auto len       = strlen(path);
    auto separator = '/';
    if (path[len - 1] != separator) {
        path[len]     = separator;
        path[len + 1] = 0;
    }
    path_normalize(path);
}

const char *
path_get_slash(char *path)
{
    return QString(path).endsWith("/") ? "" : "/";
}

void
path_append_filename(char *dest, const char *s1, const char *s2)
{
    size_t dest_size = 260;
    size_t len;

    if (!dest || !s1 || !s2)
        return;

    if (dest != s1)
        snprintf(dest, dest_size, "%s", s1);

    len = strlen(dest);

    if (len > 0 && dest[len - 1] != '/' && dest[len - 1] != '\\') {
        if (len + 1 < dest_size) {
            dest[len++] = '/';
            dest[len]   = '\0';
        }
    }

    if (len < dest_size - 1) {
        strncat(dest, s2, dest_size - len - 1);
    }
}

void
plat_tempfile(char *bufp, char *prefix, char *suffix)
{
    QString name;

    if (prefix != nullptr) {
        name.append(QString("%1-").arg(prefix));
    }

    name.append(QDateTime::currentDateTime().toString("yyyyMMdd-hhmmss-zzz"));
    if (suffix)
        name.append(suffix);
    strcpy(bufp, name.toUtf8().data());
}

void
plat_remove(char *path)
{
    QFile(path).remove();
}

void *
plat_mmap(size_t size, uint8_t executable, uint8_t* large)
{
    if (large)
        *large = 0;
#if defined Q_OS_WINDOWS
    static bool priv_tried = false;
    if (!priv_tried) {
        priv_tried = true;
        HANDLE tok;
        if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &tok)) {
            TOKEN_PRIVILEGES tp = { };
            tp.PrivilegeCount   = 1;
            if (LookupPrivilegeValueW(nullptr, L"SeLockMemoryPrivilege", &tp.Privileges[0].Luid)) {
                tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
                AdjustTokenPrivileges(tok, FALSE, &tp, 0, nullptr, nullptr);
            }
            CloseHandle(tok);
        }
    }
    const size_t lp = GetLargePageMinimum();
    if (lp) {
        const size_t rounded = (size + lp - 1) & ~(lp - 1);
        void* p = VirtualAlloc(nullptr, rounded, MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE);
        if (p) {
            if (large)
                *large = 1;
            return p;
        }
    }
    return VirtualAlloc(NULL, size, MEM_COMMIT, executable ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE);
#elif defined Q_OS_UNIX
#    if defined Q_OS_DARWIN && defined MAP_JIT
    void *ret = mmap(0, size, PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0), MAP_ANON | MAP_PRIVATE | (executable ? MAP_JIT : 0), -1, 0);
#    elif defined(PROT_MPROTECT)
    void *ret = mmap(0, size, PROT_MPROTECT(PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0)), MAP_ANON | MAP_PRIVATE, -1, 0);
    if (ret)
        mprotect(ret, size, PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0));
#    else
    void *ret = mmap(0, size, PROT_READ | PROT_WRITE | (executable ? PROT_EXEC : 0), MAP_ANON | MAP_PRIVATE, -1, 0);
#       ifdef MADV_HUGEPAGE
    if (ret && ret != MAP_FAILED) {
        if (large) {
            *large = !madvise(ret, size, MADV_HUGEPAGE);
        }
    }
#       endif
#    endif
    return (ret == MAP_FAILED) ? nullptr : ret;
#endif
}

void
plat_munmap(void *ptr, size_t size)
{
#if defined Q_OS_WINDOWS
    VirtualFree(ptr, 0, MEM_RELEASE);
#else
    munmap(ptr, size);
#endif
}

extern bool cpu_thread_running;

#ifdef Q_OS_WINDOWS
/* SetThreadDescription was added in 14393 and SetProcessInformation in 8. Revisit if we ever start requiring 10. */
static void *kernel32_handle                                                                                                                                                = NULL;
static HRESULT(WINAPI *pSetThreadDescription)(HANDLE hThread, PCWSTR lpThreadDescription)                                                                                   = NULL;
static HRESULT(WINAPI *pSetProcessInformation)(HANDLE hProcess, PROCESS_INFORMATION_CLASS ProcessInformationClass, LPVOID ProcessInformation, DWORD ProcessInformationSize) = NULL;
static dllimp_t kernel32_imports[]                                                                                                                                          = {
    // clang-format off
    { "SetThreadDescription",  &pSetThreadDescription  },
    { "SetProcessInformation", &pSetProcessInformation },
    { NULL,                    NULL                    }
    // clang-format on
};

static void
enter_pause(void)
{
    static PROCESS_POWER_THROTTLING_STATE low_state = {
        .Version     = PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        .ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
        .StateMask   = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION
    };

    if (!kernel32_handle) {
        kernel32_handle = dynld_module("kernel32.dll", kernel32_imports);
        if (!kernel32_handle) {
            kernel32_handle        = kernel32_imports; /* store dummy pointer to avoid trying again */
            pSetThreadDescription  = NULL;
            pSetProcessInformation = NULL;
        }
    }

    if (pSetProcessInformation)
        pSetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, (LPVOID) &low_state, sizeof(low_state));
}

void
exit_pause(void)
{
    static PROCESS_POWER_THROTTLING_STATE high_state = {
        .Version     = PROCESS_POWER_THROTTLING_CURRENT_VERSION,
        .ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED | PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION,
        .StateMask   = 0
    };

    if (!kernel32_handle) {
        kernel32_handle = dynld_module("kernel32.dll", kernel32_imports);
        if (!kernel32_handle) {
            kernel32_handle        = kernel32_imports; /* store dummy pointer to avoid trying again */
            pSetThreadDescription  = NULL;
            pSetProcessInformation = NULL;
        }
    }

    if (pSetProcessInformation)
        pSetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, (LPVOID) &high_state, sizeof(high_state));
}
#endif

#ifdef Q_OS_LINUX
/* libgamemode up to 1.8.1 aborts the process (dbus_connection_unref(NULL) is
   fatal in libdbus) if it cannot connect to the session bus, which is the case
   under sudo, so only use it if a session bus can be found like libdbus would. */
static bool
gamemode_session_bus_available(void)
{
    struct stat st;
    char        path[4096];

    /* sudo/su: the session bus belongs to another user */
    if ((geteuid() == 0) || (geteuid() != getuid()))
        return false;

    const char *addr = getenv("DBUS_SESSION_BUS_ADDRESS");
    if (addr && addr[0]) {
        /* A unix:path= address must point to an existing socket. Other
           transports (abstract sockets, TCP) cannot be checked cheaply. */
        const char *addr_path = strstr(addr, "unix:path=");
        if (!addr_path)
            return true;
        addr_path += 10;
        size_t len = strcspn(addr_path, ",;");
        if (len >= sizeof(path))
            return false;
        memcpy(path, addr_path, len);
        path[len] = '\0';
        return (stat(path, &st) == 0) && S_ISSOCK(st.st_mode);
    }

    /* Without an address, libdbus looks for $XDG_RUNTIME_DIR/bus owned by us. */
    const char *runtime_dir = getenv("XDG_RUNTIME_DIR");
    if (!runtime_dir || !runtime_dir[0])
        return false;
    snprintf(path, sizeof(path), "%s/bus", runtime_dir);
    return (lstat(path, &st) == 0) && S_ISSOCK(st.st_mode) && (st.st_uid == getuid());
}
#endif

/* Set while a run state update is queued for the GUI thread, so a burst of
   changes (automation steps) collapses into one update with the latest state. */
static std::atomic_flag run_state_queued = ATOMIC_FLAG_INIT;

/* The same for indicator changes (indicator.h). */
static std::atomic_flag indicators_queued = ATOMIC_FLAG_INIT;

/* The same for media changes (media.h). */
static std::atomic_flag media_queued = ATOMIC_FLAG_INIT;

/* Host-side reactions to a run state change (runctl.h), on the GUI thread. */
static void
run_state_changed(void)
{
    /* Clear first: a change after this point queues another update. */
    run_state_queued.clear();

    static bool was_paused = false;
    const bool  paused     = (runctl_state() == RUN_PAUSED);

    if (paused != was_paused) {
        was_paused = paused;

#if defined(Q_OS_WINDOWS) || defined(Q_OS_MACOS)
        if (paused)
            enter_pause();
        else
            exit_pause();
#endif

#ifdef Q_OS_LINUX
        static const bool gamemode_available = gamemode_session_bus_available();
        if (gamemode_available) {
            if (paused)
                gamemode_request_end();
            else
                gamemode_request_start();
        }
#endif

        if (paused && mouse_capture)
            plat_mouse_capture(0);

        QString title      = main_window->getTitle();
        QString pausedText = QObject::tr(" - PAUSED");
        if (title.contains(pausedText))
            title = title.left(title.indexOf(pausedText));
        emit main_window->setTitle(paused && !(runctl_pause_reasons() & RUN_PAUSE_POWER) ? title.append(pausedText) : title);
    }

    main_window->updateUiPauseState();
    main_window->updateUiFastForwardState();

#ifdef Q_OS_WINDOWS
    if (source_hwnd)
        PostMessage((HWND) (uintptr_t) source_hwnd, WM_SENDSTATUS, (WPARAM) paused, (LPARAM) (HWND) main_window->winId());
#endif
}

void
ui_notify(int what)
{
    if (!main_window)
        return;

    switch (what) {
        case UI_NOTIFY_RUN_STATE:
            if (run_state_queued.test_and_set())
                break;
            QMetaObject::invokeMethod(main_window, [] { run_state_changed(); }, Qt::QueuedConnection);
            break;
        case UI_NOTIFY_INDICATORS:
            if (indicators_queued.test_and_set())
                break;
            QMetaObject::invokeMethod(
                main_window, [] {
                    /* Clear first: a change after this point queues another refresh. */
                    indicators_queued.clear();
                    main_window->updateStatusEmptyIcons();
                },
                Qt::QueuedConnection);
            break;
        case UI_NOTIFY_MEDIA:
            if (media_queued.test_and_set())
                break;
            QMetaObject::invokeMethod(
                main_window, [] {
                    /* Clear first: a change after this point queues another refresh. */
                    media_queued.clear();
                    if (MediaMenu::ptr)
                        MediaMenu::ptr->mediaChanged();
                },
                Qt::QueuedConnection);
            break;
        case UI_NOTIFY_SPEED:
            QMetaObject::invokeMethod(main_window, [] { ui_emu_status(runctl_speed()); }, Qt::QueuedConnection);
            break;
        default:
            break;
    }
}

void
plat_power_off(void)
{
    if (expansion_mode && main_window && !(runctl_pause_reasons() & RUN_PAUSE_POWER)) {
        runctl_pause(RUN_PAUSE_POWER);
        // Flush only after the current instruction and device handler return.
        runctl_call([](void *) {
            ide_wait_for_async_reads();
            hdd_image_sync_all();
            nvr_save();
#ifdef PHYSICAL_STORAGE
            storage_physics_coasting();
#endif
        }, nullptr);
        return;
    }
    if (runctl_pause_reasons() & RUN_PAUSE_POWER) return;
    plat_mouse_capture(0);
    plat_clean_up();
    confirm_exit_cmdl = 0;
    ide_wait_for_async_reads();
    hdd_image_sync_all();
    nvr_save();

    /* Deduct a sufficiently large number of cycles that no instructions will
       run before the main thread is terminated */
    x86_sub_cycles(99999999);

    runctl_request_stop();
    QTimer::singleShot(0, (const QWidget *) main_window, &QMainWindow::close);
}

/* Converts the language code string to a numeric language ID */
int
plat_language_code(char *langcode)
{
    return Preferences::languageCodeToId(QString(langcode));
}

/* Converts the numeric language ID to a language code string */
void
plat_language_code_r(int id, char *outbuf, int len)
{
    qstrncpy(outbuf, Preferences::languageIdToCode(id).toUtf8().constData(), len);
    return;
}

void
plat_ui_language(char *outbuf, int len)
{
    QString code = Preferences::languageIdToCode(lang_id);
    if (code == "system")
        plat_system_language(outbuf, len);
    else
        qstrncpy(outbuf, code.toUtf8().constData(), len);
}

void
plat_system_language(char *outbuf, int len)
{
    QString code = QLocale::system().uiLanguages().value(0, QLocale::system().name());
    qstrncpy(outbuf, code.toUtf8().constData(), len);
}

void *
dynld_module(const char *name, dllimp_t *table)
{
    QString     libraryName = name;
    QFileInfo   fi(libraryName);
    QStringList removeSuffixes = { "dll", "dylib", "so" };
    if (removeSuffixes.contains(fi.suffix())) {
        libraryName = fi.completeBaseName();
    }

    auto lib = std::unique_ptr<QLibrary>(new QLibrary(libraryName));
    if (lib->load()) {
        for (auto imp = table; imp->name != nullptr; imp++) {
            auto ptr = lib->resolve(imp->name);
            if (ptr == nullptr) {
                lib->unload();
                return nullptr;
            }
            auto imp_ptr = reinterpret_cast<void **>(imp->func);
            *imp_ptr     = reinterpret_cast<void *>(ptr);
        }
    } else {
        return nullptr;
    }

    return lib.release();
}

void
dynld_close(void *handle)
{
    auto lib = reinterpret_cast<QLibrary *>(handle);
    if (lib == nullptr)
        return;

    lib->unload();
    delete lib;
}

void
startblit()
{
    blitmx_contention++;
    if (blitmx.try_lock()) {
        return;
    }

    blitmx.lock();
}

/* startblit(), but giving up after timeout_ms; nonzero if the lock is held.
   For the UI thread, which must not wait on an emulation thread that may
   itself be waiting on the UI thread. */
int
startblit_timeout(int timeout_ms)
{
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);

    blitmx_contention++;
    do {
        if (blitmx.try_lock())
            return 1;
        std::this_thread::yield();
    } while (std::chrono::steady_clock::now() < deadline);
    blitmx_contention--;

    return 0;
}

void
endblit()
{
    blitmx_contention--;
    blitmx.unlock();
    if (blitmx_contention > 0) {
        /*
         * Keep contention handoff cooperative without injecting a fixed 1 ms stall
         * into emulation cadence.
         */
        std::this_thread::yield();
    }
}
} /*extern "C" */

#ifdef Q_OS_WINDOWS
size_t
mbstoc16s(uint16_t dst[], const char src[], int len)
{
    if (src == NULL)
        return 0;
    if (len < 0)
        return 0;

    size_t ret = MultiByteToWideChar(CP_UTF8, 0, src, -1, reinterpret_cast<LPWSTR>(dst), dst == NULL ? 0 : len);

    if (!ret) {
        return -1;
    }

    return ret;
}

size_t
c16stombs(char dst[], const uint16_t src[], int len)
{
    if (src == NULL)
        return 0;
    if (len < 0)
        return 0;

    size_t ret = WideCharToMultiByte(CP_UTF8, 0, reinterpret_cast<LPCWCH>(src), -1, dst, dst == NULL ? 0 : len, NULL, NULL);

    if (!ret) {
        return -1;
    }

    return ret;
}
#endif

#ifdef _WIN32
#    define LIB_NAME_GS   "gsdll64.dll"
#    define LIB_NAME_GPCL "gpcl6dll64.dll"
#    define LIB_NAME_PCAP "Npcap"
#    define LIB_NAME_MDSX "mdsx.dll"
#    define LIB_NAME_AARU "libaaruformat.dll"
#else
#    define LIB_NAME_GS   "libgs"
#    define LIB_NAME_GPCL "libgpcl6"
#    define LIB_NAME_PCAP "libpcap"
#    ifdef __APPLE__
#        define LIB_NAME_MDSX "mdsx.dylib"
#        define LIB_NAME_AARU "libaaruformat.dylib"
#    else
#        define LIB_NAME_MDSX "mdsx.so"
#        define LIB_NAME_AARU "libaaruformat.so"
#    endif
#endif

QMap<int, QByteArray> Preferences::translatedstrings;

void
Preferences::reloadStrings()
{
    translatedstrings.clear();
    translatedstrings[STRING_PCAP_ERROR_NO_DEVICES]     = QCoreApplication::translate("", "No PCap devices found. Make sure %1 is installed and that you are on a %1-compatible network connection.").arg(LIB_NAME_PCAP).toUtf8();
    translatedstrings[STRING_PCAP_ERROR_INVALID_DEVICE] = QCoreApplication::translate("", "Invalid PCap device. Make sure %1 is installed and that you are on a %1-compatible network connection.").arg(LIB_NAME_PCAP).toUtf8();
    translatedstrings[STRING_GHOSTSCRIPT_ERROR]         = QCoreApplication::translate("", "Unable to initialize Ghostscript. %1 is required for automatic conversion of PostScript files to PDF.\n\nAny documents sent to the generic PostScript printer will be saved as PostScript (.ps) files.").arg(LIB_NAME_GS).toUtf8();
    translatedstrings[STRING_GHOSTPCL_ERROR]       = QCoreApplication::translate("", "Unable to initialize GhostPCL. %1 is required for automatic conversion of PCL files to PDF.\n\nAny documents sent to the generic PCL printer will be saved as Printer Command Language (.pcl) files.").arg(LIB_NAME_GPCL).toUtf8();
    translatedstrings[STRING_HW_NOT_AVAILABLE_MACHINE]  = QCoreApplication::translate("", "Machine \"%s\" is not available due to missing ROMs in the roms/machines directory. Switching to an available machine.").toUtf8();
    translatedstrings[STRING_HW_NOT_AVAILABLE_VIDEO]    = QCoreApplication::translate("", "Video card \"%s\" is not available due to missing ROMs in the roms/video directory. Switching to an available video card.").toUtf8();
    translatedstrings[STRING_HW_NOT_AVAILABLE_DEVICE]   = QCoreApplication::translate("", "Device \"%s\" is not available due to missing ROMs. Ignoring the device.").toUtf8();
    translatedstrings[STRING_HW_NOT_AVAILABLE_TITLE]    = QCoreApplication::translate("", "Hardware not available").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_TITLE] = QCoreApplication::translate("", "Unsupported Hardware").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_TEXT] = QCoreApplication::translate("", "Hardware in this machine profile is not supported by this current build of 86Box.").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_OTHERS] = QCoreApplication::translate("", "(and %i others)").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_REPLACE] = QCoreApplication::translate("", "Loading the configuration anyway will replace the machine and overwrite the existing configuration.").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_REMOVE] = QCoreApplication::translate("", "Loading the configuration anyway will remove these components and overwrite the existing configuration.").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_REPLACE_REMOVE] = QCoreApplication::translate("", "Loading the configuration anyway will replace the machine, remove the other components and overwrite the existing configuration.").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_CONTINUE] = QCoreApplication::translate("", "Do you want to continue?").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_MACHINE] = QCoreApplication::translate("", "Machine type \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_VIDEO] = QCoreApplication::translate("", "Video card \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_KEYBOARD] = QCoreApplication::translate("", "Keyboard \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_MOUSE] = QCoreApplication::translate("", "Mouse \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_TABLET] = QCoreApplication::translate("", "Tablet \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_JOYSTICK] = QCoreApplication::translate("", "Joystick \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_SOUND] = QCoreApplication::translate("", "Sound card \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_MIDI_OUT] = QCoreApplication::translate("", "MIDI output device \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_MIDI_IN] = QCoreApplication::translate("", "MIDI input device \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_NETWORK] = QCoreApplication::translate("", "Network card \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_SERIAL] = QCoreApplication::translate("", "Serial port device \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_PARALLEL] = QCoreApplication::translate("", "Parallel port device \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_GAMEPORT] = QCoreApplication::translate("", "Game port \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_SCSI] = QCoreApplication::translate("", "SCSI card \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_FDC] = QCoreApplication::translate("", "Floppy controller \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_HDC] = QCoreApplication::translate("", "Disk controller \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_CDROM_INTERFACE] = QCoreApplication::translate("", "CD-ROM interface \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_MEMORY] = QCoreApplication::translate("", "Memory expansion card \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_ROM] = QCoreApplication::translate("", "ROM expansion card \"%s\"").toUtf8();
    translatedstrings[STRING_UNSUPPORTED_RTC] = QCoreApplication::translate("", "RTC card \"%s\"").toUtf8();
    translatedstrings[STRING_NET_ERROR]                 = QCoreApplication::translate("", "Failed to initialize network driver:\n\n%s\n\nThe network configuration will be switched to the null driver.").toUtf8();
    translatedstrings[STRING_ESCP_ERROR]                = QCoreApplication::translate("", "Unable to find Dot-Matrix fonts. TrueType fonts in the \"roms/printer/fonts\" directory are required for the emulation of the Generic ESC/P 2 Dot-Matrix Printer.").toUtf8();
    translatedstrings[STRING_EDID_READ_ERROR]           = QCoreApplication::translate("", "EDID file \"%s\" is invalid.").toUtf8();
    translatedstrings[STRING_EDID_TOO_LARGE]            = QCoreApplication::translate("", "EDID file \"%s\" is too large.").toUtf8();
    translatedstrings[STRING_CDROM_OPEN_ISO_ERROR]      = QCoreApplication::translate("", "Unable to open image or folder \"%s\".").toUtf8();
    translatedstrings[STRING_CDROM_OPEN_CUE_ERROR]      = QCoreApplication::translate("", "Unable to open cue sheet \"%s\".").toUtf8();
    translatedstrings[STRING_CDROM_OPEN_MDS_ERROR]      = QCoreApplication::translate("", "Unable to open MDS file \"%s\".").toUtf8();
    translatedstrings[STRING_CDROM_LOAD_IMAGE_ERROR]    = QCoreApplication::translate("", "Unable to load CD-ROM image \"%s\".").toUtf8();
    translatedstrings[STRING_CDROM_LOAD_MDSX_ERROR]     = QCoreApplication::translate("", "Unable to load image \"%s\": %1 is missing, which is required for Daemon Tools MDS v2 and MDX image support.").arg(LIB_NAME_MDSX).toUtf8();
    translatedstrings[STRING_CDROM_LOAD_AARU_ERROR]     = QCoreApplication::translate("", "Unable to load image \"%s\": %1 is missing, which is required for Aaru format image support.").arg(LIB_NAME_AARU).toUtf8();
    translatedstrings[STRING_CDROM_DVD_IN_CD_DRIVE]     = QCoreApplication::translate("", "The DVD image \"%s\" has been inserted into a drive that does not support DVD media and will be ignored.").toUtf8();
    translatedstrings[STRING_CDROM_IMAGE_TOO_LARGE]     = QCoreApplication::translate("", "The image \"%s\" exceeds the maximum capacity of this drive and will be ignored.").toUtf8();
    translatedstrings[STRING_CDROM_HOST_IN_USE]         = QCoreApplication::translate("", "The drive is in use by another application. Close it and select the drive again.").toUtf8();
    translatedstrings[STRING_CDROM_HOST_ERROR]          = QCoreApplication::translate("", "The drive cannot be opened. See the log for more information.").toUtf8();
    translatedstrings[STRING_CHARDEV_CONNECT_ERROR]     = QCoreApplication::translate("", "%s: Could not connect to %s: %s").toUtf8();
    translatedstrings[STRING_CHARDEV_CREATE_ERROR]      = QCoreApplication::translate("", "%s: Could not create %s: %s").toUtf8();
    translatedstrings[STRING_CHARDEV_ATTACHED]          = QCoreApplication::translate("", "%s: Attached to %s").toUtf8();
    translatedstrings[STRING_CHARDEV_VCON_IN_USE]       = QCoreApplication::translate("", "%s: Virtual console already in use by %s").toUtf8();
    translatedstrings[STRING_CHARDEV_TERMINAL_ERROR]    = QCoreApplication::translate("", "%s: Could not create terminal: %s").toUtf8();
    translatedstrings[STRING_USB_NO_PORT]               = QCoreApplication::translate("", "%s was not connected: every USB port of this machine is in use.").toUtf8();
    translatedstrings[STRING_USB_NO_CONTROLLER]         = QCoreApplication::translate("", "%s was not connected: this machine has no USB controller that can take devices.").toUtf8();
    translatedstrings[STRING_PC98_SASI_CONFIRM_IMPORT]  = QCoreApplication::translate("", "The PC-9801-27 cannot use this disk layout directly.\n%s\n\nConvert this image to a %u MB SASI disk with 256-byte sectors?\n%s\n\n86Box will save the copy's path in the VM configuration and use it for all writes and future boots. The original will remain unchanged. Choose No to leave this disk disconnected.").toUtf8();
    translatedstrings[STRING_PC98_SASI_CONFIRM_REUSE]   = QCoreApplication::translate("", "The PC-9801-27 cannot use this disk layout directly.\n%s\n\nUse the existing %u MB SASI copy with 256-byte sectors?\n%s\n\n86Box will save the copy's path in the VM configuration and use it for all writes and future boots. The original will remain unchanged. Choose No to leave this disk disconnected.").toUtf8();
    translatedstrings[STRING_MINDSET_HDC_SECTOR_SIZE]   = QCoreApplication::translate("", "SASI disk %u could not be attached:\n%s\n\nThe Mindset needs an image with 512-byte sectors.").toUtf8();
    translatedstrings[STRING_MINDSET_HDC_TYPE_INVALID]  = QCoreApplication::translate("", "SASI disk %u could not be attached:\n%s\n\nThe selected drive type setting is not valid. The disk was not installed.").toUtf8();
    translatedstrings[STRING_MINDSET_HDC_GEOM_MISMATCH] = QCoreApplication::translate("", "SASI disk %u could not be attached:\n%s\n\nAll drives share the same jumpers, so they must match the same cartridge geometry. This disk matches %u/%u/%u, but %s matches %u/%u/%u. No drives were installed.").toUtf8();
    translatedstrings[STRING_MINDSET_HDC_GEOM_SETTING]  = QCoreApplication::translate("", "SASI disk %u could not be attached:\n%s\n\nThe configured geometry %u/%u/%u does not match the drive type setting (%u/%u/%u). The disk was not installed.").toUtf8();
    translatedstrings[STRING_MINDSET_HDC_GEOM_UNSUP]    = QCoreApplication::translate("", "SASI disk %u could not be attached:\n%s\n\nThe configured geometry %u/%u/%u does not match any supported drive type. The disk was not installed.").toUtf8();
    translatedstrings[STRING_MINDSET_HDC_GEOM_TYPE]     = QCoreApplication::translate("", "SASI disk %u could not be attached:\n%s\n\nThe configured geometry %u/%u/%u does not match drive type %u (%u/%u/%u). The disk was not installed.").toUtf8();
#ifdef USE_VFIO
    translatedstrings[STRING_VFIO_NO_CONTAINER]         = QCoreApplication::translate("", "VFIO: Could not open /dev/vfio/vfio: %s. Make sure the vfio-pci module is loaded.").toUtf8();
    translatedstrings[STRING_VFIO_INVALID_LOCATION]     = QCoreApplication::translate("", "VFIO %s: Invalid device location.").toUtf8();
    translatedstrings[STRING_VFIO_DEVICE_NOT_FOUND]     = QCoreApplication::translate("", "VFIO %s: Device not found.").toUtf8();
    translatedstrings[STRING_VFIO_NO_IOMMU_GROUP]       = QCoreApplication::translate("", "VFIO %s: Device has no IOMMU group. Make sure VT-d or IOMMU is enabled on your system.").toUtf8();
    translatedstrings[STRING_VFIO_NOT_BOUND]            = QCoreApplication::translate("", "VFIO %s: Device is not bound to vfio-pci.").toUtf8();
    translatedstrings[STRING_VFIO_GROUP_OPEN_ERROR]     = QCoreApplication::translate("", "VFIO %s: Could not open IOMMU group %d: %s").toUtf8();
    translatedstrings[STRING_VFIO_GROUP_NOT_VIABLE]     = QCoreApplication::translate("", "VFIO %s: IOMMU group %d is not viable. All devices in the group must be bound to vfio-pci.").toUtf8();
    translatedstrings[STRING_VFIO_DMA_ERROR]            = QCoreApplication::translate("", "VFIO: Could not map guest memory for DMA: %s. The locked memory limit (ulimit -l) may be too low.").toUtf8();
    translatedstrings[STRING_VFIO_ROM_FILE_FALLBACK]    = QCoreApplication::translate("", "VFIO %s: Could not read ROM file \"%s\"; using the device's own ROM.").toUtf8();
    translatedstrings[STRING_VFIO_ROM_FILE_DISABLED]    = QCoreApplication::translate("", "VFIO %s: Could not read ROM file \"%s\"; the ROM is disabled.").toUtf8();
    translatedstrings[STRING_VFIO_ROM_INVALID]          = QCoreApplication::translate("", "VFIO %s: The ROM looks invalid. A custom ROM can be loaded through the VFIO settings.").toUtf8();
    translatedstrings[STRING_VFIO_SETUP_QUESTION]      = QCoreApplication::translate("", "VFIO: These devices must be bound to vfio-pci, which requires administrator rights:\n\n%s\nBind them now?").toUtf8();
    translatedstrings[STRING_VFIO_SETUP_ACCESS]        = QCoreApplication::translate("", "VFIO: Administrator rights are required to give 86Box access to the passed-through devices. Continue?").toUtf8();
    translatedstrings[STRING_VFIO_SETUP_GROUP]         = QCoreApplication::translate("", "These devices were not selected, but share an IOMMU group with a selected device, so they will be bound as well:").toUtf8();
    translatedstrings[STRING_VFIO_SETUP_REFUSED]       = QCoreApplication::translate("", "VFIO %s: IOMMU group %d also contains %s, which the host needs. The group will not be bound to vfio-pci.").toUtf8();
    translatedstrings[STRING_VFIO_SETUP_FAILED]        = QCoreApplication::translate("", "VFIO: Could not prepare the devices for passthrough:\n%s").toUtf8();
    translatedstrings[STRING_VFIO_SETUP_MANUAL]        = QCoreApplication::translate("", "VFIO: Administrator rights could not be requested. To prepare the devices for passthrough, run this command, then hard reset:\n\n%s").toUtf8();
#endif
}

char *
plat_get_string(int i)
{
    if (Preferences::translatedstrings.empty()) {
        if (!Preferences::translationsLoaded)
            Preferences::loadTranslators(QCoreApplication::instance());
        Preferences::reloadStrings();
    }

    return Preferences::translatedstrings[i].data();
}

int
plat_chdir(char *path)
{
    return QDir::setCurrent(QString(path)) ? 0 : -1;
}

#ifdef _WIN32
void plat_get_system_directory(char *outbuf)
{
    wchar_t wc[512];
    GetSystemWindowsDirectoryW(wc, 512);
    QString str = QString::fromWCharArray(wc);
    strcpy(outbuf, str.toUtf8());
}
#endif

void
plat_get_global_config_dir(char *outbuf, const size_t len)
{
    if (portable_mode) {
        strncpy(outbuf, exe_path, len);
    } else {
        const auto dir = QDir(QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
        if (!dir.exists()) {
            if (!dir.mkpath(".")) {
                qWarning("Failed to create global configuration directory %s", dir.absolutePath().toUtf8().constData());
            }
        }
        strncpy(outbuf, dir.canonicalPath().toUtf8().constData(), len);
    }

    path_slash(outbuf);
}

void
plat_get_global_data_dir(char *outbuf, const size_t len)
{
    if (portable_mode) {
        strncpy(outbuf, exe_path, len);
    } else {
        const auto dir = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation));
        if (!dir.exists()) {
            if (!dir.mkpath(".")) {
                qWarning("Failed to create global data directory %s", dir.absolutePath().toUtf8().constData());
            }
        }
        strncpy(outbuf, dir.canonicalPath().toUtf8().constData(), len);
    }

    path_slash(outbuf);
}

void
plat_get_temp_dir(char *outbuf, const uint8_t len)
{
    const auto dir = QDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation));
    strncpy(outbuf, dir.canonicalPath().toUtf8().constData(), len);
    path_slash(outbuf);
}

void
plat_get_vmm_dir(char *outbuf, const size_t len)
{
    QString path;

    if (portable_mode) {
        path = QDir(exe_path).filePath(VMM_PATH);
    } else {
#ifdef Q_OS_WINDOWS
        path = QDir::home().filePath(VMM_PATH_WINDOWS);
#else
        path = QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)).filePath(VMM_PATH);
#endif
    }

    strncpy(outbuf, path.toUtf8().constData(), len);
    path_slash(outbuf);
}

void
plat_init_rom_paths(void)
{
    auto paths = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);

#ifdef _WIN32
    // HACK: The standard locations returned for GenericDataLocation include
    // the EXE path and a `data` directory within it as the last two entries.

    // Remove the entries as we don't need them.
    paths.removeLast();
    paths.removeLast();
#endif

    for (auto &path : paths) {
#ifdef __APPLE__
        rom_add_path(QDir(path).filePath("net." EMU_NAME "." EMU_NAME "/roms").toUtf8().constData());
        rom_add_path(QDir(path).filePath(EMU_NAME "/roms").toUtf8().constData());
#else
        rom_add_path(QDir(path).filePath(EMU_NAME "/roms").toUtf8().constData());
#endif
    }
}

void
plat_init_asset_paths(void)
{
    auto paths = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);

#ifdef _WIN32
    // HACK: The standard locations returned for GenericDataLocation include
    // the EXE path and a `data` directory within it as the last two entries.

    // Remove the entries as we don't need them.
    paths.removeLast();
    paths.removeLast();
#endif

    for (auto &path : paths) {
#ifdef __APPLE__
        asset_add_path(QDir(path).filePath("net." EMU_NAME "." EMU_NAME "/assets").toUtf8().constData());
        asset_add_path(QDir(path).filePath(EMU_NAME "/assets").toUtf8().constData());
#else
        asset_add_path(QDir(path).filePath(EMU_NAME "/assets").toUtf8().constData());
#endif
    }
}

void
plat_get_cpu_string(char *outbuf, uint8_t len)
{
    QString cpu_string("Unknown");
    /* Write the default string now in case we have to exit early from an error */
    qstrncpy(outbuf, cpu_string.toUtf8().constData(), len);

#ifdef Q_OS_WINDOWS
    HKEY hKey;
    if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", 0, KEY_QUERY_VALUE, &hKey) == ERROR_SUCCESS) {
        unsigned char buf[256];
        DWORD         bufSize = sizeof(buf);
        if (RegQueryValueExA(hKey, "ProcessorNameString", NULL, NULL, buf, &bufSize) == ERROR_SUCCESS)
            cpu_string = reinterpret_cast<const char *>(buf);
        RegCloseKey(hKey);
    }
#elif defined(Q_OS_LINUX)
    QString cpuinfo("/proc/cpuinfo");
    if (!QFileInfo(cpuinfo).isReadable())
        return;
    QFile file(cpuinfo);
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QTextStream textStream(&file);
        auto regex = QRegularExpression(QStringLiteral("model name\\s*:\\s*(.+)"));
        QString line;
        while (!(line = textStream.readLine()).isNull()) {
            auto match = regex.match(line);
            if (match.hasMatch()) {
                cpu_string = match.captured(1).trimmed();
                break;
            }
        }
        file.close();
    }
#elif defined(Q_OS_MACOS)
    auto process = new QProcess();
    process->start("/usr/sbin/sysctl", QStringList() << "machdep.cpu.brand_string");
    if (!process->waitForStarted() || !process->waitForFinished())
        return;
    auto command_result = QString(process->readAll());
    auto idx = command_result.indexOf(':');
    if (idx > -1)
        cpu_string = command_result.mid(idx + 1).trimmed();
#endif

    qstrncpy(outbuf, cpu_string.toUtf8().constData(), len);
}

void
plat_set_thread_name(void *thread, const char *name)
{
#ifdef Q_OS_WINDOWS
    if (!kernel32_handle) {
        kernel32_handle = dynld_module("kernel32.dll", kernel32_imports);
        if (!kernel32_handle) {
            kernel32_handle        = kernel32_imports; /* store dummy pointer to avoid trying again */
            pSetThreadDescription  = NULL;
            pSetProcessInformation = NULL;
        }
    }

    if (pSetThreadDescription) {
        wchar_t wname[1024];
        mbstowcs(wname, name, (sizeof(wname) / sizeof(wname[0])) - 1);
        pSetThreadDescription(thread ? (HANDLE) thread : GetCurrentThread(), wname);
    }
#else
#    ifdef Q_OS_DARWIN
    if (thread) /* macOS pthread can only set self's name */
        return;
    char truncated[64];
#    elif defined(Q_OS_NETBSD)
    char truncated[64];
#    elif defined(__HAIKU__)
    if (thread) /* BeOS threads can only easily set self's name */
        return;
    char truncated[32];
#    else
    char truncated[16];
#    endif
    strncpy(truncated, name, sizeof(truncated) - 1);
#    ifdef Q_OS_DARWIN
    pthread_setname_np(truncated);
#    elif defined(Q_OS_NETBSD)
    pthread_setname_np(thread ? *((pthread_t *) thread) : pthread_self(), truncated, (void *) "%s");
#    elif defined(__HAIKU__)
    rename_thread(find_thread(NULL), truncated);
#    elif defined(Q_OS_OPENBSD)
    pthread_set_name_np(thread ? *((pthread_t *) thread) : pthread_self(), truncated);
#    else
    pthread_setname_np(thread ? *((pthread_t *) thread) : pthread_self(), truncated);
#    endif
#endif
}

void
plat_break(void)
{
#ifdef Q_OS_WINDOWS
    DebugBreak();
#else
    raise(SIGTRAP);
#endif
}

#if !defined(Q_OS_WINDOWS) && !defined(Q_OS_MACOS)
static int
have_env_var(const char *var, const char *cmp = NULL)
{
    const char *val = getenv(var);
    return val && (cmp ? !strnicmp(val, cmp, strlen(cmp)) : val[0]);
}
#endif

int
plat_run_command(const char *cmd, const char **env, const char *title)
{
    auto process = new QProcess();
    process->setInputChannelMode(QProcess::ForwardedInputChannel);
    process->setProcessChannelMode(QProcess::ForwardedChannels);
    process->setWorkingDirectory(QString::fromUtf8(usr_path));

    /* Take advantage of macOS displaying the script name in the title bar. */
    auto titleq = QString::fromUtf8(title);
#ifndef Q_OS_WINDOWS
    char buf[PATH_MAX];
#endif
#ifdef Q_OS_MACOS
    auto idx = titleq.lastIndexOf('\n');
    if (idx > -1) {
        snprintf(buf, sizeof(buf), "%s", titleq.mid(idx + 1).replace('/', QChar(0xff0f)).toUtf8().constData()); /* replace slash with fullwidth slash */
        titleq.truncate(idx);
    } else
#endif
#ifndef Q_OS_WINDOWS
        buf[0] = '\0';
#endif
    titleq.replace(QRegularExpression(QStringLiteral("\\n([^\\n]*)")), QStringLiteral(" [\\1]"));

    if (
#ifndef Q_OS_WINDOWS
        titleq.isNull() &&
#endif
        env && *env) { /* set environment variables for direct execution */
        auto envq = QProcessEnvironment::systemEnvironment();
        while (*env) {
            if (!*env[0]) {
                env++;
                continue;
            }
            auto varq = QString::fromUtf8(*env++);
            auto idx = varq.indexOf('=');
            if (idx > 0)
                envq.insert(varq.left(idx), varq.mid(idx + 1));
            else
                envq.insert(varq, QStringLiteral(""));
        }
        process->setProcessEnvironment(envq);
    }

#ifdef Q_OS_WINDOWS
    /* Set up terminal execution if requested. */
    if (!titleq.isNull()) {
        auto titlew = titleq.toStdWString();
        process->setCreateProcessArgumentsModifier([titlew] (QProcess::CreateProcessArguments *args) {
            args->flags |= CREATE_NEW_CONSOLE;
            args->startupInfo->dwFlags &= ~STARTF_USESTDHANDLES;
            if (titlew[0])
                args->startupInfo->lpTitle = (wchar_t *) titlew.c_str();
        });
    }

    /* Execute command. */
    process->setProgram(QString::fromUtf8(getenv("ComSpec")));
    process->setNativeArguments(QString::fromUtf8(cmd).prepend(QStringLiteral("/c ")));
    return process->startDetached();
#else
    /* Generate script. */
    if (!buf[0])
        plat_tempfile(buf, (char *) ".temp", (char *) ".sh");
    char *script = nvr_path(buf);
    QFile f(script);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text))
        return 0;
    f.write("#!/bin/sh\nrm -f -- \"$0\"\n");
#    ifdef Q_OS_MACOS
    bool title_is_dir = (titleq == QDir(QDir::cleanPath(process->workingDirectory())).dirName());
    if (title_is_dir)
        titleq = QStringLiteral("");
    f.write("cd '");
    f.write(process->workingDirectory().replace(QStringLiteral("'"), QStringLiteral("'\\''")).toUtf8());
    f.write("'\n. /etc/$([ -n \"$BASH\" ] && echo ba || ([ -n \"$ZSH_VERSION\" ] && echo z))shrc_$TERM_PROGRAM\nupdate_terminal_cwd\n");
#    endif
    if (
#    ifdef Q_OS_MACOS
        title_is_dir ||
#    endif
        !titleq.isEmpty()) {
        f.write("printf '\\e]0;%s\\a' '");
        f.write(titleq.replace(QStringLiteral("\a"), QStringLiteral("")).replace(QStringLiteral("'"), QStringLiteral("'\\''")).toUtf8());
        f.write("'\n");
    }
    if (!titleq.isNull()) {
        if (env && *env) { /* set environment variables for terminal execution */
            f.write("export");
            while (*env) {
                if (!*env[0]) {
                    env++;
                    continue;
                }
                auto varq = QString::fromUtf8(*env++);
                if (!varq.contains('='))
                    varq.append('=');
                f.write(varq.replace(QStringLiteral("'"), QStringLiteral("'\\''")).prepend(QStringLiteral(" '")).append(QStringLiteral("'")).toUtf8());
            }
            f.write("\n");
        }
    }
    f.write("clear\n");
    f.write(cmd);
    f.write("\n");
    f.close();
    f.setPermissions(QFileDevice::ReadUser | QFileDevice::WriteUser | QFileDevice::ExeUser);

    /* Execute script directly or under a terminal emulator if requested. */
    if (titleq.isNull()) {
        process->setProgram(QStringLiteral("/bin/sh"));
        process->setArguments(QStringList() << script);
        if (process->startDetached())
            return 1;
    } else {
#    ifdef Q_OS_MACOS
        /* We can't control the lack of auto-exit by default. */
        process->setProgram(QStringLiteral("open"));
        process->setArguments(QStringList() << QStringLiteral("-b") << QStringLiteral("com.apple.Terminal") << script);
        process->start();
        if (process->waitForStarted() && process->waitForFinished())
            return 1;
#    else
        /* Build terminal list, prioritizing the detected desktop environment's own terminal.
           Derived from xdg-utils/scripts/xdg-utils-common.in:detectDE */
        QStringList terminals;
        bool is_kde = have_env_var("XDG_CURRENT_DESKTOP", "KDE") || have_env_var("KDE_FULL_SESSION");
        if (is_kde || have_env_var("XDG_CURRENT_DESKTOP", "TDE") || have_env_var("XDG_CURRENT_DESKTOP", "Trinity") || have_env_var("DESKTOP_SESSION", "trinity") || have_env_var("TDE_FULL_SESSION"))
            terminals.prepend(QStringLiteral("konsole"));
        else
            terminals << QStringLiteral("konsole");
        if (have_env_var("XDG_CURRENT_DESKTOP", "GNOME") || have_env_var("DESKTOP_SESSION", "gnome") || have_env_var("GNOME_DESKTOP_SESSION_ID") ||
            have_env_var("XDG_CURRENT_DESKTOP", "Cinnamon") || have_env_var("XDG_CURRENT_DESKTOP", "X-Cinnamon") ||
            have_env_var("XDG_CURRENT_DESKTOP", "Unity"))
            terminals.prepend(QStringLiteral("gnome-terminal"));
        else
            terminals << QStringLiteral("gnome-terminal");
        if (have_env_var("XDG_CURRENT_DESKTOP", "MATE") || have_env_var("DESKTOP_SESSION", "MATE") || have_env_var("MATE_DESKTOP_SESSION_ID"))
            terminals.prepend(QStringLiteral("mate-terminal"));
        else
            terminals << QStringLiteral("mate-terminal");
        if (have_env_var("XDG_CURRENT_DESKTOP", "XFCE") || have_env_var("DESKTOP_SESSION", "xfce") || have_env_var("DESKTOP_SESSION", "xfce4") || have_env_var("DESKTOP_SESSION", "Xfce Session"))
            terminals.prepend(QStringLiteral("xfce4-terminal"));
        else
            terminals << QStringLiteral("xfce4-terminal");
        if (have_env_var("XDG_CURRENT_DESKTOP", "LXQt") || have_env_var("LXQT_SESSION_CONFIG"))
            terminals.prepend(QStringLiteral("qterminal"));
        else
            terminals << QStringLiteral("qterminal");
        if (have_env_var("XDG_CURRENT_DESKTOP", "LXDE") || have_env_var("DESKTOP_SESSION", "LXDE") || have_env_var("DESKTOP_SESSION", "Lubuntu"))
            terminals.prepend(QStringLiteral("lxterminal"));
        else
            terminals << QStringLiteral("lxterminal");
        terminals.prepend(QStringLiteral("kitty")); /* priority 3 (non-DE terminal likely to be willingly installed by user) */
        terminals.prepend(QStringLiteral("x-terminal-emulator")); /* priority 2 (Debian alternatives system) */
        terminals.prepend(QStringLiteral("xdg-terminal-exec")); /* priority 1 (still a proposal with limited adoption as of writing) */
        terminals << QStringLiteral("xterm") << QStringLiteral("urxvt") << QStringLiteral("rxvt"); /* priority last */

        /* Try executing terminals. */
        for (const auto &terminal : terminals) {
            process->setProgram(terminal);
            QStringList args;
            if (terminal == QStringLiteral("xdg-terminal-exec")) {
                args << QStringLiteral("--title=" EMU_NAME) << QStringLiteral("--dir=").append(process->workingDirectory()) << QStringLiteral("--");
            } else if (terminal == QStringLiteral("gnome-terminal")) {
                /* Really old versions will ignore -t and print a warning. */
                args << QStringLiteral("-t") << QStringLiteral(EMU_NAME) << QStringLiteral("--");
            } else {
                /* Hide script name in the Konsole title bar. */
                bool is_konsole = (terminal == QStringLiteral("konsole"));
                if (is_konsole && is_kde) /* KDE konsole */
                    args << QStringLiteral("-p") << QStringLiteral("tabtitle=%w");
                else if (is_konsole || /* Trinity Konsole (no effect on KDE Konsole) */
                         (terminal == QStringLiteral("x-terminal-emulator")) ||
                         (terminal == QStringLiteral("xterm")) || terminal.endsWith(QStringLiteral("rxvt")))
                    args << QStringLiteral("-T") << QStringLiteral(EMU_NAME);
                else if (terminal == QStringLiteral("mate-terminal"))
                    args << QStringLiteral("-t") << QStringLiteral(EMU_NAME);
                args << QStringLiteral("-e");
            }
            process->setArguments(args << script);
            if (process->startDetached())
                return 1;
        }
#    endif
    }

    /* Delete script if execution failed. */
    f.remove();
    return 0;
#endif
}
