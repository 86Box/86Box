/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Definitions for the image files of DiskOnChips. Include
 *          diskonchip.h first.
 *
 * Authors: Nathan Lewis
 *
 *          Copyright 2026 Nathan Lewis.
 */
#ifndef EMU_DISKONCHIP_IMAGE_H
#define EMU_DISKONCHIP_IMAGE_H

/* The versions of the firmware. 5.1.4 has 5.1 in its files. */
#define DOC_VERSION(major, minor) (((major) << 8) | (minor))
#define DOC_VERSION_1_23          DOC_VERSION(1, 23)
#define DOC_VERSION_5_1           DOC_VERSION(5, 1)

/* The oldest processor that a firmware runs on. */
enum {
    DOC_CPU_8086 = 0,
    DOC_CPU_386
};

/* The firmware that a new chip can have: X() gets the name, a short one that
   does not change, the size of the file in bytes, the file in DOC_ROM_DIR, the
   version, the processor, and if it is a Phoenix compatible one.

   Those that run on any processor are first, and then the ones for a 386. In
   both, the Phoenix compatible ones are last, and the versions go up. Those have
   a "customized mount sequence, for BIOSs such as Phoenix BIOSs", for PCs where
   the other does not work (the readme of 5.1.4). M-Systems' names for them end
   in P.

   This is for tables that have to be constant, like DOC_MODEL_LIST. The same is
   in doc_firmwares.

   There is none before 1.23. The driver of 1.21 takes the geometry of the disk from
   its partition table, and a new disk has none. */
// clang-format off
#define DOC_FIRMWARE_LIST(X)                                                                                                    \
    X("[8086] M-Systems 1.23",            "v123_8086",  45056,  "doc2000_v1.23_8086.bin",  DOC_VERSION(1, 23), DOC_CPU_8086, 0) \
    X("[8086] M-Systems 4.2",             "v42_8086",   45056,  "doc2000_v4.2_8086.bin",   DOC_VERSION(4, 2),  DOC_CPU_8086, 0) \
    X("[8086] M-Systems 1.23 (Phoenix)",  "v123_8086p", 45056,  "doc2000_v1.23_8086p.bin", DOC_VERSION(1, 23), DOC_CPU_8086, 1) \
    X("[8086] M-Systems 4.2 (Phoenix)",   "v42_8086p",  45056,  "doc2000_v4.2_8086p.bin",  DOC_VERSION(4, 2),  DOC_CPU_8086, 1) \
    X("[i386] M-Systems 1.23",            "v123_386",   43008,  "doc2000_v1.23_386.bin",   DOC_VERSION(1, 23), DOC_CPU_386,  0) \
    X("[i386] M-Systems 4.2",             "v42_386",    43008,  "doc2000_v4.2_386.bin",    DOC_VERSION(4, 2),  DOC_CPU_386,  0) \
    X("[i386] M-Systems 5.1.4",           "v514_386",   198752, "doc2000_v5.1.4_386.bin",  DOC_VERSION(5, 1),  DOC_CPU_386,  0) \
    X("[i386] M-Systems 1.23 (Phoenix)",  "v123_386p",  43008,  "doc2000_v1.23_386p.bin",  DOC_VERSION(1, 23), DOC_CPU_386,  1) \
    X("[i386] M-Systems 4.2 (Phoenix)",   "v42_386p",   43008,  "doc2000_v4.2_386p.bin",   DOC_VERSION(4, 2),  DOC_CPU_386,  1) \
    X("[i386] M-Systems 5.1.4 (Phoenix)", "v514_386p",  198752, "doc2000_v5.1.4_386p.bin", DOC_VERSION(5, 1),  DOC_CPU_386,  1)
// clang-format on

typedef struct doc_firmware_info_t {
    const char *name;
    const char *internal_name;
    uint32_t    size; /* in bytes */
    const char *file; /* in DOC_ROM_DIR */
    uint16_t    version;
    uint8_t     cpu;
    uint8_t     phoenix;
} doc_firmware_info_t;

typedef enum doc_image_result_t {
    DOC_IMAGE_OK                = 0,
    DOC_IMAGE_ERR_INVALID_PARAM = -1,
    DOC_IMAGE_ERR_OPEN          = -2, /* There is no such file. */
    DOC_IMAGE_ERR_IO            = -3, /* It cannot be read, or made. */
    DOC_IMAGE_ERR_UNSUPPORTED   = -4, /* No model has an image of this size. */
    DOC_IMAGE_ERR_EXISTS        = -5,
    DOC_IMAGE_ERR_NO_FIRMWARE   = -6, /* The file with the firmware is not there... */
    DOC_IMAGE_ERR_BAD_FIRMWARE  = -7, /* ...or is something else... */
    DOC_IMAGE_ERR_OLD_FIRMWARE  = -8  /* ...or is older than the first for the model. */
} doc_image_result_t;

typedef struct doc_image_create_params_t {
    const char        *path;
    const doc_model_t *model;
    const char        *firmware; /* A ROM file, or NULL for an erased chip. */
} doc_image_create_params_t;

typedef struct doc_image_info_t {
    int64_t            size_bytes;
    int                asic;       /* What the firmware in it is for, as DOC_ASIC_x, or -1 if that does
                                      not show: it can be erased, or have something else. */
    int                num_models; /* The models that have an image of this size, without those that the */
    const doc_model_t *models[2];  /* firmware is not for. The size leaves two at most. */
} doc_image_info_t;

#ifdef __cplusplus
extern "C" {
#endif

/* The firmware, ended by one without a name. */
extern const doc_firmware_info_t doc_firmwares[];

/* The one with this short name, or NULL. */
extern const doc_firmware_info_t *doc_get_firmware(const char *internal_name);

/* If a new chip of the model can have a firmware of this version. */
extern int doc_takes_version(const doc_model_t *model, uint16_t version);

/* Finds out what an image is of. A chip can have it open. */
extern int doc_image_probe(const char *path, doc_image_info_t *info);

/* Makes the image of a new chip, with a firmware and a disk without a partition,
   or of an erased one. There is no file after a failure. What already exists is
   never touched: DOC_IMAGE_ERR_EXISTS. After DOC_IMAGE_ERR_IO, errno has the
   reason. */
extern int doc_image_create(const doc_image_create_params_t *params);

#ifdef __cplusplus
}
#endif

#endif /* EMU_DISKONCHIP_IMAGE_H */
