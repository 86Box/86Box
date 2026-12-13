/* Hardware and storage pages for the classic 86Box new machine wizard. */
#include "qt_vmmanager_addmachine.hpp"
#include "qt_machine_selector.hpp"
#include "qt_filefield.hpp"
#include "qt_harddrive_common.hpp"
#include "qt_models_common.hpp"
#include "qt_settings_completer.hpp"

#include <QCheckBox>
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

class StoragePage final : public QWizardPage {
    Q_DECLARE_TR_FUNCTIONS(StoragePage)
public:
    explicit StoragePage(HardwarePage *hardware) : hardware(hardware)
    {
        setTitle(tr("Storage"));
        setSubTitle(tr("Choose a hard disk and optional installation media. Files are created when you finish."));
        auto *layout = new QVBoxLayout(this);
        auto *box = new QGroupBox(tr("Hard disk"));
        auto *grid = new QGridLayout(box);
        grid->addWidget(create, 0, 0, 1, 2);
        grid->addWidget(size, 0, 2);
        size->setRange(1, 32767);
        size->setSuffix(tr(" MiB"));
        size->setAccessibleName(tr("Virtual disk capacity"));
        grid->addWidget(existing, 1, 0, 1, 3);
        grid->setColumnMinimumWidth(0, 16);
        grid->setColumnStretch(1, 1);
        grid->addWidget(image, 2, 1, 1, 2);
        grid->addWidget(none, 3, 0, 1, 3);
        layout->addWidget(box);
        auto *media = new QGroupBox(tr("CD-ROM drive"));
        auto *mediaLayout = new QVBoxLayout(media);
        mediaLayout->addWidget(cd);
        mediaLayout->addWidget(iso);
        layout->addWidget(media);
        layout->addWidget(note);
        layout->addStretch();
        note->setWordWrap(true);
        image->setFilter(Harddrives::imageFilter());
        iso->setFilter(tr("CD images (*.iso)"));
        image->setPlaceholderText(tr("Select an existing disk image…"));
        iso->setPlaceholderText(tr("Optional ISO image"));
        for (auto *field : {image, iso}) {
            field->setMaximumWidth(QWIDGETSIZE_MAX);
            connect(field, &FileField::fileTextEntered, this, &QWizardPage::completeChanged);
        }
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
        controller.clear();
        const char *card = IS_AT(id) ? "ide_isa" : "xtide";
        const int preferred = machine_has_flags(id, MACHINE_IDE_PRI) ? 1
                            : machine_has_flags(id, MACHINE_HDC) ? -1 : hdc_get_from_internal_name(card);
        for (const auto &entry : HardwareChoices::diskControllers(id)) {
            if (preferred > 0 && entry.id == preferred) {
                controller = hdc_get_internal_name(entry.id);
                break;
            }
        }
        const bool available = !controller.isEmpty();
        create->setEnabled(available);
        existing->setEnabled(available);
        (available ? create : none)->setChecked(true);
        cd->setEnabled(available && IS_AT(id));
        cd->setChecked(cd->isEnabled() && machine_has_flags(id, MACHINE_IDE_SEC));
        size->setValue(!IS_AT(id) ? 20 : machine_get_type(id) < MACHINE_TYPE_SOCKET4 ? 128 : 2048);
        updateControls();
    }

    bool isComplete() const override
    {
        return (!existing->isChecked() || !image->fileName().isEmpty())
            && (create->isChecked() || existing->isChecked() || none->isChecked());
    }

