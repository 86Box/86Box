/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          macOS host optical drive support: finds the drives, takes
 *          exclusive access and sends SCSI commands.
 *
 * Authors: Arjan Vlek,
 *          Claude (Opus 5.5)
 *
 *          Copyright 2026 Arjan Vlek.
 */
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <CoreFoundation/CoreFoundation.h>
#include <DiskArbitration/DiskArbitration.h>
#include <IOKit/IOCFPlugIn.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/scsi/SCSITaskLib.h>
#include <IOKit/storage/IOBDMedia.h>
#include <IOKit/storage/IOCDBlockStorageDevice.h>
#include <IOKit/storage/IOCDMedia.h>
#include <IOKit/storage/IODVDMedia.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/cdrom.h>
#include <86box/plat.h>
#include <86box/plat_cdrom_ioctl.h>
#include <86box/plat_unused.h>
#include <86box/cdrom_ioctl_scsi.h>
#include <86box/cdrom_ioctl_toc.h>

#define MAX_DRIVES      16
#define UNMOUNT_TIMEOUT 100 /* Steps of 100 ms */

typedef struct host_drive_t {
    io_service_t     service;
    uint64_t         entry_id;
    ioctl_drive_id_t id;
} host_drive_t;

typedef struct mac_drive_t {
    char                      path[1024];
    _Atomic uint64_t          entry_id; /* The drive of the last connection attempt, 0 = none. */

    /* Empty while the drive is not connected. */
    IOCFPlugInInterface     **plugin;
    MMCDeviceInterface      **mmc;
    SCSITaskDeviceInterface **device;
    SCSITaskInterface       **task;
    int                       exclusive;

    /* Notifications */
    dispatch_queue_t          queue;
    IONotificationPortRef     port;
    io_iterator_t             arrived;
    io_iterator_t             gone;
    void                    (*callback)(void *arg, ioctl_host_event_t event);
    void                     *arg;
} mac_drive_t;

/* Drive search */
static void
get_string(const void *value, char *dst, const size_t len)
{
    dst[0] = '\0';

    if (value == NULL)
        return;

    if (CFGetTypeID(value) == CFStringGetTypeID()) {
        if (!CFStringGetCString((CFStringRef) value, dst, (CFIndex) len, kCFStringEncodingUTF8))
            dst[0] = '\0';
    } else if (CFGetTypeID(value) == CFNumberGetTypeID()) {
        int number = 0;

        CFNumberGetValue((CFNumberRef) value, kCFNumberIntType, &number);
        snprintf(dst, len, "%i", number);
    }

    ioctl_id_trim(dst);
}

static void
get_property(const io_service_t service, CFStringRef key, char *dst, const size_t len)
{
    CFTypeRef value = IORegistryEntryCreateCFProperty(service, key, kCFAllocatorDefault, 0);

    get_string(value, dst, len);
    if (value != NULL)
        CFRelease(value);
}

/* The nearest USB device above the drive, or 0. The caller releases it. */
static io_service_t
find_usb_parent(const io_service_t service)
{
    io_service_t current = service;

    IOObjectRetain(current);
    while ((current != 0) && !IOObjectConformsTo(current, "IOUSBHostDevice")) {
        io_service_t parent = 0;

        if (IORegistryEntryGetParentEntry(current, kIOServicePlane, &parent) != KERN_SUCCESS)
            parent = 0;
        IOObjectRelease(current);
        current = parent;
    }

    return current;
}

