/* The number that each network card is attached under, over hard resets.
 * network.c is included directly. The devices of the cards are empty: the
 * CMakeLists.txt takes their names from the list in network.c. */
#include "../../src/network/network.c"
#include "network_reset_devices.h"

#define CHECK(x)                                                          \
    do {                                                                  \
        if (!(x)) {                                                       \
            printf("%s:%d: check failed: %s\n", __func__, __LINE__, #x); \
            failures++;                                                   \
        }                                                                 \
    } while (0)

static int        failures;
static netcard_t *cards[NET_CARD_MAX + 1]; /* by the instance of the device; 1 is on-board */

const device_t device_none;
const device_t device_internal;
int            slirp_card_num = 2;
static int     slirp_nets[NET_CARD_MAX]; /* by the number of the card */

/* Each driver returns its own state, which tells the network of the card. */
static int null_net, slirp_net, switch_net;

static void *
null_init(UNUSED(const netcard_t *card), UNUSED(const uint8_t *mac), UNUSED(void *priv), UNUSED(char *error))
{
    return &null_net;
}

static void *
slirp_init(const netcard_t *card, UNUSED(const uint8_t *mac), UNUSED(void *priv), UNUSED(char *error))
{
    slirp_nets[card->card_num] = slirp_card_num++;
    return &slirp_net;
}

static void *
switch_init(UNUSED(const netcard_t *card), UNUSED(const uint8_t *mac), UNUSED(void *priv), UNUSED(char *error))
{
    return &switch_net;
}

static void
driver_close(UNUSED(void *priv))
{
}

const netdrv_t net_null_drv   = { .init = null_init, .close = driver_close };
const netdrv_t net_slirp_drv  = { .init = slirp_init, .close = driver_close };
const netdrv_t net_switch_drv = { .init = switch_init, .close = driver_close };
const netdrv_t net_pcap_drv;
const netdrv_t net_tap_drv;
const netdrv_t net_vde_drv;

int
net_pcap_prepare(UNUSED(netdev_t *devs))
{
    return 0;
}

int
net_tap_prepare(void)
{
    return -1;
}

int
net_vde_prepare(void)
{
    return -1;
}

mutex_t *
thread_create_mutex(void)
{
    return NULL;
}

void
thread_close_mutex(UNUSED(mutex_t *mutex))
{
}

int
thread_wait_mutex(UNUSED(mutex_t *mutex))
{
    return 1;
}

int
thread_release_mutex(UNUSED(mutex_t *mutex))
{
    return 1;
}

void
timer_add(UNUSED(pc_timer_t *timer), UNUSED(void (*callback)(void *priv)), UNUSED(void *priv), UNUSED(int start_timer))
{
}

void
timer_on_auto(UNUSED(pc_timer_t *timer), UNUSED(double period))
{
}

void
timer_stop(UNUSED(pc_timer_t *timer))
{
}

void
ui_sb_update_icon(UNUSED(int tag), UNUSED(int active))
{
}

void
ui_sb_update_icon_write(UNUSED(int tag), UNUSED(int write))
{
}

void
ui_sb_update_icon_state(UNUSED(int tag), UNUSED(int state))
{
}

int
ui_msgbox(UNUSED(int flags), UNUSED(char *message))
{
    return 0;
}

char *
plat_get_string(UNUSED(int id))
{
    return "%s";
}

void
pclog(UNUSED(const char *fmt), ...)
{
}

void
fatal(const char *fmt, ...)
{
    printf("%s", fmt);
    exit(1);
}

int
device_available(UNUSED(const device_t *dev))
{
    return 1;
}

int
device_has_config(UNUSED(const device_t *dev))
{
    return 0;
}

const char *
device_get_internal_name(UNUSED(const device_t *dev))
{
    return "";
}

/* A network card: attaches itself when it is added, as the real ones do. */
void *
device_add_inst(UNUSED(const device_t *dev), int inst)
{
    static uint8_t mac[6];

    return cards[inst] = network_attach(NULL, mac, NULL, NULL);
}

/* The order of pc_reset_hard_init(): an on-board controller is added with the
   machine, before network_reset() adds the other cards. */
static void
hard_reset(int onboard)
{
    for (int i = 1; i <= NET_CARD_MAX; i++) {
        if (cards[i] != NULL)
            netcard_close(cards[i]);
        cards[i] = NULL;
    }

    network_pre_reset();
    if (onboard)
        device_add_inst(&device_internal, 1);
    network_reset();
}

static void
check_cards(int onboard)
{
    CHECK(cards[1]->card_num == 0);
    CHECK(cards[1]->host_drv.priv == &slirp_net);
    CHECK(cards[2]->card_num == 1);
    CHECK(cards[2]->host_drv.priv == &switch_net);
    CHECK(cards[3]->card_num == 2);
    CHECK(cards[3]->host_drv.priv == &null_net);
    CHECK(cards[4]->card_num == 3);
    CHECK(cards[4]->host_drv.priv == &slirp_net);

    /* The networks are the same after each reset. network_reset() counts from 2
       again, so an on-board controller shares its number with the next card. */
    CHECK(slirp_nets[0] == 2);
    CHECK(slirp_nets[3] == (onboard ? 2 : 3));

    /* A card without a network is disconnected; the others are not. */
    CHECK(network_is_connected(0));
    CHECK(network_is_connected(1));
    CHECK(!network_is_connected(2));
    CHECK(network_is_connected(3));
}

int
main(void)
{
    net_cards_conf[0].net_type = NET_TYPE_SLIRP;
    net_cards_conf[1].net_type = NET_TYPE_NLSWITCH;
    net_cards_conf[2].net_type = NET_TYPE_NONE;
    net_cards_conf[3].net_type = NET_TYPE_SLIRP;
    for (int i = 0; i < 4; i++)
        net_cards_conf[i].device_num = NET_INTERNAL + 1 + i;

    /* Four cards in slots, then the first one on the board. */
    for (int onboard = 0; onboard <= 1; onboard++) {
        if (onboard)
            net_cards_conf[0].device_num = NET_INTERNAL;
        for (int i = 0; i < 3; i++) {
            hard_reset(onboard);
            check_cards(onboard);
        }
    }

    if (!failures)
        puts("Network reset tests passed");
    return failures != 0;
}
