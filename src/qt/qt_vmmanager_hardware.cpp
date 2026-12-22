/* Hardware and storage pages for the classic 86Box new machine wizard. */
#include "qt_vmmanager_addmachine.hpp"
#include "qt_vmmanager_storage.hpp"
#include "qt_machine_selector.hpp"
#include "qt_filefield.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_models_common.hpp"
#include "qt_settings_completer.hpp"

#include <algorithm>
#include <QCheckBox>
#include <QCoreApplication>
#include <QRadioButton>
#include <QProgressDialog>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QMessageBox>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/machine.h>
#include <86box/mouse.h>
#include <86box/video.h>
#include <86box/hdc.h>
#include <86box/hdd.h>
#include <86box/sound.h>
#include <86box/hdc_ide.h>
#include <86box/scsi.h>
#include <cpu_table.h>
}

namespace {
using Wizard = VMManagerAddMachine;

// All choices are local to the wizard. The manager has no active guest and
// must not call the Settings pages' save() methods or change machine globals.
class HardwarePage final : public QWizardPage {
    Q_DECLARE_TR_FUNCTIONS(HardwarePage)
public:
    HardwarePage()
    {
        setTitle(tr("Hardware"));
        setSubTitle(tr("Type a motherboard name to search across all machine types."));

        auto *layout = new QVBoxLayout(this);
        auto *system = new QGroupBox(tr("System"));
        auto *form = new QFormLayout(system);
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->addRow(tr("Machine &type:"), type);
        form->addRow(tr("&Motherboard:"), board);
        form->addRow(tr("&CPU:"), family);
        auto *models = new QHBoxLayout;
        models->addWidget(speed, 1);
        auto *label = new QLabel(tr("&FPU:"));
        label->setBuddy(fpu);
        models->addWidget(label);
        models->addWidget(fpu, 1);
        auto *speedLabel = new QLabel(tr("&Speed (MHz):"));
        speedLabel->setBuddy(speed);
        form->addRow(speedLabel, models);
        form->addRow(tr("&Video card:"), video);
        form->addRow(tr("M&ouse:"), mouse);
        layout->addWidget(system);
        selector = new MachineSelector(this, type, board, family, speed, fpu, ram);
        mouseSearch = new SettingsCompleter(mouse, nullptr);
        videoSearch = new SettingsCompleter(video, nullptr);
        for (auto *combo : {type, board, family, speed, fpu, video, mouse}) {
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setMinimumContentsLength(10);
            combo->setInsertPolicy(QComboBox::NoInsert);
        }
        auto *memory = new QGroupBox(tr("Memory"));
        auto *grid = new QGridLayout(memory);
        grid->addWidget(slider, 0, 0, 1, 2);
        grid->addWidget(ram, 0, 2);
        grid->addWidget(low, 1, 0);
        grid->addWidget(high, 1, 1, Qt::AlignRight);
        grid->setColumnStretch(0, 1);
        grid->setColumnStretch(1, 1);
        ram->setKeyboardTracking(false);
        ram->setAccessibleName(tr("Memory size"));
        slider->setAccessibleName(tr("Memory size"));
        layout->addWidget(memory);
        layout->addWidget(warning);
        layout->addStretch();
        connect(selector, &MachineSelector::machineChanged, this, &HardwarePage::updateHardware);
        connect(selector, &MachineSelector::processorChanged, this, &HardwarePage::updateStatus);
        connect(video, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateStatus(); });
        connect(video, QOverload<int>::of(&QComboBox::activated), this, [this] { preferredVideo = video->currentData(); });
        connect(mouse, QOverload<int>::of(&QComboBox::activated), this, [this] { preferredMouse = mouse->currentData(); });
        connect(slider, &QSlider::valueChanged, this, [this](int value) {
            ram->setValue(ram->minimum() + value * ram->singleStep());
        });
        connect(ram, QOverload<int>::of(&QSpinBox::valueChanged), this, [this](int value) {
            const int index = (value - ram->minimum()) / ram->singleStep();
            slider->setValue(index);
            ram->setValue(ram->minimum() + index * ram->singleStep());
        });
    }

    ~HardwarePage() override { Models::ClearDevices(); }

    int nextId() const override { return Wizard::Page_Storage; }
    int machineId() const { return selector->selection().board; }

