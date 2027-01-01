/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The Media menu of the SDL frontend: the removable drives and
 *          what goes into them, and the recent images of each.
 *
 * Authors: David Hrdlička, <hrdlickadavid@outlook.com>
 *
 *          Copyright 2026 David Hrdlička.
 */
#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "sdl_compat.h"
#include "imgui.h"

/* SDL header redefines HAVE_STDARG_H. */
#undef HAVE_STDARG_H
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/config.h>
#include <86box/timer.h>
#include <86box/device.h>
#include <86box/scsi_device.h>
#include <86box/cdrom.h>
#include <86box/mem.h>
#include <86box/fat_image.h>
#include <86box/fdd.h>
#include <86box/indicator.h>
#include <86box/mo.h>
#include <86box/network.h>
#include <86box/path.h>
#include <86box/pcmcia.h>
#include <86box/plat.h>
#include <86box/rdisk.h>
#include <86box/scsi_tape.h>
#include <86box/ui.h>
#include <86box/usb.h>

#include "osd_explorer.hpp"
#include "osd_media.hpp"
#include "sdl_cmd.h"
#include "sdl_sbar.h"
#include "sdl_ui.h"
#include "sdl_ui_media.h"
#include "sdl_ui_menu.h"
#include "sdl_ui_modal.h"

/* What was in each drive as of the last update, as media_mount() takes it. */
static std::string       media_sources[MEDIA_KIND_MAX][MEDIA_MAX_DRIVES];
static std::atomic<bool> media_update_pending { false };

static std::string
media_source(media_kind_t kind, int id)
{
    char path[MAX_IMAGE_PATH_LEN];

    return media_get_source(kind, id, path, sizeof(path));
}

void
sdl_ui_media_init(void)
{
    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto kind = (media_kind_t) k;
        (void) media_take_changed(kind);
        for (int id = 0; id < media_drive_count(kind); id++)
            media_sources[k][id] = media_source(kind, id);
    }
}

void
sdl_ui_media_changed(void)
{
    media_update_pending = true;
    sdl_ui_request_redraw();
}

/* Put an image that left the drive first, without the one that is in it now
   and without those that are gone. */
static void
media_add_history(media_kind_t kind, int id, const std::string &old_source, const std::string &new_source)
{
    char **history = osd_media_history(kind, id);
    if (history == nullptr)
        return;

    std::vector<std::string> paths;
    const auto               add = [&paths, &new_source](const std::string &path) {
        if (!path.empty() && (path != new_source) && (std::find(paths.begin(), paths.end(), path) == paths.end())
            && osd_media_exists(path.c_str()))
            paths.push_back(path);
    };

    add(old_source);
    for (int i = 0; i < MAX_PREV_IMAGES; i++) {
        if (history[i] != nullptr)
            add(history[i]);
    }
    paths.resize(MAX_PREV_IMAGES);

    for (int i = 0; i < MAX_PREV_IMAGES; i++) {
        /* Without a configuration file nothing has allocated them. */
        if (history[i] == nullptr)
            history[i] = (char *) std::calloc((MAX_IMAGE_PATH_LEN + 1) << 1, sizeof(char));
        if (history[i] != nullptr)
            std::snprintf(history[i], MAX_IMAGE_PATH_LEN, "%s", paths[i].c_str());
    }
}

void
sdl_ui_media_update(void)
{
    bool changed = false;

    if (!media_update_pending.exchange(false))
        return;

    for (int k = 0; k < MEDIA_KIND_MAX; k++) {
        const auto            kind    = (media_kind_t) k;
        const media_changes_t changes = media_take_changed(kind);

        for (int id = 0; id < media_drive_count(kind); id++) {
            if (!media_was_changed(&changes, id))
                continue;

            const std::string source = media_source(kind, id);
            if (source == media_sources[k][id])
                continue;
            /* The guest changes the disc of a changer by itself. */
            if ((kind != MEDIA_CDROM) || !cdrom_is_nec_changer(&cdrom[id]))
                media_add_history(kind, id, media_sources[k][id], source);
            media_sources[k][id] = source;
            changed              = true;
        }
    }

    if (changed)
        config_save();
}

