/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Windows named pipe and UNIX FIFO character device.
 *
 *
 *
 * Authors: RichardG, <richardg867@gmail.com>
 *
 *          Copyright 2026 RichardG.
 */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#    define WIN32_LEAN_AND_MEAN
#    include <windows.h>
#else
#    include <errno.h>
#    include <unistd.h>
#    include <fcntl.h>
#    include <sys/stat.h>
#endif
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/ini.h>
#include <86box/char.h>
#include <86box/log.h>
#include <86box/plat.h>
#include <86box/ui.h>

#ifdef ENABLE_CHAR_PIPE_LOG
int char_pipe_do_log = ENABLE_CHAR_PIPE_LOG;

static void
char_pipe_log(void *priv, const char *fmt, ...)
{
    va_list ap;

    if (char_pipe_do_log) {
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define char_pipe_log(priv, fmt, ...)
#endif

typedef struct {
    void        *log;
    char_port_t *port;
    int          mode;
    uint32_t     last_connect_attempt;
    unsigned int reconnect : 1;
    unsigned int server    : 1;
#ifdef _WIN32
    unsigned int block_connect : 1;
    char         path[257]; /* "The entire pipe name string can be up to 256 characters long." */
    HANDLE       fd;
#else
    unsigned int block_connect_in  : 1;
    unsigned int block_connect_out : 1;
    unsigned int direction         : 1;
    size_t       path_len;
    char        *path_in;
    char        *path_out;
    int          fd_in;
    int          fd_out;
#endif
} char_pipe_t;

static void
char_pipe_disconnect(char_pipe_t *dev, int fds)
{
#ifdef _WIN32
    if (fds && CHAR_FD_VALID(dev->fd)) {
        /* If the client is gone, keep the server pipe and listen for another client on it. Recreating
           the pipe would allow the other end to find it missing or to take over the server role. */
        int keep = (fds != 3) && dev->server && !dev->block_connect && DisconnectNamedPipe(dev->fd);
        if (keep && !ConnectNamedPipe(dev->fd, NULL)) {
            DWORD err = GetLastError();
            keep      = (err == ERROR_PIPE_LISTENING) || (err == ERROR_PIPE_CONNECTED);
        }
        if (!keep) {
            /* Don't flush, as that blocks until the other end reads everything, which may never happen.
               The other end can still read any remaining data as long as the pipe is not disconnected. */
            CloseHandle(dev->fd);
            dev->fd = INVALID_HANDLE_VALUE;
        }
    }

    int prev           = dev->block_connect;
    dev->block_connect = 1;
    char_update_status(dev->port);
    dev->block_connect = prev;
#else
    if (fds && (dev->fd_in == dev->fd_out) && CHAR_FD_VALID(dev->fd_in)) { /* PTY mode */
        close(dev->fd_in);
        dev->fd_in = dev->fd_out = -1;
    } else {
        if ((fds & 1) && CHAR_FD_VALID(dev->fd_in)) {
            close(dev->fd_in);
            dev->fd_in = -1;
        }
        if ((fds & 2) && CHAR_FD_VALID(dev->fd_out)) {
            close(dev->fd_out);
            dev->fd_out = -1;
        }
    }

    int prev_in           = dev->block_connect_in;
    int prev_out          = dev->block_connect_out;
    dev->block_connect_in = dev->block_connect_out = 1;
    char_update_status(dev->port);
    dev->block_connect_in  = prev_in;
    dev->block_connect_out = prev_out;
#endif
}

static int
char_pipe_connect(char_pipe_t *dev, int startup)
{
#ifdef _WIN32
    /* Stop if the server pipe was kept after a disconnection. */
    if (CHAR_FD_VALID(dev->fd))
        return 1;
#endif

    /* Limit the connection attempt rate. */
    uint32_t now = plat_get_ticks();
    if (LIKELY(!startup) && ((now - dev->last_connect_attempt) < CHAR_RECONNECT_MS))
        return 0;
    dev->last_connect_attempt = now;

    /* Stop if there's nothing to connect to. */
#ifdef _WIN32
    if (!dev->path[0])
#else
    if (!(dev->path_in && dev->path_in[0]) && !(dev->path_out && dev->path_out[0]))
#endif
    {
        if (startup)
            char_pipe_log(dev->log, "No path specified\n");
        return 0;
    }

    char msg[1024];
#ifdef _WIN32
    /* Connect or create pipe. */
    char  fmt[512];
    DWORD create_err = 0;
retry:
    if (dev->mode != CHAR_PIPE_MODE_CLIENT) {
        dev->fd = CreateNamedPipeA(dev->path, PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_NOWAIT, 1, 65536, 65536, NMPWAIT_USE_DEFAULT_WAIT, NULL);
        if (CHAR_FD_VALID(dev->fd)) {
            char_pipe_log(dev->log, "Created new pipe: %s\n", dev->path);
            dev->block_connect = !dev->reconnect;
            dev->server        = 1;
        } else {
            create_err = GetLastError();
            char_pipe_log(dev->log, "CreateNamedPipeA failed (%08X)\n", create_err);

            snprintf(fmt, sizeof(fmt), "FormatMessageA failed");
            FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, create_err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), fmt, sizeof(fmt), NULL);
            snprintf(msg, sizeof(msg), plat_get_string(STRING_CHARDEV_CREATE_ERROR), dev->port->name, dev->path, fmt);
            if (dev->mode == CHAR_PIPE_MODE_SERVER)
                goto errmsg;
            else
                goto client;
        }
    } else {
client:
        dev->fd = CreateFileA(dev->path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        if (CHAR_FD_VALID(dev->fd)) {
            char_pipe_log(dev->log, "Connected to existing pipe: %s\n", dev->path);
            dev->block_connect = !dev->reconnect;
            dev->server        = 0;

            /* Configure client pipe. */
            DWORD mode = PIPE_READMODE_BYTE | PIPE_NOWAIT;
            SetNamedPipeHandleState(dev->fd, &mode, NULL, NULL);
        } else {
            DWORD err = GetLastError();
            char_pipe_log(dev->log, "CreateFileA failed (%08X)\n", err);

            /* A server which is still running may take a moment to notice that we disconnected from
               it by hard resetting. Give it some time to do so and start listening again. On auto
               mode, also try again if the server went away after preventing us from becoming one. */
            uint32_t elapsed = plat_get_ticks() - now;
            if (startup && (elapsed < CHAR_RECONNECT_MS) && ((err == ERROR_PIPE_BUSY) || ((err == ERROR_FILE_NOT_FOUND) && (create_err == ERROR_PIPE_BUSY)))) {
                WaitNamedPipeA(dev->path, CHAR_RECONNECT_MS - elapsed);
                goto retry;
            }

            if ((dev->mode != CHAR_PIPE_MODE_CLIENT) && (err != ERROR_PIPE_BUSY)) { /* on auto mode, delay create failed message to here */
                if (startup)
                    ui_msgbox(MBX_ERROR, msg);
                else
                    char_pipe_log(dev->log, "%s\n", msg);
            }
            snprintf(fmt, sizeof(fmt), "FormatMessageA failed");
            FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM, NULL, err, MAKELANGID(LANG_NEUTRAL, SUBLANG_DEFAULT), fmt, sizeof(fmt), NULL);
            snprintf(msg, sizeof(msg), plat_get_string(STRING_CHARDEV_CONNECT_ERROR), dev->port->name, dev->path, fmt);
            goto errmsg;
        }
    }
#else
    /* Connect directly to the configured path if a character device exists there. */
    if ((dev->mode != CHAR_PIPE_MODE_SERVER) && !CHAR_FD_VALID(dev->fd_out) && !CHAR_FD_VALID(dev->fd_in)) {
        char prev                    = dev->path_out[dev->path_len];
        dev->path_out[dev->path_len] = '\0';
        struct stat stats;
        if (!stat(dev->path_out, &stats) && S_ISCHR(stats.st_mode)) {
            dev->fd_out = dev->fd_in = open(dev->path_out, O_RDWR | O_NONBLOCK);
            if (CHAR_FD_VALID(dev->fd_out)) {
                char_pipe_log(dev->log, "Connected to PTY: %s\n", dev->path_out);
                dev->path_out[dev->path_len] = prev;
                goto end;
            } else {
                int err = errno;
                char_pipe_log(dev->log, "PTY open failed (%d)\n", err);

                snprintf(msg, sizeof(msg), plat_get_string(STRING_CHARDEV_CONNECT_ERROR), dev->port->name, dev->path_out, strerror(err));
                ui_msgbox(MBX_ERROR, msg);
                dev->path_out[dev->path_len] = prev;
                goto errmsg;
            }
        }
        dev->path_out[dev->path_len] = prev;
    }

    /* Determine pipe direction. */
    int out_test_fd = -1;
    if (dev->mode == CHAR_PIPE_MODE_SERVER) {
        dev->direction = 0;
    } else if (dev->mode == CHAR_PIPE_MODE_CLIENT) {
        dev->direction = 1;
    } else if (!CHAR_FD_VALID(dev->fd_out) && !CHAR_FD_VALID(dev->fd_in)) { /* autodetection can only be performed if .in isn't already open on this end */
        out_test_fd    = open(dev->path_in, O_WRONLY | O_NONBLOCK);         /* fails if nobody is connected; if successful, fd reused further below */
        dev->direction = CHAR_FD_VALID(out_test_fd);
        char_pipe_log(dev->log, "Autodetected direction: %s\n", dev->direction ? "client" : "server");
    }

    /* Connect or create pipes. */
    for (int i = 0; i <= 1; i++) {
        /* Skip pipe if it's already connected. */
        int *target = (i == 0) ? &dev->fd_out : &dev->fd_in;
        if (CHAR_FD_VALID(*target))
            continue;

        const char *path       = ((i ^ dev->direction) == 0) ? dev->path_out : dev->path_in;
        int         create_err = 0;
        if (CHAR_FD_VALID(out_test_fd)) {
            /* Reuse file descriptor from earlier test. */
            *target     = out_test_fd;
            out_test_fd = -1;
        } else {
            /* Create pipe if it doesn't exist. */
            if (mkfifo(path, 0666)) {
                create_err = errno;
                char_pipe_log(dev->log, "%s mkfifo failed (%d)\n", (i == 0) ? "Output" : "Input", create_err);
            }

            /* Connect to pipe. */
            *target = open(path, ((i == 0) ? O_WRONLY : O_RDONLY) | O_NONBLOCK);
        }
        if (CHAR_FD_VALID(*target)) {
            char_pipe_log(dev->log, "Connected to %s pipe: %s\n", (i == 0) ? "output" : "input", path);
            if (i == 0)
                dev->block_connect_out = !dev->reconnect;
            else
                dev->block_connect_in = !dev->reconnect;
        } else {
            int err = errno;
            char_pipe_log(dev->log, "%s open failed (%d)\n", (i == 0) ? "Output" : "Input", err);

            if ((i == 0) && (errno == ENXIO)) /* don't display error if nobody is connected to the out pipe */
                continue;

            for (int j = 0; j <= 1; j++) {
                snprintf(msg, sizeof(msg), (j == 0) ? plat_get_string(STRING_CHARDEV_CONNECT_ERROR) : plat_get_string(STRING_CHARDEV_CREATE_ERROR), dev->port->name, path, strerror(err));
                if (startup)
                    ui_msgbox(MBX_ERROR, msg);
                else
                    char_pipe_log(dev->log, "%s\n", msg);
                err = create_err;
                if (!err)
                    break;
            }
        }
    }
#endif

#ifndef _WIN32
end:
#endif
    char_update_status(dev->port);
    return 1;

errmsg:
    char_pipe_disconnect(dev, 0); /* just update status */
    if (msg[0]) {
        if (startup)
            ui_msgbox(MBX_ERROR, msg);
        else
            char_pipe_log(dev->log, "%s\n", msg);
    }
    return 0;
}

