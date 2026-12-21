/* Check that add-in PCI cards that remember a slot get it back, and what
   happens when they cannot. */
#include <stdio.h>
#include <86box/pci_slot_pin.h>

static int failed;

#define CHECK(cond)                                                    \
    do {                                                               \
        if (!(cond)) {                                                 \
            fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                            \
            failed++;                                                  \
        }                                                              \
    } while (0)

/* The ASUS P/I-P55T2P4: north bridge, four add-in slots, south bridge. */
static void
reset_slots(pci_pin_slot_t *s)
{
    static const pci_pin_slot_t layout[6] = {
        { 0, 0 },
        { 1, 1 },
        { 2, 1 },
        { 3, 1 },
        { 4, 1 },
        { 0, 0 }
    };

    for (int i = 0; i < 6; i++)
        s[i] = layout[i];
}

/* A network card that was in slot 2 stays there when a sound card that is
   added before it, and remembers nothing yet, comes along. */
static void
test_keeps_slot(void)
{
    pci_pin_slot_t slots[6];
    uint8_t        req[3] = { 1, 0, 2 }; /* video, new sound card, network */
    int            out[3];

    reset_slots(slots);
    CHECK(pci_pin_assign(slots, 6, req, 3, out) == 2);
    CHECK(out[0] == 1);
    CHECK(out[1] == -1); /* goes first-fit afterwards, to slot 3 */
    CHECK(out[2] == 2);
}

/* Two cards asking for the same slot: the first one added gets it. */
static void
test_duplicate(void)
{
    pci_pin_slot_t slots[6];
    uint8_t        req[2] = { 3, 3 };
    int            out[2];

    reset_slots(slots);
    CHECK(pci_pin_assign(slots, 6, req, 2, out) == 1);
    CHECK(out[0] == 3);
    CHECK(out[1] == -1);
}

/* A slot the machine does not have (after a machine change), or one that
   is not usable (taken, or kept for a bridge), is not given out. */
static void
test_missing_or_unusable(void)
{
    pci_pin_slot_t slots[6];
    uint8_t        req[2] = { 7, 4 };
    int            out[2];

    reset_slots(slots);
    slots[4].usable = 0;
    CHECK(pci_pin_assign(slots, 6, req, 2, out) == 0);
    CHECK(out[0] == -1);
    CHECK(out[1] == -1);
}

/* On-board entries have no slot number and never match. */
static void
test_no_request(void)
{
    pci_pin_slot_t slots[6];
    uint8_t        req[2] = { 0, 0 };
    int            out[2];

    reset_slots(slots);
    CHECK(pci_pin_assign(slots, 6, req, 2, out) == 0);
    CHECK((out[0] == -1) && (out[1] == -1));
}

int
main(void)
{
    test_keeps_slot();
    test_duplicate();
    test_missing_or_unusable();
    test_no_request();

    if (failed)
        return 1;

    printf("pci_slot_pin: all tests passed\n");
    return 0;
}
