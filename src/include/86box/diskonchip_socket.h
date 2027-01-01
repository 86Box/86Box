/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          The settings of a socket for a DiskOnChip, for the cards and
 *          boards that have one.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#ifndef EMU_DISKONCHIP_SOCKET_H
#define EMU_DISKONCHIP_SOCKET_H

/* The firmware of a new chip as choices in the settings. From then on it is in the
   image, together with the disk. The settings only have those whose files are
   there, and none at all last. */
#define DOC_SOCKET_FIRMWARE_ROW(title, id, bytes, file, version, cpu, phoenix) \
    {                                                                          \
        .name          = title,                                                \
        .internal_name = id,                                                   \
        .bios_type     = BIOS_NORMAL,                                          \
        .files_no      = 1,                                                    \
        .local         = 0,                                                    \
        .size          = bytes,                                                \
        .files         = { DOC_ROM_DIR file }                                  \
    },

#define DOC_SOCKET_FIRMWARE                        \
    {                                              \
        DOC_FIRMWARE_LIST(DOC_SOCKET_FIRMWARE_ROW) \
        {                                          \
            .name          = "None (erased)",      \
            .internal_name = "none",               \
            .bios_type     = BIOS_NORMAL,          \
            .files_no      = -1,                   \
            .local         = 0,                    \
            .size          = 0,                    \
            .files         = { "" }                \
        },                                         \
        { .files_no = 0 }                          \
    }

/* The models as choices for the chip in a socket, each with its number. A socket has
   0 for its own choice before them, like none at all. Any other chip that fits there
   needs a number that no model has. Only DIPs fit, so the models in other packages
   are left out. */
#define DOC_SOCKET_MODEL_DIP(text, num)  { .description = text, .value = num },
#define DOC_SOCKET_MODEL_TSOP(text, num)
#define DOC_SOCKET_MODEL_ROW(title, id, num, part_number, size, package, asic, chips, part, boot) \
    DOC_SOCKET_MODEL_##package(title, num)
#define DOC_SOCKET_MODELS DOC_MODEL_LIST(DOC_SOCKET_MODEL_ROW)

/* The names of a socket's settings, without the suffix for the socket. The first is
   the one for its chip, which the socket has itself. */
#define DOC_SOCKET_CHIP_NAME     "chip"
#define DOC_SOCKET_FIRMWARE_NAME "doc_firmware"
#define DOC_SOCKET_IMAGE_NAME    "doc_image"

/* The settings that a socket needs for a DiskOnChip, after the one for its chip. */
#define DOC_SOCKET_FILES(suffix)                                           \
    {                                                                      \
        .name           = DOC_SOCKET_FIRMWARE_NAME suffix,                 \
        .description    = "Initial firmware",                              \
        .type           = CONFIG_BIOS,                                     \
        .default_string = "v42_8086",                                      \
        .default_int    = 0,                                               \
        .file_filter    = NULL,                                            \
        .spinner        = { 0 },                                           \
        .selection      = { { 0 } },                                       \
        .bios           = DOC_SOCKET_FIRMWARE,                             \
        .depends_on     = DOC_SOCKET_CHIP_NAME suffix,                     \
        .applies        = doc_socket_chip_is_doc,                          \
        .fits           = doc_socket_firmware_fits                         \
    },                                                                     \
    {                                                                      \
        .name           = DOC_SOCKET_IMAGE_NAME suffix,                    \
        .description    = "Image file",                                    \
        .type           = CONFIG_FNAME,                                    \
        .default_string = "",                                              \
        .default_int    = 0,                                               \
        .file_filter    = "DiskOnChip images (*.img)|*.img",               \
        .spinner        = { 0 },                                           \
        .selection      = { { 0 } },                                       \
        .bios           = { { 0 } },                                       \
        .depends_on     = DOC_SOCKET_CHIP_NAME suffix,                     \
        .applies        = doc_socket_chip_is_doc,                          \
        .fits           = doc_socket_image_fits                            \
    }

#ifdef __cplusplus
extern "C" {
#endif

struct _mem_mapping_;

/* Puts the chip with this number together, with the settings of the socket with
   this suffix, and makes a new one if its image is not there. Without a name for
   that, it is in the machine's own directory, and has the name of the file given
   here with the model after it. Returns NULL for an empty socket: if the number
   is 0, or, with a warning, if there is no such model, it is not a DIP, or its files
   are no use. */
extern doc_t *doc_socket_open(const device_t *info, int model, const char *suffix, const char *file);

/* The path of an image file from the settings of a socket, also if it has another chip:
   without a directory, it is in the machine's own. Returns 0 if it is too long. */
extern int doc_socket_path(char *path, size_t size, const char *image);

/* If the file of a chip can be opened to change it, or made if it is not there. */
extern int doc_socket_file_usable(const char *path);

/* For the settings above: if the chip with this number, as text, is a DiskOnChip, and
   if that can have this firmware, or this image. That can also be one that is not
   there yet, but not one that cannot be opened or made. */
extern int doc_socket_chip_is_doc(const char *chip);
extern int doc_socket_firmware_fits(const char *chip, const char *firmware);
extern int doc_socket_image_fits(const char *chip, const char *image);

/* A warning. If there was the same one before, it is only in the log: a machine can
   reset over and over. Those of doc_socket_open() come again after the socket has
   worked. */
extern void doc_socket_warning(const char *fmt, ...);

/* The same for another chip that a socket can have, or for another socket. It comes
   again after the faults of this socket were forgotten, as they are when it works. */
extern void doc_socket_other_fault(const char *chip, const char *socket, const char *fmt, ...);
extern void doc_socket_forget_faults(const char *socket);

/* Adds a mapping of the chip, for a block that starts with its window. */
extern void doc_socket_map(doc_t *doc, struct _mem_mapping_ *mapping, uint32_t base, uint32_t size, uint32_t flags);

#ifdef __cplusplus
}
#endif

#endif /* EMU_DISKONCHIP_SOCKET_H */
