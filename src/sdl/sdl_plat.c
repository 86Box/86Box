#include "sdl_compat.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#ifdef _WIN32
#    include <direct.h>
#    include <windows.h>
#endif

#include <86box/86box.h>
#include <86box/timer.h>
#include <86box/nvr.h>
#include <86box/config.h>
#include <86box/hdc_ide.h>
#include <86box/hdd.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/runctl.h>
#include <86box/media.h>
#include <86box/ui.h>
#include <86box/version.h>
#include "cpu.h"

#include "sdl_render.h"
#ifdef USE_SDL_IMGUI_UI
#    include "sdl_ui_sbar.h"
#endif

/*
 * File system manipulation
 */

int
plat_getcwd(char *bufp, int max)
{
    return getcwd(bufp, max) != 0;
}

int
plat_chdir(char *str)
{
    return chdir(str);
}

FILE *
plat_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

FILE *
plat_fopen64(const char *path, const char *mode)
{
    return fopen(path, mode);
}

int
plat_dir_check(char *path)
{
    struct stat stats;
    if (stat(path, &stats) < 0)
        return 0;
    return S_ISDIR(stats.st_mode);
}

int
plat_file_check(const char *path)
{
    struct stat stats;
    if (stat(path, &stats) < 0)
        return 0;
    return !S_ISDIR(stats.st_mode);
}

int
plat_dir_create(char *path)
{
#ifdef _WIN32
    return mkdir(path);
#else
    return mkdir(path, S_IRWXU);
#endif
}

void
plat_remove(char *path)
{
    remove(path);
}

/*
 * String localization
 */

