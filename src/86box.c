/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Main emulator module where most things are controlled.
 *
 * Authors: Sarah Walker, <https://pcem-emulator.co.uk/>
 *          Miran Grca, <mgrca8@gmail.com>
 *          Fred N. van Kempen, <decwiz@yahoo.com>
 *          Jasmine Iwanek, <jriwanek@gmail.com>
 *          Marcos Alves
 *
 *          Copyright 2008-2020 Sarah Walker.
 *          Copyright 2016-2020 Miran Grca.
 *          Copyright 2017-2020 Fred N. van Kempen.
 *          Copyright 2021      Laci bá'
 *          Copyright 2021      dob205
 *          Copyright 2021      Andreas J. Reichel.
 *          Copyright 2021-2026 Jasmine Iwanek.
 *          Copyright 2026      Marcos Alves.
 */
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wchar.h>
#include <unistd.h>
#include <math.h>

#ifndef _WIN32
#    include <pwd.h>
#endif
#ifdef __APPLE__
#    include <string.h>
#    ifdef __aarch64__
#        include <pthread.h>
#    endif
#endif

#define HAVE_STDARG_H
#define PCLOG_IMPLEMENTATION
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/mem.h>
#include "cpu.h"
#ifdef USE_DYNAREC
#    include "codegen_public.h"
#endif
#include <86box/io.h>
#include <86box/rom.h>
#include <86box/dma.h>
#include <86box/pci.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/pit.h>
#include <86box/random.h>
#include <86box/nvr.h>
#include <86box/machine.h>
#include <86box/weitek.h>
#include <86box/bugger.h>
#include <86box/postcard.h>
#include <86box/unittester.h>
#include <86box/softpower.h>
#include <86box/ibm5140_power.h>
#include <86box/novell_cardkey.h>
#include <86box/mcamem.h>
#include <86box/isamem.h>
#include <86box/isarom.h>
#include <86box/isartc.h>
#include <86box/pcmcia.h>
#include <86box/lpt.h>
#include <86box/serial.h>
#include <86box/keyboard.h>
#include <86box/vid_video_input.h>
#include <86box/fm_radio.h>
#include <86box/tv_station.h>
#include <86box/vid_capture.h>
#include <86box/mouse.h>
#include <86box/gameport.h>
#include <86box/fdd.h>
#include <86box/fdd_audio.h>
#include <86box/fdc_ext.h>
#include <86box/hdd.h>
#include <86box/hdd_audio.h>
#include <86box/hdc.h>
#include <86box/hdc_ide.h>
#include <86box/scsi.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/cdrom_interface.h>
#include <86box/rdisk.h>
#include <86box/mo.h>
#include <86box/scsi_tape.h>
#include <86box/md.h>
#include <86box/scsi_disk.h>
#include <86box/thread.h>
#include <86box/network.h>
#include <86box/sound.h>
#include <86box/usb.h>
#include <86box/midi.h>
#include <86box/video.h>
#include <86box/ui.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/plat_dir.h>
#include <86box/version.h>
#include <86box/gdbstub.h>
#include <86box/debugger.h>
#include <86box/automation.h>
#include <86box/pc_block.h>
#ifdef USE_AUTOMATION
#    define AUTOMATION_ACTIVE (automation_path[0] != '\0')
#else
#    define AUTOMATION_ACTIVE 0
#endif
#include <86box/indicator.h>
#include <86box/acpi.h>
#include <86box/nv/vid_nv_rivatimer.h>
#include <86box/vfio.h>
#include <86box/runctl.h>

/* Stuff that used to be globally declared in plat.h but is now extern there
   and declared here instead. */
int          dopause = 1;  /* system is paused */
volatile int is_quit;  /* system exit requested */
uint64_t     timer_freq;
char         emu_version[200]; /* version ID string */

#ifdef MTR_ENABLED
int tracing_on = 0;
#endif

/* Commandline options. */
int dump_on_exit        = 0; /* (O) dump regs on exit */
int start_in_fullscreen = 0; /* (O) start in fullscreen */
int start_fast_forward  = 0; /* (O) start in fast forward mode */
int start_paused        = 0; /* (O) start paused */
#ifdef _WIN32
int force_debug = 0; /* (O) force debug output */
#endif
int settings_only     = 0; /* (O) show only the settings dialog */
int confirm_exit_cmdl = 1; /* (O) do not ask for confirmation on quit if set to 0 */
#ifdef _WIN32
uint64_t unique_id   = 0;
uint64_t source_hwnd = 0;
#endif
char       rom_path[1024]   = { '\0' };     /* (O) full path to ROMs */
rom_path_t rom_paths        = { "", NULL }; /* (O) full paths to ROMs */
char       asset_path[1024] = { '\0' };     /* (O) full path to assets */
rom_path_t asset_paths      = { "", NULL }; /* (O) full paths to assets */
char       log_path[1024]   = { '\0' };     /* (O) full path of logfile */
char       vm_name[1024]    = { '\0' };     /* (O) display name of the VM */
int      do_nothing                             = 0;
int      dump_missing                           = 0;
int      clear_cmos                             = 0;
#ifdef USE_INSTRUMENT
uint8_t  instru_enabled                         = 0;
uint64_t instru_run_ms                          = 0;
#endif
int      clear_flash                            = 0;
int      auto_paused                            = 0;
int      auto_dialog_paused                     = 0;

/* Configuration values. */
int      window_remember;
int      vid_resize;                                              /* (C) allow resizing */
int      invert_display                         = 0;              /* (C) invert the display */
int      disable_doubling                       = 0;              /* (C) disable pixel and line doubling */
int      suppress_overscan                      = 0;              /* (C) suppress overscans */
int      lang_id                                = 0;              /* (G) language id */
int      scale                                  = 0;              /* (C) screen scale factor */
int      dpi_scale                              = 0;              /* (C) DPI scaling of the emulated
                                                                         screen */
int      vid_api                                = 0;              /* (C) video renderer */
int      vid_cga_contrast                       = 0;              /* (C) video */
int      video_fullscreen                       = 0;              /* (C) video */
int      video_fullscreen_scale                 = 0;              /* (C) video */
int      fullscreen_ui_visible                  = 0;              /* (C) video */
int      enable_overscan                        = 0;              /* (C) video */
int      force_43                               = 0;              /* (C) video */
int      force_device_aspect                    = 0;              /* (C) video */
int      video_filter_method                    = 1;              /* (C) video */
int      video_vsync                            = 0;              /* (C) video */
int      video_framerate                        = -1;             /* (C) video */
int      video_vk_device                        = 0;              /* (C) video */
int      bugger_enabled                         = 0;              /* (C) enable ISAbugger */
int      novell_keycard_enabled                 = 0;              /* (C) enable Novell NetWare 2.x key card emulation. */
int      postcard_enabled                       = 0;              /* (C) enable POST card */
int      unittester_enabled                     = 0;              /* (C) enable unit tester device */
int      softpower_enabled                      = 0;              /* (C) enable PC Convertible-style soft power card */
int      gameport_type[GAMEPORT_MAX]            = { 0, 0 };       /* (C) enable gameports */
int      mcamem_type[MCAMEM_MAX]                = { 0, 0, 0, 0 }; /* (C) enable MCA mem cards */
int      isamem_type[ISAMEM_MAX]                = { 0, 0, 0, 0 }; /* (C) enable ISA mem cards */
int      isarom_type[ISAROM_MAX]                = { 0, 0, 0, 0 }; /* (C) enable ISA ROM cards */
int      isartc_type                            = 0;              /* (C) enable ISA RTC card */
int      gfxcard[GFXCARD_MAX]                   = { 0 };          /* (C) graphics/video card */
int      show_second_monitors                   = 1;              /* (C) show non-primary monitors */
char     sound_input_dev_name[512]              = { 0 };          /* (C) name of sound input device  */
int      sound_input_enabled                    = 0;              /* (C) enable sound input  */
int      sound_sample_rate                      = FREQ_48000;     /* (C) sound output sample rate */
int      sb_input_rate                          = FREQ_44100;     /* (C) SB16/AWE32 hardware sample rate */
int      voodoo_enabled                         = 0;              /* (C) video option */
int      powervr_enabled                        = 0;              /* (C) video option */
int      ibm8514_standalone_enabled             = 0;              /* (C) video option */
int      xga_standalone_enabled                 = 0;              /* (C) video option */
int      da2_standalone_enabled                 = 0;              /* (C) video option */
int      pc98_wab_enabled                       = 0;              /* (C) video option */
uint32_t mem_size                               = 0;              /* (C) memory size (Installed on
                                                                         system board)*/
uint32_t isa_mem_size                           = 0;              /* (C) memory size (ISA Memory Cards) */
int      mem_ecc                                = 0;              /* (C) ECC memory modules installed */
uint32_t mem_ecc_rate                           = 0;              /* (C) simulated correctable memory
                                                                         errors per hour */
int      cpu_use_dynarec                        = 0;              /* (C) cpu uses/needs Dyna */
int      cpu                                    = 0;              /* (C) cpu type */
int      fpu_type                               = 0;              /* (C) fpu type */
int      fpu_softfloat                          = 0;              /* (C) fpu uses softfloat */
int      time_sync                              = 0;              /* (C) enable time sync */
int      time_offset_years                      = 0;              /* (C) year offset for time sync */
int      time_fixed_year                        = 0;              /* (C) fixed year for time sync (0 = none) */
int      time_keep_date                         = 0;              /* (C) time sync keeps the guest's own date */
int      confirm_reset                          = 1;              /* (G) enable reset confirmation */
int      confirm_exit                           = 1;              /* (G) enable exit confirmation */
int      confirm_save                           = 1;              /* (G) enable save confirmation */
int      chd_precache_level                     = 0;              /* (G) CHD precache level */
int      pit_mode                               = -1;             /* (C) force setting PIT mode */
int      fm_driver                              = 0;              /* (C) select FM sound driver */
int      open_dir_usr_path                      = 0;              /* (G) default file open dialog directory
                                                                         of usr_path */
