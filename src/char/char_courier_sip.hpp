/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          A telephone line from a SIP server, for the built-in Courier.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#ifndef CHAR_COURIER_SIP_HPP
#define CHAR_COURIER_SIP_HPP

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>

/* The address of a computer. Looking up a name can take many seconds, and cannot be
   stopped, so that is done on a thread that nothing has to wait for. */
class HostLookup {
public:
    explicit HostLookup(const std::string &host);

    bool done() const { return found->done; }
    /* As text, once it is done, and empty if there is none. */
    const std::string &address() const { return found->address; }

private:
    struct Found {
        std::atomic<bool> done { false };
        std::string       address;
    };
    std::shared_ptr<Found> found;
};

class SipLine {
public:
    struct Account {
        std::string server; /* host or host:port, also of a telephone without a server */
        std::string user;   /* none: it does not register */
        std::string password;
        int         port = 0; /* its own, 0 for any */
        bool        alaw = false; /* the law it asks for first */
        bool        octets = false; /* it can have calls that are not sound, see clear() */
    };
    enum State {
        IDLE,
        CALLING, /* silence, or what the far end sends */
        RINGING, /* it rings there, and sends no sound for that */
        TALKING,
        FAILED,
        ENDED /* by the far end */
    };

    /* bell is set while the line rings. */
    SipLine(const Account &account, std::atomic<bool> &bell);
    ~SipLine();

    /* clear is for a call with octets that are not sound. */
    void call(const std::string &number, bool clear = false);
    /* Takes the call that rings. If it is gone the state is ENDED. */
    void  answer();
    void  hang_up();
    /* Refuses the call that rings, as one that this end cannot have. */
    void  refuse();
    /* Whether the call that rings or is up is one with octets, by RFC 4040. */
    bool  clear();
    /* The SIP status that refused the last call, 0 if there was no answer. */
    int   refusal();
    /* The number of the call that rings, "P" if it is withheld, or nothing. */
    std::string caller();
    State state();
    /* As many samples each way, with G.711's full scale, or octets. Waits for the far end's,
       which keeps to its own clock, but not long if there are none. Returns whether
       there were, and so whether this took the time that they last. */
    bool exchange(const int16_t *from, int16_t *to, size_t len);
    /* COURIER_ACCOUNT_*, at any time. */
    int registration() const;
    /* No more of that. */
    void quit();

private:
    struct Work;
    std::unique_ptr<Work> work;
};

#endif
