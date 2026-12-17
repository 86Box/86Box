/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Host optical drive backend on top of a platform-specific
 *          function that sends one SCSI command.
 *
 * Authors: Arjan Vlek,
 *          Claude (Opus 5.5)
 *
 *          Copyright 2026 Arjan Vlek.
 */
#ifndef CDROM_IOCTL_SCSI_H
#define CDROM_IOCTL_SCSI_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* All times are in ms. The tests use shorter times. */
typedef struct ioctl_scsi_times_t {
    uint32_t command;       /* Limit for one command. A drive is reset when it reaches this limit. */
    uint32_t second_try;    /* Do not start a second attempt with less time than this. */
    uint32_t read_wait;     /* The longest wait of a read before its own command starts. */
    uint32_t poll_interval;
    uint32_t poll_late;     /* After this wait, the worker goes before the reads that wait. */
    uint32_t eject_wait;    /* Time for the disc to disappear after an eject. */
} ioctl_scsi_times_t;

extern ioctl_scsi_times_t ioctl_scsi_times;

typedef struct ioctl_cmd_result_t {
    int      sent;      /* The host accepted the command and reported its end. */
    int      completed; /* The drive completed the command, possibly with an error. */
    int      gone;      /* The drive is no longer connected. */
    uint8_t  status;    /* SCSI status, 0 = GOOD. */
    uint32_t received;  /* Number of bytes that the drive really sent. */
    uint8_t  sense[18];
} ioctl_cmd_result_t;

typedef enum ioctl_connect_t {
    IOCTL_CONNECTED = 0,
    IOCTL_ABSENT,        /* The drive is not connected to the host. */
    IOCTL_IN_USE,        /* Another application uses the drive. */
    IOCTL_CONNECT_ERROR
} ioctl_connect_t;

typedef enum ioctl_host_event_t {
    IOCTL_DRIVE_ARRIVED = 0, /* Some drive was connected, possibly a different one. */
    IOCTL_DRIVE_GONE         /* The drive of this transport was disconnected. */
} ioctl_host_event_t;

/* Access to one drive. The tests replace this with a simulated drive. */
typedef struct ioctl_transport_t {
    void *priv;
    /*
     * Take the drive. This can take many seconds, so it must stop when cancelled(arg)
     * is not 0. After a failure, no resources of the drive stay in use.
     */
    ioctl_connect_t (*connect)(void *priv, int (*cancelled)(void *arg), void *arg);
    /*
     * Optional: tell the user that the drive is not available. "result" is IOCTL_IN_USE or
     * IOCTL_CONNECT_ERROR. This must not wait for the user, because the user interface can
     * wait for this thread.
     */
    void (*report)(void *priv, ioctl_connect_t result);
    /* Release the drive. connect() can be called again after this. */
    void (*disconnect)(void *priv);
    /* Send one command that reads "len" bytes (0 = no data), and wait for its end.
       "data" is always aligned to 16 bytes. */
    void (*command)(void *priv, const uint8_t *cdb, int cdb_len, uint8_t *data, uint32_t len,
                    uint32_t timeout_ms, ioctl_cmd_result_t *res);
    /* Monotonic time in ms. */
    uint64_t (*now)(void *priv);
    /*
     * Start and stop the notifications. The callback can come from any thread. It can come
     * immediately for drives that are already connected. After stop() there are no more
     * callbacks, and none is active.
     */
    void (*start)(void *priv, void (*callback)(void *arg, ioctl_host_event_t event), void *arg);
    void (*stop)(void *priv);
    /* Free the transport. The drive is already released. */
    void (*close)(void *priv);
} ioctl_transport_t;

/*
 * Create the backend, try to connect and set dev->ops. The backend is also valid, but
 * empty, if the drive is not available. Return NULL, with the transport closed, only if
 * there is not sufficient memory.
 */
extern void *ioctl_scsi_open(cdrom_t *dev, const ioctl_transport_t *transport);

#ifdef __cplusplus
}
#endif

#endif /* CDROM_IOCTL_SCSI_H */