int      video_fullscreen_scale_maximized       = 0;              /* (C) Whether fullscreen scaling settings
                                                                         also apply when maximized. */
int      do_auto_pause                          = 0;              /* (G) Auto-pause the emulator on focus
                                                                         loss */
int      do_auto_dialog_pause                   = 0;              /* (G) Auto-pause the emulator on dialog boxes */
int      force_constant_mouse                   = 0;              /* (C) Force constant updating of the mouse */
int      pause_on_sleep                         = 1;              /* (C) Pause the emulator while the guest
                                                                         is in an ACPI sleeping state */
int      hook_enabled                           = 1;              /* (C) Keyboard hook is enabled */
int      test_mode                              = 0;              /* (C) Test mode */
char     uuid[MAX_UUID_LEN]                     = { '\0' };       /* (C) UUID or machine identifier */
int      sound_muted                            = 0;              /* (C) Is sound muted? */
int      serial_board_type                      = 0;              /* (C) Standalone serial board */
int      jumpered_internal_ecp_dma              = 0;              /* (C) Jumpered internal EPC DMA */
int      inhibit_multimedia_keys;                                 /* (G) Inhibit multimedia keys on Windows. */
int      force_10ms;                                              /* (C) Force 10ms CPU frame intervals. */
int      vmm_disabled                           = 0;              /* (G) disable built-in manager */
int      vmm_discord_presence                   = 0;              /* (G) Discord status: off, name and hardware, hardware only, no details */
char     vmm_path_cfg[1024]                     = { '\0' };       /* (G) VMs path (unless -E is used)*/
int      vmm_update_check                       = 1;              /* (G) check for updates when the manager starts */
int      vmm_regex_search                       = 0;              /* (G) search the manager with regular expressions */
int      vmm_window_remember                    = 0;              /* (G) remember the manager's window size and position */
int      vmm_delete_to_trash                    = 0;              /* (G) delete machines to the trash */

int      other_ide_present = 0;                                   /* IDE controllers from non-IDE cards are
                                                                     present */
int      other_scsi_present = 0;                                  /* SCSI controllers from non-SCSI cards are
                                                                     present */

int      is_pcjr = 0;                                             /* The current machine is PCjr. */
int      portable_mode = 0;                                       /* We are running in portable mode
                                                                     (global dirs = exe path) */
int      global_cfg_overridden = 0;                               /* Global config file was overriden on command line */

int      monitor_edid = 0;                                        /* (C) Which EDID to use. 0=default, 1=custom. */
char     monitor_edid_path[1024] = { 0 };                         /* (C) Path to custom EDID */
#ifdef USE_VFIO
vfio_device_conf_t vfio_device_conf[VFIO_DEVICE_MAX] = { 0 };    /* (C) VFIO passthrough devices */
#endif

double   video_gl_input_scale = 1.0;                              /* (C) OpenGL 3.x input scale */
int      video_gl_input_scale_mode = FULLSCR_SCALE_FULL;          /* (C) OpenGL 3.x input stretch mode */
int      color_scheme = 0;                                        /* (C) Color scheme of UI */
char     ui_style[64] = { 0 };                                    /* (C) Qt style of UI, empty for the default */
int      fdd_sounds_enabled = 1;                                  /* (C) Floppy drive sounds enabled */
int      is_new_808x = 0;                                         /* (C) Use the new 808x code. */

int      gdbstub_port = 12345;                                    /* (C) The GDB stub port. */

// Accelerator key array
struct accelKey acc_keys[NUM_ACCELS];

// Default accelerator key values
struct accelKey def_acc_keys[NUM_ACCELS] = {
    {
        .name="send_ctrl_alt_del",
        .desc="Send Control+Alt+Del",
        .seq="Ctrl+F12"
    },
    {
        .name="send_ctrl_alt_esc",
        .desc="Send Control+Alt+Escape",
        .seq="Ctrl+F10"
    },
    {
        .name="fullscreen",
        .desc="Toggle fullscreen",
        .seq="Ctrl+Alt+PgUp"
    },
    {
        .name="toggle_ui_fullscreen",
        .desc="Toggle UI in fullscreen",
        .seq="Ctrl+Alt+PgDown"
    },
    {
        .name="screenshot",
        .desc="Take screenshot",
        .seq="Ctrl+F11"
    },
    {
        .name="raw_screenshot",
        .desc="Take raw screenshot",
        .seq=""
    },
    {
        .name="copy_screenshot",
        .desc="Copy screenshot",
        .seq=""
    },
    {
        .name="copy_raw_screenshot",
        .desc="Copy raw screenshot",
        .seq=""
    },
    {
        .name="fast_forward",
        .desc="Fast forward",
        .seq="Ctrl+Shift+F"
    },
    {
        .name="release_mouse",
        .desc="Release mouse pointer",
        .seq="Ctrl+Shift+G"
    },
    {
        .name="hard_reset",
        .desc="Hard reset",
        .seq="Ctrl+Shift+F12"
    },
    {
        .name="pause",
        .desc="Toggle pause",
        .seq="Ctrl+Shift+P"
    },
    {
        .name="mute",
        .desc="Toggle mute",
        .seq="Ctrl+Shift+M"
    },
    {
        .name="force_interpretation",
        .desc="Force interpretation",
        .seq="Ctrl+Shift+I"
    },
    {
        .name="nmi",
        .desc="Non-maskable interrupt",
        .seq=""
    },
    {
        .name="toggle_osd",
        .desc="Toggle on-screen display",
        .seq="Ctrl+Shift+O"
    }
,
    {
        .name="exit",
        .desc="Exit",
        .seq=""
    }
};

char vmm_path[1024] = { '\0' }; /* VM manager path to scan for VMs */
int  start_vmm = 1;

/* Statistics. */
extern int mmuflush;

extern int output;
int        atfullspeed;

extern double exp_pow_table[0x800];

char  exe_path[2048]; /* path (dir) of executable */
char  usr_path[1024]; /* path (dir) of user data */
char  cfg_path[1024]; /* full path of config file */
char  global_cfg_path[1024]; /* full path of config file */
FILE *stdlog = NULL;  /* file to log output to */
void (*pclog_hook)(const char *) = NULL; /* optional UI log hook */
#if 0
int   scrnsz_x = SCREEN_RES_X; /* current screen size, X */
int   scrnsz_y = SCREEN_RES_Y; /* current screen size, Y */
#endif
int config_changed; /* config has changed */
int framecountx        = 0;
static pc_block_t pc_block; /* pc_run()'s carry from block to block */
int hard_reset_pending = 0;

#if 0
int unscaled_size_x = SCREEN_RES_X; /* current unscaled size X */
int unscaled_size_y = SCREEN_RES_Y; /* current unscaled size Y */
int efscrnsz_y = SCREEN_RES_Y;
#endif

__thread int is_cpu_thread = 0;


#define LOG_SIZE_BUFFER 8192            /* Log size buffer */

#ifndef RELEASE_BUILD

static char buff[LOG_SIZE_BUFFER];

static int seen = 0;

static int suppr_seen = 1;

// Functions only used in this translation unit
void pclog_ensure_stdlog_open(void);
#endif

/*
    Ensures STDLOG is open for pclog_ex and pclog_ex_cyclic
*/
void pclog_ensure_stdlog_open(void)
{
#ifndef RELEASE_BUILD
    if (stdlog == NULL) {
        if (log_path[0] != '\0') {
            stdlog = plat_fopen(log_path, "w");
            if (stdlog == NULL)
                stdlog = stdout;
        } else
            stdlog = stdout;
    }
#endif
}

/*
 * Log something to the logfile or stdout.
 *
 * To avoid excessively-large logfiles because some
 * module repeatedly logs, we keep track of what is
 * being logged, and catch repeating entries.
 */
void
pclog_ex(UNUSED(const char *fmt), UNUSED(va_list ap))
{
#ifndef RELEASE_BUILD
    char *temp = calloc(1, LOG_SIZE_BUFFER);

    if (!fmt || !fmt[0])
        return;

    pclog_ensure_stdlog_open();

    vsprintf(temp, fmt, ap);
    if (suppr_seen && !strcmp(buff, temp))
        seen++;
    else {
        if (suppr_seen && seen)
            fprintf(stdlog, "*** %d repeats ***\n", seen);
        seen = 0;
        strcpy(buff, temp);
        fprintf(stdlog, "%s", temp);
        automation_log_text(temp, 0);
        if (pclog_hook)
            pclog_hook(temp);
    }

    fflush(stdlog);

    free(temp);
#endif
}

void
pclog_toggle_suppr(void)
{
#ifndef RELEASE_BUILD
    suppr_seen ^= 1;
#endif
}

/* Log something. We only do this in non-release builds. */
void
pclog(UNUSED(const char *fmt), ...)
{
#ifndef RELEASE_BUILD
    va_list ap;

    va_start(ap, fmt);
    pclog_ex(fmt, ap);
    va_end(ap);
#endif
}

/* Log something even in release builds. */
void
always_log(const char *fmt, ...)
{
    char    temp[LOG_SIZE_BUFFER];
    va_list ap;

    va_start(ap, fmt);

    if (stdlog == NULL) {
        if (log_path[0] != '\0') {
            stdlog = plat_fopen(log_path, "w");
            if (stdlog == NULL)
                stdlog = stdout;
        } else
            stdlog = stdout;
    }

    vsprintf(temp, fmt, ap);
    fprintf(stdlog, "%s", temp);
    automation_log_text(temp, 0);
    if (pclog_hook)
        pclog_hook(temp);
    fflush(stdlog);
    va_end(ap);
}

