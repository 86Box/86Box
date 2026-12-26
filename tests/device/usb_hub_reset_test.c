#undef NDEBUG
#include <assert.h>

#include "../../src/usb_hub.c"

const device_t device_none = { 0 };
static int instances[USB_HUB_MAX];
static int count;

void timer_stop(UNUSED(pc_timer_t *timer)) { abort(); }
void timer_disable(UNUSED(pc_timer_t *timer)) { abort(); }
void timer_on_auto(UNUSED(pc_timer_t *timer), UNUSED(double period)) { abort(); }
void timer_add(UNUSED(pc_timer_t *timer), UNUSED(void (*callback)(void *)), UNUSED(void *priv), UNUSED(int start)) { abort(); }
void usb_dev_bus_reset(UNUSED(usb_dev_t *dev)) { abort(); }
void usb_dev_init(UNUSED(usb_dev_t *dev)) { abort(); }
void usb_dev_add(UNUSED(usb_dev_t *dev), UNUSED(const device_t *info)) { abort(); }
void usb_dev_remove(UNUSED(usb_dev_t *dev)) { abort(); }
int usb_dev_suspended(UNUSED(const usb_dev_t *dev)) { abort(); }
void usb_resume_upstream(UNUSED(usb_dev_t *dev)) { abort(); }
const char *device_get_internal_name(const device_t *dev) { return dev->internal_name; }

void *
device_add_inst(UNUSED(const device_t *dev), int instance)
{
    instances[count++] = instance;
    return NULL;
}

int
main(void)
{
    usb_hub_type[1] = 1;
    usb_hub_reset();
    assert(count == 1 && instances[0] == 2);

    count = 0;
    usb_hub_type[0] = 1;
    usb_hub_reset();
    assert(count == 2 && instances[0] == 1 && instances[1] == 2);

    count = 0;
    usb_hub_type[1] = 0;
    usb_hub_reset();
    assert(count == 1 && instances[0] == 1);

    count = 0;
    usb_hub_type[0] = usb_hub_type[1] = 0;
    usb_hub_reset();
    assert(count == 0);
    return 0;
}
