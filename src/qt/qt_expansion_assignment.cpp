/*
 * 86Box    Expansion slot assignments and Settings device controls.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qt_expansion_assignment.hpp"
#include "qt_expansion_board.hpp"
#include "qt_expansion_picker.hpp"
#include "qt_settings.hpp"
#include "qt_settingsexpansion.hpp"
#include "qt_settingsmachine.hpp"

#include <algorithm>
#include <utility>
#include <QCheckBox>
#include <QComboBox>
#include <QSet>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/cdrom_interface.h>
#include <86box/ini.h>
#include <86box/config.h>
#include <86box/fdc_ext.h>
#include <86box/hdd.h>
#include <86box/fdd.h>
#include <86box/cdrom.h>
#include <86box/hdc.h>
#include <86box/isamem.h>
#include <86box/isarom.h>
#include <86box/machine.h>
#include <86box/mem.h>
#include <86box/nvr.h>
#include <86box/timer.h>
#include <86box/network.h>
#include <86box/pci.h>
#include <86box/rom.h>
#include <86box/scsi.h>
#include <86box/sound.h>
#include <86box/usb.h>
#include <86box/video.h>
#include <86box/vid_capture.h>
#include <86box/vid_8514a_device.h>
#include <86box/vid_xga_device.h>
#include <86box/vid_ps55da2.h>
#include <86box/isartc.h>
#include <86box/mcamem.h>
#include <86box/midi.h>
#include <86box/snd_mpu401.h>
#include <86box/novell_cardkey.h>
#include <86box/postcard.h>
}

#include "qt_card_catalog.hpp"

namespace Expansion {
using DeviceLookup = const device_t *(*) (int);
static int
captureControlSlot(const QByteArray &name)
{
    const auto *binding = cardBinding(name);
    return binding ? binding->captureSlot() : -1;
}

// The regular pages remain the source of device availability, instances
// and pending settings. A checkbox represents a single optional adapter.
struct Control {
    DeviceLookup    lookup     = nullptr;
    const device_t *single     = nullptr;
    int             configured = 0;
};

static Control
cardControl(const CardBinding &binding, int machine)
{
    const int i = binding.instance - 1;

    switch (binding.kind) {
        case CardKind::Video:
            return { video_card_getdevice, nullptr, gfxcard[i] };
        case CardKind::Voodoo:
            return { nullptr, &voodoo_device, voodoo_enabled };
        case CardKind::PowerVR:
            return { nullptr, &powervr_pcx_device, powervr_enabled };
        case CardKind::IBM8514:
            return { nullptr, machine_has_bus(machine, MACHINE_BUS_MCA) ? &ibm8514_mca_device : &gen8514_isa_device,
                     ibm8514_standalone_enabled };
        case CardKind::Xga:
            return { nullptr, &xga_device, xga_standalone_enabled };
        case CardKind::Da2:
            return { nullptr, &ps55da2_device, da2_standalone_enabled };
        case CardKind::Usb:
            return { usb_card_get_device, nullptr, usb_card_type };
        case CardKind::CdInterface:
            return { cdrom_interface_get_device, nullptr, cdrom_interface_current };
        case CardKind::Clock:
            return { isartc_get_device, nullptr, isartc_type };
        case CardKind::Post:
            return { nullptr, &postcard_device, postcard_enabled };
        case CardKind::Key:
            return { nullptr, &novell_keycard_device, novell_keycard_enabled };
        case CardKind::Midi:
            return { nullptr, machine_has_bus(machine, MACHINE_BUS_MCA) ? &mpu401_mca_device : &mpu401_device,
                     mpu401_standalone_enable };
        case CardKind::Floppy:
            // PC-98 always uses its native FDC, even with a stale PC card selection.
            if (IS_ARCH(machine, MACHINE_PC98))
                return {};
            return { fdc_card_getdevice, nullptr, fdc_current[0] };
        case CardKind::Sound:
            return { sound_card_getdevice, nullptr, sound_card_current[i] };
        case CardKind::Network:
            return { network_card_getdevice, nullptr, net_cards_conf[i].device_num };
        case CardKind::HardDisk:
            return { hdc_get_device, nullptr, hdc_current[i] };
        case CardKind::Scsi:
            return { scsi_card_getdevice, nullptr, scsi_card_current[i] };
        case CardKind::Memory:
            if (machine_has_bus(machine, MACHINE_BUS_MCA))
                return { mcamem_get_device, nullptr, mcamem_type[i] };
            return { isamem_get_device, nullptr, isamem_type[i] };
        case CardKind::Rom:
            return { isarom_get_device, nullptr, isarom_type[i] };
        case CardKind::Capture:
            // Capture cards are managed directly by the Routing page.
            return {};
    }
    Q_UNREACHABLE();
}

static const device_t *
cardAt(QComboBox *combo, const Control &control, int index)
{
    if (!control.lookup || (combo && (index < 0 || !combo->itemData(index).isValid())))
        return nullptr;
    const int       value  = combo ? combo->itemData(index).toInt() : control.configured;
    const device_t *device = value > 0 ? control.lookup(value) : nullptr;
    if (!device || !device->internal_name || !*device->internal_name || (device->flags & DEVICE_ONBOARD))
        return nullptr;
    const QByteArray id(device->internal_name);
    return id == "internal" || id == "none" || id.contains("_onboard") ? nullptr : device;
}

QString
cardIcon(const CardBinding *binding)
{
    if (!binding)
        return QStringLiteral("isa_memory");
    return QString::fromLatin1(cardStyle(binding->kind).icon);
}

bool
extender(const QByteArray &id)
{
    return id == pciBridge || id == isaRiser || id == ibm5161;
}

QString
adapterName(const QByteArray &id)
{
    if (id == ibm5161)
        return SettingsExpansion::tr("IBM 5161 Expansion Unit");
    return id == pciBridge ? SettingsExpansion::tr("DEC 21150 PCI bridge") : SettingsExpansion::tr("ISA expansion riser");
}

// Keep hard contradictions out, including profile-specific width, Pro
// and voltage restrictions. Prefer verified matches during slot assignment.
Match
compatible(const Physical &card, const Physical &socket)
{
    if (Expansion::fits(card, socket))
        return Match::Verified;
    if (card.bus != socket.bus || (card.bus != Bus::Pci && card.bus != Bus::Agp))
        return Match::No;
    if (card.pro && !socket.pro)
        return Match::No;
    if (card.width > socket.width && !card.narrower)
        return Match::No;
    if (card.voltages && socket.voltages && !(card.voltages & socket.voltages))
        return Match::No;
    return Match::BusOnly;
}

static QString
physicalName(Physical card)
{
    if (card.bus == Bus::Pci && !card.width)
        return QStringLiteral("PCI");
    Slot s;
    s.physical = card;
    return Expansion::slotName(s);
}

QString
cleanName(QString name)
{
    if (name.startsWith('[') && name.contains("] "))
        name = name.mid(name.indexOf("] ") + 2);
    return name.simplified();
}

// Read pending edits when the page exists, otherwise use the current machine configuration.
const device_t *
selectedCard(Settings *settings, const CardBinding &binding, QString *title)
{
    const device_t *device = nullptr;
    QString         name;

    if (binding.kind == CardKind::Capture) {
        const int type = settings->currentCaptureCard(binding.captureSlot());
        if (type > CAPTURE_CARD_NONE)
            device = capture_card_get_device(type);
    } else {
        const auto control = cardControl(binding, settings->currentMachine());
        const auto key     = QString::fromLatin1(binding.name);
        if (control.single) {
            auto *check = settings->findChild<QCheckBox *>(key);
            if (check ? check->isChecked() : control.configured != 0)
                device = control.single;
            if (title && check)
                name = check->text().remove('&');
        } else if (control.lookup) {
            auto *combo = settings->findChild<QComboBox *>(key);
            device      = cardAt(combo, control, combo ? combo->currentIndex() : -1);
            if (title && combo)
                name = cleanName(combo->currentText());
        }
    }
    if (!device || !device->internal_name)
        return nullptr;
    if (title)
        *title = name.isEmpty() ? cleanName(QString::fromUtf8(device->name)) : name;
    return device;
}

int
emptyCardSelection(const QByteArray &binding)
{
    // Removing the add-in card restores the machine default. Respect an
    // explicitly disabled controller when undoing an addition in Settings.
    const auto *control = cardBinding(binding);
    if (control && control->kind == CardKind::Floppy && fdc_current[0] != FDC_NONE)
        return FDC_INTERNAL;
    return 0;
}

// Keep card changes on the same path as the normal Settings pages so they
// update their dependent selectors before the board is refreshed.
bool
setCardSelection(Settings *settings, const QByteArray &id, const QVariant &value)
{
    if (id.isEmpty() || extender(id))
        return true;
    const auto *binding = cardBinding(id);
    if (!binding)
        return false;
    if (binding->kind == CardKind::Capture) {
        const int slot = binding->captureSlot();
        settings->setCaptureCard(slot, value.toInt());
        return settings->currentCaptureCard(slot) == value.toInt();
    }
    const auto name = QString::fromLatin1(id);
    if (auto *check = settings->findChild<QCheckBox *>(name)) {
        if (!check->isEnabled())
            return false;
        check->setChecked(value.toBool());
        return check->isChecked() == value.toBool();
    }
    auto *combo = settings->findChild<QComboBox *>(name);
    if (!combo || !combo->isEnabled())
        return false;
    const int index = combo->findData(value);
    if (index < 0)
        return false;
    combo->setCurrentIndex(index);
    return combo->currentData() == value;
}

QVariant
cardSelection(Settings *settings, const QByteArray &id)
{
    const int slot = captureControlSlot(id);
    if (slot >= 0)
        return settings->currentCaptureCard(slot);
    const auto name = QString::fromLatin1(id);
    if (auto *combo = settings->findChild<QComboBox *>(name))
        return combo->currentData();
    if (auto *check = settings->findChild<QCheckBox *>(name))
        return check->isChecked();
    return {};
}

} // namespace Expansion

using namespace Expansion;

QString
SettingsExpansion::assignedName(const QString &slot, Physical *physical, const device_t **device) const
{
    const auto a = assignments.value(slot);
    if (a.control.isEmpty())
        return {};
    if (extender(a.control)) {
        if (physical)
            *physical = a.control == pciBridge ? Physical { Bus::Pci, 32 } : Physical { Bus::Isa, 8 };
        return adapterName(a.control);
    }
    const auto *binding = cardBinding(a.control);
    if (!binding || (a.sliPartner && !sli))
        return {};
    QString     name;
    const auto *dev = selectedCard(settings, *binding, &name);
    if (!dev || a.card != QString::fromUtf8(dev->internal_name))
        return {};
    if (device)
        *device = dev;
    if (physical)
        *physical = Expansion::cardPhysical(a.card, dev->flags, layout.cardProfiles.value(a.card));
    return binding->kind == CardKind::Voodoo && sli ? tr("%1 (SLI)").arg(name) : name;
}

bool
SettingsExpansion::accepts5161(int row) const
{
    const auto &slot = layout.connectors[row];
    // The 5160's eighth slot requires a card-select response. The
    // extender does not supply it. The XT Model 286 is a 5162.
    const bool xt = machine == "ibmxt" || machine == "ibmxt86" || machine == "ibmxt_inboard386";
    return !(xt && row == 7) && slot.fixedCard.isEmpty() && Expansion::fits({ Bus::Isa, 8 }, slot.physical);
}

// Reconcile cards already configured in classic settings without altering
// their device controls. Explicit allocations always precede automatic ones.
void
SettingsExpansion::syncDevices()
{
    QVector<Slot> all;
    for (const auto &slot : layout.connectors)
        if (slot.fixedCard.isEmpty())
            all.append(slot);
    for (const auto &child : children)
        for (const auto &slot : child.connectors)
            if (slot.fixedCard.isEmpty())
                all.append(slot);
    // Both PCI cards belong to one device and share a single Display control.
    // Keep the partner distinct even if it precedes the original slot.
    QSet<QPair<QByteArray, bool>> used;
    QSet<QString>                 shared;
    const auto                    voodoo     = QString::fromUtf8(voodoo_device.internal_name);
    const auto                    voodooCard = Expansion::cardPhysical(voodoo, voodoo_device.flags, layout.cardProfiles.value(voodoo));
    for (const auto &slot : all) {
        auto a = assignments.value(slot.id);
        if (a.control.isEmpty())
            continue;
        if (used.contains({ a.control, a.sliPartner }) || assignedName(slot.id).isEmpty() || (a.control == voodooControl && compatible(voodooCard, slot.physical) == Match::No) || (!slot.bay.isEmpty() && shared.contains(slot.bay))) {
            assignments.remove(slot.id);
            continue;
        }
        used.insert({ a.control, a.sliPartner });
        if (!slot.bay.isEmpty())
            shared.insert(slot.bay);
    }
    auto place = [&](const Physical &card, const Assignment &a) {
        if (used.contains({ a.control, a.sliPartner }))
            return true;
        const Slot *best = nullptr;
        int         rank = 0;
        for (const auto &slot : all) {
            if (assignments.contains(slot.id) || shared.contains(slot.bay))
                continue;
            auto match = compatible(card, slot.physical);
            if (match == Match::No)
                continue;
            int value = (match == Match::Verified ? 4 : 1) + (card.bus == slot.physical.bus ? 2 : 0) + (card.width == slot.physical.width ? 1 : 0);
            if (value > rank) {
                rank = value;
                best = &slot;
            }
        }
        if (!best)
            return false;
        assignments.insert(best->id, a);
        if (!best->bay.isEmpty())
            shared.insert(best->bay);
        return true;
    };
    unplaced.clear();
    missingSliSlot = false;
    pciOverflow    = false;
    for (const auto &binding : cardBindings()) {
        if (sli && binding.kind == CardKind::Voodoo) {
            if (selectedCard(settings, binding))
                missingSliSlot = !place(voodooCard, { binding.name, voodoo }) || !place(voodooCard, { binding.name, voodoo, true });
            continue;
        }
        if (used.contains({ binding.name, false }))
            continue;
        QString     name;
        const auto *dev = selectedCard(settings, binding, &name);
        if (!dev || (dev->flags & DEVICE_ONBOARD))
            continue;
        const auto id   = QString::fromUtf8(dev->internal_name);
        const auto card = Expansion::cardPhysical(id, dev->flags, layout.cardProfiles.value(id));
        if (card.bus != Bus::Unknown && !place(card, { binding.name, id })) {
            unplaced.append(name);
            pciOverflow |= card.bus == Bus::Pci;
        }
    }
    pciOverflow |= missingSliSlot;
}

static bool
takesPciBridge(int machineId, const QString &machine)
{
    return machine_has_bus(machineId, MACHINE_BUS_PCI) && machine != "presario2240" && machine != "presario4500";
}

// The classic settings accept more PCI cards than there are slots, and the
// machine then starts with a bridge in the last one. Show it as a card, so
// that it is saved with the machine.
bool
SettingsExpansion::addOverflowBridge()
{
    if (!pciOverflow || !takesPciBridge(settings->currentMachine(), machine))
        return false;
    for (const auto &a : assignments)
        if (a.control == pciBridge)
            return false;
    const auto &connectors = layout.host().connectors;
    for (auto slot = connectors.crbegin(); slot != connectors.crend(); ++slot) {
        if (slot->physical.bus != Bus::Pci || !slot->fixedCard.isEmpty() || extender(assignments.value(slot->id).control))
            continue;
        assignments.insert(slot->id, { pciBridge, QString::fromLatin1(pciBridge) });
        return true;
    }
    return false;
}

void
SettingsExpansion::ensureCardPages()
{
    for (int page : { Settings::PAGE_DISPLAY, Settings::PAGE_SOUND, Settings::PAGE_NETWORK,
                      Settings::PAGE_PORTS, Settings::PAGE_STORAGE, Settings::PAGE_OTHER })
        settings->ensurePage(page);
}

int
SettingsExpansion::occupiedBay(const Expansion::Slot &slot) const
{
    if (slot.bay.isEmpty())
        return 0;
    auto find = [&](const Expansion::Layout &candidate) {
        for (int i = 0; i < candidate.connectors.size(); ++i) {
            const auto &other = candidate.connectors[i];
            if (other.bay == slot.bay && slot.id != other.id && assignments.contains(other.id))
                return candidate.slotNumber(i);
        }
        return 0;
    };
    if (int number = find(layout))
        return number;
    for (const auto &child : children)
        if (int number = find(child))
            return number;
    return 0;
}

// Probe for Add with no output vector. Use exactly the same eligibility
// checks as the picker, stopping at the first match before catalog lookup.
bool
SettingsExpansion::cardChoices(int boardIndex, int row, TreeCategory filter, QVector<CardChoice> *output) const
{
    if (boardIndex < 0 || boardIndex > children.size())
        return false;
    const auto &target = boardIndex ? children.at(boardIndex - 1) : layout;
    if (row < 0 || row >= target.connectors.size())
        return false;
    const auto &slot = target.connectors.at(row);
    const auto  old  = assignments.value(slot.id);
    if (!slot.fixedCard.isEmpty() || occupiedBay(slot) || (!output && !old.control.isEmpty()))
        return false;
    const auto accepts = [filter](TreeCategory category) {
        return filter == TreeCategory::Uncategorized || filter == category;
    };
    const auto machineId   = settings->currentMachine();
    const auto categoryFor = [](const CardBinding &binding) {
        const auto style = cardStyle(binding.kind);
        return CardCategory { QString::fromLatin1(style.category), tr(style.category), cardIcon(&binding) };
    };
    QSet<QString> seen;
    // For replacement, prefer the existing instance over any free instance.
    auto controls = cardBindings();
    if (!old.control.isEmpty())
        std::stable_partition(controls.begin(), controls.end(), [&](const CardBinding &c) { return c.name == old.control; });
    for (const auto &binding : std::as_const(controls)) {
        if (!accepts(cardStyle(binding.kind).treeCategory))
            continue;
        const auto control = cardControl(binding, machineId);
        if (!control.single && !control.lookup)
            continue;
        const auto category = output ? categoryFor(binding) : CardCategory {};
        const auto key      = QString::fromLatin1(binding.name);
        auto      *combo    = control.single ? nullptr : settings->findChild<QComboBox *>(key);
        auto      *check    = control.single ? settings->findChild<QCheckBox *>(key) : nullptr;
        const bool current  = binding.name == old.control;
        // The Display page has already applied the core's multi-adapter rules.
        // Offer its primary choices separately, never as additional adapters.
        const bool replacePrimary = binding.primaryVideo() && !current && combo && combo->currentData().toInt() != VID_NONE;
        if (control.single) {
            if (!check || !check->isEnabled() || (!current && check->isChecked()))
                continue;
        } else if (!combo || !combo->isEnabled())
            continue;
        // Internal is the default even on an XT. It occupies no slot, but
        // selecting an external FDC must replace it, never add a second one.
        const bool replaceFdc = binding.kind == CardKind::Floppy && combo->currentData().toInt() == FDC_INTERNAL;
        if (!control.single && !current && !replacePrimary && !replaceFdc && combo->currentData().toInt() != 0)
            continue;
        for (int i = 0; i < (control.single ? 1 : combo->count()); ++i) {
            const device_t *dev = control.single ? control.single : cardAt(combo, control, i);
            if (!dev || !dev->internal_name)
                continue;
            const QString id       = QString::fromUtf8(dev->internal_name);
            auto          physical = Expansion::cardPhysical(id, dev->flags, layout.cardProfiles.value(id));
            if (compatible(physical, slot.physical) == Match::No)
                continue;
            if (replacePrimary && i == combo->currentIndex())
                continue;
            if (!output)
                return true;
            const auto signature = (replacePrimary ? QStringLiteral("primary/") : category.id + "/") + id;
            if (seen.contains(signature))
                continue;
            seen.insert(signature);
            auto title = control.single ? check->text().remove('&') : cleanName(combo->itemText(i));
            if (sli && control.single == &voodoo_device)
                title = tr("%1 (SLI, two PCI slots)").arg(title);
            const auto meta = CardCatalog::lookup(id, title);
            output->append({ binding.name, category, id,
                             title,
                             physicalName(physical), meta.manufacturer, meta.chipset, meta.year,
                             control.single ? QVariant(true) : combo->itemData(i),
                             current && old.card == id,
                             replacePrimary ? cleanName(combo->currentText()) : QString(), dev, replaceFdc });
        }
    }
    if (!boardIndex || (layout.riser && hosts.at(boardIndex - 1).isEmpty())) {
        const CardCategory adapters { QStringLiteral("adapter"), tr("Expansion boards"), QStringLiteral("isa_memory") };
        const auto         unit = settings->machine->expansionUnit();
        if (accepts(TreeCategory::Bridges) && !boardIndex && accepts5161(row) && (unit == SettingsMachine::ExpansionUnit::Disabled || old.control == ibm5161)) {
            if (!output)
                return true;
            const auto id    = QString::fromLatin1(ibm5161);
            const auto title = adapterName(ibm5161);
            const auto meta  = CardCatalog::lookup(id, title);
            output->append({ ibm5161, adapters, id, title, tr("8-bit ISA"), meta.manufacturer, meta.chipset, meta.year, {}, old.control == ibm5161 });
        }
        const bool pci = slot.physical.bus == Bus::Pci;
        const bool isa = slot.physical.bus == Bus::Isa || slot.physical.bus == Bus::Eisa || slot.physical.bus == Bus::Vlb;
        if (accepts(cardStyle(CardKind::Capture).treeCategory) && pci && machine_has_bus(machineId, MACHINE_BUS_PCI)) {
            const auto *capture = cardBinding(old.control);
            if (!capture || capture->kind != CardKind::Capture) {
                capture = nullptr;
                for (const auto &candidate : cardBindings()) {
                    if (candidate.kind == CardKind::Capture && settings->currentCaptureCard(candidate.captureSlot()) == CAPTURE_CARD_NONE) {
                        capture = &candidate;
                        break;
                    }
                }
            }
            if (capture) {
                const auto &capBinding = capture->name;
                for (int type = CAPTURE_CARD_BT848; type < CAPTURE_CARD_COUNT; ++type) {
                    const device_t *dev = capture_card_get_device(type);
                    if (!dev || !dev->internal_name)
                        continue;
                    if (!output)
                        return true;
                    const QString cid   = QString::fromUtf8(dev->internal_name);
                    const QString title = cleanName(QString::fromUtf8(dev->name));
                    const auto    meta  = CardCatalog::lookup(cid, title);
                    output->append({ capBinding, categoryFor(*capture),
                                     cid, title, QStringLiteral("PCI"), meta.manufacturer, meta.chipset, meta.year,
                                     type, capBinding == old.control && old.card == cid });
                }
            }
        }
        const auto key    = pci ? pciBridge : isaRiser;
        bool       exists = false;
        for (auto it = assignments.cbegin(); it != assignments.cend(); ++it)
            if (it.key() != slot.id && it->control == key)
                exists = true;
        if (accepts(TreeCategory::Bridges) && !exists && ((pci && takesPciBridge(machineId, machine)) || (isa && machine_has_bus(machineId, MACHINE_BUS_ISA)))) {
            if (!output)
                return true;
            const auto id    = QString::fromLatin1(key);
            const auto title = adapterName(key);
            const auto meta  = CardCatalog::lookup(id, title);
            output->append({ key, adapters, id, title, pci ? "PCI" : "ISA", meta.manufacturer, meta.chipset, meta.year, {}, old.control == key });
        }
    }
    if (!output)
        return false;
    std::stable_sort(output->begin(), output->end(), [](const CardChoice &a, const CardChoice &b) {
        return a.category.title.localeAwareCompare(b.category.title) < 0;
    });
    return !output->isEmpty();
}