/* Log a fatal error, and display a UI message before exiting. */
void
fatal(const char *fmt, ...)
{
    char *temp = calloc(1, LOG_SIZE_BUFFER);
    va_list ap;
    char   *sp;

    va_start(ap, fmt);

    if (stdlog == NULL) {
        if (log_path[0] != '\0') {
            stdlog = plat_fopen(log_path, "w");
            if (stdlog == NULL)
                stdlog = stdout;
        } else
            stdlog = stdout;
    }

    vsprintf(temp, fmt, ap);

    /* Make sure the message does not have a trailing newline. */
    if ((sp = strchr(temp, '\n')) != NULL)
        *sp = '\0';

    /* Re-add the newline into the log. */
    fprintf(stdlog, "%s\n", temp);
    automation_log_text(temp, 1);
    fflush(stdlog);
    va_end(ap);

    nvr_save();

#ifdef ENABLE_808X_LOG
    dumpregs(1);
#endif

    runctl_pause(RUN_PAUSE_FATAL);

    /* A connected automation client would wait forever on a machine that has
       stopped, behind a dialog it can't answer: send it the message and close
       its connection now, so it knows. */
    automation_fatal(temp);

    ui_msgbox(MBX_ERROR | MBX_FATAL, temp);

    /* Cleanly terminate all of the emulator's components so as
       to avoid things like threads getting stuck. */
    do_stop();

    fflush(stdlog);
    free(temp);

    exit(-1);
}

void
fatal_ex(const char *fmt, va_list ap)
{
    char  temp[LOG_SIZE_BUFFER];
    char *sp;

    if (stdlog == NULL) {
        if (log_path[0] != '\0') {
            stdlog = plat_fopen(log_path, "w");
            if (stdlog == NULL)
                stdlog = stdout;
        } else
            stdlog = stdout;
    }

    vsprintf(temp, fmt, ap);

    /* Make sure the message does not have a trailing newline. */
    if ((sp = strchr(temp, '\n')) != NULL)
        *sp = '\0';

    /* Re-add the newline into the log. */
    fprintf(stdlog, "%s\n", temp);
    automation_log_text(temp, 1);
    fflush(stdlog);

    nvr_save();

#ifdef ENABLE_808X_LOG
    dumpregs(1);
#endif

    runctl_pause(RUN_PAUSE_FATAL);

    /* A connected automation client would wait forever on a machine that has
       stopped, behind a dialog it can't answer: send it the message and close
       its connection now, so it knows. */
    automation_fatal(temp);

    ui_msgbox(MBX_ERROR | MBX_FATAL, temp);

    /* Cleanly terminate all of the emulator's components so as
       to avoid things like threads getting stuck. */
    do_stop();

    fflush(stdlog);
}

/* Log a warning error, and display a UI message without exiting. */
void
warning(const char *fmt, ...)
{
    char *temp = calloc(1, LOG_SIZE_BUFFER);
    va_list ap;
    char   *sp;

    va_start(ap, fmt);

    if (stdlog == NULL) {
        if (log_path[0] != '\0') {
            stdlog = plat_fopen(log_path, "w");
            if (stdlog == NULL)
                stdlog = stdout;
        } else
            stdlog = stdout;
    }

    vsprintf(temp, fmt, ap);

    /* Make sure the message does not have a trailing newline. */
    if ((sp = strchr(temp, '\n')) != NULL)
        *sp = '\0';

    /* Re-add the newline into the log. */
    fprintf(stdlog, "%s\n", temp);
    automation_log_text(temp, 1);
    if (pclog_hook)
        pclog_hook(temp);
    fflush(stdlog);
    va_end(ap);

    runctl_pause(RUN_PAUSE_MESSAGE);

    /* With an automation client, nobody may be there to dismiss the dialog,
       and while it's up the machine and the socket are stuck (headless, for
       good). The message is in the log; carry on. */
    if (!AUTOMATION_ACTIVE)
        ui_msgbox(MBX_WARNING, temp);

    fflush(stdlog);
    free(temp);

    runctl_resume(RUN_PAUSE_MESSAGE);
}

void
warning_ex(const char *fmt, va_list ap)
{
    char *temp = calloc(1, LOG_SIZE_BUFFER);
    char *sp;

    if (stdlog == NULL) {
        if (log_path[0] != '\0') {
            stdlog = plat_fopen(log_path, "w");
            if (stdlog == NULL)
                stdlog = stdout;
        } else
            stdlog = stdout;
    }

    vsprintf(temp, fmt, ap);

    /* Make sure the message does not have a trailing newline. */
    if ((sp = strchr(temp, '\n')) != NULL)
        *sp = '\0';


    /* Re-add the newline into the log. */
    fprintf(stdlog, "%s\n", temp);
    automation_log_text(temp, 1);
    fflush(stdlog);

    runctl_pause(RUN_PAUSE_MESSAGE);

    /* With an automation client, nobody may be there to dismiss the dialog,
       and while it's up the machine and the socket are stuck (headless, for
       good). The message is in the log; carry on. */
    if (!AUTOMATION_ACTIVE)
        ui_msgbox(MBX_WARNING, temp);

    fflush(stdlog);
    free(temp);

    runctl_resume(RUN_PAUSE_MESSAGE);
}

#ifdef ENABLE_PC_LOG
int pc_do_log = ENABLE_PC_LOG;

static void
pc_log(const char *fmt, ...)
{
    va_list ap;

    if (pc_do_log) {
        va_start(ap, fmt);
        pclog_ex(fmt, ap);
        va_end(ap);
    }
}
#else
#    define pc_log(fmt, ...)
#endif

const char *
plat_dir_get_path(plat_dir_t *context)
{
    if (context->path[context->path_dir_len])
        return context->path;
    if (plat_dir_is_special_entry(plat_dir_get_name(context)))
        return context->path;
    const size_t len = context->path_dir_len + strlen(plat_dir_get_name(context)) + 2;
    if (len > context->path_len) {
        char *new_path = (char *) realloc(context->path, len);
        if (new_path == NULL) {
            fatal("new_path == NULL");
            return NULL;
        } else {
            context->path     = new_path;
            context->path_len = len;
        }
    }
    snprintf(&context->path[context->path_dir_len], context->path_len - context->path_dir_len,
#ifdef _WIN32
        "\\"
#else
        "/"
#endif
        "%s", plat_dir_get_name(context));
    return context->path;
}

int
plat_dir_list_files(const char *path, char ***names)
{
    plat_dir_t context  = PLAT_DIR_INIT;
    char     **list     = NULL;
    int        count    = 0;
    int        capacity = 0;
    int        more;

    *names = NULL;
    if (!plat_dir_open(&context, path)) {
        plat_dir_close(&context);
        return -1;
    }

#ifdef _WIN32
    /* Opening reads the first entry already and plat_dir_read() goes on after it. It is ".", except in the
       root directory of a drive, which has none. */
    context.path[context.path_dir_len] = '\0';
    more = !plat_dir_is_special_entry(plat_dir_get_name(&context)) || plat_dir_read(&context);
#else
    more = plat_dir_read(&context);
#endif
    for (; more; more = plat_dir_read(&context)) {
#ifdef plat_dir_is_file_stat
        /* The directory entry of a link says nothing about what it leads to. */
        if (!plat_dir_is_file(&context) && (plat_dir_is_dir(&context) || !plat_dir_is_file_stat(&context)))
            continue;
#else
        if (!plat_dir_is_file(&context))
            continue;
#endif

        if (count == capacity) {
            char **grown = (char **) realloc(list, (size_t) (capacity + 64) * sizeof(char *));
            if (grown == NULL)
                break;
            list = grown;
            capacity += 64;
        }
        /* From the path, as plat_dir_get_name() gives the name of a link's target on Windows. */
        list[count] = strdup(&plat_dir_get_path(&context)[context.path_dir_len + 1]);
        if (list[count] == NULL)
            break;
        count++;
    }
    plat_dir_close(&context);

    if (more) {
        /* Out of memory. */
        plat_dir_free_list(list, count);
        return -1;
    }
    *names = list;
    return count;
}

void
plat_dir_free_list(char **names, int count)
{
    for (int i = 0; i < count; i++)
        free(names[i]);
    free(names);
}

static void
delete_nvr_file(uint8_t flash)
{
    /* Set up the NVR file's name. */
    const  size_t c = strlen(machine_get_nvr_name()) + 5;
    char  *fn       = (char *) calloc(1, c + 1);

    if (fn == NULL)
        fatal("Error allocating memory for the removal of the %s file\n",
              flash ? "BIOS flash" : "CMOS");

    if (flash)
        sprintf(fn, "%s.bin", machine_get_nvr_name());
    else
        sprintf(fn, "%s.nvr", machine_get_nvr_name());

    remove(nvr_path(fn));

    free(fn);
    fn = NULL;
}

#ifdef _WIN32
void
pc_debug_console(void)
{
    if (!force_debug && AllocConsole()) {
        force_debug = 1;
        freopen("CONIN$", "r", stdin);
        freopen("CONOUT$", "w", stdout);
        freopen("CONOUT$", "w", stderr);
    }
    if (force_debug && vm_name[0])
        SetConsoleTitle(vm_name);
}
#endif

extern void  device_find_all_descs(void);