static void
get_drive_id(const io_service_t service, ioctl_drive_id_t *id)
{
    char            vendor[64]  = { 0 };
    char            product[64] = { 0 };
    char            serial[128] = { 0 };
    CFDictionaryRef info        = IORegistryEntryCreateCFProperty(service,
                                                                  CFSTR(kIOPropertyDeviceCharacteristicsKey),
                                                                  kCFAllocatorDefault, 0);
    io_service_t    usb         = find_usb_parent(service);

    memset(id, 0x00, sizeof(ioctl_drive_id_t));
    id->instance = 1;

    if (info != NULL) {
        if (CFGetTypeID(info) == CFDictionaryGetTypeID()) {
            get_string(CFDictionaryGetValue(info, CFSTR(kIOPropertyVendorNameKey)), vendor, sizeof(vendor));
            get_string(CFDictionaryGetValue(info, CFSTR(kIOPropertyProductNameKey)), product, sizeof(product));
            get_string(CFDictionaryGetValue(info, CFSTR(kIOPropertyProductSerialNumberKey)), serial, sizeof(serial));
        }
        CFRelease(info);
    }

    snprintf(id->name, sizeof(id->name), "%s %s", vendor, product);
    ioctl_id_trim(id->name);
    if (id->name[0] == '\0')
        snprintf(id->name, sizeof(id->name), "CD/DVD");

    if (usb != 0) {
        id->is_usb = 1;
        get_property(usb, CFSTR("idVendor"), id->id1, sizeof(id->id1));
        get_property(usb, CFSTR("idProduct"), id->id2, sizeof(id->id2));
        get_property(usb, CFSTR("USB Serial Number"), id->serial, sizeof(id->serial));
        IOObjectRelease(usb);
    } else {
        snprintf(id->id1, sizeof(id->id1), "%s", vendor);
        snprintf(id->id2, sizeof(id->id2), "%s", product);
        snprintf(id->serial, sizeof(id->serial), "%s", serial);
    }
}

static int
compare_drives(const void *a, const void *b)
{
    const uint64_t id_a = ((const host_drive_t *) a)->entry_id;
    const uint64_t id_b = ((const host_drive_t *) b)->entry_id;

    return (id_a > id_b) - (id_a < id_b);
}

/* List the connected drives. The caller releases the services. */
static int
find_drives(host_drive_t *drives)
{
    io_iterator_t it  = 0;
    io_service_t  service;
    int           num = 0;

    if (IOServiceGetMatchingServices(MACH_PORT_NULL, IOServiceMatching(kIOCDBlockStorageDeviceClass),
                                     &it) != KERN_SUCCESS)
        return 0;

    while ((service = IOIteratorNext(it)) != 0) {
        if ((num == MAX_DRIVES) ||
            (IORegistryEntryGetRegistryEntryID(service, &drives[num].entry_id) != KERN_SUCCESS)) {
            IOObjectRelease(service);
            continue;
        }

        drives[num].service = service;
        get_drive_id(service, &drives[num].id);
        num++;
    }
    IOObjectRelease(it);

    /* Number identical drives in a fixed order. */
    qsort(drives, num, sizeof(host_drive_t), compare_drives);
    for (int i = 1; i < num; i++)
        for (int j = 0; j < i; j++)
            if (ioctl_id_equal(&drives[i].id, &drives[j].id, 0))
                drives[i].id.instance++;

    return num;
}

/* The service of the drive with this path, or 0. The caller releases it. */
static io_service_t
find_drive(const char *path)
{
    host_drive_t     drives[MAX_DRIVES];
    ioctl_drive_id_t id;
    io_service_t     ret = 0;

    if (!ioctl_id_decode(path, &id))
        return 0;

    const int num = find_drives(drives);

    for (int i = 0; i < num; i++) {
        if ((ret == 0) && ioctl_id_equal(&drives[i].id, &id, 1))
            ret = drives[i].service;
        else
            IOObjectRelease(drives[i].service);
    }

    return ret;
}

int
ioctl_get_host_drives(ioctl_host_drive_t *list, const int max)
{
    host_drive_t drives[MAX_DRIVES];
    const int    num = find_drives(drives);
    int          ret = 0;

    for (int i = 0; i < num; i++) {
        if ((ret < max) && ioctl_id_encode(&drives[i].id, list[ret].path, sizeof(list[ret].path))) {
            ioctl_get_drive_name(list[ret].path, list[ret].name, sizeof(list[ret].name));
            ret++;
        }
        IOObjectRelease(drives[i].service);
    }

    return ret;
}

void
ioctl_get_drive_name(const char *path, char *name, const size_t len)
{
    ioctl_drive_id_t id;

    if (!ioctl_id_decode(path, &id) || (id.name[0] == '\0'))
        snprintf(name, len, "CD/DVD");
    else if (id.instance > 1)
        snprintf(name, len, "%s #%i", id.name, id.instance);
    else
        snprintf(name, len, "%s", id.name);
}

/*
 * Unmount
 *
 * The time limit does not cancel a request, so its callback can come after the caller
 * stopped waiting. The caller and each request thus hold their own reference.
 */
