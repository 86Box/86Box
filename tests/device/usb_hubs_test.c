#undef NDEBUG
#include <assert.h>
#include <string.h>

#include "../../src/usb.c"

static int mutex_storage;
static char flash_from[USB_PORT_LABEL];
static char flash_to[USB_PORT_LABEL];
static int warnings;
int usb_hub_type[USB_HUB_MAX] = { 1, 1 };

mutex_t *thread_create_mutex(void) { return (mutex_t *) &mutex_storage; }
void thread_close_mutex(UNUSED(mutex_t *mutex)) {}
int thread_wait_mutex(UNUSED(mutex_t *mutex)) { return 0; }
int thread_release_mutex(UNUSED(mutex_t *mutex)) { return 0; }
void warning(UNUSED(const char *fmt), ...) { warnings++; }

int
usb_flash_dev_info(UNUSED(const usb_dev_t *dev), UNUSED(char *fn), UNUSED(int n), UNUSED(uint8_t *wp))
{
    return 0;
}

void
usb_flash_cfg_rehome(const char *from, const char *to)
{
    snprintf(flash_from, sizeof(flash_from), "%s", from);
    snprintf(flash_to, sizeof(flash_to), "%s", to);
}

static void
set_irq(UNUSED(void *priv), UNUSED(int level))
{
}

static int
hub_ports(UNUSED(usb_dev_t *dev))
{
    return 4;
}

static usb_dev_t *
hub_port_dev(usb_dev_t *dev, int port)
{
    return ((usb_dev_t **) dev->priv)[port];
}

int
main(void)
{
    static const usb_dev_ops_t hub_ops = { .n_ports = hub_ports, .port_dev = hub_port_dev };
    static const usb_dev_ops_t device_ops = { 0 };
    usb_dev_t *children[2][4] = { { 0 } };
    usb_dev_t hubs[2] = { 0 };
    usb_dev_t devices[2] = { 0 };
    uhci_t uhci = { 0 };
    ohci_t ohci = { 0 };
    usb_t controller = { 0 };
    usb_port_info_t ports[USB_PORTS_MAX];
    char port[USB_PORT_LABEL];
    int n;

    assert(USB_PORTS_MAX >= 11);
    controller.uhci = &uhci;
    controller.ohci = &ohci;
    ohci.set_irq = set_irq;
    ohci.ports = ohci.ndp = 3;
    usb_hcs[0] = &controller;

    for (int i = 0; i < 2; i++) {
        hubs[i].name = "USB Hub";
        hubs[i].ops = &hub_ops;
        hubs[i].priv = children[i];
        hubs[i].port = &ohci.port[i];
        ohci.port[i].usb = &hubs[i];
        usb_slots[i].dev = &hubs[i];
        devices[i].name = "Device";
        devices[i].ops = &device_ops;
        devices[i].port = &children[i][0];
        devices[i].parent = &hubs[i];
        children[i][0] = &devices[i];
        usb_slots[USB_HUB_MAX + i].dev = &devices[i];
    }

    assert(!strcmp(usb_slot_internal_name(0), "usb_hub_4port"));
    assert(!strcmp(usb_slot_internal_name(1), "usb_hub_4port_2"));
    usb_slots_update();
    n = usb_ports_get(ports, USB_PORTS_MAX);
    assert(n == 11);
    assert(!strcmp(ports[0].label, "1") && ports[0].slot == 0);
    assert(!strcmp(ports[1].label, "1.1") && ports[1].slot == USB_HUB_MAX);
    assert(!strcmp(ports[5].label, "2") && ports[5].slot == 1);
    assert(!strcmp(ports[6].label, "2.1") && ports[6].slot == USB_HUB_MAX + 1);

    usb_slot_move(1, "3");
    usb_slot_port(USB_HUB_MAX, port);
    assert(!strcmp(port, "1.1"));
    usb_slot_port(USB_HUB_MAX + 1, port);
    assert(!strcmp(port, "3.1"));
    assert(!strcmp(flash_from, "2") && !strcmp(flash_to, "3"));
    assert(usb_hub_port_reserved(0, "3"));

    usb_slot_move(1, "4");
    usb_slot_port(USB_HUB_MAX + 1, port);
    assert(!strcmp(port, "4.1"));
    assert(!strcmp(flash_from, "3") && !strcmp(flash_to, "4"));

    usb_slot_want(0, 0);
    assert(!usb_slot_wanted(0) && usb_slot_wanted(1));
    ohci.port[0].usb = NULL;
    hubs[0].port = NULL;
    hubs[0].home_port = &ohci.port[0];
    usb_slots_update();
    assert(usb_hub_port_reserved(1, "1"));
    assert(!usb_hub_port_reserved(0, "1"));
    assert(!usb_hub_root_available(&hubs[1], &ohci.port[0]));
    assert(usb_hub_root_available(&hubs[0], &ohci.port[0]));
    assert(usb_hub_root_available(&devices[0], &ohci.port[0]));
    usb_slot_move(1, "1");
    assert(warnings == 1);
    usb_slot_port(1, port);
    assert(!strcmp(port, "4"));
    usb_slot_want(0, 1);
    assert(usb_slot_wanted(0) && usb_slot_wanted(1));
    return 0;
}