static void
pc_show_usage(void)
{
    char p[8192] = { 0 };

    sprintf(p,
            "\nUsage: 86box [options] [cfg-file]\n\n"
            "Valid options are:\n\n"
            "-? or --help\t\t\t- show this information\n"
#ifdef USE_AUTOMATION
            "--automation endpoint\t\t- listen for automation commands: unix:path or\n"
            "\t\t\t\t   tcp:[host:]port (bare value: a path, or a port on Windows)\n"
            "--automation-hold\t\t- start with the machine held for automation\n"
            "--automation-seed n\t\t- make the emulator's random numbers repeatable\n"
            "\t\t\t\t  (generated MACs, floppy weak bits) from seed 'n'\n"
            "--automation-token-file path\t- TCP: write the access token to 'path'\n"
            "--automation-allow-remote\t- TCP: allow a non-loopback listen address\n"
            "--automation-insecure\t\t- TCP: accept clients without a token (any local process,\n"
            "\t\t\t\t  or with --automation-allow-remote anyone, controls the machine)\n"
#endif
            "--fast-forward\t\t- start with fast forward enabled\n"
            "--paused\t\t\t- start with the machine paused\n"
            "-A or --assetpath path\t\t- set 'path' to be asset path\n"
#ifdef SHOW_EXTRA_PARAMS
            "-C or --config path\t\t- set 'path' to be config file\n"
#endif
#ifdef _WIN32
            "-D or --debug\t\t\t- force debug output logging\n"
#endif
#ifndef USE_SDL_UI
            "-E or --vmmpath\t\t- vm manager path\n"
#endif
            "-F or --fullscreen\t\t- start in fullscreen mode\n"
            "-G or --lang langid\t\t- start with specified language\n"
            "\t\t\t\t   (e.g. en-US, or system)\n"
#ifdef SHOW_EXTRA_PARAMS
#ifdef _WIN32
            "-H or --hwnd id,hwnd\t\t- sends back the main dialog's hwnd\n"
#endif
#endif
            "-I or --image d:path\t\t- load 'path' as floppy image on drive d\n"
#ifdef USE_INSTRUMENT
            "-J or --instrument name\t- set 'name' to be the profiling instrument\n"
#endif
            "-L or --logfile path\t\t- set 'path' to be the logfile\n"
            "-M or --missing\t\t- dump missing machines and video cards\n"
            "-N or --noconfirm\t\t- do not ask for confirmation on quit\n"
            "-P or --vmpath path\t\t- set 'path' to be root for vm\n"
            "-O or --global path\t\t- set 'path' to be global config file\n"
            "-R or --rompath path\t\t- set 'path' to be ROM path\n"
#ifndef USE_SDL_UI
            "-S or --settings\t\t\t- show only the settings dialog\n"
#endif
#ifdef SHOW_EXTRA_PARAMS
            "-T or --testmode\t\t- test mode: execute the test mode entry\n"
            "\t\t\t\t   point on init/hard reset\n"
#endif
            "-V or --vmname name\t\t- overrides the name of the running VM\n"
#ifdef _WIN32
            "-W or --nohook\t\t- disables keyboard hook\n"
#else
            "-W or --nohook\t\t- alters keyboard behavior\n"
#endif
            "-X or --clear what\t\t- clears the 'what' (cmos/flash/both)\n"
#ifdef SHOW_EXTRA_PARAMS
            "-Y or --donothing\t\t- do not show any UI or run the emulation\n"
#endif
            "-Z or --lastvmpath\t\t- the last param. is VM path rather than config\n"
            "\n"
            "--window_x pos_x\t\t- Set window position in the horizontal direction\n"
            "--window_y pos_y\t\t- Set window position in the vertical direction\n"
            "--window_w width\t\t- Set window width\n"
            "--window_h height\t\t- Set window height\n"
#ifndef USE_SDL_UI
            "--assume_copied_vm\t\t- Assume the VM is always copied on this run (regenerates UUID and MAC addresses)\n"
            "--assume_moved_vm\t\t- Assume the VM is always moved on this run (regenerates UUID only)\n"
#endif
            "\nA config file can be specified. If none is, the default file will be used.\n");

#if defined _WIN32 && !(defined WIN_CONSOLE_LOG)
    ui_msgbox(MBX_INFO, p);
#else
    always_log("%s", p);
#endif
}

/*
 * Perform initial startup of the PC.
 *
 * This is the platform-indepenent part of the startup,
 * where we check commandline arguments and load a
 * configuration file.
 */
