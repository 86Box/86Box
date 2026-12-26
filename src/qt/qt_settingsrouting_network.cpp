/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Network tab of Routing. The connections belong to the Network, PCMCIA
   and Ports pages: this shows and changes the choices there, and saves nothing. */
#include "qt_deviceconfig.hpp"
#include "qt_settingsinputrouting.hpp"
#include "qt_settings_completer.hpp"
#include "qt_settingsnetwork.hpp"
#include "qt_settingspcmcia.hpp"
#include "qt_settingsports.hpp"
#include <QApplication>
#include <QFontMetrics>
#include <algorithm>
#include <cstring>

extern "C" {
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/char.h>
#include <86box/timer.h>
#include <86box/thread.h>
#include <86box/network.h>
}

using namespace InputGraph;

namespace {
/* Node::hardwareSlot of a card: its entry in net_cards_conf, or a modem's COM port. */
constexpr int ModemSlotBase = NET_CONF_MAX;
/* PCap lists the connected host interfaces, and others up to this many. */
constexpr int ShortInterfaceList = 2;
constexpr int MinWidth = 146, MaxWidth = 300;

bool
isPlip(int card)
{
    const char *name = network_card_get_internal_name(card);

    return name && !strcmp(name, "plip");
}

QString
interfaceName(int intf)
{
    return QCoreApplication::translate("SettingsNetwork", network_devs[intf].description);
}
}

void
SettingsInputRouting::setNetworkPages(SettingsNetwork *cards, SettingsPcmcia *sockets, SettingsPorts *ports)
{
    networkCards = cards;
    pcCards      = sockets;
    modems       = ports;
    refreshNetwork();
}

NetworkLink
SettingsInputRouting::networkLink(int slot) const
{
    if (slot >= ModemSlotBase)
        return { NET_TYPE_SLIRP };

    NetworkLink link = (slot < NET_CARD_MAX) ? networkCards->link(slot) : pcCards->link(slot - NET_CARD_MAX);
    /* As network_attach() does. */
    if (slirpOnly(slot) && (link.type >= NET_TYPE_PCAP))
        link = { NET_TYPE_SLIRP };
    return link;
}

bool
SettingsInputRouting::slirpOnly(int slot) const
{
    return (slot >= ModemSlotBase) || ((slot < NET_CARD_MAX) && isPlip(networkCards->netCard(slot)));
}

void
SettingsInputRouting::refreshNetwork()
{
    if (!networkCards)
        return;
    nodes.clear();
    networkWires.clear();

    const auto addCard = [this](int slot, const QString &name, const QString &place) {
        const int id   = addNode(NetworkCard, QPointF(16, 16 + nodes.size() * 80), name);
        auto     *card = node(id);
        const auto link = networkLink(slot);

        card->hardwareSlot = slot;
        card->secondary    = slot >= ModemSlotBase      ? tr("%1 · SLiRP, fixed").arg(place) :
                             link.type == NET_TYPE_NONE ? tr("%1 · Not connected").arg(place) :
                             link.netboot               ? tr("%1 · TFTP boot").arg(place) :
                             slirpOnly(slot)            ? tr("%1 · SLiRP only").arg(place) : place;
    };
    for (int i = 0; i < NET_CARD_MAX; i++)
        if (networkCards->netCard(i) != NET_NONE)
            addCard(i, networkCards->netCardName(i), tr("Card %1").arg(i + 1));
    for (int s = 0; s < NET_CONF_MAX - NET_CARD_MAX; s++)
        if (const auto name = pcCards->netCardName(s); !name.isEmpty())
            addCard(NET_CARD_MAX + s, QStringLiteral("[PCMCIA] ") + name, tr("Socket %1").arg(QChar('A' + s)));
    for (int port : modems->modemPorts())
        addCard(ModemSlotBase + port, DeviceConfig::DeviceName(&char_modem_device, nullptr, 1), tr("COM%1").arg(port + 1));

    const Nodes cards = nodes;
    int         y     = 16;
    const auto  uses  = [&](int type) {
        return std::any_of(cards.cbegin(), cards.cend(), [&](const Node &card) { return networkLink(card.hardwareSlot).type == type; });
    };
    const auto addHost = [&](int type, const QString &name, const QString &note) {
        auto *host         = node(addNode(NetworkHost, QPointF(326, y), name));
        host->hardwareSlot = type;
        host->secondary    = note;
        y += 80;
        return host;
    };

    pcapInterfaces.clear();
    if (network_ndev > 1) {
        for (const auto &card : cards) {
            const auto link = networkLink(card.hardwareSlot);
            if ((link.type == NET_TYPE_PCAP) && !pcapInterfaces.contains(link.intf))
                pcapInterfaces.append(link.intf);
        }
        /* Entry 0 is "None": there only while a card has it. */
        int listed = pcapInterfaces.size() - pcapInterfaces.count(0);
        for (int i = 1; i < network_ndev; i++) {
            if (pcapInterfaces.contains(i) || (!allInterfaces && (listed >= ShortInterfaceList)))
                continue;
            pcapInterfaces.append(i);
            listed++;
        }
        std::sort(pcapInterfaces.begin(), pcapInterfaces.end());
        auto *host = addHost(NET_TYPE_PCAP, QStringLiteral("PCap"), tr("Host interfaces"));
        for (int i : pcapInterfaces)
            host->sockets.append(interfaceName(i));
        if (network_ndev - 1 > ShortInterfaceList)
            host->link = allInterfaces ? tr("Show less") : tr("Show all");
        y += (host->sockets.size() + !host->link.isEmpty()) * 20;
    }
    addHost(NET_TYPE_NLSWITCH, QCoreApplication::translate("SettingsNetwork", "Local Switch"), tr("Shared with VMs on your network"));
    addHost(NET_TYPE_SLIRP, QStringLiteral("SLiRP"), tr("A separate network for each card"));
    /* These need a name, which is given on the page of the card. */
    const QString named = tr("Set up in Properties");
    if (uses(NET_TYPE_VDE))
        addHost(NET_TYPE_VDE, QStringLiteral("VDE"), named);
    if (uses(NET_TYPE_TAP))
        addHost(NET_TYPE_TAP, QStringLiteral("TAP"), named);
    if (uses(NET_TYPE_NRSWITCH))
        addHost(NET_TYPE_NRSWITCH, QCoreApplication::translate("SettingsNetwork", "Remote Switch"), named);

    /* One width for each side, for its longest text. */
    const auto fit = [this](Kind kind) {
        auto bold = QApplication::font();
        bold.setBold(true);
        const QFontMetrics title(bold), text(QApplication::font());
        int                width = MinWidth;
        for (const auto &item : nodes) {
            if (item.kind != kind)
                continue;
            width = qMax(width, title.horizontalAdvance(item.value) + 30);
            for (const auto &line : item.sockets + QStringList { item.secondary })
                width = qMax(width, text.horizontalAdvance(line) + 30);
        }
        width = qMin(width, MaxWidth);
        for (auto &item : nodes)
            if (item.kind == kind)
                item.blockWidth = width;
        return width;
    };
    const int left = fit(NetworkCard);
    fit(NetworkHost);
    for (auto &item : nodes)
        if (item.kind == NetworkHost)
            item.position.setX(16 + left + 165);

    for (const auto &card : cards) {
        const auto link = networkLink(card.hardwareSlot);
        for (const auto &host : nodes) {
            if ((host.kind != NetworkHost) || (host.hardwareSlot != link.type))
                continue;
            const bool pcap  = link.type == NET_TYPE_PCAP;
            const bool modem = card.hardwareSlot >= ModemSlotBase;
            const bool here  = pcap || (link.type == NET_TYPE_SLIRP) || (link.type == NET_TYPE_NLSWITCH);
            networkWires.append({ card.id, host.id, pcap ? int(pcapInterfaces.indexOf(link.intf)) : 0,
                                  modem, modem || !here,
                                  (pcap && !link.intf) ? QCoreApplication::translate("SettingsNetwork",
                                      "When \"None\" is selected, the network card will not be used.") : QString() });
        }
    }

    if (!node(selected))
        selected = 0;
    rebuildScene();
}