char *
plat_get_string(int i)
{
    switch (i) {
        case STRING_PCAP_ERROR_NO_DEVICES:
            return "No PCap devices found. Make sure libpcap is installed and that you are on a libpcap-compatible network connection.";
        case STRING_PCAP_ERROR_INVALID_DEVICE:
            return "Invalid PCap device. Make sure libpcap is installed and that you are on a libpcap-compatible network connection.";
        case STRING_GHOSTSCRIPT_ERROR:
            return "Unable to initialize Ghostscript. libgs is required for automatic conversion of PostScript files to PDF.\n\nAny documents sent to the generic PostScript printer will be saved as PostScript (.ps) files.";
        case STRING_GHOSTPCL_ERROR:
            return "Unable to initialize GhostPCL. libgpcl6 is required for automatic conversion of PCL files to PDF.\n\nAny documents sent to the generic PCL printer will be saved as Printer Command Language (.pcl) files.";
        case STRING_HW_NOT_AVAILABLE_MACHINE:
            return "Machine \"%s\" is not available due to missing ROMs in the roms/machines directory. Switching to an available machine.";
        case STRING_HW_NOT_AVAILABLE_VIDEO:
            return "Video card \"%s\" is not available due to missing ROMs in the roms/video directory. Switching to an available video card.";
        case STRING_HDD_IMAGE_IN_USE:
            return "The disk image \"%s\", or an image it is based on, is in use by another program, such as another copy of 86Box. The disk will not be attached.";
        case STRING_HW_NOT_AVAILABLE_DEVICE:
            return "Device \"%s\" is not available due to missing ROMs. Ignoring the device.";
        case STRING_HW_NOT_AVAILABLE_TITLE:
            return "Hardware not available";
        case STRING_UNSUPPORTED_TITLE:
            return "Unsupported Hardware";
        case STRING_UNSUPPORTED_TEXT:
            return "Hardware in this machine profile is not supported by this current build of 86Box.";
        case STRING_UNSUPPORTED_OTHERS:
            return "(and %i others)";
        case STRING_UNSUPPORTED_REPLACE:
            return "Loading the configuration anyway will replace the machine and overwrite the existing configuration.";
        case STRING_UNSUPPORTED_REMOVE:
            return "Loading the configuration anyway will remove these components and overwrite the existing configuration.";
        case STRING_UNSUPPORTED_REPLACE_REMOVE:
            return "Loading the configuration anyway will replace the machine, remove the other components and overwrite the existing configuration.";
        case STRING_UNSUPPORTED_CONTINUE:
            return "Do you want to continue?";
        case STRING_UNSUPPORTED_MACHINE:
            return "Machine type \"%s\"";
        case STRING_UNSUPPORTED_VIDEO:
            return "Video card \"%s\"";
        case STRING_UNSUPPORTED_KEYBOARD:
            return "Keyboard \"%s\"";
        case STRING_UNSUPPORTED_MOUSE:
            return "Mouse \"%s\"";
        case STRING_UNSUPPORTED_TABLET:
            return "Tablet \"%s\"";
        case STRING_UNSUPPORTED_JOYSTICK:
            return "Joystick \"%s\"";
        case STRING_UNSUPPORTED_SOUND:
            return "Sound card \"%s\"";
        case STRING_UNSUPPORTED_MIDI_OUT:
            return "MIDI output device \"%s\"";
        case STRING_UNSUPPORTED_MIDI_IN:
            return "MIDI input device \"%s\"";
        case STRING_UNSUPPORTED_NETWORK:
            return "Network card \"%s\"";
        case STRING_UNSUPPORTED_SERIAL:
            return "Serial port device \"%s\"";
        case STRING_UNSUPPORTED_PARALLEL:
            return "Parallel port device \"%s\"";
        case STRING_UNSUPPORTED_GAMEPORT:
            return "Game port \"%s\"";
        case STRING_UNSUPPORTED_SCSI:
            return "SCSI card \"%s\"";
        case STRING_UNSUPPORTED_FDC:
            return "Floppy controller \"%s\"";
        case STRING_UNSUPPORTED_HDC:
            return "Disk controller \"%s\"";
        case STRING_UNSUPPORTED_CDROM_INTERFACE:
            return "CD-ROM interface \"%s\"";
        case STRING_UNSUPPORTED_MEMORY:
            return "Memory expansion card \"%s\"";
        case STRING_UNSUPPORTED_ROM:
            return "ROM expansion card \"%s\"";
        case STRING_UNSUPPORTED_RTC:
            return "RTC card \"%s\"";
        case STRING_NET_ERROR:
            return "Failed to initialize network driver:\n\n%s\n\nThe network configuration will be switched to the null driver.";
        case STRING_ESCP_ERROR:
            return "Unable to find Dot-Matrix fonts. TrueType fonts in the \"roms/printer/fonts\" directory are required for the emulation of the Generic ESC/P 2 Dot-Matrix Printer.";
        case STRING_EDID_READ_ERROR:
            return "EDID file \"%s\" is invalid.";
        case STRING_EDID_TOO_LARGE:
            return "EDID file \"%s\" is too large.";
        case STRING_CDROM_OPEN_ISO_ERROR:
            return "Unable to open image or folder \"%s\".";
        case STRING_CDROM_OPEN_CUE_ERROR:
            return "Unable to open cue sheet \"%s\".";
        case STRING_CDROM_OPEN_MDS_ERROR:
            return "Unable to open MDS file \"%s\".";
        case STRING_CDROM_LOAD_IMAGE_ERROR:
            return "Unable to load CD-ROM image \"%s\".";
        case STRING_CDROM_LOAD_MDSX_ERROR:
            return "Unable to load image \"%s\": mdsx.so is missing, which is required for Daemon Tools MDS v2 and MDX image support.";
        case STRING_CDROM_LOAD_AARU_ERROR:
            return "Unable to load image \"%s\": libaaruformat.so is missing, which is required for Aaru format image support.";
        case STRING_CDROM_DVD_IN_CD_DRIVE:
            return "The DVD image \"%s\" has been inserted into a drive that does not support DVD media and will be ignored.";
        case STRING_CDROM_IMAGE_TOO_LARGE:
            return "The image \"%s\" exceeds the maximum capacity of this drive and will be ignored.";
        case STRING_CDROM_HOST_IN_USE:
            return "The drive is in use by another application. Close it and select the drive again.";
        case STRING_CDROM_HOST_ERROR:
            return "The drive cannot be opened. See the log for more information.";
        case STRING_CHARDEV_CONNECT_ERROR:
            return "%s: Could not connect to %s: %s";
        case STRING_CHARDEV_CREATE_ERROR:
            return "%s: Could not create %s: %s";
        case STRING_CHARDEV_ATTACHED:
            return "%s: Attached to %s";
        case STRING_CHARDEV_VCON_IN_USE:
            return "%s: Virtual console already in use by %s";
        case STRING_CHARDEV_TERMINAL_ERROR:
            return "%s: Could not create terminal: %s";
        case STRING_USB_NO_PORT:
            return "%s was not connected: every USB port of this machine is in use.";
        case STRING_USB_NO_CONTROLLER:
            return "%s was not connected: this machine has no USB controller that can take devices.";
        case STRING_PC98_SASI_CONFIRM_IMPORT:
            return "The PC-9801-27 cannot use this disk layout directly.\n%s\n\nConvert this image to a %u MB SASI disk with 256-byte sectors?\n%s\n\n86Box will save the copy's path in the VM configuration and use it for all writes and future boots. The original will remain unchanged. Choose No to leave this disk disconnected.";
        case STRING_PC98_SASI_CONFIRM_REUSE:
            return "The PC-9801-27 cannot use this disk layout directly.\n%s\n\nUse the existing %u MB SASI copy with 256-byte sectors?\n%s\n\n86Box will save the copy's path in the VM configuration and use it for all writes and future boots. The original will remain unchanged. Choose No to leave this disk disconnected.";
        case STRING_MINDSET_HDC_SECTOR_SIZE:
            return "SASI disk %u could not be attached:\n%s\n\nThe Mindset needs an image with 512-byte sectors.";
        case STRING_MINDSET_HDC_TYPE_INVALID:
            return "SASI disk %u could not be attached:\n%s\n\nThe selected drive type setting is not valid. The disk was not installed.";
        case STRING_MINDSET_HDC_GEOM_MISMATCH:
            return "SASI disk %u could not be attached:\n%s\n\nAll drives share the same jumpers, so they must match the same cartridge geometry. This disk matches %u/%u/%u, but %s matches %u/%u/%u. No drives were installed.";
        case STRING_MINDSET_HDC_GEOM_SETTING:
            return "SASI disk %u could not be attached:\n%s\n\nThe configured geometry %u/%u/%u does not match the drive type setting (%u/%u/%u). The disk was not installed.";
        case STRING_MINDSET_HDC_GEOM_UNSUP:
            return "SASI disk %u could not be attached:\n%s\n\nThe configured geometry %u/%u/%u does not match any supported drive type. The disk was not installed.";
        case STRING_MINDSET_HDC_GEOM_TYPE:
            return "SASI disk %u could not be attached:\n%s\n\nThe configured geometry %u/%u/%u does not match drive type %u (%u/%u/%u). The disk was not installed.";
#ifdef USE_VFIO
        case STRING_VFIO_NO_CONTAINER:
            return "VFIO: Could not open /dev/vfio/vfio: %s. Make sure the vfio-pci module is loaded.";
        case STRING_VFIO_INVALID_LOCATION:
            return "VFIO %s: Invalid device location.";
        case STRING_VFIO_DEVICE_NOT_FOUND:
            return "VFIO %s: Device not found.";
        case STRING_VFIO_NO_IOMMU_GROUP:
            return "VFIO %s: Device has no IOMMU group. Make sure VT-d or IOMMU is enabled on your system.";
        case STRING_VFIO_NOT_BOUND:
            return "VFIO %s: Device is not bound to vfio-pci.";
        case STRING_VFIO_GROUP_OPEN_ERROR:
            return "VFIO %s: Could not open IOMMU group %d: %s";
        case STRING_VFIO_GROUP_NOT_VIABLE:
            return "VFIO %s: IOMMU group %d is not viable. All devices in the group must be bound to vfio-pci.";
        case STRING_VFIO_DMA_ERROR:
            return "VFIO: Could not map guest memory for DMA: %s. The locked memory limit (ulimit -l) may be too low.";
        case STRING_VFIO_ROM_FILE_FALLBACK:
            return "VFIO %s: Could not read ROM file \"%s\"; using the device's own ROM.";
        case STRING_VFIO_ROM_FILE_DISABLED:
            return "VFIO %s: Could not read ROM file \"%s\"; the ROM is disabled.";
        case STRING_VFIO_ROM_INVALID:
            return "VFIO %s: The ROM looks invalid. A custom ROM can be loaded through the VFIO settings.";
        case STRING_VFIO_SETUP_QUESTION:
            return "VFIO: These devices must be bound to vfio-pci, which requires administrator rights:\n\n%s\nBind them now?";
        case STRING_VFIO_SETUP_ACCESS:
            return "VFIO: Administrator rights are required to give 86Box access to the passed-through devices. Continue?";
        case STRING_VFIO_SETUP_GROUP:
            return "These devices were not selected, but share an IOMMU group with a selected device, so they will be bound as well:";
        case STRING_VFIO_SETUP_REFUSED:
            return "VFIO %s: IOMMU group %d also contains %s, which the host needs. The group will not be bound to vfio-pci.";
        case STRING_VFIO_SETUP_FAILED:
            return "VFIO: Could not prepare the devices for passthrough:\n%s";
        case STRING_VFIO_SETUP_MANUAL:
            return "VFIO: Administrator rights could not be requested. To prepare the devices for passthrough, run this command, then hard reset:\n\n%s";
#endif
    }
    return "";
}