int
pc_init(int argc, char *argv[])
{
    char            *ppath = NULL;
    char            *rpath = NULL;
    char            *apath = NULL;
    char            *cfg = NULL;
    char            *global = NULL;
    char            *p;
    char             temp[2048];
    char             vm_path[1024];
    char            *fn[FDD_NUM] = { NULL };
    int              window_x_1 = 0;
    int              window_y_1 = 0;
    int              window_w_1 = 0;
    int              window_h_1 = 0;
    int              win_rem_set_x = 0;
    int              win_rem_set_y = 0;
    int              win_rem_set_w = 0;
    int              win_rem_set_h = 0;
    char             drive = 0;
    char            *temp2 = NULL;
    char            *what;
    const struct tm *info;
    time_t           now;
    int              c;
    int              lvmp = 0;
    int lang_init = 0;

    /* Grab the executable's full path. */
    plat_get_exe_name(exe_path, sizeof(exe_path) - 1);
    p  = path_get_filename(exe_path);
    *p = '\0';
#if defined(__APPLE__)
    char contents_path[2048] = {0};
    c = strlen(exe_path);
    if ((c >= 16) && !strcmp(&exe_path[c - 16], "/Contents/MacOS/")) {
        strncpy(contents_path, exe_path, c - 7);
        exe_path[c - 16] = '\0';
        p                = path_get_filename(exe_path);
        *p               = '\0';
    }
#elif !defined(_WIN32)
    /* Grab the actual path if we are an AppImage. */
    p = getenv("APPIMAGE");
    if (p && (p[0] != '\0'))
        path_get_dirname(exe_path, p);
#endif

    path_normalize(exe_path);
    path_slash(exe_path);

    /*
     * Determine if we are running in portable mode.
     *
     * We enable portable mode if the EXE path
     * contains the global config file.
     */
    path_append_filename(temp, exe_path, GLOBAL_CONFIG_FILE);

    FILE *fp = fopen(temp, "r");
    if (fp) {
        portable_mode = 1;
        fclose(fp);
    }

    /*
     * Get the current working directory.
     *
     * This is normally the directory from where the
     * program was run. If we have been started via
     * a shortcut (desktop icon), however, the CWD
     * could have been set to something else.
     */
    plat_getcwd(usr_path, sizeof(usr_path) - 1);
    plat_getcwd(rom_path, sizeof(rom_path) - 1);
    plat_getcwd(asset_path, sizeof(asset_path) - 1);

    for (uint8_t i = 0; i < FDD_NUM; i++) {
        fdd_drive_t *drv = &drives[i];

        memset(drv, 0x00, sizeof(fdd_drive_t));
    }

    for (c = 1; c < argc; c++) {
        if (argv[c][0] != '-')
            break;

        if (!strcasecmp(argv[c], "--help") || !strcasecmp(argv[c], "-?")) {
usage:
            for (uint8_t i = 0; i < FDD_NUM; i++) {
                if (fn[i] != NULL) {
                    free(fn[i]);
                    fn[i] = NULL;
                }
            }

            pc_show_usage();
            return 0;
        } else if (!strcasecmp(argv[c], "--lastvmpath") || !strcasecmp(argv[c], "-Z")) {
            lvmp = 1;
#ifdef _WIN32
        } else if (!strcasecmp(argv[c], "--debug") || !strcasecmp(argv[c], "-D")) {
            pc_debug_console();
#endif
#ifndef USE_SDL_UI
        } else if (!strcasecmp(argv[c], "--vmmpath") ||
                   !strcasecmp(argv[c], "-E")) {
            /* Using this variable for vm manager path
               Temporary solution!*/
            if ((c+1) == argc) goto usage;
            char *vp = argv[++c];
            if ((strlen(vp) + 1) >= sizeof(vmm_path))
                memcpy(vmm_path, vp, sizeof(vmm_path));
            else
                memcpy(vmm_path, vp, strlen(vp) + 1);
#endif
#ifdef USE_AUTOMATION
        } else if (!strcasecmp(argv[c], "--automation")) {
            if ((c + 1) == argc)
                goto usage;

            snprintf(automation_path, sizeof(automation_path), "%s", argv[++c]);
        } else if (!strcasecmp(argv[c], "--automation-hold")) {
            automation_start_held = 1;
        } else if (!strcasecmp(argv[c], "--automation-seed")) {
            if ((c + 1) == argc)
                goto usage;

            automation_seed     = (uint32_t) strtoul(argv[++c], NULL, 0);
            automation_seed_set = 1;
        } else if (!strcasecmp(argv[c], "--automation-token-file")) {
            if ((c + 1) == argc)
                goto usage;

            snprintf(automation_token_file, sizeof(automation_token_file), "%s", argv[++c]);
        } else if (!strcasecmp(argv[c], "--automation-allow-remote")) {
            automation_allow_remote = 1;
        } else if (!strcasecmp(argv[c], "--automation-insecure")) {
            automation_insecure = 1;
#endif
        } else if (!strcasecmp(argv[c], "--fast-forward")) {
            start_fast_forward = 1;
        } else if (!strcasecmp(argv[c], "--paused")) {
            start_paused = 1;
        } else if (!strcasecmp(argv[c], "--fullscreen") || !strcasecmp(argv[c], "-F")) {
            start_in_fullscreen = 1;
        } else if (!strcasecmp(argv[c], "--logfile") || !strcasecmp(argv[c], "-L")) {
            if ((c + 1) == argc)
                goto usage;

            strcpy(log_path, argv[++c]);
        } else if (!strcasecmp(argv[c], "--vmpath") || !strcasecmp(argv[c], "-P")) {
            if ((c + 1) == argc)
                goto usage;

            ppath = argv[++c];
            start_vmm = 0;
        } else if (!strcasecmp(argv[c], "--rompath") || !strcasecmp(argv[c], "-R")) {
            if ((c + 1) == argc)
                goto usage;

            rpath = argv[++c];
            rom_add_path(rpath);
        } else if (!strcasecmp(argv[c], "--assetpath") || !strcasecmp(argv[c], "-A")) {
            if ((c + 1) == argc)
                goto usage;

            apath = argv[++c];
            asset_add_path(apath);
        } else if (!strcasecmp(argv[c], "--config") || !strcasecmp(argv[c], "-C")) {
            if ((c + 1) == argc || plat_dir_check(argv[c + 1]))
                goto usage;

            cfg = argv[++c];
            start_vmm = 0;
        } else if (!strcasecmp(argv[c], "--global") || !strcasecmp(argv[c], "-O")) {
            if ((c + 1) == argc || plat_dir_check(argv[c + 1]))
                goto usage;

            global_cfg_overridden = 1;
            global = argv[++c];
        } else if (!strcasecmp(argv[c], "--image") || !strcasecmp(argv[c], "-I")) {
            if ((c + 1) == argc)
                goto usage;

            temp2 = (char *) calloc(2048, 1);
            if (sscanf(argv[++c], "%c:%2047s", &drive, temp2) != 2) {
                fprintf(stderr, "Invalid input format for --image option.\n");
                free(temp2);
                goto usage;
            }
            const char old_drive = drive;
            drive = (char) (drive & 0x1f);
            if (old_drive > 0x40)
                drive--;
            if (drive < 0)
                drive = 0;
            if (drive >= FDD_NUM)
                drive = FDD_NUM - 1;
            fn[(int) drive] = (char *) calloc(2048, 1);
            strcpy(fn[(int) drive], temp2);
            pclog("Drive %c: %s\n", drive + 0x41, fn[(int) drive]);
            free(temp2);
            temp2 = NULL;
        } else if (!strcasecmp(argv[c], "--vmname") || !strcasecmp(argv[c], "-V")) {
            if ((c + 1) == argc)
                goto usage;

            strcpy(vm_name, argv[++c]);
#ifndef USE_SDL_UI
        } else if (!strcasecmp(argv[c], "--settings") || !strcasecmp(argv[c], "-S")) {
            settings_only = 1;
#endif
        } else if (!strcasecmp(argv[c], "--testmode") || !strcasecmp(argv[c], "-T")) {
            test_mode = 1;
        } else if (!strcasecmp(argv[c], "--noconfirm") || !strcasecmp(argv[c], "-N")) {
            confirm_exit_cmdl = 0;
        } else if (!strcasecmp(argv[c], "--missing") || !strcasecmp(argv[c], "-M")) {
            dump_missing = 1;
        } else if (!strcasecmp(argv[c], "--donothing") || !strcasecmp(argv[c], "-Y")) {
            do_nothing = 1;
        } else if (!strcasecmp(argv[c], "--nohook") || !strcasecmp(argv[c], "-W")) {
            hook_enabled = 0;
        } else if (!strcasecmp(argv[c], "--assume_moved_vm") || !strcasecmp(argv[c], "--assume_copied_vm")) {
            // do nothing, handled in Qt only.
        } else if (!strcasecmp(argv[c], "--clear") || !strcasecmp(argv[c], "-X")) {
            if ((c + 1) == argc)
                goto usage;

            what = argv[++c];

            if (!strcasecmp(what, "cmos"))
                clear_cmos = 1;
            else if (!strcasecmp(what, "flash"))
                clear_flash = 1;
            else if (!strcasecmp(what, "both")) {
                clear_cmos = 1;
                clear_flash = 1;
            } else
                goto usage;
#ifdef _WIN32
        } else if (!strcasecmp(argv[c], "--hwnd") || !strcasecmp(argv[c], "-H")) {

            if ((c + 1) == argc)
                goto usage;

            argv[++c][16] = '\0';
            source_hwnd   = strtoull(&(argv[c][17]), NULL, 16);
            unique_id     = strtoull(&(argv[c][0]), NULL, 16);
#endif
        } else if (!strcasecmp(argv[c], "--lang") || !strcasecmp(argv[c], "-G")) {
            // This function is currently unimplemented for *nix but has placeholders.

            lang_init = plat_language_code(argv[++c]);
            if (!lang_init)
                always_log("\nWarning: Invalid language code, ignoring --lang parameter.\n\n");

            // The return value of 0 only means that the code is invalid,
            //   not related to that translation is exists or not for the
            //  selected language.
        } else if (!strcasecmp(argv[c], "--test") || !strcasecmp(argv[c], "-T")) {
            /* some (undocumented) test function here.. */

            /* .. and then exit. */
            return 0;
        } else if (!strcasecmp(argv[c], "--window_x")) {
            if ((c + 1) == argc)
                goto usage;

            win_rem_set_x = 1;
            window_x_1 = strtoull(&(argv[++c][0]), NULL, 10);
        } else if (!strcasecmp(argv[c], "--window_y")) {
            if ((c + 1) == argc)
                goto usage;

            win_rem_set_y = 1;
            window_y_1 = strtoull(&(argv[++c][0]), NULL, 10);
        } else if (!strcasecmp(argv[c], "--window_w")) {
            if ((c + 1) == argc)
                goto usage;

            win_rem_set_w = 1;
            window_w_1 = strtoull(&(argv[++c][0]), NULL, 10);
        } else if (!strcasecmp(argv[c], "--window_h")) {
            if ((c + 1) == argc)
                goto usage;

            win_rem_set_h = 1;
            window_h_1 = strtoull(&(argv[++c][0]), NULL, 10);
#ifdef USE_INSTRUMENT
        } else if (!strcasecmp(argv[c], "--instrument") || !strcasecmp(argv[c], "-J")) {
            if ((c + 1) == argc)
                goto usage;
            instru_enabled = 1;
            sscanf(argv[++c], "%llu", &instru_run_ms);
#endif
        }

        /* Uhm... out of options here.. */
        else
            goto usage;
    }

    /* One argument (config file) allowed. */
    if (c < argc) {
        if (lvmp)
            ppath = argv[c++];
        else
            cfg = argv[c++];

        start_vmm = 0;
    }

    if (c != argc)
        goto usage;

    path_slash(usr_path);
    path_slash(rom_path);
    path_slash(asset_path);

    /*
     * If the user provided a path for files, use that
     * instead of the current working directory. We do
     * make sure that if that was a relative path, we
     * make it absolute.
     */
    if (ppath != NULL) {
        if (!path_abs(ppath)) {
            /*
             * This looks like a relative path.
             *
             * Add it to the current working directory
             * to convert it (back) to an absolute path.
             */
            strcat(usr_path, ppath);
        } else {
            /*
             * The user-provided path seems like an
             * absolute path, so just use that.
             */
            strcpy(usr_path, ppath);
        }

        /* If the specified path does not yet exist,
           create it. */
        if (!plat_dir_check(usr_path))
            plat_dir_create(usr_path);
    }

    /* The VM path given with --vmpath, if any. */
    strcpy(vm_path, usr_path);

    /* Grab the name of the configuration file. */
    if (cfg == NULL)
        cfg = CONFIG_FILE;

    /*
     * If the configuration file name has (part of)
     * a pathname, consider that to be part of the
     * actual working directory.
     *
     * This can happen when people load a config
     * file using the UI, for example.
     */
    p = path_get_filename(cfg);
    if (cfg != p) {
        /*
         * OK, the configuration file name has a
         * path component. Separate the two, and
         * add the path component to the cfg path.
         */
        *(p - 1) = '\0';

        /*
         * If this is an absolute path, keep it, as
         * there is probably have a reason to do so.
         * Otherwise, assume the pathname given is
         * relative to whatever the usr_path is.
         */
        if (path_abs(cfg))
            strcpy(usr_path, cfg);
        else
            strcat(usr_path, cfg);
    }

    /* Make sure we have a trailing backslash. */
    path_slash(usr_path);

    /* At this point, we can safely create the full path name. */
    path_append_filename(cfg_path, usr_path, p);

    /*
     * Without --vmpath, the VM-local ROM and asset paths
     * are in the directory of the configuration file.
     */
    if (ppath == NULL)
        strcpy(vm_path, usr_path);

    // Add the VM-local ROM path.
    path_append_filename(temp, vm_path, "roms");
    rom_add_path(temp);

    // Add the standard ROM path in the same directory as the executable.
    path_append_filename(temp, exe_path, "roms");
    rom_add_path(temp);

    plat_init_rom_paths();

    // Add the VM-local asset path.
    path_append_filename(temp, vm_path, "assets");
    asset_add_path(temp);

    // Add the standard asset path in the same directory as the executable.
    path_append_filename(temp, exe_path, "assets");
    asset_add_path(temp);

#if defined(__APPLE__)
    // Add the standard asset path within the app bundle.
    if (contents_path[0] != '\0') {
        path_append_filename(temp, contents_path, "Resources/assets");
        asset_add_path(temp);
    }
#elif !defined(_WIN32)
    // Add the standard asset paths within the AppImage.
    p = getenv("APPDIR");
    if (p && (p[0] != '\0')) {
        path_append_filename(temp, p, "usr/local/share/" EMU_NAME "/assets");
        asset_add_path(temp);
        path_append_filename(temp, p, "usr/share/" EMU_NAME "/assets");
        asset_add_path(temp);
    }
#endif

    plat_init_asset_paths();

    /*
     * If the user provided a path for ROMs, use that
     * instead of the current working directory. We do
     * make sure that if that was a relative path, we
     * make it absolute.
     */
    if (rpath != NULL) {
        if (!path_abs(rpath)) {
            /*
             * This looks like a relative path.
             *
             * Add it to the current working directory
             * to convert it (back) to an absolute path.
             */
            strcat(rom_path, rpath);
        } else {
            /*
             * The user-provided path seems like an
             * absolute path, so just use that.
             */
            strcpy(rom_path, rpath);
        }

        /* If the specified path does not yet exist,
           create it. */
        if (!plat_dir_check(rom_path))
            plat_dir_create(rom_path);
    } else
        rom_path[0] = '\0';

    /*
     * If the user provided a path for ROMs, use that
     * instead of the current working directory. We do
     * make sure that if that was a relative path, we
     * make it absolute.
     */
    if (apath != NULL) {
        if (!path_abs(apath)) {
            /*
             * This looks like a relative path.
             *
             * Add it to the current working directory
             * to convert it (back) to an absolute path.
             */
            strcat(asset_path, apath);
        } else {
            /*
             * The user-provided path seems like an
             * absolute path, so just use that.
             */
            strcpy(asset_path, apath);
        }

        /* If the specified path does not yet exist,
           create it. */
        if (!plat_dir_check(asset_path))
            plat_dir_create(asset_path);
    } else
        asset_path[0] = '\0';

    /* Make sure we have a trailing backslash. */
    if (rom_path[0] != '\0')
        path_slash(rom_path);
    if (asset_path[0] != '\0')
        path_slash(asset_path);

    /* Build the global configuration file path. */
    if (global == NULL) {
        plat_get_global_config_dir(global_cfg_path, sizeof(global_cfg_path));
        // avoid strcpy global_cfg_path over itself (valgrind says it's bad...)
        // path_append_filename(global_cfg_path, global_cfg_path, GLOBAL_CONFIG_FILE);
        path_slash(global_cfg_path);
        strcat(global_cfg_path, GLOBAL_CONFIG_FILE);
    } else {
        strncpy(global_cfg_path, global, sizeof(global_cfg_path) - 1);
    }

    /*
     * Get the current directory's name
     *
     * At this point usr_path is perfectly initialized.
     * If no --vmname parameter specified we'll use the
     *   working directory name as the VM's name.
     */
    if (!vm_name[0]) {
        char ltemp[1024] = { '\0' };
        path_get_dirname(ltemp, usr_path);
        strcpy(vm_name, path_get_filename(ltemp));
    }

#ifdef _WIN32
    /* Update debug console title with the VM name. */
    if (force_debug)
        pc_debug_console();
#endif

    /*
     * This is where we start outputting to the log file,
     * if there is one. Create a little info header first.
     */
    struct tm time_buf;

    (void) time(&now);
#ifdef _WIN32
    if (localtime_s(&time_buf, &now) == 0)
        info = &time_buf;
    else
        info = NULL;
#else
    info = localtime_r(&now, &time_buf);
#endif

    if (info)
        strftime(temp, sizeof(temp), "%Y/%m/%d %H:%M:%S", info);
    else
        strcpy(temp, "unknown");

    pclog("#\n# %s v%s logfile, created %s\n#\n",
          EMU_NAME, EMU_VERSION_FULL, temp);

    if (portable_mode) {
        pclog("# Portable mode enabled.\n");
    }

    pclog("# Emulator path: %s\n", exe_path);
    pclog("# Global configuration file: %s\n", global_cfg_path);

    /* Initialize the keyboard accelerator list with default values */
    for (int x = 0; x < NUM_ACCELS; x++) {
        strcpy(acc_keys[x].name, def_acc_keys[x].name);
        strcpy(acc_keys[x].desc, def_acc_keys[x].desc);
        strcpy(acc_keys[x].seq, def_acc_keys[x].seq);
    }

    /* Load the global configuration file. */
    config_load_global();
    config_save_global(); // hack

    /* Determine whether to start the VM manager. */
#ifndef USE_SDL_UI
    if (vmm_disabled && start_vmm)
#endif
    {
        start_vmm = 0;
#ifdef __APPLE__
        if (!strncmp(exe_path, "/private/var/folders/", 21)) {
            ui_msgbox_header(MBX_ERROR | MBX_FATAL, "App Translocation", EMU_NAME " cannot determine the emulated machine's location due to a macOS security feature. Please move the " EMU_NAME " app to another folder (not /Applications), or make a copy of it and open that copy instead.");
            return 0;
        }
#endif
    }

#ifndef USE_SDL_UI
    if (strlen(vmm_path) != 0) {
        /* -E specified on the command line. */
        start_vmm = 1;
    } else {
        strncpy(vmm_path, vmm_path_cfg, sizeof(vmm_path) - 1);
        vmm_path[sizeof(vmm_path) - 1] = '\0';
    }

    if (start_vmm) {
        pclog("# VM Manager enabled. Path: %s\n", vmm_path);
        strncpy(usr_path, vmm_path, sizeof(usr_path) - 1);
        usr_path[sizeof(usr_path) - 1] = '\0';
    } else
#endif
    {
        pclog("# VM: %s\n#\n", vm_name);
        pclog("# Configuration file: %s\n#\n\n", cfg_path);
        pclog("# Userfiles path: %s\n", usr_path);

        for (rom_path_t *cur_rom_path = &rom_paths; cur_rom_path != NULL; cur_rom_path = cur_rom_path->next) {
            pclog("# ROM path: %s\n", cur_rom_path->path);
        }

        for (rom_path_t *cur_asset_path = &asset_paths; cur_asset_path != NULL; cur_asset_path = cur_asset_path->next) {
            pclog("# Asset path: %s\n", cur_asset_path->path);
        }

        /* Set before the CPU thread exists, so they apply from the first quantum;
           the frontends pick the state up from runctl when the thread starts. */
        if (start_fast_forward)
            runctl_set_mode(RUN_MODE_FAST);
        if (start_paused)
            runctl_pause(RUN_PAUSE_USER);

        /*
         * We are about to read the configuration file, which MAY
         * put data into global variables (the hard- and floppy
         * disks are an example) so we have to initialize those
         * modules before we load the config..
         */
        hdd_init();
        network_init();
        mouse_init();
        cdrom_global_init();
        rdisk_global_init();
        mo_global_init();
        tape_global_init();
        md_global_init();

        /*
           Set the ID of all the floppy drives so their configuration
           can load.
         */
        for (uint8_t i = 0; i < FDD_NUM; i++) {
            fdd_drive_t *drv = &drives[i];

            drv->id    = i;
            drv->empty = 1;
        }

        /*
           Load the configuration file; the user may choose not to, for a
           machine this build does not have, and then nothing is saved.
         */
        if (!config_load())
            return 0;

        /*
           Clear the CMOS and/or BIOS flash file, if we were started with
           the relevant parameter(s).
         */
        if (clear_cmos) {
            delete_nvr_file(0);
            clear_cmos = 0;
        }

        if (clear_flash) {
            delete_nvr_file(1);
            clear_flash = 0;
        }

        for (uint8_t i = 0; i < FDD_NUM; i++) {
            fdd_drive_t *drv = &drives[i];
            if (fn[i] != NULL) {
                if (strlen(fn[i]) <= 511)
                    strncpy(drv->image_path, fn[i], 511);
                free(fn[i]);
                fn[i] = NULL;
            }
        }

        if (win_rem_set_x || win_rem_set_y || win_rem_set_w || win_rem_set_h) {
            int old_window_remember = window_remember;
            window_remember = 1;
            vid_resize = (win_rem_set_w || win_rem_set_h);
            window_x = win_rem_set_x ? window_x_1 : (old_window_remember ? window_x : 0);
            window_y = win_rem_set_y ? window_y_1 : (old_window_remember ? window_y : 0);
            window_w = win_rem_set_w ? window_w_1 : (old_window_remember ? window_w : 640);
            window_h = win_rem_set_h ? window_h_1 : (old_window_remember ? window_h : 480);
        }
    }

    /* Load the desired language */
    if (lang_init)
        lang_id = lang_init;

    /* All good! */
    return 1;
}