    bool isComplete() const override
    {
        return selector->isComplete() && video->currentIndex() >= 0 && mouse->currentIndex() >= 0;
    }

    void initializePage() override
    {
        selector->initialize({-1, -1, 0, FPU_NONE, 32768}, MACHINE_TYPE_SOCKET7);
        if (!type->count())
            warning->setText(tr("No compatible motherboard ROMs were found."));
    }

    QString configuration() const
    {
        const auto choices = selector->selection();
        const auto *selected = &cpu_families[choices.family];
        const int model = choices.speed;
        const auto &processor = selected->cpus[model];
        QString data = QStringLiteral("[Machine]\nmachine = %1\ncpu_family = %2\ncpu_speed = %3\ncpu_multi = %4\n"
                                      "fpu_type = %5\nmem_size = %6\n")
                           .arg(machine_get_internal_name_ex(choices.board), selected->internal_name)
                           .arg(processor.rspeed).arg(processor.multi, 0, 'g', 12)
                           .arg(fpu_get_internal_name(selected, model, choices.fpu))
                           .arg(choices.ramKiB);
#ifdef USE_DYNAREC
        if (processor.cpu_flags & CPU_SUPPORTS_DYNAREC)
            data += QStringLiteral("cpu_use_dynarec = 1\n");
#endif
        data += QStringLiteral("\n[Video]\ngfxcard = %1\n").arg(video_get_internal_name(video->currentData().toInt()));
        data += QStringLiteral("\n[Input devices]\nmouse_type = %1\n").arg(mouse_get_internal_name(mouse->currentData().toInt()));
        return data;
    }

    QString boardName() const { return board->itemText(board->currentIndex()); }
    QString processorName() const { return family->currentText() + " / " + speed->currentText() + " MHz"; }
    QString memorySize() const { return ram->text(); }
    QString videoName() const { return video->itemText(video->currentIndex()); }
    QString fpuName() const { return fpu->currentText(); }
    QString mouseName() const { return mouse->itemText(mouse->currentIndex()); }

private:
    QComboBox *type = new QComboBox, *board = new QComboBox, *family = new QComboBox,
              *speed = new QComboBox, *fpu = new QComboBox, *video = new QComboBox, *mouse = new QComboBox;
    QVariant preferredVideo, preferredMouse;
    QSpinBox *ram = new QSpinBox;
    QSlider *slider = new QSlider(Qt::Horizontal);
    QLabel *low = new QLabel, *high = new QLabel, *warning = new QLabel;
    MachineSelector *selector;
    SettingsCompleter *mouseSearch, *videoSearch;

    void updateHardware(int id)
    {
        const QSignalBlocker block(slider);
        slider->setRange(0, (ram->maximum() - ram->minimum()) / ram->singleStep());
        slider->setValue((ram->value() - ram->minimum()) / ram->singleStep());
        slider->setEnabled(ram->isEnabled());
        low->setText(QString::number(ram->minimum()) + ram->suffix());
        high->setText(slider->maximum() ? QString::number(ram->maximum()) + ram->suffix() : tr("Fixed"));

        QByteArray mouseName(machine_has_bus(id, MACHINE_BUS_PS2_PORTS) ? "ps2" : "msserial");
        const int recommended = machine_has_flags(id, MACHINE_MOUSE) ? MOUSE_TYPE_INTERNAL
                                                                     : mouse_get_from_internal_name(mouseName.data());
        HardwareChoices::populateMouse(mouse, mouseSearch, id, preferredMouse.isValid() ? preferredMouse.toInt() : -1,
                                       recommended);

        const QSignalBlocker videoBlock(video);
        const int cards[GFXCARD_MAX] = {};
        HardwareChoices::populateVideo(video, videoSearch, id, cards, 0);
        int index = video->findData(preferredVideo);
        if (index < 0)
            index = video->findData(int(VID_INTERNAL));
        if (index < 0 && machine_has_bus(id, MACHINE_BUS_PCI)) {
            char name[] = "s3_trio64_pci";
            const int pci = video_get_video_from_internal_name(name);
            if (pci != VID_NONE)
                index = video->findData(pci);
        }
        if (index < 0) {
            QByteArray name(IS_AT(id) ? "vga" : "cga");
            const int preferred = video_get_video_from_internal_name(name.data());
            if (preferred != VID_NONE)
                index = video->findData(preferred);
        }
        if (index < 0)
            index = video->count() > 1 ? 1 : 0;
        video->setCurrentIndex(index);
        video->setToolTip(video->currentText());
        updateStatus();
    }