enum {
    UNMOUNT_WAITING = 0,
    UNMOUNT_DONE,
    UNMOUNT_ABANDONED
};

typedef struct unmount_t {
    atomic_int           refs;
    atomic_int           state;
    DASessionRef         session;
    DADiskRef            disk;
    dispatch_queue_t     queue;
    dispatch_semaphore_t done;
    DAReturn             result;
} unmount_t;

static void
unmount_release(unmount_t *um)
{
    if (atomic_fetch_sub(&um->refs, 1) != 1)
        return;

    if (um->session != NULL) {
        DASessionSetDispatchQueue(um->session, NULL);
        CFRelease(um->session);
    }
    if (um->disk != NULL)
        CFRelease(um->disk);
    if (um->queue != NULL)
        dispatch_release(um->queue);
    if (um->done != NULL)
        dispatch_release(um->done);
    free(um);
}

static void
mount_callback(UNUSED(DADiskRef disk), UNUSED(DADissenterRef dissenter), void *context)
{
    unmount_release((unmount_t *) context);
}

/* Give the disc back to macOS. */
static void
unmount_undo(unmount_t *um)
{
    atomic_fetch_add(&um->refs, 1);
    DADiskMount(um->disk, NULL, kDADiskMountOptionWhole, mount_callback, um);
}

static void
unmount_callback(UNUSED(DADiskRef disk), DADissenterRef dissenter, void *context)
{
    unmount_t *um = (unmount_t *) context;

    um->result = (dissenter == NULL) ? kDAReturnSuccess : DADissenterGetStatus(dissenter);

    if (atomic_exchange(&um->state, UNMOUNT_DONE) == UNMOUNT_WAITING)
        dispatch_semaphore_signal(um->done);
    else if (um->result == kDAReturnSuccess)
        unmount_undo(um);

    unmount_release(um);
}

/* The disc in the drive, or 0. The caller releases it. */
static io_service_t
find_media(const io_service_t drive)
{
    io_iterator_t it  = 0;
    io_service_t  ret = 0;
    io_service_t  service;

    if (IORegistryEntryCreateIterator(drive, kIOServicePlane, kIORegistryIterateRecursively, &it) != KERN_SUCCESS)
        return 0;

    while ((service = IOIteratorNext(it)) != 0) {
        if ((ret == 0) && (IOObjectConformsTo(service, kIOCDMediaClass) ||
                           IOObjectConformsTo(service, kIODVDMediaClass) ||
                           IOObjectConformsTo(service, kIOBDMediaClass)))
            ret = service;
        else
            IOObjectRelease(service);
    }
    IOObjectRelease(it);

    return ret;
}

/*
 * Unmount all volumes of the disc. Return IOCTL_CONNECTED on success, and IOCTL_IN_USE if
 * an application refuses. On success, *ret is NULL if there was nothing to unmount.
 * Otherwise the caller releases it. The wait stops when cancelled(arg) is not 0, and the
 * callback then does the cleanup.
 */