void
pc_speed_changed(void)
{
    if (cpu_s != NULL) {
        if (cpu_s->cpu_type >= CPU_286)
            pit_set_clock(cpu_s->rspeed);
        else
            pit_set_clock((uint32_t) 14318184.0);
    }
}

void
pc_full_speed(void)
{
    if (!atfullspeed) {
        pc_log("Set fullspeed - %i %i\n", is386, is486);
        pc_speed_changed();
    }
    atfullspeed = 1;
}

/* Initialize modules, ran once, after pc_init. */
int
pc_init_roms(void)
{
    int     c;
    int     m;
    char    tempc[512];

    if (dump_missing) {
        c = 0;
        while (machine_get_internal_name_ex(c) != NULL) {
            m = machine_available(c);
            if (!m)
                pclog("Missing machine: %s\n", machine_getname(c));
            c++;
        }

        c = 0;
        while (video_get_internal_name(c) != NULL) {
            memset(tempc, 0, sizeof(tempc));
            device_get_name(video_card_getdevice(c), 0, tempc);
            if ((c > 1) && !(tempc[0]))
                break;
            m = video_card_available(c);
            if (!m)
                pclog("Missing video card: %s\n", tempc);
            c++;
        }

        dump_missing = 0;
    }

    pc_log("Scanning for ROM images:\n");
    c = m = 0;
    while (machine_get_internal_name_ex(m) != NULL) {
        c += machine_available(m);
        m++;
    }
    if (c == 0) {
        /* No usable ROMs found, aborting. */
        return 0;
    }
    pc_log("A total of %d ROM sets have been loaded.\n", c);

    return 1;
}

int
pc_init_modules(void)
{
    int  c;
    char temp[512];
    char tempc[512];

    /* Load the ROMs for the selected machine. */
    if (!machine_available(machine)) {
        int fallback = -1;

        snprintf(temp, sizeof(temp), plat_get_string(STRING_HW_NOT_AVAILABLE_MACHINE), machine_getname(machine));
        for (c = 0; machine_get_internal_name_ex(c) != NULL; c++) {
            if (machine_available(c)) {
                fallback = c;
                break;
            }
        }
        if (fallback == -1) {
            fatal("No available machines\n");
            exit(-1);
        }
        if (ui_msgbox_header(MBX_WARNING | MBX_QUESTION_YN,
                             plat_get_string(STRING_HW_NOT_AVAILABLE_TITLE), temp) != 1)
            return 0;
        machine = fallback;
        config_save();
    }

    /* Make sure we have a usable video card. */
    if (!video_card_available(gfxcard[0])) {
        int fallback = -1;

        memset(tempc, 0, sizeof(tempc));
        device_get_name(video_card_getdevice(gfxcard[0]), 0, tempc);
        snprintf(temp, sizeof(temp), plat_get_string(STRING_HW_NOT_AVAILABLE_VIDEO), tempc);
        for (c = 0; video_get_internal_name(c) != NULL; c++) {
            if (video_card_available(c)) {
                fallback = c;
                break;
            }
        }
        if (fallback == -1) {
            fatal("No available video cards\n");
            exit(-1);
        }
        if (ui_msgbox_header(MBX_WARNING | MBX_QUESTION_YN,
                             plat_get_string(STRING_HW_NOT_AVAILABLE_TITLE), temp) != 1)
            return 0;
        gfxcard[0] = fallback;
        config_save();
    }

    for (int i = 1; i < GFXCARD_MAX; i++) {
        if (!video_card_available(gfxcard[i])) {
            memset(tempc, 0, sizeof(tempc));
            device_get_name(video_card_getdevice(gfxcard[i]), 0, tempc);
            snprintf(temp, sizeof_w(temp), plat_get_string(STRING_HW_NOT_AVAILABLE_DEVICE), tempc);
            if (ui_msgbox_header(MBX_WARNING | MBX_QUESTION_YN,
                                 plat_get_string(STRING_HW_NOT_AVAILABLE_TITLE), temp) != 1)
                return 0;
            gfxcard[i] = VID_NONE;
        }
    }

    atfullspeed = 0;

    random_init();
#ifdef USE_AUTOMATION
    if (automation_seed_set)
        random_seed(automation_seed);
#endif

    mem_init();

#ifdef USE_DYNAREC
#    if defined(__APPLE__) && defined(__aarch64__)
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(0);
    }