/* Converts the language code string to a numeric language ID */
int
plat_language_code(UNUSED(char *langcode))
{
    /* or maybe not */
    return 0;
}

/* Converts the numeric language ID to a language code string */
void
plat_language_code_r(UNUSED(int id), UNUSED(char *outbuf), UNUSED(int len))
{
    /* or maybe not */
    return;
}

/* The SDL UI isn't translated; the host's language is what the locale says. */
void
plat_ui_language(char *outbuf, int len)
{
    plat_system_language(outbuf, len);
}

void
plat_system_language(char *outbuf, int len)
{
    static const char *vars[] = { "LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG" };
    outbuf[0]                 = '\0';
    for (size_t i = 0; i < (sizeof(vars) / sizeof(vars[0])); i++) {
        const char *v = getenv(vars[i]);
        if (v && v[0]) {
            snprintf(outbuf, len, "%s", v);
            return;
        }
    }
}

/*
 * Path manipulation
 */

void
path_slash(char *path)
{
    if (path[strlen(path) - 1] != '/') {
        strcat(path, "/");
    }
    path_normalize(path);
}

const char *
path_get_slash(char *path)
{
    char *ret = "";

    if (path[strlen(path) - 1] != '/')
        ret = "/";

    return ret;
}

/* Return the last element of a pathname. */
char *
path_get_basename(const char *path)
{
    int c = (int) strlen(path);

    while (c > 0) {
        if (path[c] == '/')
            return ((char *) &path[c + 1]);
        c--;
    }

    return ((char *) path);
}