    bool validatePage() override
    {
        if (existing->isChecked()) {
            const QString path = diskPath();
            const auto bytes = path.toUtf8();
            if (!validFile(path) || hdd_image_probe(bytes.constData(), &disk) != HDD_IMAGE_OK
                || disk.is_block_device || (disk.sector_size && disk.sector_size != 512)
                || !disk.cylinders || !disk.heads || !disk.spt || disk.cylinders > Harddrives::IdeMaxCylinders
                || disk.heads > Harddrives::IdeMaxHeads || disk.spt > Harddrives::IdeMaxSectors) {
                QMessageBox::warning(this, tr("Hard disk"), tr("Select a readable IDE disk image with 512-byte sectors."));
                return false;
            }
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
        return tr("New dynamic VHD, %1").arg(capacity());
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
        if (controller == "internal")
            return tr("Onboard IDE");
        return controller == "xtide" ? tr("XT-IDE") : tr("ISA IDE");
    }

    bool write(const QDir &folder, QString &config)
    {
        if (!validatePage())
            return false;
        if (create->isChecked()) {
            const auto path = folder.absoluteFilePath("disk.vhd").toUtf8();
            hdd_image_create_params_t params{};
            params.path = path.constData();
            params.format = IMG_FMT_VHD_DYNAMIC;
            params.sector_size = 512;
            params.vhd_blocksize = HDD_VHD_BLOCK_LARGE;
            hdd_image_calc_chs(&params.cylinders, &params.heads, &params.spt, size->value());
            if (hdd_image_create(&params) != HDD_IMAGE_OK) {
                QMessageBox::critical(this, tr("Hard disk"), tr("Could not create the virtual hard disk."));
                return false;
            }
            disk = {};
            disk.cylinders = params.cylinders;
            disk.heads = params.heads;
            disk.spt = params.spt;
        }
        if (!none->isChecked() || cd->isChecked())
            config += QStringLiteral("\n[Storage controllers]\nhdc_1 = %1\n").arg(controller);
        if (!none->isChecked()) {
            config += QStringLiteral("\n[Hard disks]\nhdd_01_parameters = %1, %2, %3, %4, ide\n"
                                     "hdd_01_ide_channel = 0:0\nhdd_01_fn = %5\n")
                          .arg(disk.spt).arg(disk.heads).arg(disk.cylinders).arg(int(disk.read_only))
                          .arg(create->isChecked() ? QStringLiteral("disk.vhd") : diskPath());
        }
        config += QStringLiteral("\n[Floppy and CD-ROM drives]\n");
        if (IS_AT(hardware->machineId()) && machine_get_type(hardware->machineId()) >= MACHINE_TYPE_386SX)
            config += QStringLiteral("fdd_01_type = 35_2hd\nfdd_02_type = none\n");
        if (cd->isChecked()) {
            config += QStringLiteral("cdrom_01_parameters = 1, atapi\ncdrom_01_ide_channel = %1\n")
                          .arg(machine_has_flags(hardware->machineId(), MACHINE_IDE_SEC) ? "1:0" : "0:1");
            if (!isoPath().isEmpty())
                config += QStringLiteral("cdrom_01_image_path = %1\n").arg(isoPath());
        }
        return true;
    }

private:
    HardwarePage *hardware;
    int previous = -1;
    QString controller;
    hdd_image_info_t disk{};
    QRadioButton *create = new QRadioButton(tr("Create a &dynamically expanding VHD"));
    QRadioButton *existing = new QRadioButton(tr("Use an &existing disk image"));
    QRadioButton *none = new QRadioButton(tr("Do &not add a hard disk"));
    QSpinBox *size = new QSpinBox;
    QCheckBox *cd = new QCheckBox(tr("Add an &ATAPI CD-ROM drive"));
    FileField *image = new FileField, *iso = new FileField;
    QLabel *note = new QLabel;

    QString diskPath() const { return QFileInfo(image->fileName()).absoluteFilePath(); }
    QString isoPath() const { return cd->isChecked() && !iso->fileName().isEmpty() ? QFileInfo(iso->fileName()).absoluteFilePath() : QString(); }

    static bool validFile(const QString &path)
    {
        const QFileInfo file(path);
        return file.isFile() && file.isReadable() && path.toUtf8().size() < 512 && !path.contains('\n') && !path.contains('\r');
    }

    QString capacity() const
    {
        uint32_t cylinders, heads, sectors;
        hdd_image_calc_chs(&cylinders, &heads, &sectors, size->value());
        return Harddrives::capacityText(cylinders, heads, sectors, 512);
    }

    void updateControls()
    {
        size->setEnabled(create->isChecked());
        image->setEnabled(existing->isChecked());
        iso->setEnabled(cd->isChecked());
        if (controller.isEmpty())
            note->setText(tr("Configure this machine’s storage controller in Settings after creation."));
        else if (create->isChecked())
            note->setText(tr("Controller: %1    Capacity after geometry adjustment: %2").arg(controllerName(), capacity()));
        else
            note->setText(tr("Controller: %1").arg(controllerName()));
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