    void updateStatus()
    {
        warning->setText(!isComplete() ? tr("No compatible hardware combination is available.")
                         : video->currentData().toInt() == VID_NONE ? tr("No video card selected. The machine will have no display.") : QString());
        warning->setVisible(!warning->text().isEmpty());
        emit completeChanged();
    }
};

// Plan against a new guest's controllers, without installing them in Settings.
struct StorageAdapter {
    int bus;
    int id;
    QString name;
    int primary = -1;
    int secondary = -1;
};

QVector<StorageAdapter>
storageAdapters(int machineId)
{
    QVector<StorageAdapter> result;
    for (const auto &card : HardwareChoices::diskControllers(machineId)) {
        if (!card.id)
            continue;
        const int hdc[HDC_MAX] = { card.id };
        for (int bus : { HDD_BUS_MFM, HDD_BUS_XTA, HDD_BUS_ESDI, HDD_BUS_SASI }) {
            bus_owner_t owner{};
            if (hdc_plan(&owner, bus, machineId, hdc))
                result.append({bus, card.id, card.name});
        }

        // A non-removable chipset may already own 0 and 1. Only offer
        // channels actually claimed by this adapter in the default plan.
        const int sound[SOUND_CARD_MAX] = {};
        ide_owner_t owners[IDE_BUS_MAX];
        const int count = ide_plan(owners, machineId, hdc, sound, nullptr, nullptr);
        StorageAdapter ide{HDD_BUS_IDE, card.id, card.name};
        for (int i = 0; i < count; ++i) {
            if (card.id == HDC_INTERNAL ? !owners[i].onboard
                                        : owners[i].onboard || owners[i].device != card.dev)
                continue;
            if (ide.primary < 0)
                ide.primary = i;
            else {
                ide.secondary = i;
                break;
            }
        }
        if (ide.primary >= 0)
            result.append(ide);
    }
    for (const auto &card : HardwareChoices::scsiControllers(machineId))
        if (card.id)
            result.append({HDD_BUS_SCSI, card.id, card.name});
    if (machine_has_flags(machineId, MACHINE_LPT_PRI))
        for (int i = 0; i < HDD_LPT_BRIDGES; ++i)
            result.append({HDD_BUS_LPT, i, Harddrives::lptBridgeName(i)});
    return result;
}

