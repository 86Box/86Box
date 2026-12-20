#ifndef QT_SETTINGS_BUS_TRACKING_HPP
#define QT_SETTINGS_BUS_TRACKING_HPP

#include <QWidget>

#define TRACK_CLEAR  0
#define TRACK_SET    1

#define DEV_HDD      0x01
#define DEV_CDROM    0x02
#define DEV_RDISK    0x04
#define DEV_MO       0x08
#define DEV_TAPE     0x10
#define DEV_FDD      0x20
#define DEV_LPT      0x40
#define DEV_MD       0x80

#define BUS_MFM      0
#define BUS_ESDI     1
#define BUS_XTA      2
#define BUS_IDE      3
#define BUS_SCSI     4

#define CHANNEL_NONE 0xff

namespace Ui {
class SettingsBusTracking;
}

class SettingsBusTracking {
public:
    explicit SettingsBusTracking();
    ~SettingsBusTracking() = default;

    QList<int> busChannelsInUse(int bus);

    /* These return 0xff is none is free. */
    uint8_t next_free_hitachi_channel();
    uint8_t next_free_mke_channel();
    uint8_t next_free_mfm_channel();
    uint8_t next_free_sasi_channel();
    uint8_t next_free_esdi_channel();
    uint8_t next_free_xta_channel();
    uint8_t next_free_ide_channel();
    uint8_t next_free_scsi_id();
    uint8_t next_free_virtio_unit();
    uint8_t next_free_fdc_unit();
    uint8_t next_free_lpt_port();

    int mke_bus_full();
    int mfm_bus_full();
    int sasi_bus_full();
    int esdi_bus_full();
    int xta_bus_full();
    int ide_bus_full();
    int scsi_bus_full();

    /* Set: 0 = Clear the device from the tracking, 1 = Set the device on the tracking.
       Device type: 1 = Hard Disk, 2 = CD-ROM, 4 = Removable disk, 8 = Magneto-Optical.
       Bus: 0 = MFM, 1 = ESDI, 2 = XTA, 3 = IDE, 4 = SCSI. */
    void device_track(int set, uint8_t dev_type, int bus, int channel);

private:
    /* Proprietary CD interfaces: 4 devices, 8 tracking bits per device. */
    uint64_t hitachi_tracking { 0 };
    uint64_t mke_tracking { 0 };
    /* 1 channel, 2 devices per channel, 8 bits per device = 16 bits. */
    uint64_t mfm_tracking { 0 };
    /* PC-9801-27: two SASI target units. */
    uint64_t sasi_tracking { 0 };
    /* 1 channel, 2 devices per channel, 8 bits per device = 16 bits. */
    uint64_t esdi_tracking { 0 };
    /* 1 channel, 2 devices per channel, 8 bits per device = 16 bits. */
    uint64_t xta_tracking { 0 };
    /* Four VirtIO block functions, 8 bits per device. */
    uint64_t virtio_tracking { 0 };
    /* 16 channels (prepatation for that weird IDE card), 2 devices per channel, 8 bits per device = 256 bits. */
    uint64_t ide_tracking[4] { 0, 0, 0, 0 };
    /* 9 buses (rounded upwards to 16for future-proofing), 16 devices per bus,
       8 bits per device (future-proofing) = 2048 bits. */
    uint64_t scsi_tracking[32] { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    /* 8 FDC drive lines, 8 bits per line. */
    uint64_t fdc_tracking { 0 };
    /* 4 LPT ports, 8 bits per port. */
    uint64_t lpt_tracking { 0 };

    bool philips_tracking { false };
    bool cm100_tracking { false };
    bool sony_tracking { false };
    bool mitsumi_tracking;
};

#endif // QT_SETTINGS_BUS_TRACKING_HPP