static ioctl_connect_t
unmount_disc(const io_service_t drive, unmount_t **ret, int (*cancelled)(void *arg), void *arg)
{
    const io_service_t media = find_media(drive);

    *ret = NULL;
    if (media == 0)
        return IOCTL_CONNECTED;

    unmount_t *um = (unmount_t *) calloc(1, sizeof(unmount_t));

    if (um == NULL) {
        IOObjectRelease(media);
        return IOCTL_CONNECT_ERROR;
    }

    atomic_init(&um->refs, 1);
    atomic_init(&um->state, UNMOUNT_WAITING);
    um->queue   = dispatch_queue_create("net.86box.cdrom.unmount", DISPATCH_QUEUE_SERIAL);
    um->done    = dispatch_semaphore_create(0);
    um->session = DASessionCreate(kCFAllocatorDefault);
    if (um->session != NULL)
        um->disk = DADiskCreateFromIOMedia(kCFAllocatorDefault, um->session, media);
    IOObjectRelease(media);

    if ((um->queue == NULL) || (um->done == NULL) || (um->disk == NULL)) {
        unmount_release(um);
        return IOCTL_CONNECT_ERROR;
    }

    DASessionSetDispatchQueue(um->session, um->queue);

    atomic_fetch_add(&um->refs, 1);
    DADiskUnmount(um->disk, kDADiskUnmountOptionWhole, unmount_callback, um);

    int done = 0;

    for (int i = 0; !done && (i < UNMOUNT_TIMEOUT) && !cancelled(arg); i++)
        done = (dispatch_semaphore_wait(um->done, dispatch_time(DISPATCH_TIME_NOW, 100 * NSEC_PER_MSEC)) == 0);

    if (!done && (atomic_exchange(&um->state, UNMOUNT_ABANDONED) == UNMOUNT_WAITING)) {
        pclog("CD-ROM: no result from the unmount of the disc\n");
        unmount_release(um);
        return IOCTL_CONNECT_ERROR;
    }

    if (um->result == kDAReturnSuccess) {
        *ret = um;
        return IOCTL_CONNECTED;
    }

    const DAReturn result = um->result;

    /* A refusal of one volume does not stop the unmount of the others, so undo these. */
    if (result != kDAReturnNotMounted)
        unmount_undo(um);

    unmount_release(um);
    if (result == kDAReturnNotMounted)
        return IOCTL_CONNECTED;

    pclog("CD-ROM: the disc is in use, unmount error %08X\n", (unsigned) result);
    return IOCTL_IN_USE;
}

/* SCSI commands */
static void
mac_command(void *priv, const uint8_t *cdb, const int cdb_len, uint8_t *data, const uint32_t len,
            const uint32_t timeout_ms, ioctl_cmd_result_t *res)
{
    const mac_drive_t  *drive    = (const mac_drive_t *) priv;
    SCSITaskInterface **task     = drive->task;
    SCSITaskSGElement   range    = { 0 };
    SCSI_Sense_Data     sense    = { 0 };
    SCSITaskStatus      status   = kSCSITaskStatus_No_Status;
    SCSIServiceResponse response = kSCSIServiceResponse_SERVICE_DELIVERY_OR_TARGET_FAILURE;
    UInt64              received = 0;
    UInt8               command[16];

    memcpy(command, cdb, cdb_len);
    range.address = (mach_vm_address_t) (uintptr_t) data;
    range.length  = len;

    (*task)->ResetForNewTask(task);
    (*task)->SetCommandDescriptorBlock(task, command, (UInt8) cdb_len);
    (*task)->SetScatterGatherEntries(task, (len > 0) ? &range : NULL, (len > 0) ? 1 : 0, len,
                                     (len > 0) ? kSCSIDataTransfer_FromTargetToInitiator :
                                                 kSCSIDataTransfer_NoDataTransfer);
    (*task)->SetTimeoutDuration(task, timeout_ms);

    const IOReturn result = (*task)->ExecuteTaskSync(task, &sense, &status, &received);

    (*task)->GetSCSIServiceResponse(task, &response);

    res->sent      = (result == kIOReturnSuccess);
    res->completed = (response == kSCSIServiceResponse_TASK_COMPLETE);
    res->gone      = (result == kIOReturnNoDevice) || (result == kIOReturnNotAttached) ||
                     (result == (IOReturn) MACH_SEND_INVALID_DEST);
    res->status    = (uint8_t) status;
    res->received  = (received > len) ? len : (uint32_t) received;
    memcpy(res->sense, &sense, sizeof(res->sense));
}

/* Only one message at a time. The log has all failures. */
static atomic_int message_active;

static void
show_message(UNUSED(CFRunLoopTimerRef timer), void *info)
{
    const int in_use = ((ioctl_connect_t) (intptr_t) info == IOCTL_IN_USE);

    warning("%s", plat_get_string(in_use ? STRING_CDROM_HOST_IN_USE : STRING_CDROM_HOST_ERROR));
    atomic_store(&message_active, 0);
}

/*
 * Only the main thread can show a message, and it can wait for the caller at this moment,
 * for example to stop the worker. Thus let the main thread do it later. This uses a timer
 * and not the main dispatch queue, because the open message would block that queue.
 */