class StoragePage final : public QWizardPage {
    Q_DECLARE_TR_FUNCTIONS(StoragePage)
public:
    explicit StoragePage(HardwarePage *hardware) : hardware(hardware)
    {
        setTitle(tr("Storage"));
        setSubTitle(tr("Choose a controller, hard disk and optional installation media."));
        auto *layout = new QVBoxLayout(this);
        auto *row = new QHBoxLayout;
        auto *label = new QLabel(tr("&Controller:"));
        label->setBuddy(controller);
        row->addWidget(label);
        row->addWidget(bus);
        row->addWidget(controller, 1);
        bus->setAccessibleName(tr("Storage bus"));
        controller->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        controller->setMinimumContentsLength(12);
        Harddrives::widenPopup(controller);
        layout->addLayout(row);

        auto *box = new QGroupBox(tr("Hard disk"));
        auto *grid = new QGridLayout(box);
        grid->addWidget(create, 0, 0, 1, 3);
        grid->setColumnMinimumWidth(0, 16);
        grid->setColumnStretch(1, 1);
        grid->addWidget(format, 1, 1);
        grid->addWidget(size, 1, 2);
        grid->addWidget(parentImage, 2, 1, 1, 2);
        grid->addWidget(existing, 3, 0, 1, 3);
        grid->addWidget(image, 4, 1, 1, 2);
        grid->addWidget(none, 5, 0, 1, 3);
        layout->addWidget(box);

        auto *media = new QGroupBox(tr("CD-ROM drive"));
        auto *mediaLayout = new QVBoxLayout(media);
        mediaLayout->addWidget(cd);
        mediaLayout->addWidget(iso);
        layout->addWidget(media);
        layout->addWidget(note);
        layout->addStretch();
        note->setWordWrap(true);
        format->setAccessibleName(tr("Disk image format"));
        size->setSuffix(tr(" MiB"));
        size->setAccessibleName(tr("Virtual disk capacity"));
        image->setFilter(Harddrives::imageFilter());
        iso->setFilter(tr("CD images (*.iso)"));
        image->setPlaceholderText(tr("Select an existing disk image…"));
        parentImage->setPlaceholderText(tr("Select a parent disk image…"));
        iso->setPlaceholderText(tr("Optional ISO image"));
        for (auto *field : {image, parentImage, iso}) {
            field->setMaximumWidth(QWIDGETSIZE_MAX);
            connect(field, &FileField::fileTextEntered, this, &QWizardPage::completeChanged);
            connect(field, &FileField::fileSelected, this, &QWizardPage::completeChanged);
        }
        connect(bus, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateAdapters(); });
        connect(controller, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateControls(); });
        connect(format, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this] { updateControls(); });
        for (auto *choice : {create, existing, none})
            connect(choice, &QRadioButton::toggled, this, [this] { updateControls(); });
        connect(cd, &QCheckBox::toggled, this, [this] { updateControls(); });
        connect(size, QOverload<int>::of(&QSpinBox::valueChanged), this, [this] { updateControls(); });
    }

    int nextId() const override { return Wizard::Page_Review; }

    void initializePage() override
    {
        const int id = hardware->machineId();
        if (previous == id)
            return;
        previous = id;
        adapters = storageAdapters(id);
        const QSignalBlocker block(bus);
        Harddrives::populateBuses(bus->model());
        for (int i = bus->count() - 1; i >= 0; --i) {
            const int type = bus->itemData(i).toInt();
            if (std::none_of(adapters.cbegin(), adapters.cend(), [type](const StorageAdapter &a) { return a.bus == type; }))
                bus->removeItem(i);
        }
        const bool available = !adapters.isEmpty();
        bus->setEnabled(available);
        controller->setEnabled(available);
        create->setEnabled(available);
        existing->setEnabled(available);
        // Prefer onboard storage, then the familiar ISA IDE / XT-IDE defaults.
        int preferred = bus->findData(HDD_BUS_IDE);
        for (const auto &a : adapters) {
            if (a.bus != HDD_BUS_LPT && a.id == 1) {
                preferred = bus->findData(a.bus);
                if (a.bus == HDD_BUS_IDE)
                    break;
            }
        }
        bus->setCurrentIndex(available ? qMax(0, preferred) : -1);
        updateAdapters();
        (available && type() != HDD_BUS_LPT ? create : none)->setChecked(true);
        size->setValue(!IS_AT(id) || type() == HDD_BUS_MFM || type() == HDD_BUS_XTA ? 20
                         : machine_get_type(id) < MACHINE_TYPE_SOCKET4 ? 128 : 2048);
        cd->setChecked(cd->isEnabled() && (type() == HDD_BUS_SCSI || adapter().secondary >= 0));
        updateControls();
    }

    bool isComplete() const override
    {
        if (none->isChecked())
            return true;
        if (controller->currentIndex() < 0)
            return false;
        if (existing->isChecked())
            return !image->fileName().isEmpty();
        return create->isChecked() && (!differencing() || !parentImage->fileName().isEmpty());
    }

    bool validatePage() override
    {
        if (!isComplete())
            return false;
        if (existing->isChecked() || differencing()) {
            const QString path = diskPath();
            if (!validFile(path) || hdd_image_probe(path.toUtf8().constData(), &disk) != HDD_IMAGE_OK
                || disk.is_block_device || !fits(disk)
                || (disk.type == HDD_IMAGE_RAW && (disk.size_bytes % 512 != 0
                    || QStringList{"vhd", "qcow", "qcow2", "hdx", "nhd"}.contains(QFileInfo(path).suffix(), Qt::CaseInsensitive)))) {
                QMessageBox::warning(this, tr("Hard disk"), tr("Select a readable disk image with a sector size and geometry supported by %1.").arg(bus->currentText()));
                return false;
            }
            if (differencing()) {
                const bool vhd = formatId() == IMG_FMT_VHD_DIFF;
                if (disk.type != HDD_IMAGE_VHD && (vhd || (disk.type != HDD_IMAGE_QCOW2 && disk.type != HDD_IMAGE_RAW))) {
                    QMessageBox::warning(this, tr("Parent image"), vhd ? tr("Choose a VHD parent image.") : tr("Choose a QCOW2, VHD or raw parent image."));
                    return false;
                }
            } else if (!QFileInfo(path).isWritable()) {
                disk.read_only = 1;
            }
        }
        if (create->isChecked() && !differencing() && !fits(geometry())) {
            QMessageBox::warning(this, tr("Hard disk"), tr("The selected disk size is not supported by %1.").arg(bus->currentText()));
            return false;
        }
        if (!isoPath().isEmpty() && !validFile(isoPath())) {
            QMessageBox::warning(this, tr("CD-ROM drive"), tr("Select a readable ISO image or clear the path."));
            return false;
        }
        return true;
    }

    QString diskDescription() const
    {
        if (none->isChecked())
            return tr("None");
        if (existing->isChecked())
            return QDir::toNativeSeparators(diskPath());
        if (differencing())
            return tr("%1, parent %2").arg(format->currentText(), QDir::toNativeSeparators(diskPath()));
        return tr("%1, %2").arg(format->currentText(), capacity());
    }

    QString cdDescription() const
    {
        if (!cd->isChecked())
            return tr("None");
        return isoPath().isEmpty() ? tr("Empty") : QDir::toNativeSeparators(isoPath());
    }

    QString controllerName() const
    {
        if (none->isChecked() && !cd->isChecked())
            return tr("No disk attached");
        return tr("%1 — %2").arg(bus->currentText(), controller->currentText());
    }

    bool write(const QDir &folder, QString &config)
    {
        if (!validatePage())
            return false;
        const QString fileName = QStringLiteral("disk.") + Harddrives::imageSuffix(formatId());
        if (create->isChecked() && !createImage(folder.absoluteFilePath(fileName)))
            return false;

        const auto a = adapter();
        if ((!none->isChecked() || cd->isChecked()) && type() != HDD_BUS_LPT) {
            config += QStringLiteral("\n[Storage controllers]\n");
            if (type() == HDD_BUS_SCSI)
                config += QStringLiteral("scsicard_1 = %1\n").arg(scsi_card_get_internal_name(a.id));
            else
                config += QStringLiteral("hdc_1 = %1\n").arg(hdc_get_internal_name(a.id));
        }
        if (!none->isChecked()) {
            const QString key = QString::fromLatin1(hdd_bus_to_string(type(), 0));
            config += QStringLiteral("\n[Hard disks]\nhdd_01_parameters = %1, %2, %3, %4, %5\n")
                          .arg(disk.spt).arg(disk.heads).arg(disk.cylinders).arg(int(disk.read_only)).arg(key);
            if (type() == HDD_BUS_IDE)
                config += QStringLiteral("hdd_01_ide_channel = %1:0\n").arg(a.primary);
            else if (type() == HDD_BUS_SCSI)
                config += QStringLiteral("hdd_01_scsi_location = 0:00\n");
            else if (type() == HDD_BUS_LPT)
                config += QStringLiteral("hdd_01_lpt_port = 0\nhdd_01_lpt_bridge = %1\n").arg(hdd_lpt_bridge_get_internal_name(a.id));
            else
                config += QStringLiteral("hdd_01_%1_channel = 0\n").arg(key);
            config += QStringLiteral("hdd_01_fn = %1\n").arg(create->isChecked() ? fileName : diskPath());
        }
        config += QStringLiteral("\n[Floppy and CD-ROM drives]\n");
        if (IS_AT(hardware->machineId()) && machine_get_type(hardware->machineId()) >= MACHINE_TYPE_386SX)
            config += QStringLiteral("fdd_01_type = 35_2hd\nfdd_02_type = none\n");
        if (cd->isChecked()) {
            if (type() == HDD_BUS_SCSI)
                config += QStringLiteral("cdrom_01_parameters = 1, scsi\ncdrom_01_scsi_location = 0:02\n");
            else
                config += QStringLiteral("cdrom_01_parameters = 1, atapi\ncdrom_01_ide_channel = %1:%2\n")
                              .arg(a.secondary >= 0 ? a.secondary : a.primary).arg(a.secondary >= 0 ? 0 : 1);
            if (!isoPath().isEmpty())
                config += QStringLiteral("cdrom_01_image_path = %1\n").arg(isoPath());
        }
        return true;
    }

