/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          A socket with a DiskOnChip as the settings have it.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#define HAVE_STDARG_H
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/path.h>
#include <86box/plat.h>
#include <86box/diskonchip.h>
#include <86box/diskonchip_image.h>
#include <86box/diskonchip_socket.h>

/* The kinds of DiskOnChip, as DOC_ASIC_x. */
static const char *const doc_socket_kinds[] = {
    "DiskOnChip 2000 of the older kind",
    "DiskOnChip Millennium",
    "DiskOnChip 2000 of the later kind"
};

/* The warnings that there have been, each with the file name of its socket. */
static struct doc_warning_t {
    struct doc_warning_t *next;
    char                  socket[64];
    char                  text[];
} *doc_socket_warnings = NULL;

static void
doc_socket_add_warning(const char *chip, const char *socket, const char *fmt, va_list ap)
{
    struct doc_warning_t *entry;
    char                  text[4096];

    vsnprintf(text, sizeof(text), fmt, ap);

    for (entry = doc_socket_warnings; entry != NULL; entry = entry->next) {
        if (!strcmp(entry->socket, socket) && !strcmp(entry->text, text)) {
            pclog("%s: %s\n", chip, text);
            return;
        }
    }

    entry = (struct doc_warning_t *) malloc(sizeof(struct doc_warning_t) + strlen(text) + 1);
    if (entry != NULL) {
        snprintf(entry->socket, sizeof(entry->socket), "%s", socket);
        strcpy(entry->text, text);
        entry->next         = doc_socket_warnings;
        doc_socket_warnings = entry;
    }

    warning("%s: %s\n", chip, text);
}

void
doc_socket_warning(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    doc_socket_add_warning("DiskOnChip", "", fmt, ap);
    va_end(ap);
}

/* The same for a fault that ends when the socket works. It has the socket's name, as
   more than one can have it. */
static void
doc_socket_fault(const char *socket, const char *fmt, ...)
{
    char    chip[96];
    va_list ap;

    snprintf(chip, sizeof(chip), "DiskOnChip (%s)", socket);
    va_start(ap, fmt);
    doc_socket_add_warning(chip, socket, fmt, ap);
    va_end(ap);
}

void
doc_socket_other_fault(const char *chip, const char *socket, const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    doc_socket_add_warning(chip, socket, fmt, ap);
    va_end(ap);
}

/* The socket works, so there is a warning again if it no longer does. */
void
doc_socket_forget_faults(const char *socket)
{
    struct doc_warning_t **link = &doc_socket_warnings;

    while (*link != NULL) {
        struct doc_warning_t *entry = *link;

        if (!strcmp(entry->socket, socket)) {
            *link = entry->next;
            free(entry);
        } else
            link = &entry->next;
    }
}

int
doc_socket_chip_is_doc(const char *chip)
{
    return doc_get_model(atoi(chip)) != NULL;
}

int
doc_socket_firmware_fits(const char *chip, const char *firmware)
{
    const doc_model_t         *model = doc_get_model(atoi(chip));
    const doc_firmware_info_t *info  = doc_get_firmware(firmware);

    return (model != NULL) && ((info == NULL) || doc_takes_version(model, info->version));
}

/* Not in the nvr directory, whose files are not expected to be disks. */
int
doc_socket_path(char *path, size_t size, const char *image)
{
    return path_join(path, size, path_abs((char *) image) ? "" : usr_path, image);
}

int
doc_socket_file_usable(const char *path)
{
    char  dir[2048];
    FILE *fp = plat_fopen(path, "rb+");

    if (fp != NULL) {
        fclose(fp);
        return 1;
    }
    if (errno != ENOENT)
        return 0;
    path_get_dirname(dir, path);

    return plat_dir_check(dir);
}

int
doc_socket_image_fits(const char *chip, const char *image)
{
    const doc_model_t *model = doc_get_model(atoi(chip));
    doc_image_info_t   info;
    char               path[2048];
    int                result;

    if (model == NULL)
        return 0;
    if (image[0] == '\0')
        return 1;
    if (!doc_socket_path(path, sizeof(path), image) || !doc_socket_file_usable(path))
        return 0;

    result = doc_image_probe(path, &info);
    if (result == DOC_IMAGE_ERR_OPEN)
        return 1;
    for (int i = 0; (result == DOC_IMAGE_OK) && (i < info.num_models); i++) {
        if (info.models[i] == model)
            return 1;
    }

    return 0;
}

/* Makes the image of a new chip, with the firmware from the settings. If that is
   not there, there is no chip: an erased one would stay erased when it is. */