static void
mac_report(UNUSED(void *priv), const ioctl_connect_t result)
{
    CFRunLoopTimerContext context = { .info = (void *) (intptr_t) result };

    if (atomic_exchange(&message_active, 1) != 0)
        return;

    CFRunLoopTimerRef timer = CFRunLoopTimerCreate(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent(), 0.0, 0, 0,
                                                   show_message, &context);

    if (timer == NULL) {
        atomic_store(&message_active, 0);
        return;
    }

    CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
    CFRunLoopWakeUp(CFRunLoopGetMain());
    CFRelease(timer);
}

static uint64_t
mac_now(UNUSED(void *priv))
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC_RAW) / NSEC_PER_MSEC;
}

/* Also used after a partial failure, so each part is optional. */
static void
mac_disconnect(void *priv)
{
    mac_drive_t *drive = (mac_drive_t *) priv;

    if (drive->task != NULL)
        (*drive->task)->Release(drive->task);
    if (drive->device != NULL) {
        if (drive->exclusive)
            (*drive->device)->ReleaseExclusiveAccess(drive->device);
        (*drive->device)->Release(drive->device);
    }
    if (drive->mmc != NULL)
        (*drive->mmc)->Release(drive->mmc);
    if (drive->plugin != NULL)
        IODestroyPlugInInterface(drive->plugin);

    drive->task      = NULL;
    drive->device    = NULL;
    drive->mmc       = NULL;
    drive->plugin    = NULL;
    drive->exclusive = 0;
}

static IOReturn
take_drive(const io_service_t service, mac_drive_t *drive)
{
    SInt32   score  = 0;
    IOReturn result = IOCreatePlugInInterfaceForService(service, kIOMMCDeviceUserClientTypeID,
                                                        kIOCFPlugInInterfaceID, &drive->plugin, &score);

    if (result != kIOReturnSuccess)
        return result;
    if (drive->plugin == NULL)
        return kIOReturnNoResources;

    if (((*drive->plugin)->QueryInterface(drive->plugin, CFUUIDGetUUIDBytes(kIOMMCDeviceInterfaceID),
                                          (LPVOID *) &drive->mmc) != S_OK) || (drive->mmc == NULL))
        return kIOReturnUnsupported;

    drive->device = (*drive->mmc)->GetSCSITaskDeviceInterface(drive->mmc);
    if (drive->device == NULL)
        return kIOReturnUnsupported;

    result = (*drive->device)->ObtainExclusiveAccess(drive->device);
    if (result != kIOReturnSuccess)
        return result;
    drive->exclusive = 1;

    drive->task = (*drive->device)->CreateSCSITask(drive->device);

    return (drive->task != NULL) ? kIOReturnSuccess : kIOReturnNoResources;
}

static ioctl_connect_t
mac_connect(void *priv, int (*cancelled)(void *arg), void *arg)
{
    mac_drive_t       *drive   = (mac_drive_t *) priv;
    const io_service_t service = find_drive(drive->path);
    uint64_t           id      = 0;
    unmount_t         *um      = NULL;
    ioctl_connect_t    ret     = IOCTL_IN_USE;

    if (service == 0) {
        pclog("CD-ROM: host drive \"%s\" is not connected\n", drive->path);
        return IOCTL_ABSENT;
    }

    IORegistryEntryGetRegistryEntryID(service, &id);
    atomic_store(&drive->entry_id, id);

    /* This succeeds if macOS did not mount a disc, for example after a new connection. */
    IOReturn result = cancelled(arg) ? kIOReturnAborted : take_drive(service, drive);

    if (result != kIOReturnSuccess)
        mac_disconnect(drive);

    if (((result == kIOReturnBusy) || (result == kIOReturnExclusiveAccess)) && !cancelled(arg))
        ret = unmount_disc(service, &um, cancelled, arg);

    /* Unmounted, so a drive that is still busy is in use by an application. */
    if (ret == IOCTL_CONNECTED) {
        ret    = IOCTL_IN_USE;
        result = cancelled(arg) ? kIOReturnAborted : take_drive(service, drive);

        if (result != kIOReturnSuccess) {
            mac_disconnect(drive);
            if (um != NULL)
                unmount_undo(um);
        }
        if (um != NULL)
            unmount_release(um);
    }

    IOObjectRelease(service);

    if (result == kIOReturnSuccess)
        ret = IOCTL_CONNECTED;
    else {
        pclog("CD-ROM: no access to the host drive, error %08X\n", (unsigned) result);
        if ((result == kIOReturnNoDevice) || (result == kIOReturnNotAttached))
            ret = IOCTL_ABSENT;
        else if ((result != kIOReturnBusy) && (result != kIOReturnExclusiveAccess))
            ret = IOCTL_CONNECT_ERROR;
    }

    return ret;
}