private:
    HardwarePage *hardware;
    int previous = -1;
    QVector<StorageAdapter> adapters;
    hdd_image_info_t disk{};
    QComboBox *bus = new QComboBox, *controller = new QComboBox, *format = new QComboBox;
    QRadioButton *create = new QRadioButton(tr("Create a new &hard disk"));
    QRadioButton *existing = new QRadioButton(tr("Use an &existing disk image"));
    QRadioButton *none = new QRadioButton(tr("Do &not add a hard disk"));
    QSpinBox *size = new QSpinBox;
    QCheckBox *cd = new QCheckBox;
    FileField *image = new FileField, *parentImage = new FileField, *iso = new FileField;
    QLabel *note = new QLabel;

    int type() const { return bus->currentData().toInt(); }
    int formatId() const { return format->currentData().toInt(); }
    StorageAdapter adapter() const { return adapters.value(controller->currentData().toInt()); }
    bool differencing() const { return create->isChecked() && (formatId() == IMG_FMT_VHD_DIFF || formatId() == IMG_FMT_QCOW2_DIFF); }
    QString diskPath() const { return QFileInfo((differencing() ? parentImage : image)->fileName()).absoluteFilePath(); }
    QString isoPath() const { return cd->isChecked() && !iso->fileName().isEmpty() ? QFileInfo(iso->fileName()).absoluteFilePath() : QString(); }

    static bool validFile(const QString &path)
    {
        const QFileInfo file(path);
        return file.isFile() && file.isReadable() && path.toUtf8().size() < 512 && !path.contains('\n') && !path.contains('\r');
    }

    bool fits(const hdd_image_info_t &d) const
    {
        if (!d.cylinders || !d.heads || !d.spt || d.size_bytes > 0x1FFFFFFE00ULL)
            return false;
        if (d.sector_size != 512 && !(type() == HDD_BUS_SASI && d.sector_size == 256))
            return false;
        switch (type()) {
            case HDD_BUS_MFM: return d.cylinders <= 2047 && d.heads <= 15 && d.spt <= 26;
            case HDD_BUS_XTA: return d.cylinders <= 1023 && d.heads <= 16 && d.spt <= 63;
            case HDD_BUS_ESDI: return d.cylinders <= 266305 && d.heads <= 16 && d.spt <= 99;
            default: return d.cylinders <= Harddrives::IdeMaxCylinders && d.heads <= Harddrives::IdeMaxHeads && d.spt <= Harddrives::IdeMaxSectors;
        }
    }

    hdd_image_info_t geometry() const
    {
        hdd_image_info_t d{};
        const bool pc98Sasi = type() == HDD_BUS_SASI && adapter().id != HDC_INTERNAL;
        d.sector_size = pc98Sasi ? 256 : 512;
        if (pc98Sasi)
            Harddrives::sasiGeometry(size->value(), d.cylinders, d.heads, d.spt);
        else if (type() == HDD_BUS_MFM)
            VMManager::Storage::mfmGeometry(size->value(), d.cylinders, d.heads, d.spt);
        else
            hdd_image_calc_chs(&d.cylinders, &d.heads, &d.spt, size->value());
        return d;
    }

    QString capacity() const
    {
        const auto d = geometry();
        const auto bytes = quint64(d.cylinders) * d.heads * d.spt * d.sector_size;
        if (bytes < 1024 * 1024)
            return tr("%1 KiB").arg(bytes / 1024);
        return Harddrives::capacityText(d.cylinders, d.heads, d.spt, d.sector_size);
    }

    bool createImage(const QString &fileName)
    {
        const auto path = fileName.toUtf8();
        const auto parent = differencing() ? diskPath().toUtf8() : QByteArray();
        if (!differencing())
            disk = geometry();
        hdd_image_create_params_t params{};
        params.path = path.constData();
        params.format = formatId();
        params.sector_size = disk.sector_size;
        params.vhd_blocksize = HDD_VHD_BLOCK_LARGE;
        params.vhd_parent = parent.isEmpty() ? nullptr : parent.constData();
        params.exclusive = 1;
        params.cylinders = disk.cylinders;
        params.heads = disk.heads;
        params.spt = disk.spt;

        QProgressDialog progress(tr("Creating hard disk…"), QString(), 0, 100, wizard());
        progress.setWindowModality(Qt::WindowModal);
        progress.setMinimumDuration(500);
        progress.setValue(0);
        params.progress_priv = &progress;
        params.progress_cb = [](int percent, void *priv) {
            auto *dialog = static_cast<QProgressDialog *>(priv);
            if (dialog->value() != percent)
                dialog->setValue(percent);
        };
        const int result = hdd_image_create(&params);
        progress.reset();
        disk.cylinders = params.cylinders;
        disk.heads = params.heads;
        disk.spt = params.spt;
        disk.read_only = 0;
        if (result != HDD_IMAGE_OK || !fits(disk)) {
            QMessageBox::critical(this, tr("Hard disk"), differencing()
                ? tr("Could not create the differencing image. Check the parent image and available disk space.")
                : tr("Could not create the hard disk. Check the disk size and available space."));
            return false;
        }
        return true;
    }

    void updateAdapters()
    {
        const QSignalBlocker block(controller);
        const QSignalBlocker blockFormat(format);
        controller->clear();
        const int preferred = hdc_get_from_internal_name(IS_AT(previous) ? "ide_isa" : "xtide");
        int selected = -1;
        for (int i = 0; i < adapters.size(); ++i) {
            const auto &a = adapters[i];
            if (a.bus != type())
                continue;
            if (a.bus == HDD_BUS_IDE && (a.id == HDC_INTERNAL || (selected < 0 && a.id == preferred)))
                selected = controller->count();
            controller->addItem(a.name, i);
        }
        controller->setCurrentIndex(qMax(0, selected));

        const int oldFormat = format->count() ? formatId() : IMG_FMT_VHD_DYNAMIC;
        format->clear();
        Harddrives::populateImageFormats(format);
        if (type() == HDD_BUS_SASI) {
            for (int i = format->count() - 1; i >= 0; --i) {
                const int id = format->itemData(i).toInt();
                if (id != IMG_FMT_HDI && id != IMG_FMT_NHD)
                    format->removeItem(i);
            }
        }
        const int index = format->findData(oldFormat);
        format->setCurrentIndex(index >= 0 ? index : format->findData(type() == HDD_BUS_SASI ? IMG_FMT_HDI : IMG_FMT_VHD_DYNAMIC));
        updateControls();
    }

    void updateControls()
    {
        const QSignalBlocker block(size);
        const QSignalBlocker blockCD(cd);
        const bool optical = type() == HDD_BUS_SCSI || (type() == HDD_BUS_IDE && IS_AT(previous));
        cd->setEnabled(optical);
        cd->setText(type() == HDD_BUS_SCSI ? tr("Add a &SCSI CD-ROM drive") : tr("Add an &ATAPI CD-ROM drive"));
        if (!optical)
            cd->setChecked(false);
        iso->setEnabled(cd->isChecked());
        format->setEnabled(create->isChecked());
        size->setEnabled(create->isChecked() && !differencing());
        size->setVisible(!differencing());
        parentImage->setVisible(differencing());
        parentImage->setFilter(formatId() == IMG_FMT_VHD_DIFF ? tr("VHD images (*.vhd)") : Harddrives::imageFilter());
        image->setEnabled(existing->isChecked());
        controller->setToolTip(controller->currentText());

        // Limit the automatic CHS algorithm before it changes to a geometry
        // the selected controller cannot address.
        int limit = formatId() == IMG_FMT_HDI ? 4095 : 130558;
        if (type() == HDD_BUS_SASI)
            limit = 40;
        else if (type() == HDD_BUS_MFM)
            limit = 127;
        else if (type() == HDD_BUS_XTA)
            limit = 503;
        else if (type() == HDD_BUS_ESDI)
            limit = qMin(limit, 32255);
        size->setRange(type() == HDD_BUS_SASI ? 5 : 1, limit);
        if (adapters.isEmpty())
            note->setText(tr("Configure this machine’s storage controller in Settings after creation."));
        else if (differencing())
            note->setText(tr("Capacity is inherited from the parent image. Keep the parent in its original location."));
        else if (create->isChecked())
            note->setText(tr("Capacity after geometry adjustment: %1").arg(capacity()));
        else if (!optical)
            note->setText(tr("You can add a separate CD-ROM controller in Settings."));
        else
            note->clear();
        emit completeChanged();
    }
};