static const char *
media_folder_error(int result, media_kind_t kind)
{
    switch (result) {
        case FAT_IMAGE_UNSUPPORTED:
            return "The selected drive does not support folder mounting.";
        case FAT_IMAGE_FULL:
            return (kind == MEDIA_FLOPPY)
                ? "The contents exceed the capacity of the configured floppy drive."
                : "The contents don't fit on any medium the drive takes, or a file is 4 GB or larger.";
        case FAT_IMAGE_ROOT_FULL:
            return "There are too many files in the top folder for the root directory of the medium.";
        case FAT_IMAGE_WRITE_ERROR:
            return "The temporary image could not be written.";
        case FAT_IMAGE_NO_MEMORY:
            return "There is not enough memory to build the image.";
        default:
            return "The folder or archive could not be read.";
    }
}

static void
media_report(media_result_t result, const media_status_t &status, media_kind_t kind, const std::string &path)
{
    switch (result) {
        case MEDIA_OK:
            if (status.left_out) {
                std::string reasons;
                const auto  add = [&reasons](const char *reason) {
                    reasons += (reasons.empty() ? "" : "\n\n") + std::string(reason);
                };

                if (status.left_out & FAT_IMAGE_LEFT_OUT_SPACE)
                    add(media_folder_error(FAT_IMAGE_FULL, kind));
                if (status.left_out & FAT_IMAGE_LEFT_OUT_ROOT)
                    add(media_folder_error(FAT_IMAGE_ROOT_FULL, kind));
                if (status.left_out & FAT_IMAGE_LEFT_OUT_READ)
                    add("Unable to read file");
                sdl_cmd_show_message(MBX_WARNING, "Warning", reasons.c_str());
            }
            break;

        case MEDIA_ERR_PLAYLIST:
            sdl_cmd_show_message(MBX_ERROR, "Unable to read file", "The playlist could not be read, or it lists no images.");
            break;

        case MEDIA_ERR_FOLDER:
            sdl_cmd_show_message(MBX_ERROR, "Unable to mount folder or archive", media_folder_error(status.fat_result, kind));
            break;

        case MEDIA_ERR_LOAD:
            sdl_cmd_show_message(MBX_ERROR, "Unable to open file",
                             ("The image could not be opened:\n" + path).c_str());
            break;

        default:
            /* The drive or the next image went away while the menu was open. */
            break;
    }
}

static void
media_mount_path(media_kind_t kind, int id, const std::string &path, bool wp)
{
    media_status_t       status = {};
    const media_result_t result = media_mount(kind, id, path.c_str(), wp, &status);

    media_report(result, status, kind, path);
}

static void
media_pick(media_kind_t kind, int id, bool folder, bool wp)
{
    std::string       initial_path = osd_media_initial_path(kind, id, folder);
    OsdExplorerConfig config;
    std::string       path;

    /* Folders are likely to be next to the images. */
    if (folder && initial_path.empty())
        initial_path = osd_media_initial_path(kind, id, false);

    config.title        = folder ? "Mount folder" : (wp ? "Existing image (Write-protected)" : "Existing image");
    config.accept_label = "Mount";
    config.mode         = folder ? OsdExplorerMode::Directory : OsdExplorerMode::File;
    config.archives     = !folder && osd_media_takes_archives(kind);
    config.initial_path = initial_path.empty() ? usr_path : initial_path.c_str();
    if (!folder)
        config.extension_globs = osd_media_extensions(kind);

    if (!sdl_ui_modal_pick_path(config, &path))
        return;
    if (!osd_media_path_fits(path)) {
        sdl_cmd_show_message(MBX_ERROR, "Unable to open file", "The path is too long.");
        return;
    }

    osd_media_set_last_picked(kind, folder, path.c_str());
    media_mount_path(kind, id, path, wp);
}

/* ImGui ends a label at the first "##". */
static std::string
media_label(std::string text, const char *id)
{
    for (size_t at = 0; (at = text.find("##", at)) != std::string::npos; at += 2)
        text.insert(at + 1, " ");

    return text + "###" + id;
}

/* A path as short as it can be told from others: just the name of the file. */
static std::string
media_file_name(const std::string &path)
{
    std::string file = osd_media_strip_prefix(path.c_str());

    while ((file.size() > 1) && ((file.back() == '/') || (file.back() == '\\')))
        file.pop_back();

    const std::string name = path_get_filename(&file[0]);
    return name.empty() ? file : name;
}