char *
path_get_filename(char *s)
{
    int c = strlen(s) - 1;

    while (c > 0) {
        if (s[c] == '/' || s[c] == '\\')
            return (&s[c + 1]);
        c--;
    }

    return s;
}

char *
path_get_extension(char *s)
{
    int c = strlen(s) - 1;

    if (c <= 0)
        return s;

    while (c && s[c] != '.')
        c--;

    if (!c)
        return (&s[strlen(s)]);

    return (&s[c + 1]);
}

void
path_append_filename(char *dest, const char *s1, const char *s2)
{
    strcpy(dest, s1);
    path_slash(dest);
    strcat(dest, s2);
}

void
path_get_dirname(char *dest, const char *path)
{
    int   c   = (int) strlen(path);
    char *ptr = (char *) path;

    while (c > 0) {
        if (path[c] == '/' || path[c] == '\\') {
            ptr = (char *) &path[c];
            break;
        }
        c--;
    }

    /* Copy to destination. */
    while (path < ptr)
        *dest++ = *path++;
    *dest = '\0';
}

/*
 * Common locations
 */

void
plat_get_exe_name(char *s, int size)
{
    const char *basepath = SDL_GetBasePath();

    snprintf(s, size, "%s%s", basepath, basepath[strlen(basepath) - 1] == '/' ? EMU_NAME : "/" EMU_NAME);
}