static int
doc_socket_create(const device_t *info, const doc_model_t *model, const char *suffix, const char *file, const char *path)
{
    doc_image_create_params_t params = { .path = path, .model = model };
    const char               *firmware_name;
    const char               *firmware = NULL;
    char                      name[64];
    int                       result = DOC_IMAGE_ERR_NO_FIRMWARE;

    /* "None" is an empty name. There is no file for a firmware that is not known:
       device_get_bios_file() has the default one for that, and the chip would keep
       it. */
    snprintf(name, sizeof(name), DOC_SOCKET_FIRMWARE_NAME "%s", suffix);
    firmware_name = device_get_config_bios(name);
    if (!strcmp(firmware_name, "none") || (doc_get_firmware(firmware_name) != NULL))
        firmware = device_get_bios_file(info, firmware_name, 0);
    if (firmware != NULL) {
        params.firmware = (firmware[0] != '\0') ? firmware : NULL;
        result          = doc_image_create(&params);
    } else
        firmware = firmware_name;

    switch (result) {
        case DOC_IMAGE_OK:
            return 1;
        case DOC_IMAGE_ERR_NO_FIRMWARE:
            doc_socket_fault(file, "a new chip needs its firmware, %s. The socket is left empty.", firmware);
            break;
        case DOC_IMAGE_ERR_BAD_FIRMWARE:
            doc_socket_fault(file, "%s is not a firmware for a new chip. The socket is left empty.", firmware);
            break;
        case DOC_IMAGE_ERR_OLD_FIRMWARE:
            doc_socket_fault(file, "the firmware %s is too old for a %s. The socket is left empty.", firmware, model->name);
            break;
        default:
            doc_socket_fault(file, "%s cannot be made: %s. The socket is left empty.", path, strerror(errno));
            break;
    }

    return 0;
}

doc_t *
doc_socket_open(const device_t *info, int num, const char *suffix, const char *file)
{
    const doc_model_t *model;
    const char        *image;
    doc_image_info_t   found;
    doc_t             *doc;
    char               name[64];
    char               path[2048];

    if (num == 0)
        return NULL;

    /* From a version that has more of them, perhaps. */
    model = doc_get_model(num);
    if (model == NULL) {
        doc_socket_fault(file, "model %i is not known. The socket is left empty.", num);
        return NULL;
    }

    /* The settings do not offer these. */
    if (model->package != DOC_PACKAGE_DIP) {
        doc_socket_fault(file, "a %s does not fit in a socket. The socket is left empty.", model->name);
        return NULL;
    }

    snprintf(name, sizeof(name), DOC_SOCKET_IMAGE_NAME "%s", suffix);
    image = device_get_config_string(name);
    if (image[0] == '\0') {
        snprintf(name, sizeof(name), "%s_%s.img", file, model->internal_name);
        image = name;
    }
    if (!doc_socket_path(path, sizeof(path), image)) {
        doc_socket_fault(file, "the path of the image %s is too long. The socket is left empty.", image);
        return NULL;
    }

    if (!doc_has_boot_code(model)) {
        doc_socket_fault(file, "a %s needs its boot code, %s. The socket is left empty.", model->name, DOC_BOOT_ROM_FILE);
        return NULL;
    }

    if ((doc_image_probe(path, &found) == DOC_IMAGE_ERR_OPEN) && !doc_socket_create(info, model, suffix, file, path))
        return NULL;

    doc = doc_open(model, path);
    if (doc == NULL)
        doc_socket_fault(file, "%s cannot be used: %s. The socket is left empty.", path,
                         (errno == EBUSY) ? "another chip has it" : ((errno == EINVAL) ? "it has a wrong size" : strerror(errno)));
    else if ((found.asic >= 0) && (found.asic != model->asic))
        doc_socket_fault(file, "the firmware in %s is for a %s, and the socket has a %s. It will not start.", path,
                         doc_socket_kinds[found.asic], model->name);
    else
        doc_socket_forget_faults(file);

    return doc;
}

static uint8_t
doc_socket_read(uint32_t addr, void *priv)
{
    return doc_read((doc_t *) priv, addr);
}

/* Reads have effects, so their order matters. */
static uint16_t
doc_socket_readw(uint32_t addr, void *priv)
{
    uint16_t ret = doc_read((doc_t *) priv, addr);

    ret |= doc_read((doc_t *) priv, addr + 1) << 8;

    return ret;
}

static uint32_t
doc_socket_readl(uint32_t addr, void *priv)
{
    uint32_t ret = doc_socket_readw(addr, priv);

    ret |= (uint32_t) doc_socket_readw(addr + 2, priv) << 16;

    return ret;
}

static void
doc_socket_write(uint32_t addr, uint8_t val, void *priv)
{
    doc_write((doc_t *) priv, addr, val);
}

void
doc_socket_map(doc_t *doc, mem_mapping_t *mapping, uint32_t base, uint32_t size, uint32_t flags)
{
    mem_mapping_add(mapping, base, size,
                    doc_socket_read, doc_socket_readw, doc_socket_readl,
                    doc_socket_write, NULL, NULL,
                    NULL, MEM_MAPPING_EXTERNAL | MEM_MAPPING_ROM_WS | flags, doc);
}
