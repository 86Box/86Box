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
#ifdef ENABLE_IOCTL_LOG
#include <stdarg.h>
#endif
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/log.h>
#include <86box/plat_unused.h>
#include <86box/scsi_device.h>
#include <86box/cdrom_ioctl_scsi.h>
#include <86box/cdrom_ioctl_toc.h>

#define SUBCHANNEL_SIZE    96
#define FULL_SECTOR_SIZE   (RAW_SECTOR_SIZE + SUBCHANNEL_SIZE)
/* READ CD returns the main data and 16 bytes of formatted Q. */
#define READ_CD_SIZE       (RAW_SECTOR_SIZE + 16)
/* Sectors in one command for sequential reads of a DVD. One command for each sector is slow. */
#define READ_AHEAD         16
/* The longest DVD structure: 2048 bytes and the header. */
#define DVD_STRUCTURE_SIZE 2052
/* Read the Q data at the current position, without the main data. */
#define SECTOR_CURRENT_POS 0xffffffff

/* The most events that one change can leave in the queue of the drive. */
#define MAX_EVENTS         8
/* Attempts to read the data of a disc, before the worker waits for a change. */
#define MAX_DISC_ATTEMPTS  5

/* Codes of GET EVENT STATUS NOTIFICATION, media class. */
#define EVENT_NONE         0
#define EVENT_EJECT        1
#define EVENT_NEW_MEDIA    2
#define EVENT_REMOVAL      3

ioctl_scsi_times_t ioctl_scsi_times = {
    .command       = 6000,
    .second_try    = 1000,
    .read_wait     = 7000,
    .poll_interval = 500,
    .poll_late     = 2000,
    .eject_wait    = 3000
};

typedef enum disc_state_t {
    STATE_DISCONNECTED = 0,
    STATE_DENIED,     /* The drive is connected, but not available to us. */
    STATE_NO_DISC,
    STATE_PREPARING,  /* The worker reads the data of a new disc. */
    STATE_PUBLISHING, /* The worker tells the core about the new disc. */
    STATE_READY
} disc_state_t;

/*
 * Two locks protect this structure. The command lock ("busy") gives the right to send one
 * command. "mutex" protects all other fields, and is never held during a command or a
 * call to the core.
 */
typedef struct ioctl_t {
    cdrom_t          *dev;
    void             *log;
    ioctl_transport_t drive;

    pthread_mutex_t   mutex;
    pthread_cond_t    cond; /* Signals each change of the fields below. */
    int               busy;
    int               readers;        /* Reads that wait for the command lock. */
    int               worker_waiting;
    uint64_t          worker_since;   /* Start of that wait. */
    int               worker_granted; /* The command lock was passed to the worker. */
    int               active_reads;   /* Threads in read_sector(). */
    int               closing;

    disc_state_t      state;
    uint32_t          generation; /* Increases with each report of a change. */
    int               connected;  /* The transport holds the drive. */
    int               wake;
    int               arrived;
    int               set_empty;  /* The core does not know yet that the disc is gone. */
    ioctl_toc_t       toc;        /* The disc that the core knows. */
    int               no_q;       /* The drive cannot read Q data of this disc. */

    /* Read-ahead for DVDs. The command lock protects these fields. */
    _Alignas(16) uint8_t ahead[READ_AHEAD * COOKED_SECTOR_SIZE];
    uint32_t          ahead_generation;
    uint32_t          ahead_lba;
    uint32_t          ahead_num;  /* 0 if there is no data. */
    uint32_t          next_lba;   /* The sector after the last read. */
    uint32_t          single_end; /* Read the sectors before this one by one, after an error. */

    /* Only for the worker, and for ioctl_scsi_open() before the worker starts. */
    pthread_t         worker;
    int               worker_active;
    int               no_events;  /* The drive has no event command. */
    int               attempts;   /* Failed attempts to read the data of this disc. */
    uint32_t          attempts_generation;
    uint64_t          eject_time; /* 0 if no eject is in progress. */
    ioctl_toc_t       prepared;
    ioctl_toc_t       check;
} ioctl_t;

typedef enum cmd_status_t {
    CMD_OK = 0,
    CMD_ERROR,
    CMD_ATTENTION,   /* Sense 6, but not a disc change. */
    CMD_DISC_CHANGED,
    CMD_NO_DISC,
    CMD_NOT_READY,   /* The disc is starting. */
    CMD_GONE,
    CMD_UNSUPPORTED, /* Illegal request. */
    CMD_CANCELLED    /* Not sent: the backend closes. */
} cmd_status_t;

#ifdef ENABLE_IOCTL_LOG
int ioctl_do_log = ENABLE_IOCTL_LOG;

static void
ioctl_log(void *priv, const char *fmt, ...)
{
    if (ioctl_do_log) {
        va_list ap;
        va_start(ap, fmt);
        log_out(priv, fmt, ap);
        va_end(ap);
    }
}
#else
#    define ioctl_log(priv, fmt, ...)
#endif

/*
 * Send one command. "min_len" is the number of bytes that are necessary for a useful
 * result. A command can fail with an incorrect number of bytes and without sense data.
 */