static size_t
char_pipe_read(uint8_t *buf, size_t len, void *priv)
{
    char_pipe_t *dev = (char_pipe_t *) priv;

#ifdef _WIN32
    int   connect = !CHAR_FD_VALID(dev->fd) && !dev->block_connect;
    DWORD ret     = 0;
retry:
    if (connect)
        char_pipe_connect(dev, 0);
    if (CHAR_FD_VALID(dev->fd)) {
        BOOL result = PeekNamedPipe(dev->fd, NULL, len, NULL, &ret, NULL);
        if (result && (ret > 0))
            result = ReadFile(dev->fd, buf, MIN(len, ret), &ret, NULL);
        if (!result && (!dev->server || (GetLastError() != ERROR_BAD_PIPE))) { /* ERROR_BAD_PIPE = waiting for a client */
            char_pipe_log(dev->log, "ReadFile failed (%08X)\n", GetLastError());
            ret = 0;
            char_pipe_disconnect(dev, 1);
            if (!dev->block_connect && !connect)
#else
    int     connect = !CHAR_FD_VALID(dev->fd_in) && !dev->block_connect_in;
    ssize_t ret     = 0;
retry:
    if (connect)
        char_pipe_connect(dev, 0);
    if (CHAR_FD_VALID(dev->fd_in) && ((ret = read(dev->fd_in, buf, len)) < 0)) {
        ret = 0;
        if ((errno != EAGAIN) && (errno != EWOULDBLOCK)) {
            char_pipe_log(dev->log, "read failed (%d)\n", errno);
            char_pipe_disconnect(dev, 1);
            if (!dev->block_connect_in && !connect)
#endif
            {
                connect = 1;
                goto retry;
            }
        }
    }
    return ret;
}

static size_t
char_pipe_write(uint8_t *buf, size_t len, void *priv)
{
    char_pipe_t *dev = (char_pipe_t *) priv;

#ifdef _WIN32
    int   connect = !CHAR_FD_VALID(dev->fd) && !dev->block_connect;
    DWORD ret     = 0;
    if (connect)
        char_pipe_connect(dev, 0);
retry:
    if (CHAR_FD_VALID(dev->fd)) {
        BOOL result = WriteFile(dev->fd, buf, len, &ret, NULL);
        if (!result && (!dev->server || (GetLastError() != ERROR_PIPE_LISTENING))) { /* ERROR_PIPE_LISTENING = waiting for a client */
            char_pipe_log(dev->log, "WriteFile failed (%08X)\n", GetLastError());
            ret = 0;
            char_pipe_disconnect(dev, 2);
            if (!dev->block_connect && !connect)
#else
    int     connect = !CHAR_FD_VALID(dev->fd_out) && !dev->block_connect_out;
    ssize_t ret     = 0;
retry:
    if (connect)
        char_pipe_connect(dev, 0);
    if (CHAR_FD_VALID(dev->fd_out)) {
        do {
            ret = write(dev->fd_out, buf, len);
        } while ((ret == 0) || ((ret < 0) && ((errno == EAGAIN) || (errno == EWOULDBLOCK))));
        if (ret < 0) {
            ret = 0;
            char_pipe_log(dev->log, "write failed (%d)\n", errno);
            char_pipe_disconnect(dev, 2);
            if (!dev->block_connect_out && !connect)
#endif
            {
                connect = 1;
                goto retry;
            }
        }
    }
    return ret;
}

static uint32_t
char_pipe_status(void *priv)
{
    char_pipe_t *dev = (char_pipe_t *) priv;

    uint32_t ret = (dev->port->chardev.flags & (CHAR_LPT_NIBBLE | CHAR_LPT_PTI)) ? 0 : (CHAR_LPT_ERROR | CHAR_LPT_SELECT);
#ifdef _WIN32
    if (!CHAR_FD_VALID(dev->fd) && !dev->block_connect)
        char_pipe_connect(dev, 0);
    return CHAR_FD_VALID(dev->fd) ? (ret | CHAR_COM_DSR | CHAR_COM_DCD | CHAR_COM_CTS) : CHAR_DISCONNECTED;
#else
    if ((!CHAR_FD_VALID(dev->fd_in) && !dev->block_connect_in) || (!CHAR_FD_VALID(dev->fd_out) && !dev->block_connect_out))
        char_pipe_connect(dev, 0);
    return (CHAR_FD_VALID(dev->fd_in) ? (ret | CHAR_COM_DSR | CHAR_COM_DCD) : CHAR_RX_DISCONNECTED) | (CHAR_FD_VALID(dev->fd_out) ? (ret | CHAR_COM_CTS) : CHAR_TX_DISCONNECTED);
#endif
}

static void
char_pipe_close(void *priv)
{
    char_pipe_t *dev = (char_pipe_t *) priv;

    char_pipe_log(dev->log, "close()\n");
    log_close(dev->log);

    char_pipe_disconnect(dev, 3);

#ifndef _WIN32
    free(dev->path_in);
    free(dev->path_out);
#endif

    free(dev);
}

static void *
char_pipe_init(const device_t *info)
{
    char_pipe_t *dev = (char_pipe_t *) calloc(1, sizeof(char_pipe_t));

    /* Get configuration. */
    const char *path = device_get_config_string("path");
#ifdef _WIN32
    while ((path[0] == '\\') || (path[0] == '/')) /* strip leading slashes */
        path++;
    if (path[0]) {
        snprintf(dev->path, sizeof(dev->path), !strnicmp(path, ".\\pipe\\", 7) ? "\\\\%s" : "\\\\.\\pipe\\%s", path); /* add \\.\pipe\ prefix if not present */
        for (int i = 10; dev->path[i]; i++) {
            if (dev->path[i] == '/') /* convert forward slashes to backslashes */
                dev->path[i] = '\\';
        }
    }
#else
    dev->path_len = strlen(path);
    size_t len    = dev->path_len + 4;
    dev->path_in  = (char *) calloc(1, len);
    snprintf(dev->path_in, len, "%s.in", path);
    dev->path_out = (char *) calloc(1, ++len);
    snprintf(dev->path_out, len, "%s.out", path);
#endif
    dev->mode      = device_get_config_int("mode");
    dev->reconnect = !!device_get_config_int("reconnect");

    /* Attach character device. */
    uint32_t flags = 0;
    if (info->flags & DEVICE_LPT) {
        switch (device_get_config_int("lpt_mode")) {
            case 0:
                flags |= CHAR_LPT_NIBBLE;
                break;

            case 2:
                flags |= CHAR_LPT_PTI;
                break;

            case 3:
                flags |= CHAR_LPT_NIBBLE | CHAR_LPT_USESTROBE;
                break;

            default:
                break;
        }
    }
    dev->port = char_attach(flags, char_pipe_read, char_pipe_write, char_pipe_status, NULL, NULL, dev);
    dev->log  = char_log_open(dev->port, "Pipe");
    char_pipe_log(dev->log, "init(%s)\n", path);

    /* Connect to pipe. */
#ifdef _WIN32
    dev->fd = INVALID_HANDLE_VALUE;
#else
    dev->fd_in = dev->fd_out = -1;
#endif
    char_pipe_connect(dev, 1);

    return dev;
}

// clang-format off
static const device_config_t char_pipe_config[] = {
    {
        .name         = "lpt_mode",
        .description  = "Parallel cable",
        .type         = CONFIG_SELECTION,
        .default_int  = 2,
        .selection    = {
            { .description = "Unidirectional (8-bit) / LapLink (4-bit)", .value = 0 },
            { .description = "Bidirectional (8-bit)",                    .value = 1 },
            { .description = "DirectParallel FAST",                      .value = 2 },
            { .description = "Raw SPP with handshaking",                  .value = 3 },
            { NULL                                                                  }
        }
    },
    {
        .name           = "path",
        .description    = "Pipe path",
#ifdef _WIN32
        .type           = CONFIG_STRING,
        .default_string = NULL,
        .default_int    = 0,
        .file_filter    = NULL,
#else
        .type           = CONFIG_FNAME,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = "FIFO / terminal (*.*)|*.*",
#endif
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    {
        .name         = "mode",
        .description  = "Mode",
        .type         = CONFIG_SELECTION,
        .default_int  = CHAR_PIPE_MODE_AUTO,
        .selection    = {
            { .description = "Auto",   .value = CHAR_PIPE_MODE_AUTO   },
            { .description = "Server", .value = CHAR_PIPE_MODE_SERVER },
            { .description = "Client", .value = CHAR_PIPE_MODE_CLIENT },
            { NULL                                                    }
        }
    },
    {
        .name           = "reconnect",
        .description    = "Reconnect automatically",
        .type           = CONFIG_BINARY,
        .default_string = NULL,
        .default_int    = 1,
        .file_filter    = NULL,
        .spinner        = { 0 },
        .selection      = { { 0 } },
        .bios           = { { 0 } }
    },
    { .name = "", .description = "", .type = CONFIG_END }
};
// clang-format on

const device_t char_pipe_com_device = {
    .name          = "Named Pipe (COM)",
    .internal_name = "pipe",
    .flags         = DEVICE_COM | DEVICE_HOTPLUG,
    .local         = 0,
    .init          = char_pipe_init,
    .close         = char_pipe_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = &char_pipe_config[1]
};

const device_t char_pipe_lpt_device = {
    .name          = "Named Pipe (LPT)",
    .internal_name = "pipe",
    .flags         = DEVICE_LPT | DEVICE_HOTPLUG,
    .local         = 0,
    .init          = char_pipe_init,
    .close         = char_pipe_close,
    .reset         = NULL,
    .available     = NULL,
    .speed_changed = NULL,
    .force_redraw  = NULL,
    .config        = char_pipe_config
};