class ReviewPage final : public QWizardPage {
    Q_DECLARE_TR_FUNCTIONS(ReviewPage)
public:
    ReviewPage(HardwarePage *hardware, StoragePage *storage) : hardware(hardware), storage(storage)
    {
        setTitle(tr("Review your machine"));
        setSubTitle(tr("Use Back to change the configuration. Finish creates the machine without starting it."));
        auto *layout = new QVBoxLayout(this);
        auto *form = new QFormLayout;
        form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
        form->addRow(tr("Name:"), name);
        form->addRow(tr("Folder:"), folder);
        form->addRow(tr("Motherboard:"), board);
        form->addRow(tr("Processor:"), cpuLabel);
        form->addRow(tr("FPU:"), fpu);
        form->addRow(tr("Memory:"), ram);
        form->addRow(tr("Video card:"), video);
        form->addRow(tr("Mouse:"), mouse);
        form->addRow(tr("Controller:"), controller);
        form->addRow(tr("Hard disk:"), disk);
        form->addRow(tr("CD-ROM:"), cd);
        layout->addLayout(form);
        layout->addStretch();
        auto *settings = new QCheckBox(tr("&Open Settings after creation"));
        registerField("openSettings", settings);
        layout->addWidget(settings);
    }

    int nextId() const override { return -1; }