#    endif
    codegen_init();
#    if defined(__APPLE__) && defined(__aarch64__)
    if (__builtin_available(macOS 11.0, *)) {
        pthread_jit_write_protect_np(1);
    }
#    endif
#endif

    keyboard_init();
    joystick_init();

    video_init();

    fdd_init();
    
    if (fdd_sounds_enabled) {
        fdd_audio_load_profiles();
        fdd_audio_init();
    }
    
    hdd_audio_load_profiles();
    hdd_audio_init();

    sound_init();

    hdc_init();

    video_reset_close();

    indicator_init();

    serial_set_next_inst(0);

    lpt_set_3bc_used(0);
    lpt_set_next_inst(0);

    for (c = 0; c <= 0x7ff; c++) {
        int64_t exp = c - 1023; /* 1023 = BIAS64 */
        exp_pow_table[c] = pow(2.0, (double) exp);
    }

    if (do_nothing) {
        do_nothing = 0;
        exit(-1);
    }

    automation_init();

    return 1;
}

void
pc_send_ca(uint16_t sc)
{
    keyboard_toggle_override();

    if (keyboard_mode >= 0x81) {
        /* Use R-Alt because PS/55 DOS and OS/2 assign L-Alt Kanji */
        keyboard_input(1, 0x1D);  /*  Ctrl key pressed */
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(1, 0x138); /* R-Alt key pressed */
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(1, sc);
        if (keyboard_get_in_reset())
            goto cleanup;
        usleep(50000);
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(0, sc);
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(0, 0x138); /* R-Alt key released */
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(0, 0x1D);  /*  Ctrl key released */
        if (keyboard_get_in_reset())
            goto cleanup;
    } else {
        keyboard_input(1, 0x1D); /* Ctrl key pressed */
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(1, 0x38); /* Alt key pressed */
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(1, sc);
        if (keyboard_get_in_reset())
            goto cleanup;
        usleep(50000);
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(0, sc);
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(0, 0x38); /* Alt key released */
        if (keyboard_get_in_reset())
            goto cleanup;
        keyboard_input(0, 0x1D); /* Ctrl key released */
        if (keyboard_get_in_reset())
            goto cleanup;
    }

cleanup:
    if (keyboard_get_in_reset())
        keyboard_all_up();
    keyboard_toggle_override();
}

/* Send the machine a Control-Alt-DEL sequence. */
void
pc_send_cad(void)
{
    pc_send_ca(0x153);
}

/* Send the machine a Control-Alt-ESC sequence. */
void
pc_send_cae(void)
{
    pc_send_ca(1);
}

/* Type an underscore on a PC-98: Shift with the RO key, as NP2kai's "Send
   underscore" does, for host keyboards that have no JIS Ro key. Host scan
   73h is the JIS Ro key, which the PC-98 keyboard translator maps to RO (33h)
   under every host layout setting. A Shift the user already holds is left
   alone. */
void
pc_send_underscore(void)
{
    const int shift_held = keyboard_recv(0x2a) || keyboard_recv(0x36);

    if (!machine_has_bus(machine, MACHINE_PC98))
        return;

    keyboard_toggle_override();

    if (!shift_held) {
        keyboard_input(1, 0x2a); /* Left Shift pressed */
        if (keyboard_get_in_reset())
            goto cleanup;
    }
    keyboard_input(1, 0x73); /* Ro pressed */
    if (keyboard_get_in_reset())
        goto cleanup;
    keyboard_input(0, 0x73); /* Ro released */
    if (keyboard_get_in_reset())
        goto cleanup;
    if (!shift_held)
        keyboard_input(0, 0x2a); /* Left Shift released */

cleanup:
    if (keyboard_get_in_reset())
        keyboard_all_up();
    keyboard_toggle_override();
}

/*
   Currently available API:

   extern void     resetx86(void);
   extern void     softresetx86(void);
   extern void     hardresetx86(void);

   extern void     biu_set_bus_cycle(int bus_cycle);
   extern void     biu_set_bus_state(int bus_state);
   extern void     biu_set_bus_next_state(int bus_next_state);
   extern void     biu_set_cycle_t1(void);
   extern void     biu_set_next_cycle(void);
   extern int      biu_get_bus_cycle(void);
   extern int      biu_get_bus_state(void);
   extern int      biu_get_bus_next_state(void);
   extern void     prefetch_queue_set_pos(int pos);
   extern void     prefetch_queue_set_ip(uint16_t ip);
   extern void     prefetch_queue_set_in(uint16_t in);
   extern void     prefetch_queue_set_suspended(int p);
   extern int      prefetch_queue_get_pos(void);
   extern uint16_t prefetch_queue_get_ip(void);
   extern uint16_t prefetch_queue_get_in(void);
   extern int      prefetch_queue_get_suspended(void);
   extern int      prefetch_queue_get_size(void);
 */
static void
pc_test_mode_entry_point(void)
{
    pclog("Test mode entry point\n=====================\n");
}

void
pc_reset_hard_close(void)
{
    ui_sb_set_ready(0);

    /* Close all the memory mappings. */
    mem_close();

    suppress_overscan = 0;

    /* Turn off timer processing to avoid potential segmentation faults. */
    timer_close();

    lpt_devices_close(0);
    serial_devices_close(0);

    nvr_save();
    nvr_close();

    mouse_close();
    
    sound_close();

    device_close_all();

    scsi_device_close_all();

    midi_out_close();

    midi_in_close();

    cdrom_close();

    rdisk_close();

    mo_close();

    tape_close();
    md_close();

    scsi_disk_close();

    sound_output_close();

    video_reset_close();

    cpu_close();

    serial_set_next_inst(0);

    lpt_set_3bc_used(0);
    lpt_set_next_inst(0);
}

/*
 * This is basically the spot where we start up the actual machine,
 * by issuing a 'hard reset' to the entire configuration. Order is
 * somewhat important here. Functions here should be named _reset
 * really, as that is what they do.
 */
void
pc_reset_hard_init(void)
{
    /* Blocks of emulated time fall as after a fresh start. */
    pc_block_reset(&pc_block);

    /*
     * First, we reset the modules that are not part of
     * the actual machine, but which support some of the
     * modules that are.
     */

    keyboard_init();

    /* Reset the IDE and SCSI presences */
    other_ide_present = other_scsi_present = 0;

    /* Mark ACPI as unavailable */
    acpi_enabled = 0;

    /* Reset the general machine support modules. */
    io_init();

    /* Turn on and (re)initialize timer processing. */
    timer_init();

    device_init();

    sound_reset();

    scsi_reset();
    scsi_device_init();

    ide_hard_reset();

    lpt_ports_reset();

    /* Initialize the actual machine and its basic modules. */
    machine_init();

    capture_card_reset();

    /* Reset some basic devices. */
    shadowbios = 0;

    /*
     * Once the machine has been initialized, all that remains
     * should be resetting all devices set up for it, to their
     * current configurations !
     *
     * For now, we will call their reset functions here, but
     * that will be a call to device_reset_all() later !
     */

    /* The PCI USB card, then the USB hub, so that both exist before any
       other USB device attaches. */
    usb_card_reset();
    usb_hub_reset();

    /* Reset and reconfigure the Sound Card layer. */
    sound_card_reset();

    /* Initialize parallel devices. */
    /* note: PLIP LPT side has to be initialized before the network side */
    lpt_standalone_init();
    lpt_devices_init();

    /* Reset the UARTs first. SLIP COM hardware needs its UART before the
       network side, while char API modem backends attach after network cards
       so their SLiRP ranges follow the ordinary network-card allocations. */
    serial_standalone_init();

    /* Reset and reconfigure the Network Card layer. */
    network_reset();

    /* Attach configured COM character devices after the network cards. */
    serial_devices_init();

    /* Reset and reconfigure the MCA memory expansion boards. */
    mcamem_reset();

    /*
     * Reset the mouse, this will attach it to any port needed.
     */
    mouse_reset();

    /* The USB keyboard goes on here, after the USB controller exists;
       keyboard_add_device() skips it. */
    if (keyboard_type == KEYBOARD_TYPE_USB)
        device_add(&keyboard_usb_device);

    /* Reset the Hard Disk Controller module. */
    hdc_reset();

    fdc_card_init();

    fdd_reset();

    /* Reset HDD audio to pick up any profile changes */
    hdd_audio_reset();

    /* Reset and reconfigure the SCSI layer. */
    scsi_card_init();
    usb_msd_hard_reset();
    usb_flash_hard_reset();

    scsi_disk_hard_reset();

    cdrom_hard_reset();

    /* Reset the CD-ROM Controller module. */
    cdrom_interface_reset();

    mo_hard_reset();

    tape_hard_reset();
    md_hard_reset();

    rdisk_hard_reset();


    /* Reset any ISA ROM cards. */
    isarom_reset();

    /* Reset any ISA RTC cards. */
    isartc_reset();

    if (weitek_fitted())
        device_add(&weitek_3167_device);
    else if (weitek_4167_fitted())
        device_add(&weitek_4167_device);

    /* The PC Card controller and its cards, if fitted. */
    pcmcia_reset();

    /* Initialize the Voodoo cards here inorder to minimize
       the chances of the SCSI controller ending up on the bridge. */
    video_voodoo_init();

#if defined(USE_VFIO) && defined(__linux__)
    /* Initialize VFIO */
    vfio_init();
#endif

    /* installs first game port if no device provides one, must be late */
    if (joystick_type[0])
        gameport_update_joystick_type(0);

    ui_sb_update_panes();

    if (config_changed) {
        config_save();

        config_changed = 0;
    } else
        ui_sb_set_ready(1);

    /* Needs the status bar... */
    if (bugger_enabled)
        device_add(&bugger_device);
    if (postcard_enabled)
        device_add(&postcard_device);
    if (unittester_enabled)
        device_add(&unittester_device);
    if (softpower_enabled && (machines[machine].init != machine_ibm5140_init))
        device_add(&softpower_device);

    if (novell_keycard_enabled)
        device_add(&novell_keycard_device);

    if (IS_ARCH(machine, MACHINE_BUS_PCI) ||
        IS_ARCH(machine, MACHINE_BUS_AGP) ||
        machine_has_flags(machine, MACHINE_PCI_INTERNAL) ||
        machine_has_flags(machine, MACHINE_AGP_INTERNAL)) {
        pci_register_cards();
        /* The AGP slot shares the bus RST# signal. */
        device_reset_all(DEVICE_PCI | DEVICE_AGP);
    }

    /* Mark IDE shadow drives (slaves with a present master) as such in case
       the IDE controllers present are not some form of PCI. */
    ide_drives_set_shadow();

    /* Every IDE board is up by now: check them against what the settings
       show for each. */
    ide_plan_check();
    scsi_plan_check();

    /* Make sure to disable any sound timers with no handlers. */
    sound_recalc_timers();

    /* Reset the CPU module. */
    resetx86();
    dma_reset();
    pci_pic_reset();
    cpu_cache_int_enabled = cpu_cache_ext_enabled = 0;

    atfullspeed = 0;
    pc_full_speed();

    cycles = 0;
#ifdef FPU_CYCLES
    fpu_cycles = 0;
#endif
#ifdef USE_DYNAREC
    cycles_main = 0;
#endif

    if (test_mode)
        pc_test_mode_entry_point();

    ui_hard_reset_completed();
}