static const char *
media_bus_name(media_kind_t kind, int id)
{
    /* The numbers are the same for all of them. */
    int bus = 0;

    switch (kind) {
        case MEDIA_CDROM:
            bus = cdrom[id].bus_type;
            break;
        case MEDIA_RDISK:
            bus = rdisk_drives[id].bus_type;
            break;
        case MEDIA_MO:
            bus = mo_drives[id].bus_type;
            break;
        case MEDIA_TAPE:
            bus = tape_drives[id].bus_type;
            break;
        default:
            return "SCSI";
    }

    switch (bus) {
        case CDROM_BUS_MKE:
            return "Panasonic/MKE";
        case CDROM_BUS_MITSUMI:
            return "Mitsumi";
        case CDROM_BUS_LPT:
            return "LPT";
        case RDISK_BUS_IDE:
            return "IDE";
        case CDROM_BUS_ATAPI:
            return "ATAPI";
        case CDROM_BUS_SCSI:
            return "SCSI";
        case CDROM_BUS_USB:
            return "USB";
        case TAPE_BUS_FDC:
            return "FDC";
        case CDROM_BUS_HITACHI:
            return "Hitachi";
        case CDROM_BUS_PHILIPS:
            return "Philips/LMS";
        case CDROM_BUS_CM100:
            return "Philips CM-100/CM-153";
        case CDROM_BUS_SONY:
            return "Sony";
        default:
            return "Unknown Bus";
    }
}

static std::string
media_drive_name(media_kind_t kind, int id)
{
    const std::string number = std::to_string(id + 1);

    switch (kind) {
        case MEDIA_CASSETTE:
            return "Cassette";
        case MEDIA_CARTRIDGE:
            return "Cartridge " + number;
        case MEDIA_FLOPPY:
            return "Floppy " + number + " (" + fdd_getname(fdd_get_type(&drives[id])) + ")";
        case MEDIA_CDROM:
            return "CD-ROM " + number + " (" + media_bus_name(kind, id) + ")";
        case MEDIA_RDISK:
            return "Removable disk " + number + " (" + media_bus_name(kind, id) + ")";
        case MEDIA_MO:
            return "MO " + number + " (" + media_bus_name(kind, id) + ")";
        case MEDIA_TAPE:
            return "Tape " + number + " (" + media_bus_name(kind, id) + ")";
        case MEDIA_MD:
            return "MD DATA " + number + " (" + media_bus_name(kind, id) + ")";
        default:
            return number;
    }
}

static void
media_draw_step(media_kind_t kind, int id, int dir)
{
    const char *unit = (kind == MEDIA_CDROM) ? "disc" : "disk";
    char        path[MAX_IMAGE_PATH_LEN];
    std::string text = std::string((dir > 0) ? "Next " : "Previous ") + unit;
    const bool  found = media_get_adjacent(kind, id, dir, path, sizeof(path)) != 0;

    if (found)
        text += " (" + media_file_name(path) + ")";
    if (ImGui::MenuItem(media_label(text, (dir > 0) ? "next" : "previous").c_str(), nullptr, false, found)) {
        const std::string image = path;
        sdl_ui_menu_defer([kind, id, dir, image] {
            media_status_t       status = {};
            const media_result_t result = media_step(kind, id, dir, &status);

            media_report(result, status, kind, image);
        });
    }
}

static void
media_draw_history(media_kind_t kind, int id)
{
    char **history = osd_media_history(kind, id);
    bool   first   = true;

    for (int i = 0; (history != nullptr) && (i < MAX_PREV_IMAGES); i++) {
        if ((history[i] == nullptr) || (history[i][0] == '\0'))
            continue;

        if (first)
            ImGui::Separator();
        first = false;

        const std::string path = history[i];
        std::string       text = media_file_name(path);
        if (path.compare(0, 5, "wp://") == 0)
            text += " (Write-protected)";
        if (ImGui::MenuItem(media_label(text, ("recent" + std::to_string(i)).c_str()).c_str()))
            sdl_ui_menu_defer([kind, id, path] { media_mount_path(kind, id, path, false); });
        ImGui::SetItemTooltip("%s", path.c_str());
    }
}