static cmd_status_t
send_command(const ioctl_t *ioctl, const uint8_t *cdb, const int cdb_len, uint8_t *data,
             const uint32_t len, const uint32_t min_len, const uint32_t timeout,
             ioctl_cmd_result_t *result)
{
    ioctl_cmd_result_t res = { 0 };
    cmd_status_t       ret = CMD_ERROR;

    if (len > 0)
        memset(data, 0x00, len);

    ioctl->drive.command(ioctl->drive.priv, cdb, cdb_len, data, len, timeout, &res);

    /* Never use more than the buffer holds. */
    if (res.received > len)
        res.received = len;
    if (result != NULL)
        *result = res;

    const uint8_t key  = res.sense[2] & 0x0f;
    const uint8_t asc  = res.sense[12];

    if (res.gone)
        ret = CMD_GONE;
    else if (res.sent && res.completed) {
        if (res.status == 0)
            ret = (res.received >= min_len) ? CMD_OK : CMD_ERROR;
        else if (key == SENSE_UNIT_ATTENTION)
            ret = (asc == ASC_MEDIUM_MAY_HAVE_CHANGED) ? CMD_DISC_CHANGED : CMD_ATTENTION;
        else if ((key == SENSE_NOT_READY) && (asc == ASC_MEDIUM_NOT_PRESENT))
            ret = CMD_NO_DISC;
        else if ((key == SENSE_NOT_READY) && (asc == 0x04))
            ret = CMD_NOT_READY;
        else if (key == SENSE_ILLEGAL_REQUEST)
            ret = CMD_UNSUPPORTED;
    }

    if (ret != CMD_OK)
        ioctl_log(ioctl->log, "Command %02X failed: sent=%i completed=%i status=%02X received=%u "
                  "sense=%X/%02X/%02X\n", cdb[0], res.sent, res.completed, res.status,
                  res.received, key, asc, res.sense[13]);

    return ret;
}

/* Wait for a signal until a time from make_deadline(). Return 0 if that time passed. */
static int
wait_until(ioctl_t *ioctl, const struct timespec *deadline)
{
    return pthread_cond_timedwait(&ioctl->cond, &ioctl->mutex, deadline) == 0;
}

static struct timespec
make_deadline(const uint32_t ms)
{
    struct timespec ts;

    clock_gettime(CLOCK_REALTIME, &ts);
    ts.tv_sec += ms / 1000;
    ts.tv_nsec += (long) (ms % 1000) * 1000000;
    if (ts.tv_nsec >= 1000000000) {
        ts.tv_nsec -= 1000000000;
        ts.tv_sec++;
    }

    return ts;
}

static uint64_t
get_time(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);

    return ((uint64_t) ts.tv_sec * 1000) + ((uint64_t) ts.tv_nsec / 1000000);
}

/* Get the command lock for a read. Call with the mutex held. Return 0 if this fails. */
static int
lock_for_read(ioctl_t *ioctl, const struct timespec *deadline)
{
    int in_time = 1;

    ioctl->readers++;
    while (ioctl->busy && !ioctl->closing && in_time)
        in_time = wait_until(ioctl, deadline);
    ioctl->readers--;

    if (ioctl->busy || ioctl->closing) {
        /* The worker can be waiting for this read only. */
        pthread_cond_broadcast(&ioctl->cond);
        return 0;
    }

    ioctl->busy = 1;

    return 1;
}

/* The same for the worker. unlock_command() decides if it goes before a read that waits. */
static int
lock_for_worker(ioctl_t *ioctl)
{
    ioctl->worker_waiting = 1;
    ioctl->worker_since   = get_time();
    while (!ioctl->worker_granted && (ioctl->busy || (ioctl->readers > 0)) && !ioctl->closing)
        pthread_cond_wait(&ioctl->cond, &ioctl->mutex);
    ioctl->worker_waiting = 0;

    if (ioctl->closing) {
        if (ioctl->worker_granted) {
            ioctl->worker_granted = 0;
            ioctl->busy           = 0;
            pthread_cond_broadcast(&ioctl->cond);
        }
        return 0;
    }

    ioctl->worker_granted = 0;
    ioctl->busy           = 1;

    return 1;
}

static void
unlock_command(ioctl_t *ioctl)
{
    /*
     * Pass the lock to the worker if no read waits. A guest that reads continuously would
     * otherwise take it again each time before the worker wakes. If a read always waits,
     * the worker gets its turn after some time, so that the eject button still works.
     */
    if (ioctl->worker_waiting &&
        ((ioctl->readers == 0) || ((get_time() - ioctl->worker_since) >= ioctl_scsi_times.poll_late)))
        ioctl->worker_granted = 1;
    else
        ioctl->busy = 0;

    pthread_cond_broadcast(&ioctl->cond);
}

/* The disc is not available from now on. Call with the mutex held. */
static void
leave_ready(ioctl_t *ioctl, const disc_state_t state)
{
    ioctl->generation++;
    ioctl->state     = state;
    ioctl->set_empty = 1;
    ioctl->wake      = 1;
    pthread_cond_broadcast(&ioctl->cond);
}

/*
 * A drive reports a change only one time, to whichever command comes first. So all
 * commands come here with their result. Call with the mutex held.
 */
static void
note_report(ioctl_t *ioctl, const cmd_status_t status)
{
    if ((status != CMD_DISC_CHANGED) && (status != CMD_NO_DISC) && (status != CMD_GONE))
        return;

    if (status == CMD_GONE) {
        if (ioctl->state != STATE_DISCONNECTED)
            leave_ready(ioctl, STATE_DISCONNECTED);
    } else if (ioctl->state == STATE_READY)
        leave_ready(ioctl, STATE_NO_DISC);
    else if (status == CMD_DISC_CHANGED)
        /* Part of a change that is already known. publish_disc() sees the new number. */
        ioctl->generation++;
    else if ((ioctl->state == STATE_PREPARING) || (ioctl->state == STATE_PUBLISHING))
        ioctl->generation++;
}