void
pc_reset_hard(void)
{
    hard_reset_pending = 1;
}

void
pc_close(UNUSED(thread_t *ptr))
{
    /* Wait a while so things can shut down. */
    plat_delay_ms(200);

    /* Claim the video blitter. */
    startblit();

    /* Terminate the UI thread. */
    is_quit = 1;

    nvr_save();

    plat_mouse_capture(0);

    /* Close all the memory mappings. */
    mem_close();

    /* Turn off timer processing to avoid potential segmentation faults. */
    timer_close();

    lpt_devices_close(0);
    serial_devices_close(0);

    for (uint8_t i = 0; i < FDD_NUM; i++)
        fdd_close(&drives[i]);

#ifdef ENABLE_808X_LOG
    if (dump_on_exit)
        dumpregs(0);
#endif

    video_input_shutdown();
    tv_station_close();
    fm_radio_close();

    sound_close();

    device_close_all();

    video_close();

    scsi_device_close_all();

    midi_out_close();

    midi_in_close();

    network_close();

    sound_cd_thread_end();

    cdrom_close();

    rdisk_close();

    mo_close();

    tape_close();
    md_close();

    scsi_disk_close();

    gdbstub_close();

    automation_close();
}

void
pc_run(void)
{
    /* Trigger a hard reset if one is pending. */
    if (hard_reset_pending) {
        hard_reset_pending = 0;
        ibm5140_power_hard_off();
        debugger_reset_begin();
        pc_reset_hard_close();
        pc_reset_hard_init();
        debugger_reset_end();
    }

    /* USB devices the user plugged in or unplugged since the last block. It
       runs here, between blocks and outside the blit lock, because a device
       that finds no free port is named in a message box. */
    usb_hotplug_process();

    cpu_turbo_button_process();

    /* Update the guest-CPU independent timer for devices with independent clock speed */
    rivatimer_update_all();

    /* Run a block of code: a millisecond (or ten) of the CPU's cycles, the
       remainder carried over (pc_block.h). */
    startblit();
    /* In an ACPI sleeping state the CPU stays stopped and only the timers
       run, until a wake event. */
    if (acpi_sleeping && !debugger_stopped())
        acpi_sleep_run(pc_block_cycles(&pc_block, cpu_s->rspeed, force_10ms ? 100 : 1000));
    else
        debugger_cpu_exec(pc_block_cycles(&pc_block, cpu_s->rspeed, force_10ms ? 100 : 1000));
    runctl_thread_quantum_done(force_10ms ? 10000 : 1000);
    /* Start or stop the emulated keyboard's repeat for keys the UI thread
       pressed or released during the block. */
    keyboard_repeat_poll();
#ifdef USE_GDBSTUB /* avoid a KBC FIFO overflow when CPU emulation is stalled */
    if (gdbstub_step == GDBSTUB_EXEC) {
#endif
        /* Likewise while the memory viewer holds the processor. */
        if (!mouse_timed && !debugger_stopped())
            mouse_process();
#ifdef USE_GDBSTUB /* avoid a KBC FIFO overflow when CPU emulation is stalled */
    }
#endif
    joystick_process(0); // Gameport 0
    endblit();

    /* Done with this frame, update statistics. */
    if (++framecountx >= (force_10ms ? 100 : 1000)) {
        framecountx = 0;
        frames      = 0;
    }
}

/* Handler for the speed timer (every RUNCTL_SPEED_TICK_MS): sample the emulation speed. */
void
pc_speed_tick(void)
{
    runctl_speed_update();
}

void
set_screen_size_monitor(int x, int y, monitor_t *monitor)
{
    int    temp_overscan_x = monitor->mon_overscan_x;
    int    temp_overscan_y = monitor->mon_overscan_y;
    int    is_svga         = (video_get_type_monitor(monitor) == VIDEO_FLAG_TYPE_SPECIAL) ||
                             (video_get_type_monitor(monitor) == VIDEO_FLAG_TYPE_8514);
    double dx;
    double dy;
    double dtx;
    double dty;

    /* Make sure we keep usable values. */
#if 0
    pc_log("SetScreenSize(%d, %d) resize=%d\n", x, y, vid_resize);
#endif
    if (x < 320)
        x = 320;
    if (y < 200)
        y = 200;
    if (x > 2048)
        x = 2048;
    if (y > 2048)
        y = 2048;

    /* Save the new values as "real" (unscaled) resolution. */
    monitor->mon_unscaled_size_x = x;
    monitor->mon_efscrnsz_y      = y;

    if (suppress_overscan)
        temp_overscan_x = temp_overscan_y = 0;

    if (force_43) {
        dx  = (double) x;
        dtx = (double) temp_overscan_x;

        dty = (double) temp_overscan_y;

        /* Account for possible overscan. */
        if (!is_svga && (temp_overscan_y == 16)) {
            /* CGA */
            dy = (((dx - dtx) / 4.0) * 3.0) + dty;
        } else if (!is_svga && (temp_overscan_y < 16)) {
            /* MDA/Hercules */
            dy = (dx / 4.0) * 3.0;
        } else {
            if (enable_overscan)
                /* EGA/(S)VGA with overscan */
                dy = (((dx - dtx) / 4.0) * 3.0) + dty;
            else
                /* EGA/(S)VGA without overscan */
                dy = (dx / 4.0) * 3.0;
        }
        monitor->mon_unscaled_size_y = (int) dy;
    } else if (force_device_aspect && monitor->mon_device_aspect_x > 0 &&
               monitor->mon_device_aspect_y > 0) {
        monitor->mon_unscaled_size_y =
            x * monitor->mon_device_aspect_y /
            monitor->mon_device_aspect_x;
    } else
        monitor->mon_unscaled_size_y = monitor->mon_efscrnsz_y;

    switch (scale) {
        case 0: /* 50% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x >> 1);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y >> 1);
            break;

        case 1: /* 100% */
            monitor->mon_scrnsz_x = monitor->mon_unscaled_size_x;
            monitor->mon_scrnsz_y = monitor->mon_unscaled_size_y;
            break;

        case 2: /* 150% */
            monitor->mon_scrnsz_x = ((monitor->mon_unscaled_size_x * 3) >> 1);
            monitor->mon_scrnsz_y = ((monitor->mon_unscaled_size_y * 3) >> 1);
            break;

        case 3: /* 200% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x << 1);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y << 1);
            break;

        case 4: /* 300% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x * 3);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y * 3);
            break;

        case 5: /* 400% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x << 2);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y << 2);
            break;

        case 6: /* 500% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x * 5);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y * 5);
            break;

        case 7: /* 600% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x * 6);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y * 6);
            break;

        case 8: /* 700% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x * 7);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y * 7);
            break;

        case 9: /* 800% */
            monitor->mon_scrnsz_x = (monitor->mon_unscaled_size_x << 3);
            monitor->mon_scrnsz_y = (monitor->mon_unscaled_size_y << 3);
            break;

        default:
            break;
    }

    plat_resize_request(monitor->mon_scrnsz_x, monitor->mon_scrnsz_y, monitor);
}

static void
resize_monitor(monitor_t *monitor, void *priv)
{
    const int natural = *(const int *) priv;
    set_screen_size_monitor(monitor->mon_unscaled_size_x,
                            natural ? monitor->mon_unscaled_size_y : monitor->mon_efscrnsz_y,
                            monitor);
}

void
reset_screen_size(void)
{
    int natural = 0;
    video_monitor_for_each(resize_monitor, &natural);
}

void
set_screen_size_natural(void)
{
    int natural = 1;
    video_monitor_for_each(resize_monitor, &natural);
}

// Helper to find an accelerator key and return it's index in acc_keys
int FindAccelerator(const char *name) {
    for (int x = 0; x < NUM_ACCELS; x++) {
        if (!strcmp(acc_keys[x].name, name))
            return x;
    }

    // No key was found
    return -1;
}