    void initializePage() override
    {
        const QString display = field("displayName").toString();
        name->setText(display.isEmpty() ? field("systemName").toString() : display);
        folder->setText(QDir::toNativeSeparators(destination()));
        board->setText(hardware->boardName());
        cpuLabel->setText(hardware->processorName());
        fpu->setText(hardware->fpuName());
        ram->setText(hardware->memorySize());
        video->setText(hardware->videoName());
        mouse->setText(hardware->mouseName());
        controller->setText(storage->controllerName());
        disk->setText(storage->diskDescription());
        cd->setText(storage->cdDescription());
    }

    bool validatePage() override
    {
        const QString path = destination();
        QDir parent = QFileInfo(path).dir();
        if (QFileInfo::exists(path) || path.toUtf8().size() + 16 >= 512) {
            QMessageBox::warning(this, tr("System location"), tr("Choose a shorter, unused folder name."));
            return false;
        }
        // Publish the disk and configuration together. Cancellation and
        // failed writes never expose a partial machine to manager discovery.
        QTemporaryDir staging(parent.filePath(".86box-XXXXXX"));
        if (!staging.isValid()) {
            QMessageBox::critical(this, tr("System location"), tr("Could not create a folder in %1.").arg(parent.path()));
            return false;
        }
        QString config = hardware->configuration();
        if (!storage->write(QDir(staging.path()), config))
            return false;
        QSaveFile file(staging.filePath(CONFIG_FILE));
        const auto bytes = config.toUtf8();
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()
            || !parent.rename(staging.path(), path)) {
            QMessageBox::critical(this, tr("Error adding system"), tr("Could not save the machine in %1.").arg(path));
            return false;
        }
        staging.setAutoRemove(false);
        return true;
    }

private:
    HardwarePage *hardware;
    StoragePage *storage;
    static QLabel *value()
    {
        auto *label = new QLabel;
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        return label;
    }
    QLabel *name = value(), *folder = value(), *board = value(), *cpuLabel = value(), *fpu = value();
    QLabel *ram = value(), *video = value(), *mouse = value(), *controller = value(), *disk = value(), *cd = value();

    QString destination() const
    {
#ifdef CUSTOM_SYSTEM_LOCATION
        const QDir root(field("systemLocation").toString());
#else
        const QDir root(vmm_path);
#endif
        return root.absoluteFilePath(field("systemName").toString());
    }
};
} // namespace

void
VMManagerAddMachine::addClassicPages()
{
    auto *hardware = new HardwarePage;
    auto *storage = new StoragePage(hardware);
    setPage(Page_Hardware, hardware);
    setPage(Page_Storage, storage);
    setPage(Page_Review, new ReviewPage(hardware, storage));
}