static void
media_draw_drive(media_kind_t kind, int id)
{
    char       path[MAX_IMAGE_PATH_LEN];
    const bool empty = media_is_empty(kind, id) || (media_get_path(kind, id, path, sizeof(path))[0] == '\0');

    ImGui::PushID((int) kind * MEDIA_MAX_DRIVES + id);
    if (ImGui::BeginMenu(media_label(media_drive_name(kind, id) + ": " + (empty ? "(empty)" : media_file_name(path)),
                                     "drive").c_str())) {
        const bool has_wp    = (kind != MEDIA_CDROM) && (kind != MEDIA_CARTRIDGE);
        const bool has_steps = (kind == MEDIA_CDROM) || (kind == MEDIA_FLOPPY);

        /* It reads the directory, so not in every frame. */
        if (has_steps && ImGui::IsWindowAppearing())
            media_refresh_series(kind, id);

        if (ImGui::MenuItem(has_wp ? "Existing image..." : "Image..."))
            sdl_ui_menu_defer([kind, id] { media_pick(kind, id, false, false); });
        if (has_wp && ImGui::MenuItem("Existing image (Write-protected)..."))
            sdl_ui_menu_defer([kind, id] { media_pick(kind, id, false, true); });
        if (osd_media_takes_folders(kind) && ImGui::MenuItem("Mount folder..."))
            sdl_ui_menu_defer([kind, id] { media_pick(kind, id, true, false); });

        media_draw_history(kind, id);

        ImGui::Separator();
        if (has_steps) {
            media_draw_step(kind, id, 1);
            media_draw_step(kind, id, -1);
        }
        if (ImGui::MenuItem(media_label(empty ? "Eject" : ("Eject " + media_file_name(path)), "eject").c_str(), nullptr,
                            false, !empty))
            sdl_ui_menu_defer([kind, id] { (void) media_eject(kind, id); });
        ImGui::EndMenu();
    }
    ImGui::PopID();
}

static const char *
media_net_type_name(int type)
{
    switch (type) {
        case NET_TYPE_SLIRP:
            return "SLiRP";
        case NET_TYPE_PCAP:
            return "PCAP";
        case NET_TYPE_VDE:
            return "VDE";
        case NET_TYPE_TAP:
            return "TAP";
        case NET_TYPE_NLSWITCH:
            return "Local Switch";
        case NET_TYPE_NRSWITCH:
            return "Remote Switch";
        default:
            return "Null Driver";
    }
}

static void
media_draw_network(int i)
{
    std::string title;

    /* After the network cards come the PC Card sockets. */
    if (i >= NET_CARD_MAX) {
        const int socket = i - NET_CARD_MAX;

        title = std::string("PC Card ") + (char) ('A' + socket) + " (" + media_net_type_name(net_cards_conf[i].net_type) + ") "
            + pcmcia_card_get_name(pcmcia_card_type[socket]);
    } else {
        const device_t *dev = network_card_getdevice(net_cards_conf[i].device_num);

        title = "NIC " + std::to_string(i + 1) + " (" + media_net_type_name(net_cards_conf[i].net_type) + ") "
            + ((dev != nullptr) ? dev->name : "");
    }

    if (ImGui::BeginMenu(media_label(title, ("net" + std::to_string(i)).c_str()).c_str())) {
        if (ImGui::MenuItem("Connected", nullptr, network_is_connected(i) != 0)) {
            sdl_ui_menu_defer([i] {
                const int connect = !network_is_connected(i);

                network_connect(i, connect);
                ui_sb_update_icon_state(SB_NETWORK | i, !connect);
                config_save();
            });
        }
        ImGui::EndMenu();
    }
}

static void
media_draw_usb(int slot, const device_t *dev)
{
    const char *own  = usb_slot_name(slot);
    std::string name = (own != nullptr) ? own : dev->name;

    if (usb_slot_is_hub(slot))
        name += " " + std::to_string(slot + 1);

    if (ImGui::BeginMenu(media_label(name, ("usb" + std::to_string(slot)).c_str()).c_str())) {
        if (ImGui::MenuItem("Connected", nullptr, usb_slot_requested(slot) != 0)) {
            sdl_ui_menu_defer([slot] {
                usb_slot_want(slot, !usb_slot_requested(slot));
                config_save();
            });
        }
        ImGui::EndMenu();
    }
}

void
sdl_ui_media_draw_menu(void)
{
    bool any = false;

    /* The status bar knows which ones the machine can reach. */
    for (int i = 0; i < sdl_sbar_count(); i++) {
        int kind;
        int index;

        sdl_sbar_get_device(i, &kind, &index);
        if (kind < (int) MEDIA_KIND_MAX)
            media_draw_drive((media_kind_t) kind, index);
        else if (kind == IND_NETWORK)
            media_draw_network(index);
        else
            continue;
        any = true;
    }

    bool first_usb = any;
    for (int slot = 0; slot < USB_SLOTS; slot++) {
        const device_t *dev = usb_slot_device(slot);

        if (dev == nullptr)
            continue;
        if (first_usb)
            ImGui::Separator();
        first_usb = false;
        any       = true;
        media_draw_usb(slot, dev);
    }

    if (!any)
        ImGui::MenuItem("(empty)", nullptr, false, false);
}