/*
 * Notifications. All callbacks run on one serial queue. An iterator gives no more
 * notifications until it is empty.
 */
static void
arrived_callback(void *context, io_iterator_t it)
{
    mac_drive_t *drive = (mac_drive_t *) context;
    io_service_t service;
    int          found = 0;

    while ((service = IOIteratorNext(it)) != 0) {
        found = 1;
        IOObjectRelease(service);
    }

    if (found)
        drive->callback(drive->arg, IOCTL_DRIVE_ARRIVED);
}

static void
gone_callback(void *context, io_iterator_t it)
{
    mac_drive_t *drive = (mac_drive_t *) context;
    io_service_t service;
    int          found = 0;

    while ((service = IOIteratorNext(it)) != 0) {
        uint64_t id = 0;

        if ((IORegistryEntryGetRegistryEntryID(service, &id) == KERN_SUCCESS) &&
            (id == atomic_load(&drive->entry_id)))
            found = 1;
        IOObjectRelease(service);
    }

    if (found)
        drive->callback(drive->arg, IOCTL_DRIVE_GONE);
}

static void
start_on_queue(void *context)
{
    mac_drive_t *drive = (mac_drive_t *) context;

    drive->port = IONotificationPortCreate(MACH_PORT_NULL);
    if (drive->port == NULL)
        return;
    IONotificationPortSetDispatchQueue(drive->port, drive->queue);

    if (IOServiceAddMatchingNotification(drive->port, kIOTerminatedNotification,
                                         IOServiceMatching(kIOCDBlockStorageDeviceClass),
                                         gone_callback, drive, &drive->gone) == KERN_SUCCESS)
        gone_callback(drive, drive->gone);
    if (IOServiceAddMatchingNotification(drive->port, kIOMatchedNotification,
                                         IOServiceMatching(kIOCDBlockStorageDeviceClass),
                                         arrived_callback, drive, &drive->arrived) == KERN_SUCCESS)
        arrived_callback(drive, drive->arrived);
}

static void
stop_on_queue(void *context)
{
    mac_drive_t *drive = (mac_drive_t *) context;

    if (drive->gone != 0)
        IOObjectRelease(drive->gone);
    if (drive->arrived != 0)
        IOObjectRelease(drive->arrived);
    if (drive->port != NULL)
        IONotificationPortDestroy(drive->port);

    drive->gone    = 0;
    drive->arrived = 0;
    drive->port    = NULL;
}

static void
mac_start(void *priv, void (*callback)(void *arg, ioctl_host_event_t event), void *arg)
{
    mac_drive_t *drive = (mac_drive_t *) priv;

    drive->callback = callback;
    drive->arg      = arg;
    drive->queue    = dispatch_queue_create("net.86box.cdrom.notify", DISPATCH_QUEUE_SERIAL);
    if (drive->queue != NULL)
        dispatch_sync_f(drive->queue, drive, start_on_queue);
}

static void
mac_stop(void *priv)
{
    mac_drive_t *drive = (mac_drive_t *) priv;

    if (drive->queue == NULL)
        return;

    /* This also waits for an active callback. */
    dispatch_sync_f(drive->queue, drive, stop_on_queue);
    dispatch_release(drive->queue);
    drive->queue = NULL;
}

static void
mac_close(void *priv)
{
    free(priv);
}

void *
ioctl_open(cdrom_t *dev, const char *drv)
{
    mac_drive_t *drive = (mac_drive_t *) calloc(1, sizeof(mac_drive_t));

    if (drive == NULL)
        return NULL;

    snprintf(drive->path, sizeof(drive->path), "%s", drv);

    const ioctl_transport_t transport = {
        .priv       = drive,
        .connect    = mac_connect,
        .report     = mac_report,
        .disconnect = mac_disconnect,
        .command    = mac_command,
        .now        = mac_now,
        .start      = mac_start,
        .stop       = mac_stop,
        .close      = mac_close
    };

    return ioctl_scsi_open(dev, &transport);
}