void
plat_get_global_config_dir(char *outbuf, const size_t len)
{
    return plat_get_global_data_dir(outbuf, len);
}

void
plat_get_vmm_dir(char *outbuf, const size_t len)
{
    // Return empty string. SDL 86Box does not have a VM manager
    if (len > 0)
        outbuf[0] = 0;
}

/*
 * Timer functions
 */

uint64_t
plat_timer_read(void)
{
    return SDL_GetPerformanceCounter();
}

static uint64_t
plat_get_ticks_common(void)
{
    static int first_use = 1;
    static uint64_t starting_time;
    static uint64_t frequency;

    uint64_t ending_time;
    uint64_t elapsed_microseconds;

    if (first_use) {
        frequency     = SDL_GetPerformanceFrequency();
        starting_time = SDL_GetPerformanceCounter();
        first_use     = 0;
    }
    ending_time          = SDL_GetPerformanceCounter();
    elapsed_microseconds = ((ending_time - starting_time) * 1000000) / frequency;

    return elapsed_microseconds;
}

uint32_t
plat_get_ticks(void)
{
    return (uint32_t) (plat_get_ticks_common() / 1000);
}

uint64_t
plat_get_ns(void)
{
    static uint64_t start;
    static uint64_t freq;

    if (!freq) {
        start = SDL_GetPerformanceCounter();
        freq  = SDL_GetPerformanceFrequency();
    }

    const uint64_t t = SDL_GetPerformanceCounter() - start;

    /* Split, so t * 1e9 can't overflow. */
    return ((t / freq) * 1000000000ULL) + (((t % freq) * 1000000000ULL) / freq);
}

void
plat_delay_ms(uint32_t count)
{
    SDL_Delay(count);
}

/*
 * Emulator support
 */

void
plat_power_off(void)
{
    confirm_exit_cmdl = 0;
    ide_wait_for_async_reads();
    hdd_image_sync_all();
    nvr_save();
    config_save();

    /* Deduct a sufficiently large number of cycles that no instructions will
       run before the main thread is terminated */
    cycles -= 99999999;

    runctl_request_stop();
}

/* Run state changes (runctl.h): mark the title while paused. */
void
ui_notify(int what)
{
    static char oldtitle[512];
    static int  was_paused = 0;
    char        title[512];

    if (what == UI_NOTIFY_SPEED) {
        ui_emu_status(runctl_speed());
        return;
    }
    if (what == UI_NOTIFY_INDICATORS) {
#ifdef USE_SDL_IMGUI_UI
        sdl_ui_sbar_indicators_changed();
#endif
        return;
    }
    if (what == UI_NOTIFY_MEDIA) {
        /* No menus or status bar to refresh: media.c has done the rest. */
        for (int k = 0; k < MEDIA_KIND_MAX; k++)
            (void) media_take_changed((media_kind_t) k);
        return;
    }
    if (what != UI_NOTIFY_RUN_STATE)
        return;

    const int paused = (runctl_state() == RUN_PAUSED);
    if (paused == was_paused)
        return;
    was_paused = paused;

    if (paused) {
        strncpy(oldtitle, ui_window_title(NULL), sizeof(oldtitle) - 1);
        strcpy(title, oldtitle);
        strcat(title, " - PAUSED");
        ui_window_title(title);
    } else {
        ui_window_title(oldtitle);
    }
}

char *
plat_vidapi_name(UNUSED(int i))
{
    return "default";
}

void
plat_get_cpu_string(char *outbuf, uint8_t len)
{
    char cpu_string[] = "Unknown";

    strncpy(outbuf, cpu_string, len);
}

/*
 * Miscellaneous functions
 */

int
stricmp(const char *s1, const char *s2)
{
    return strcasecmp(s1, s2);
}

int
strnicmp(const char *s1, const char *s2, size_t n)
{
    return strncasecmp(s1, s2, n);
}