/* Send one command from the worker. */
static cmd_status_t
worker_command(ioctl_t *ioctl, const uint8_t *cdb, const int cdb_len, uint8_t *data,
               const uint32_t len, const uint32_t min_len, ioctl_cmd_result_t *result)
{
    cmd_status_t ret = CMD_CANCELLED;

    pthread_mutex_lock(&ioctl->mutex);
    if (lock_for_worker(ioctl)) {
        if (ioctl->connected) {
            pthread_mutex_unlock(&ioctl->mutex);
            ret = send_command(ioctl, cdb, cdb_len, data, len, min_len, ioctl_scsi_times.command, result);
            pthread_mutex_lock(&ioctl->mutex);
            note_report(ioctl, ret);
        }
        unlock_command(ioctl);
    }
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

/* The same, but try again after a report that has no relation to the command. */
static cmd_status_t
worker_command_retry(ioctl_t *ioctl, const uint8_t *cdb, const int cdb_len, uint8_t *data,
                     const uint32_t len, const uint32_t min_len, ioctl_cmd_result_t *result)
{
    cmd_status_t ret = CMD_ERROR;

    for (int i = 0; i < 3; i++) {
        ret = worker_command(ioctl, cdb, cdb_len, data, len, min_len, result);
        if ((ret != CMD_ATTENTION) && (ret != CMD_DISC_CHANGED))
            break;
    }

    return ret;
}

static cmd_status_t
test_unit_ready(ioctl_t *ioctl)
{
    const uint8_t cdb[6] = { GPCMD_TEST_UNIT_READY };

    return worker_command_retry(ioctl, cdb, 6, NULL, 0, 0, NULL);
}

/* Return the next event of the media class. */
static int
get_event(ioctl_t *ioctl)
{
    /* Polled, media class. */
    const uint8_t cdb[10] = { GPCMD_GET_EVENT_STATUS_NOTIFICATION, 1, 0, 0, 0x10, 0, 0, 0, 8, 0 };
    _Alignas(16) uint8_t buf[8];

    if (ioctl->no_events)
        return EVENT_NONE;

    const cmd_status_t status = worker_command(ioctl, cdb, 10, buf, sizeof(buf), sizeof(buf), NULL);

    if (status == CMD_UNSUPPORTED) {
        ioctl_log(ioctl->log, "The drive does not report events\n");
        ioctl->no_events = 1;
    }

    /* Bit 7: no event. */
    if ((status != CMD_OK) || (buf[2] & 0x80) || ((buf[2] & 0x07) != 0x04))
        return EVENT_NONE;

    return buf[4] & 0x0f;
}

/* Very old drives have no GET CONFIGURATION. These are always CD drives. */
static int
get_media(ioctl_t *ioctl)
{
    const uint8_t cdb[10] = { GPCMD_GET_CONFIGURATION, 0, 0, 0, 0, 0, 0, 0, 8, 0 };
    _Alignas(16) uint8_t buf[8];

    if (worker_command_retry(ioctl, cdb, 10, buf, sizeof(buf), sizeof(buf), NULL) != CMD_OK)
        return IOCTL_MEDIA_CD;

    const int profile = (buf[6] << 8) | buf[7];

    ioctl_log(ioctl->log, "Disc profile %04X\n", profile);

    return ioctl_media_from_profile(profile);
}

/* The size from the table of contents is not correct for large DVDs. */
static int
read_capacity(ioctl_t *ioctl, const int media, ioctl_toc_t *toc)
{
    const uint8_t cdb[10] = { GPCMD_READ_CDROM_CAPACITY };
    _Alignas(16) uint8_t buf[8];

    if (worker_command_retry(ioctl, cdb, 10, buf, sizeof(buf), sizeof(buf), NULL) != CMD_OK)
        return 0;

    const uint32_t last = ((uint32_t) buf[0] << 24) | (buf[1] << 16) | (buf[2] << 8) | buf[3];
    const uint32_t size = ((uint32_t) buf[4] << 24) | (buf[5] << 16) | (buf[6] << 8) | buf[7];

    ioctl_log(ioctl->log, "Last block %u, block size %u\n", last, size);

    return (size == COOKED_SECTOR_SIZE) && ioctl_toc_make_single(toc, media, last);
}

static int
read_toc(ioctl_t *ioctl, ioctl_toc_t *toc)
{
    uint8_t            cdb[10] = { GPCMD_READ_TOC_PMA_ATIP, 0x02 }; /* MSF */
    uint8_t           *buf     = (uint8_t *) malloc(IOCTL_TOC_BUF_SIZE);
    ioctl_cmd_result_t res     = { 0 };
    int                ret;

    if (buf == NULL)
        return 0;

    cdb[7] = (IOCTL_TOC_BUF_SIZE >> 8) & 0xff;
    cdb[8] = IOCTL_TOC_BUF_SIZE & 0xff;

    /* Format 2, from session 1. */
    cdb[2] = 0x02;
    cdb[6] = 0x01;
    ret    = (worker_command_retry(ioctl, cdb, 10, buf, IOCTL_TOC_BUF_SIZE, 4, &res) == CMD_OK) &&
             ioctl_toc_parse_full(toc, buf, res.received);

    if (!ret) {
        ioctl_log(ioctl->log, "No full table of contents, all tracks are in session 1\n");

        /* Format 0, from track 1. */
        cdb[2] = 0x00;
        ret    = (worker_command_retry(ioctl, cdb, 10, buf, IOCTL_TOC_BUF_SIZE, 4, &res) == CMD_OK) &&
                 ioctl_toc_parse_normal(toc, buf, res.received);
    }

    free(buf);

    return ret;
}

static int
read_disc_data(ioctl_t *ioctl, ioctl_toc_t *toc)
{
    const int media = get_media(ioctl);

    return (media == IOCTL_MEDIA_CD) ? read_toc(ioctl, toc) : read_capacity(ioctl, media, toc);
}

/* Read the data of a disc that is ready into "prepared". Do not try forever if this fails. */
static int
prepare_disc(ioctl_t *ioctl, const uint32_t generation)
{
    if (generation != ioctl->attempts_generation) {
        ioctl->attempts            = 0;
        ioctl->attempts_generation = generation;
    }
    if (ioctl->attempts >= MAX_DISC_ATTEMPTS)
        return 0;

    if (read_disc_data(ioctl, &ioctl->prepared)) {
        ioctl->attempts = 0;
        return 1;
    }

    ioctl_log(ioctl->log, "The disc has no readable data\n");
    ioctl->attempts++;

    return 0;
}

static int
is_closing(void *priv)
{
    ioctl_t *ioctl = (ioctl_t *) priv;
    int      ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl->closing;
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

/* Only called when the drive is not connected, so no other thread uses the transport. */
static void
connect_drive(ioctl_t *ioctl)
{
    const ioctl_connect_t result = ioctl->drive.connect(ioctl->drive.priv, is_closing, ioctl);

    ioctl_log(ioctl->log, "Connect: result %i\n", result);

    pthread_mutex_lock(&ioctl->mutex);
    if (result == IOCTL_CONNECTED) {
        ioctl->connected = 1;
        ioctl->state     = STATE_NO_DISC;
        ioctl->generation++;
    } else
        ioctl->state = (result == IOCTL_ABSENT) ? STATE_DISCONNECTED : STATE_DENIED;
    const int denied = (ioctl->state == STATE_DENIED) && !ioctl->closing;
    pthread_mutex_unlock(&ioctl->mutex);

    if (denied && (ioctl->drive.report != NULL))
        ioctl->drive.report(ioctl->drive.priv, result);

    ioctl->no_events  = 0;
    ioctl->eject_time = 0;
}

static void
disconnect_drive(ioctl_t *ioctl)
{
    int release = 0;

    pthread_mutex_lock(&ioctl->mutex);
    if (lock_for_worker(ioctl)) {
        release          = ioctl->connected;
        ioctl->connected = 0;
        unlock_command(ioctl);
    }
    pthread_mutex_unlock(&ioctl->mutex);

    /* No other thread can start a command now. */
    if (release)
        ioctl->drive.disconnect(ioctl->drive.priv);
}

/* With the disc mechanism in our control, the button only sends a request. */
static void
eject_disc(ioctl_t *ioctl)
{
    const uint8_t allow[6] = { GPCMD_PREVENT_REMOVAL };
    const uint8_t eject[6] = { GPCMD_START_STOP_UNIT, 0, 0, 0, 0x02, 0 };

    ioctl_log(ioctl->log, "Eject request\n");

    pthread_mutex_lock(&ioctl->mutex);
    if (ioctl->state == STATE_READY)
        leave_ready(ioctl, STATE_NO_DISC);
    const int cancelled = ioctl->closing;
    pthread_mutex_unlock(&ioctl->mutex);

    if (cancelled)
        return;

    cdrom_set_empty(ioctl->dev);

    (void) worker_command_retry(ioctl, allow, 6, NULL, 0, 0, NULL);
    if (worker_command_retry(ioctl, eject, 6, NULL, 0, 0, NULL) == CMD_OK)
        ioctl->eject_time = ioctl->drive.now(ioctl->drive.priv);
    else
        ioctl_log(ioctl->log, "The eject failed\n");
}

/*
 * Remove all reports of earlier changes. Return 1 if the disc is ready, and the number of
 * events in *events. An eject request is processed here, because it is also removed.
 */
static int
drain_reports(ioctl_t *ioctl, int *events)
{
    *events = 0;

    for (int i = 0; i < MAX_EVENTS; i++) {
        const int event = get_event(ioctl);

        if (event == EVENT_EJECT) {
            eject_disc(ioctl);
            return 0;
        }
        if (event == EVENT_NONE)
            break;
        ioctl->attempts = 0;
        (*events)++;
    }

    return test_unit_ready(ioctl) == CMD_OK;
}

/* Make a new disc available to the core. */
static void
publish_disc(ioctl_t *ioctl)
{
    int      events;
    uint32_t generation;

    if (!drain_reports(ioctl, &events))
        return;

    pthread_mutex_lock(&ioctl->mutex);
    if (ioctl->state != STATE_NO_DISC) {
        pthread_mutex_unlock(&ioctl->mutex);
        return;
    }
    generation   = ioctl->generation;
    ioctl->state = STATE_PREPARING;
    pthread_mutex_unlock(&ioctl->mutex);

    const int ready = prepare_disc(ioctl, generation) && drain_reports(ioctl, &events) && (events == 0);

    pthread_mutex_lock(&ioctl->mutex);
    if (!ready || (generation != ioctl->generation) || (ioctl->state != STATE_PREPARING) || ioctl->closing) {
        if (ioctl->state == STATE_PREPARING)
            ioctl->state = STATE_NO_DISC;
        pthread_mutex_unlock(&ioctl->mutex);
        return;
    }
    ioctl->state     = STATE_PUBLISHING;
    ioctl->set_empty = 0;
    pthread_mutex_unlock(&ioctl->mutex);

    /* This calls ioctl_load(). The guest gets its notification here, so reads must wait. */
    ioctl_log(ioctl->log, "New disc: cdrom_update_status()\n");
    cdrom_update_status(ioctl->dev);

    pthread_mutex_lock(&ioctl->mutex);
    if (ioctl->state == STATE_PUBLISHING) {
        if (generation == ioctl->generation)
            ioctl->state = STATE_READY;
        else
            leave_ready(ioctl, STATE_NO_DISC);
    }
    pthread_cond_broadcast(&ioctl->cond);
    pthread_mutex_unlock(&ioctl->mutex);
}

/* An event alone is not sufficient: it can also belong to the disc that is already active. */
static void
verify_disc(ioctl_t *ioctl)
{
    const int ok = read_disc_data(ioctl, &ioctl->check);

    pthread_mutex_lock(&ioctl->mutex);
    if ((ioctl->state == STATE_READY) && !ioctl->closing &&
        (!ok || (memcmp(&ioctl->check, &ioctl->toc, sizeof(ioctl_toc_t)) != 0)))
        leave_ready(ioctl, STATE_NO_DISC);
    pthread_mutex_unlock(&ioctl->mutex);
}

static disc_state_t
get_state(ioctl_t *ioctl)
{
    disc_state_t ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl->state;
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

static void
poll_drive(ioctl_t *ioctl)
{
    const int event = get_event(ioctl);

    if (event == EVENT_EJECT) {
        eject_disc(ioctl);
        return;
    }

    const cmd_status_t status = test_unit_ready(ioctl);

    /* The next disc gets its own attempts, also if the drive reports only an event. */
    if ((event != EVENT_NONE) || (status == CMD_NO_DISC))
        ioctl->attempts = 0;

    if (ioctl->eject_time != 0) {
        /* Do not publish the disc again while the tray opens. */
        if ((status == CMD_OK) &&
            ((ioctl->drive.now(ioctl->drive.priv) - ioctl->eject_time) < ioctl_scsi_times.eject_wait))
            return;
        ioctl->eject_time = 0;
    }

    if (status != CMD_OK)
        return;

    switch (get_state(ioctl)) {
        case STATE_NO_DISC:
            publish_disc(ioctl);
            break;
        case STATE_READY:
            if ((event == EVENT_NEW_MEDIA) || (event == EVENT_REMOVAL))
                verify_disc(ioctl);
            break;
        default:
            break;
    }
}

static void *
worker_thread(void *priv)
{
    ioctl_t *ioctl = (ioctl_t *) priv;

    pthread_mutex_lock(&ioctl->mutex);
    while (!ioctl->closing) {
        const struct timespec deadline = make_deadline(ioctl_scsi_times.poll_interval);

        while (!ioctl->wake && !ioctl->closing && wait_until(ioctl, &deadline))
            ;
        if (ioctl->closing)
            break;

        const int lost    = ioctl->connected && (ioctl->state == STATE_DISCONNECTED);
        const int arrived = ioctl->arrived;

        ioctl->wake    = 0;
        ioctl->arrived = 0;

        /*
         * Repeat this at each poll. The audio thread sets the drive status to "stopped"
         * after a read without a disc, and can replace the "empty" status.
         */
        const int empty   = ioctl->set_empty || (ioctl->state != STATE_READY);

        ioctl->set_empty  = 0;
        pthread_mutex_unlock(&ioctl->mutex);

        if (empty)
            cdrom_set_empty(ioctl->dev);
        if (lost)
            disconnect_drive(ioctl);

        /* Without access, wait until the drive is connected again. */
        if (arrived && (get_state(ioctl) == STATE_DISCONNECTED))
            connect_drive(ioctl);
        if (get_state(ioctl) >= STATE_NO_DISC)
            poll_drive(ioctl);

        pthread_mutex_lock(&ioctl->mutex);
    }
    pthread_mutex_unlock(&ioctl->mutex);

    return NULL;
}

/* Can come from any thread, so leave all work to the worker. */
static void
host_event(void *priv, const ioctl_host_event_t event)
{
    ioctl_t *ioctl = (ioctl_t *) priv;

    pthread_mutex_lock(&ioctl->mutex);
    if (event == IOCTL_DRIVE_GONE)
        note_report(ioctl, CMD_GONE);
    else {
        ioctl->arrived = 1;
        ioctl->wake    = 1;
        pthread_cond_broadcast(&ioctl->cond);
    }
    pthread_mutex_unlock(&ioctl->mutex);
}

/* Shared functions (cdrom_ops_t interface). */
static int
ioctl_get_track_info(const void *local, const uint32_t track, const int end, track_info_t *ti)
{
    ioctl_t *ioctl = (ioctl_t *) local;
    int      ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl_toc_get_track_info(&ioctl->toc, track, end, ti);
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

static void
ioctl_get_raw_track_info(const void *local, int *num, uint8_t *rti)
{
    ioctl_t *ioctl = (ioctl_t *) local;

    pthread_mutex_lock(&ioctl->mutex);
    *num = ioctl->toc.num;
    memcpy(rti, ioctl->toc.rti, (size_t) ioctl->toc.num * sizeof(raw_track_info_t));
    pthread_mutex_unlock(&ioctl->mutex);
}

/* One read of the guest, from begin_read() to end_read(). */
typedef struct guest_read_t {
    uint32_t generation;
    int      media;
    uint32_t last_block;
    int      no_q;
    uint64_t start;   /* Of the call. */
    uint64_t command; /* Of the first command. */
} guest_read_t;

/*
 * Wait until a command is possible. Return 1 with the command lock, and end_read() must
 * follow. Otherwise return -1 for an error, or 0 if there is no disc.
 */
static int
begin_read(ioctl_t *ioctl, guest_read_t *read)
{
    const struct timespec deadline = make_deadline(ioctl_scsi_times.read_wait);
    int                   in_time  = 1;
    int                   ret      = 0;

    read->start = ioctl->drive.now(ioctl->drive.priv);

    pthread_mutex_lock(&ioctl->mutex);
    ioctl->active_reads++;

    /* The guest already knows the new disc, so this read must not fail. */
    while ((ioctl->state == STATE_PUBLISHING) && !ioctl->closing && in_time)
        in_time = wait_until(ioctl, &deadline);

    read->generation = ioctl->generation;

    if (!in_time)
        ret = ioctl->closing ? 0 : -1;
    else if ((ioctl->state == STATE_READY) && !ioctl->closing) {
        if (!lock_for_read(ioctl, &deadline))
            ret = ioctl->closing ? 0 : -1;
        else if (read->generation == ioctl->generation)
            ret = 1;
        else
            /* The disc changed during the wait. */
            unlock_command(ioctl);
    }

    if (ret == 1) {
        read->media      = ioctl->toc.media;
        read->last_block = ioctl_toc_get_last_block(&ioctl->toc);
        read->no_q       = ioctl->no_q;
        read->command    = ioctl->drive.now(ioctl->drive.priv);
    } else {
        /* ioctl_close() can free the structure as soon as the mutex is released. */
        ioctl_log(ioctl->log, "Read without a command: result %i\n", ret);
        ioctl->active_reads--;
        pthread_cond_broadcast(&ioctl->cond);
    }
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

/*
 * Send a command of a read, with the command lock. All commands of one read together stay
 * in the limit for one command.
 */
static cmd_status_t
read_command(ioctl_t *ioctl, const guest_read_t *read, const uint8_t *cdb, const int cdb_len,
             uint8_t *data, const uint32_t len, const uint32_t min_len, ioctl_cmd_result_t *res)
{
    cmd_status_t ret = CMD_ERROR;

    for (int i = 0; i < 2; i++) {
        const uint64_t used = ioctl->drive.now(ioctl->drive.priv) - read->command;

        if ((used > 0) && (((used + ioctl_scsi_times.second_try) > ioctl_scsi_times.command) || is_closing(ioctl)))
            break;

        ret = send_command(ioctl, cdb, cdb_len, data, len, min_len,
                           (uint32_t) (ioctl_scsi_times.command - used), res);
        /* This occurs after a reset. */
        if (ret != CMD_ATTENTION)
            break;
    }

    return ret;
}

/* Return 1 if the data is valid, -1 for an error and 0 if the disc is gone. */
static int
end_read(ioctl_t *ioctl, const guest_read_t *read, const cmd_status_t status, const uint32_t lba)
{
    int ret = 0;

    pthread_mutex_lock(&ioctl->mutex);
    note_report(ioctl, status);
    /*
     * The disc can change during the command. And after a 1 or -1, the audio code of the core
     * reads the next sector, but after ioctl_close() there is nothing left to read from.
     */
    if ((read->generation == ioctl->generation) && !ioctl->closing) {
        ret = (status == CMD_OK) ? 1 : -1;
        if (read->no_q)
            ioctl->no_q = 1;
    }
    unlock_command(ioctl);

    ioctl_log(ioctl->log, "Read LBA %u: result %i, waited %u ms, read %u ms\n", lba, ret,
              (unsigned) (read->command - read->start),
              (unsigned) (ioctl->drive.now(ioctl->drive.priv) - read->command));

    /* ioctl_close() can free the structure as soon as the mutex is released. */
    ioctl->active_reads--;
    pthread_cond_broadcast(&ioctl->cond);
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

static void
make_q(ioctl_t *ioctl, const uint32_t lba, uint8_t *q)
{
    pthread_mutex_lock(&ioctl->mutex);
    ioctl_q_make(&ioctl->toc, (int32_t) lba, q);
    pthread_mutex_unlock(&ioctl->mutex);
}

/* Read a raw CD sector and its Q data. */
static cmd_status_t
read_cd(ioctl_t *ioctl, guest_read_t *read, const uint32_t lba, uint8_t *data)
{
    static const uint8_t no_data[10] = { 0 };

    /* READ CD, 1 sector: all main data and the formatted Q data. */
    uint8_t            cdb[12] = { GPCMD_READ_CD, 0,
                                   (lba >> 24) & 0xff, (lba >> 16) & 0xff, (lba >> 8) & 0xff, lba & 0xff,
                                   0, 0, 1, 0xf8, 0x02, 0 };
    uint8_t           *q       = &data[RAW_SECTOR_SIZE];
    ioctl_cmd_result_t res     = { 0 };
    cmd_status_t       ret     = CMD_UNSUPPORTED;

    if (!read->no_q)
        ret = read_command(ioctl, read, cdb, 12, data, READ_CD_SIZE, READ_CD_SIZE, &res);

    /*
     * Some drives refuse to read Q data. Do not do this after a read error, because it
     * only makes the wait longer, or for an address outside the disc.
     */
    if ((ret == CMD_UNSUPPORTED) && (res.sense[12] != ASC_LBA_OUT_OF_RANGE)) {
        cdb[10] = 0x00;
        ret     = read_command(ioctl, read, cdb, 12, data, RAW_SECTOR_SIZE, RAW_SECTOR_SIZE, &res);
        if (ret == CMD_OK)
            read->no_q = 1;
    }

    if ((ret == CMD_OK) && (read->no_q || (memcmp(q, no_data, sizeof(no_data)) == 0)))
        make_q(ioctl, lba, q);

    return ret;
}

static cmd_status_t
read_blocks(ioctl_t *ioctl, const guest_read_t *read, const uint32_t lba, const uint32_t num, uint8_t *data)
{
    const uint8_t cdb[12] = { GPCMD_READ_12, 0,
                              (lba >> 24) & 0xff, (lba >> 16) & 0xff, (lba >> 8) & 0xff, lba & 0xff,
                              0, 0, 0, num, 0, 0 };

    return read_command(ioctl, read, cdb, 12, data, num * COOKED_SECTOR_SIZE, num * COOKED_SECTOR_SIZE, NULL);
}

/* Read a DVD sector, and add the parts of a raw CD sector that the core needs. */
static cmd_status_t
read_dvd(ioctl_t *ioctl, const guest_read_t *read, const uint32_t lba, uint8_t *data)
{
    cmd_status_t ret = CMD_ERROR;

    /* Never use the data of a different disc. */
    if (ioctl->ahead_generation != read->generation) {
        ioctl->ahead_generation = read->generation;
        ioctl->ahead_num        = 0;
        ioctl->next_lba         = 0;
        ioctl->single_end       = 0;
    }

    memset(data, 0x00, READ_CD_SIZE);

    /* Only for the second sector of a sequence and later, so that other reads stay short. */
    if (((lba - ioctl->ahead_lba) >= ioctl->ahead_num) && (lba == ioctl->next_lba) && (lba > 0) &&
        (lba >= ioctl->single_end) && (lba < read->last_block)) {
        const uint32_t left = read->last_block - lba + 1;
        const uint32_t num  = (left < READ_AHEAD) ? left : READ_AHEAD;

        ioctl->ahead_num = 0;
        ret              = read_blocks(ioctl, read, lba, num, ioctl->ahead);
        if (ret == CMD_OK) {
            ioctl->ahead_lba = lba;
            ioctl->ahead_num = num;
        } else
            ioctl->single_end = lba + num;
    }

    if ((lba - ioctl->ahead_lba) < ioctl->ahead_num) {
        memcpy(&data[16], &ioctl->ahead[(lba - ioctl->ahead_lba) * COOKED_SECTOR_SIZE], COOKED_SECTOR_SIZE);
        ret = CMD_OK;
    } else if ((ret != CMD_DISC_CHANGED) && (ret != CMD_NO_DISC) && (ret != CMD_GONE))
        /* Also if the error is in a different sector of the block. */
        ret = read_blocks(ioctl, read, lba, 1, &data[16]);

    ioctl->next_lba = lba + 1;

    ioctl_make_header(data, lba);
    make_q(ioctl, lba, &data[RAW_SECTOR_SIZE]);

    return ret;
}

/*
 * A drive cannot read the 2 seconds before the disc data. But the core reads the sector at
 * the current position to get its Q data, and a guest can be there before the first playback.
 */
static void
make_pause_sector(ioctl_t *ioctl, const uint32_t lba, uint8_t *data)
{
    uint8_t *q = &data[RAW_SECTOR_SIZE];

    memset(data, 0x00, READ_CD_SIZE);
    make_q(ioctl, lba, q);
    /* A data track. An audio track has silence. */
    if (q[0] & 0x40)
        ioctl_make_header(data, lba);
}

/*
 * Return 1 on success, 2 if the sector has no error detection data, -1 for a read error
 * and 0 if there is no disc. The audio code of the core continues after a -1 and stops
 * after a 0.
 */
static int
ioctl_read_sector(const void *local, uint8_t *buffer, const uint32_t sector)
{
    ioctl_t             *ioctl    = (ioctl_t *) local;
    const int            sub_only = (sector == SECTOR_CURRENT_POS);
    const uint32_t       lba      = sub_only ? ioctl->dev->seek_pos : sector;
    guest_read_t         read     = { 0 };
    int                  built    = 0;
    int                  ret      = begin_read(ioctl, &read);
    _Alignas(16) uint8_t data[READ_CD_SIZE];

    if (ret > 0) {
        cmd_status_t status = CMD_OK;

        const int pause = (lba >= (uint32_t) -150);

        built = (read.media != IOCTL_MEDIA_CD);

        if (pause) {
            make_pause_sector(ioctl, lba, data);
            built = (data[RAW_SECTOR_SIZE] & 0x40) != 0;
        } else if (sub_only && built)
            make_q(ioctl, lba, &data[RAW_SECTOR_SIZE]);
        else if (built)
            status = read_dvd(ioctl, &read, lba, data);
        else
            status = read_cd(ioctl, &read, lba, data);

        ret = end_read(ioctl, &read, status, lba);
    }

    if (ret > 0) {
        ioctl_q_expand(&buffer[RAW_SECTOR_SIZE], &data[RAW_SECTOR_SIZE]);
        if (!sub_only) {
            memcpy(buffer, data, RAW_SECTOR_SIZE);
            if (built)
                ret = 2;
        }
    } else if (sub_only)
        memset(&buffer[RAW_SECTOR_SIZE], 0x00, SUBCHANNEL_SIZE);
    else
        memset(buffer, 0x00, FULL_SECTOR_SIZE);

    return ret;
}

static uint8_t
ioctl_get_track_type(const void *local, const uint32_t sector)
{
    ioctl_t *ioctl = (ioctl_t *) local;
    uint8_t  ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl_toc_get_track_type(&ioctl->toc, sector);
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

static uint32_t
ioctl_get_last_block(const void *local)
{
    ioctl_t *ioctl = (ioctl_t *) local;
    uint32_t ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl_toc_get_last_block(&ioctl->toc);
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

/* The core takes the sense data from the low 24 bits of a negative value. */
static int
dvd_structure_error(const uint8_t key, const uint8_t asc, const uint8_t ascq)
{
    return (int) (0x80000000u | ((uint32_t) key << 16) | ((uint32_t) asc << 8) | ascq);
}

/*
 * Return the length field of the structure, or a negative value with the sense data. The
 * core writes the length in the answer to the guest.
 */
static int
ioctl_read_dvd_structure(const void *local, const uint8_t layer, const uint8_t format,
                         uint8_t *buffer, uint32_t *info)
{
    ioctl_t             *ioctl   = (ioctl_t *) local;
    const uint8_t        cdb[12] = { GPCMD_READ_DVD_STRUCTURE, 0, 0, 0, 0, 0, layer, format,
                                     DVD_STRUCTURE_SIZE >> 8, DVD_STRUCTURE_SIZE & 0xff, 0, 0 };
    guest_read_t         read    = { 0 };
    ioctl_cmd_result_t   res     = { 0 };
    int                  ret     = begin_read(ioctl, &read);
    cmd_status_t         status  = CMD_ERROR;
    _Alignas(16) uint8_t data[DVD_STRUCTURE_SIZE];

    if ((ret > 0) && (read.media == IOCTL_MEDIA_CD)) {
        (void) end_read(ioctl, &read, CMD_OK, 0);
        return dvd_structure_error(SENSE_ILLEGAL_REQUEST, ASC_INCOMPATIBLE_FORMAT, 0);
    }

    if (ret > 0) {
        status = read_command(ioctl, &read, cdb, 12, data, sizeof(data), 4, &res);
        ret    = end_read(ioctl, &read, status, 0);
    }

    if (ret > 0) {
        /* The length does not include its own 2 bytes. */
        const uint32_t length = (uint32_t) ((data[0] << 8) | data[1]) + 2;
        const uint32_t size   = (length < res.received) ? length : res.received;

        if (size > 4) {
            memcpy(buffer, data, size);
            return (int) size - 2;
        }
    } else if (ret == 0)
        return dvd_structure_error(SENSE_NOT_READY, ASC_MEDIUM_NOT_PRESENT, 0);
    else if (res.sent && res.completed && (res.status != 0) && ((res.sense[2] & 0x0f) != 0)) {
        if (info != NULL)
            memcpy(info, &res.sense[3], 4);
        return dvd_structure_error(res.sense[2] & 0x0f, res.sense[12], res.sense[13]);
    }

    return dvd_structure_error(SENSE_MEDIUM_ERROR, ASC_UNRECOVERED_READ_ERROR, 0);
}

static int
ioctl_is_dvd(const void *local)
{
    ioctl_t *ioctl = (ioctl_t *) local;
    int      ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl->toc.media;
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

static int
ioctl_has_audio(const void *local)
{
    ioctl_t *ioctl = (ioctl_t *) local;
    int      ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl->toc.has_audio;
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

static int
ioctl_has_data(const void *local)
{
    ioctl_t *ioctl = (ioctl_t *) local;
    int      ret;

    pthread_mutex_lock(&ioctl->mutex);
    ret = ioctl->toc.has_data;
    pthread_mutex_unlock(&ioctl->mutex);

    return ret;
}

static int
ioctl_is_empty(const void *local)
{
    return get_state((ioctl_t *) local) != STATE_READY;
}

/* cdrom_update_status() calls this from publish_disc(), with the data already checked. */
static void
ioctl_load(const void *local)
{
    ioctl_t *ioctl = (ioctl_t *) local;

    pthread_mutex_lock(&ioctl->mutex);
    if (ioctl->state == STATE_PUBLISHING) {
        ioctl->toc  = ioctl->prepared;
        ioctl->no_q = 0;
    }
    pthread_mutex_unlock(&ioctl->mutex);
}

/* The core is ready for calls from the worker only from here on. */
static void
ioctl_activate(void *local)
{
    ioctl_t *ioctl = (ioctl_t *) local;

    if (ioctl->worker_active)
        return;

    if (pthread_create(&ioctl->worker, NULL, worker_thread, ioctl) == 0) {
        ioctl->worker_active = 1;
        ioctl->drive.start(ioctl->drive.priv, host_event, ioctl);
    } else
        ioctl_log(ioctl->log, "No worker thread, disc changes are not detected\n");
}

static void
ioctl_close(void *local)
{
    ioctl_t *ioctl = (ioctl_t *) local;

    pthread_mutex_lock(&ioctl->mutex);
    ioctl->closing = 1;
    pthread_cond_broadcast(&ioctl->cond);
    pthread_mutex_unlock(&ioctl->mutex);

    /* dev->ops and dev->local are still valid here, so the worker can complete its step. */
    if (ioctl->worker_active) {
        ioctl->drive.stop(ioctl->drive.priv);
        pthread_join(ioctl->worker, NULL);
    }

    /* The CD audio thread can still be in a read. */
    pthread_mutex_lock(&ioctl->mutex);
    while (ioctl->active_reads > 0)
        pthread_cond_wait(&ioctl->cond, &ioctl->mutex);
    pthread_mutex_unlock(&ioctl->mutex);

    if (ioctl->connected)
        ioctl->drive.disconnect(ioctl->drive.priv);
    ioctl->drive.close(ioctl->drive.priv);

    /*
     * cdrom_unload() did this before, but the worker can have published a disc since, and the
     * audio code sets a different status after its last read.
     */
    cdrom_set_empty(ioctl->dev);

    pthread_cond_destroy(&ioctl->cond);
    pthread_mutex_destroy(&ioctl->mutex);
    log_close(ioctl->log);
    free(ioctl);
}

static const cdrom_ops_t ioctl_ops = {
    .get_track_info     = ioctl_get_track_info,
    .get_raw_track_info = ioctl_get_raw_track_info,
    .read_sector        = ioctl_read_sector,
    .get_track_type     = ioctl_get_track_type,
    .get_last_block     = ioctl_get_last_block,
    .read_dvd_structure = ioctl_read_dvd_structure,
    .is_dvd             = ioctl_is_dvd,
    .has_audio          = ioctl_has_audio,
    .has_data           = ioctl_has_data,
    .is_empty           = ioctl_is_empty,
    .close              = ioctl_close,
    .load               = ioctl_load,
    .activate           = ioctl_activate
};

/* Public functions. */
void *
ioctl_scsi_open(cdrom_t *dev, const ioctl_transport_t *transport)
{
    ioctl_t *ioctl = (ioctl_t *) calloc(1, sizeof(ioctl_t));
    char     n[64];

    if (ioctl == NULL) {
        transport->close(transport->priv);
        return NULL;
    }

    snprintf(n, sizeof(n), "CD-ROM %i IOCtl", dev->id + 1);
    ioctl->log   = log_open(n);
    ioctl->dev   = dev;
    ioctl->drive = *transport;
    pthread_mutex_init(&ioctl->mutex, NULL);
    pthread_cond_init(&ioctl->cond, NULL);

    connect_drive(ioctl);

    /* If the disc is not ready yet, the worker makes it available later. */
    if (ioctl->connected && (test_unit_ready(ioctl) == CMD_OK) && prepare_disc(ioctl, ioctl->generation)) {
        pthread_mutex_lock(&ioctl->mutex);
        if (ioctl->state == STATE_NO_DISC) {
            ioctl->toc   = ioctl->prepared;
            ioctl->state = STATE_READY;
        }
        pthread_mutex_unlock(&ioctl->mutex);
    }

    dev->ops = &ioctl_ops;

    return ioctl;
}