bool
SettingsInputRouting::canConnectNetwork(int source, int destination, int port) const
{
    const auto *card = InputGraph::find(nodes, source);
    const auto *host = InputGraph::find(nodes, destination);

    if (!card || !host || (card->kind != NetworkCard) || (host->kind != NetworkHost) || (card->hardwareSlot >= ModemSlotBase))
        return false;
    if (slirpOnly(card->hardwareSlot))
        return host->hardwareSlot == NET_TYPE_SLIRP;
    if (host->hardwareSlot == NET_TYPE_PCAP)
        return pcapInterfaces.value(port) > 0;
    return (host->hardwareSlot == NET_TYPE_SLIRP) || (host->hardwareSlot == NET_TYPE_NLSWITCH);
}

void
SettingsInputRouting::connectNetwork(int source, int destination, int port)
{
    const auto *card = InputGraph::find(nodes, source);
    const auto *host = InputGraph::find(nodes, destination);

    if (!card || !host)
        return;
    if (!canConnectNetwork(source, destination, port)) {
        setStatus(card->hardwareSlot >= ModemSlotBase ? tr("A modem always uses SLiRP.") :
                  slirpOnly(card->hardwareSlot)       ? tr("This card can only use SLiRP.") :
                                                        tr("Choose this connection in the properties of the card."));
        return;
    }
    selected = source;
    setNetworkLink(card->hardwareSlot, host->hardwareSlot, host->hardwareSlot == NET_TYPE_PCAP ? pcapInterfaces.value(port) : 0);
}

void
SettingsInputRouting::disconnectNetwork(int source)
{
    const auto *card = InputGraph::find(nodes, source);

    if (card && (card->kind == NetworkCard) && (card->hardwareSlot < ModemSlotBase))
        setNetworkLink(card->hardwareSlot, NET_TYPE_NONE, 0);
}

void
SettingsInputRouting::setNetworkLink(int slot, int type, int intf)
{
    if (slot < NET_CARD_MAX)
        networkCards->setLink(slot, type, intf);
    else
        pcCards->setLink(slot - NET_CARD_MAX, type, intf);
    setStatus();
    refreshNetwork();
}

void
SettingsInputRouting::toggleInterfaces()
{
    allInterfaces = !allInterfaces;
    refreshNetwork();
}

void
SettingsInputRouting::editNetworkCard(int id)
{
    const auto *card = InputGraph::find(nodes, id);

    if (!card || (card->kind != NetworkCard))
        return;
    if (card->hardwareSlot >= ModemSlotBase)
        modems->configureModem(card->hardwareSlot - ModemSlotBase);
    else if (card->hardwareSlot >= NET_CARD_MAX)
        emit pcCardSettingsRequested(card->hardwareSlot - NET_CARD_MAX);
    else
        emit networkCardSettingsRequested(card->hardwareSlot);
}
