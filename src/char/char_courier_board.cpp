/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem, run inside 86Box.
 *
 *          courieremulib is the modem. This gives it a thread, which follows
 *          the emulated machine's clock, a file for its settings, and a
 *          telephone line. The line goes to a small exchange that all the
 *          modems of the machine share, so that they can call each other.
 *          Calls to any other number can go on to the software modem, which
 *          has the internet, Telnet and the like behind it.
 *
 *          Exchanges find each other by listening on one of a few ports, and
 *          ask all of those for a number that they do not have. A connection
 *          carries one call. Its samples go one for one here as well, so the
 *          faster machine waits for the other.
 *
 *          To save time on the host, both modems of a call can be stopped once
 *          they have connected, and the data passed on without them. They have
 *          had none of it by then, and stop with the same number of samples
 *          sent each way, so they can go on later as if nothing had been.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

extern "C" {
#include <86box/86box.h>
#include <86box/mem.h>
#include <86box/nvr.h>
#include <86box/plat.h>
#include <86box/plat_netsocket.h>
#include <86box/rom.h>
}
#include <86box/char_courier.h>
#include <86box/char_courier_board.h>
#include <86box/modem/modem_softmodem.h>

#include "char_courier_sip.hpp"
#include "courier/courieremulib.h"
#include "courier/telephone.hpp"

namespace {

constexpr int BLOCK = 8; /* samples in a millisecond */

/* The software modem's line is digital, with G.711's full scale for its own.
   That is 5.6 dB below the full scale of courieremulib's. */
constexpr double TO_G711   = 1.90;
constexpr double FROM_G711 = 0.526;

int16_t
scale(int16_t sample, double by)
{
    return int16_t(std::clamp(sample * by, -32767.0, 32767.0));
}

/* An octet of A-law, which is how an ISDN line has sound, with G.711's full scale. */
int16_t
alaw_decode(int16_t octet)
{
    const int code    = octet ^ 0x55;
    const int segment = (code >> 4) & 7;
    int       value   = ((code & 15) << 4) + 8;

    if (segment)
        value = (value + 0x100) << (segment - 1);
    return int16_t((code & 0x80) ? value : -value);
}

int16_t
alaw_encode(int16_t sample)
{
    const int mask    = (sample < 0) ? 0x55 : 0xd5;
    const int value   = ((sample < 0) ? -(sample + 1) : sample) >> 3;
    int       segment = 0;

    while (value >= (0x20 << segment))
        segment++;
    return int16_t(((segment << 4) | ((value >> std::max(segment, 1)) & 15)) ^ mask);
}

/* A call from a line that is not digital, as one that is has it. */
constexpr courier_isdn_call_t SOUND = { {}, COURIER_BEARER_AUDIO, 0, {}, 0 };

bool
is_data(const courier_isdn_call_t &call)
{
    return (call.bearer == COURIER_BEARER_DATA) || (call.bearer == COURIER_BEARER_DATA_56K);
}

/* A telephone exchange. Each line is stepped by its own modem's thread. */
class Exchange {
public:
    struct Line {
        std::string number;
        /* The software modem, if calls can go there, and its number for the
           internet. It lives on the machine's thread, see serve(). */
        modem_softmodem_t *outside = nullptr;
        std::string        internet;
        std::unique_ptr<SipLine> sip; /* or a line from a SIP server */
        bool               paced = false; /* the last step took as long as a millisecond of its sound */
        std::atomic<bool>  bell { false }; /* it has a call for this line */
        bool               direct = false; /* data need not go through the modems */
        const courier_board::CountryTones *sound = &courier_board::country_tones(""); /* of its modem's country */
        bool               russian = false; /* who calls is said when the modem asks */
        bool               linked = false; /* to the exchanges of other machines */
        std::vector<std::string> hosts;    /* other computers to look for those on */
        /* An ISDN line: what step() has for it is the octets of its B channel. By
           G.711 they are A-law in a call with sound, whatever the other end has. */
        bool               digital = false;

    private:
        friend class Exchange;
        enum State { ON_HOOK, RINGING, DIAL_TONE, DIALING, CALLING, BUSY, TALKING, LEFT, OUTSIDE, ASKING, REMOTE, SERVICE } state = ON_HOOK;
        Line                       *peer    = nullptr;
        uint64_t                    time    = 0; /* samples */
        uint64_t                    since   = 0; /* when the state began */
        uint64_t                    last    = 0; /* when the last digit ended */
        bool                        loop    = false;
        uint64_t                    turned  = 0; /* when the loop last changed */
        int                         pulses  = 0;
        std::string                 dialed;
        std::deque<int16_t>         heard; /* from the other end */
        std::vector<int16_t>        said;  /* to the outside */
        bool                        connected = false; /* to the outside */
        bool                        there     = false; /* the far end of a call by SIP */
        uint64_t                    rang      = 0;     /* when bell last was on */
        std::string                 caller;            /* the number, if known; "P" if withheld */
        bool                        told      = false; /* of who calls, in this call */
        std::vector<int16_t>        id;                /* that, as sound */
        bool                        answered  = false; /* this end was called */
        int                         pause     = 0;     /* ms before that, once asked */
        courier_board::RussianRequest request;
        std::deque<uint8_t>         to_modem;          /* data, without the modems */
        std::deque<uint8_t>         to_outside;
        bool                        refused   = false; /* the modems carry this call */
        bool                        ready     = false; /* connected, and nothing to do */
        bool                        stopped   = false;
        bool                        online    = false; /* the software modem likewise */
        uint64_t                    stop      = 0;     /* samples into the call, or 0 */
        bool                        remote     = false; /* in a call with another machine */
        bool                        far_direct = false; /* whose modem has direct as well */
        bool                        far_ready  = false;
        uint64_t                    ready_at     = 0;
        uint64_t                    far_ready_at = 0;
        bool                        asked        = false; /* while ASKING */
        uint32_t                    asked_at     = 0;
        std::vector<HostLookup>     lookups; /* of those hosts */
        courier_board::DtmfReceiver receiver;
        courier_isdn_call_t         wants {};              /* what a digital line's call is for */
        unsigned                    cause = 0;             /* why it did not get it, by Q.850 */

        bool data() const { return digital && is_data(wants); }

        void enter(State next)
        {
            state = next;
            since = time;
            asked = false;
            lookups.clear();
        }

        void ring(const std::string &from, const courier_isdn_call_t &call = SOUND)
        {
            wants  = call;
            caller = from;
            told   = false;
            id.clear();
            enter(RINGING);
        }

        /* At the start of a call. */
        void clear_direct()
        {
            to_modem.clear();
            to_outside.clear();
            refused = ready = stopped = online = far_ready = false;
            stop    = 0;
        }
    };

    Line *attach(const std::string &number)
    {
        std::lock_guard<std::mutex> lock(mutex);
        lines.emplace_back();
        lines.back().number = number;
        return &lines.back();
    }

    void detach(Line *line)
    {
        std::lock_guard<std::mutex> lock(mutex);
        hang_up(*line);
        const bool linked = line->linked;
        line->linked      = false;
        if (linked)
            unlink(*line);
        lines.remove_if([line](const Line &l) { return &l == line; });
        changed.notify_all();
    }

    /* Somebody has answered. For the line's own thread. */
    bool in_call(const Line &line)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return (line.state == Line::TALKING) || ((line.state == Line::OUTSIDE) && line.connected) ||
               (line.state == Line::REMOTE) || ((line.state == Line::SERVICE) && line.there);
    }

    /* In a call through a SIP server, whose other end does not wait. For the line's
       own thread. */
    bool in_service(const Line &line)
    {
        std::lock_guard<std::mutex> lock(mutex);
        return line.state == Line::SERVICE;
    }

    /* A millisecond of one line. Returns whether its bell is ringing. */
    bool step(Line &line, bool off_hook, const int16_t *from, int16_t *to, const std::atomic<bool> &quit)
    {
        std::unique_lock<std::mutex> lock(mutex);

        std::fill_n(to, BLOCK, silence(line));
        line.time += BLOCK;
        line.paced = false;
        hook(line, off_hook);

        const uint64_t in = line.time - line.since;
        switch (line.state) {
            case Line::ON_HOOK:
                if (line.bell) {
                    if (!rung(line))
                        line.told = false;
                    line.rang = line.time;
                } else if (line.sip && !line.told && rung(line) && ((line.time - line.rang) > SECOND / 2)) {
                    line.caller = line.sip->caller();
                    say_caller(line);
                }
                send_id(line, to);
                return line.bell;
            case Line::RINGING:
                if (!line.told && (in > line.sound->ring.first() + SECOND / 2))
                    say_caller(line);
                send_id(line, to);
                return line.sound->ring.on(in);
            case Line::DIAL_TONE:
            case Line::DIALING:
                for (int i = 0; i < BLOCK; i++)
                    if (const char digit = line.receiver.listen(from[i]))
                        dial(line, digit);
                if (line.state == Line::DIAL_TONE) {
                    if (in > SECOND / 5)
                        tone(line.sound->dial, in - SECOND / 5, to);
                } else if ((line.state == Line::DIALING) && !line.pulses && ((line.time - line.last) > 3 * SECOND)) {
                    if (line.linked)
                        line.enter(Line::ASKING);
                    else
                        not_here(line);
                }
                break;
            case Line::ASKING: /* serve_links() takes it from here */
                break;
            case Line::CALLING:
                tone(line.sound->ring, in, to);
                break;
            case Line::BUSY:
                tone(line.sound->busy, in, to);
                break;
            case Line::TALKING:
                /* Both ends go at the machine's pace but not in step. Waiting
                   for the other keeps every sample, which modems need. */
                for (int i = 0; i < BLOCK; i++)
                    line.peer->heard.push_back(carry(line, *line.peer, from[i]));
                changed.notify_all();
                while ((line.state == Line::TALKING) && (line.heard.size() < BLOCK) && !quit)
                    changed.wait_for(lock, std::chrono::milliseconds(50));
                if (line.heard.size() >= BLOCK) {
                    std::copy_n(line.heard.begin(), BLOCK, to);
                    line.heard.erase(line.heard.begin(), line.heard.begin() + BLOCK);
                }
                break;
            case Line::OUTSIDE:
                for (int i = 0; i < BLOCK; i++)
                    line.said.push_back(line.digital ? alaw_decode(from[i]) : scale(from[i], LOSS * TO_G711));
                while ((line.heard.size() < BLOCK) && !quit)
                    changed.wait_for(lock, std::chrono::milliseconds(50));
                if (line.heard.size() >= BLOCK) {
                    for (int i = 0; i < BLOCK; i++)
                        to[i] = line.digital ? alaw_encode(line.heard[i]) : scale(line.heard[i], LOSS * FROM_G711);
                    line.heard.erase(line.heard.begin(), line.heard.begin() + BLOCK);
                }
                break;
            case Line::REMOTE: {
                for (int i = 0; i < BLOCK; i++)
                    line.said.push_back(line.digital ? scale(alaw_decode(from[i]), LOSS * FROM_G711) : int16_t(from[i] * LOSS));
                const auto patience = std::chrono::steady_clock::now() + std::chrono::seconds(5);
                while ((line.state == Line::REMOTE) && (line.heard.size() < BLOCK) && !quit) {
                    changed.wait_for(lock, std::chrono::milliseconds(50));
                    /* Paused, or gone without a word. */
                    if ((line.state == Line::REMOTE) && (std::chrono::steady_clock::now() > patience))
                        lose(line);
                }
                if (line.heard.size() >= BLOCK) {
                    for (int i = 0; i < BLOCK; i++)
                        to[i] = line.digital ? alaw_encode(scale(line.heard[i], TO_G711)) : line.heard[i];
                    line.heard.erase(line.heard.begin(), line.heard.begin() + BLOCK);
                }
                break;
            }
            case Line::SERVICE: {
                /* Its state changes on this thread only, and so does the line's. */
                const bool octets = line.data();
                int16_t    sent[BLOCK];
                for (int i = 0; i < BLOCK; i++)
                    sent[i] = octets ? from[i] : line.digital ? alaw_decode(from[i]) : scale(from[i], LOSS * TO_G711);
                lock.unlock();
                line.paced = line.sip->exchange(sent, to, BLOCK);
                const SipLine::State now = line.sip->state();
                lock.lock();
                for (int i = 0; i < BLOCK; i++)
                    if (!octets)
                        to[i] = line.digital ? alaw_encode(to[i]) : scale(to[i], LOSS * FROM_G711);
                line.there = now == SipLine::TALKING;
                if ((now == SipLine::RINGING) && !line.digital)
                    tone(line.sound->ring, in, to);
                else if (now == SipLine::FAILED) {
                    line.cause = cause_of(line.sip->refusal());
                    line.enter(Line::BUSY);
                }
                else if (now == SipLine::ENDED)
                    line.enter(Line::LEFT);
                break;
            }
            case Line::LEFT: /* the other end hung up */
                if (in > 5 * SECOND)
                    line.enter(Line::BUSY);
                break;
        }
        if (line.russian && line.answered && (in < 10 * SECOND))
            tell_who_asks(line, from, to);
        return false;
    }

    /* A digital line's modem makes a call. */
    void place(Line &line, const courier_isdn_call_t &call)
    {
        std::lock_guard<std::mutex> lock(mutex);

        if (line.state != Line::ON_HOOK)
            hang_up(line);
        line.loop   = true;
        line.turned = line.time;
        line.rang   = 0;
        line.cause  = 0;
        line.wants  = call;
        line.dialed.clear();
        for (const char *c = call.number; *c; c++)
            if (((*c >= '0') && (*c <= '9')) || (*c == '*') || (*c == '#'))
                line.dialed += *c;
        /* A modem that has not been told its number takes calls without one only. */
        line.wants.number[0] = 0;
        if (connect(line))
            return;
        if (line.data() && !line.sip) { /* those of other machines cannot have such a call */
            line.cause = INCOMPATIBLE;
            line.enter(Line::BUSY);
        } else if (line.linked && !line.data())
            line.enter(Line::ASKING);
        else
            not_here(line);
    }

    /* How the call of a digital line is. cause is set if it is over. */
    enum Progress { TRYING, RINGS, THERE, OVER };
    Progress progress(const Line &line, unsigned &cause)
    {
        std::lock_guard<std::mutex> lock(mutex);

        switch (line.state) {
            case Line::ASKING:
                return TRYING;
            case Line::CALLING:
                return RINGS;
            case Line::TALKING:
            case Line::OUTSIDE:
            case Line::REMOTE:
                return THERE;
            case Line::SERVICE:
                return line.there ? THERE : (line.sip->state() == SipLine::RINGING) ? RINGS : TRYING;
            case Line::BUSY:
                cause = line.cause ? line.cause : unsigned(USER_BUSY);
                return OVER;
            default:
                cause = NORMAL_CLEARING;
                return OVER;
        }
    }

    /* Whether there is a call for a digital line, and what for and from where. */
    bool offered(Line &line, courier_isdn_call_t &call, std::string &from)
    {
        std::lock_guard<std::mutex> lock(mutex);

        if (line.state == Line::RINGING) {
            call = line.wants;
            from = line.caller;
            return true;
        }
        if ((line.state != Line::ON_HOOK) || !(line.bell || rung(line)))
            return false;
        line.wants = SOUND;
        if (line.sip && line.sip->clear())
            line.wants.bearer = COURIER_BEARER_DATA;
        call = line.wants;
        from = line.sip ? line.sip->caller() : "";
        return true;
    }

    /* And its modem refuses that. */
    void decline(Line &line, unsigned cause)
    {
        std::lock_guard<std::mutex> lock(mutex);

        if (line.peer)
            line.peer->cause = cause;
        else if (line.sip && (line.state == Line::ON_HOOK)) {
            if (cause == INCOMPATIBLE)
                line.sip->refuse();
            else
                line.sip->hang_up();
        }
        hang_up(line);
        line.rang = 0;
    }

    /* Whether this call's data can go without the modems. */
    bool can_go_direct(const Line &line)
    {
        std::lock_guard<std::mutex> lock(mutex);

        return line.direct && !line.refused &&
               ((line.state == Line::OUTSIDE) || ((line.state == Line::TALKING) && line.peer->direct) ||
                ((line.state == Line::REMOTE) && line.far_direct));
    }

    /* Leaves this call to the modems, until it is over. */
    void refuse(Line &line)
    {
        std::lock_guard<std::mutex> lock(mutex);
        refuse_both(line);
    }

    /* This end is ready for that. Whether its modem stops now. */
    bool stop(Line &line)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const uint64_t              in = line.time - line.since;

        if (line.refused)
            return false;
        if (line.state == Line::OUTSIDE)
            return line.stopped = line.online;
        if (line.state == Line::REMOTE) {
            if (!line.ready)
                line.ready_at = in;
            line.ready = true;
            if (!line.far_ready)
                return false;
            /* Neither end can get REMOTE_DELAY ahead of the other, which has given
               it as many samples. */
            line.stop = std::max(line.ready_at, line.far_ready_at) + REMOTE_DELAY + BLOCK;
        } else if (line.state == Line::TALKING) {
            line.ready = true;
            if (!line.peer->ready)
                return false;
            if (line.stop == 0)
                line.stop = line.peer->stop = std::max(in, line.peer->time - line.peer->since) + BLOCK;
        } else
            return false;
        if (in > line.stop) /* it had something to do when it should have stopped */
            refuse_both(line);
        return line.stopped = in == line.stop;
    }

    /* A millisecond of a line whose modem is stopped: takes what fits of up, and
       adds up to len bytes to down. False once the modem has to go on. */
    bool pass(Line &line, std::deque<uint8_t> &up, std::vector<uint8_t> &down, size_t len)
    {
        std::lock_guard<std::mutex> lock(mutex);
        const bool                  local = line.state == Line::TALKING;

        if (line.refused || !(local || (line.state == Line::REMOTE) || ((line.state == Line::OUTSIDE) && line.online))) {
            refuse_both(line);
            return false;
        }
        std::deque<uint8_t> &to = local ? line.peer->to_modem : line.to_outside;
        while (!up.empty() && (to.size() < QUEUE)) {
            to.push_back(up.front());
            up.pop_front();
        }
        take_direct(line, down, len);
        return true;
    }

    /* What had come without the modems before they went on. */
    void rest(Line &line, std::vector<uint8_t> &down)
    {
        std::lock_guard<std::mutex> lock(mutex);
        if (line.refused)
            take_direct(line, down, line.to_modem.size());
    }

    /* Takes a call outside further, on the machine's thread. Samples go in and
       out one for one, so that the delay stays what it was at the start. */
    void serve(Line &line, uint32_t port_speed)
    {
        std::unique_lock<std::mutex> lock(mutex);
        const bool                   wanted = line.state == Line::OUTSIDE;

        if (wanted && !line.connected) {
            const std::string number = line.dialed;
            line.connected = true;
            lock.unlock();
            softmodem_call(line.outside, number.c_str(), number == line.internet, port_speed);
            softmodem_hold(line.outside, line.direct);
            lock.lock();
        } else if (!wanted && line.connected) {
            line.connected = false;
            lock.unlock();
            softmodem_set_gpo(line.outside, 0);
            return;
        }
        if (!line.connected)
            return;
        if (line.direct)
            serve_direct(line);
        if (line.said.empty())
            return;

        std::vector<int16_t> samples;
        samples.swap(line.said);
        lock.unlock();
        for (int16_t &sample : samples)
            softmodem_sample(line.outside, sample, &sample);
        lock.lock();
        line.heard.insert(line.heard.end(), samples.begin(), samples.end());
        changed.notify_all();
    }

    /* From now on the line can call other machines and be called. network is for
       those on other computers as well. */
    void link(Line &line, bool network, const std::vector<std::string> &hosts)
    {
        std::lock_guard<std::mutex> lock(mutex);

        line.linked = true;
        line.hosts  = hosts;
        if (listener != NONE && (network <= listening_to_network))
            return;
        if (listener != NONE)
            plat_netsocket_close(listener);
        listener             = NONE;
        listening_to_network = network;
        for (int i = 0; (i < PORTS) && (listener == NONE); i++) {
            port = FIRST_PORT + i;
            if (!taken(port))
                listener = network ? plat_netsocket_create_server(NET_SOCKET_TCP, (unsigned short) port)
                                   : plat_netsocket_create_local_server(NET_SOCKET_TCP, (unsigned short) port);
        }
        if (listener == NONE)
            pclog("Courier: no port for calls from other machines\n");
    }

    /* The calls with other machines, on this one's thread. Nothing here waits. */
    void serve_links()
    {
        std::lock_guard<std::mutex> lock(mutex);
        const uint32_t              now = plat_get_ticks();

        if ((listener != NONE) && (++turn % 10 == 0) && (trunks.size() < 64)) {
            const SOCKET sock = plat_netsocket_accept(listener);
            if (sock != NONE)
                trunks.emplace_back(sock, nullptr, now);
        }
        for (Line &line : lines)
            if (line.state == Line::ASKING)
                ask_all(line, now);
        for (Trunk &trunk : trunks)
            serve_trunk(trunk, now);
        trunks.remove_if([](const Trunk &trunk) { return trunk.sock == NONE; });
        for (Line &line : lines)
            if ((line.state == Line::ASKING) && line.lookups.empty() && !has_trunk(line))
                not_here(line);
    }

private:
    static constexpr SOCKET NONE       = SOCKET(-1);
    static constexpr int    FIRST_PORT = 3370;
    static constexpr int    PORTS      = 8;

    /* A connection to another machine. Each message is a letter, the length of
       the rest in two bytes, low byte first, and the rest:
         H  who calls: "CL1", 1 if it has direct, and the number
         R  it rings, and 1 if it has direct, plus 2 if I can follow; B busy; N no such number
         I  the number that calls
         A  answered; S samples; Y ready to stop, at this sample (4 bytes)
         F  the modems carry the call; D data
       It is closed at the end of the call. */
    struct Trunk {
        SOCKET               sock;
        Line                *line;
        uint32_t             born;
        bool                 caller;
        bool                 open;
        bool                 linked   = false; /* line is in a call over this */
        bool                 answered = false;
        bool                 ready    = false; /* these have been said */
        bool                 refused  = false;
        bool                 done     = false; /* to be closed once out is empty */
        std::vector<uint8_t> in;
        std::vector<uint8_t> out;

        Trunk(SOCKET sock, Line *line, uint32_t now)
            : sock(sock), line(line), born(now), caller(line != nullptr), open(line == nullptr)
        {
        }

        void say(char what, const void *data = nullptr, size_t len = 0)
        {
            const auto *bytes = static_cast<const uint8_t *>(data);

            out.push_back(uint8_t(what));
            out.push_back(uint8_t(len));
            out.push_back(uint8_t(len >> 8));
            out.insert(out.end(), bytes, bytes + len);
        }
    };

    std::list<Trunk> trunks;
    SOCKET           listener             = NONE;
    bool             listening_to_network = false;
    int              port                 = 0;
    unsigned         turn                 = 0;

    /* Whether something on this computer listens there. The answer comes at once
       if so. Two of them can have the same port, on different addresses. */
    static bool taken(int port)
    {
        const SOCKET sock = plat_netsocket_create(NET_SOCKET_TCP);
        bool         is   = false;

        if (sock == NONE)
            return true;
        if (plat_netsocket_connect(sock, "127.0.0.1", (unsigned short) port) >= 0)
            for (int i = 0; (i < 10) && !is; i++) {
                const int state = plat_netsocket_connected(sock);
                if (state < 0)
                    break;
                is = state > 0;
                if (!is)
                    plat_delay_ms(1);
            }
        plat_netsocket_close(sock);
        return is;
    }

    bool has_trunk(const Line &line) const
    {
        return std::any_of(trunks.begin(), trunks.end(),
                           [&line](const Trunk &t) { return (t.line == &line) && (t.sock != NONE); });
    }

    static void close(Trunk &trunk)
    {
        if (trunk.sock != NONE)
            plat_netsocket_close(trunk.sock);
        trunk.sock = NONE;
    }

    void unlink(const Line &line)
    {
        for (Trunk &trunk : trunks)
            if (trunk.line == &line)
                close(trunk);
        trunks.remove_if([](const Trunk &trunk) { return trunk.sock == NONE; });
        if (std::any_of(lines.begin(), lines.end(), [](const Line &l) { return l.linked; }))
            return;
        for (Trunk &trunk : trunks)
            close(trunk);
        trunks.clear();
        if (listener != NONE)
            plat_netsocket_close(listener);
        listener = NONE;
    }

    /* The machines that there may be on a computer, for the number dialed. */
    void ask(Line &line, const std::string &address, uint32_t now)
    {
        for (int i = 0; i < PORTS; i++) {
            if ((address == "127.0.0.1") && (listener != NONE) && (port == FIRST_PORT + i))
                continue; /* this one */
            const SOCKET sock = plat_netsocket_create(NET_SOCKET_TCP);
            if (sock == NONE)
                continue;
            if (plat_netsocket_connect(sock, address.c_str(), (unsigned short) (FIRST_PORT + i)) < 0) {
                plat_netsocket_close(sock);
                continue;
            }
            trunks.emplace_back(sock, &line, now);
        }
    }

    /* This computer, and the others as their addresses come. */
    void ask_all(Line &line, uint32_t now)
    {
        if (!line.asked) {
            line.asked    = true;
            line.asked_at = now;
            ask(line, "127.0.0.1", now);
            for (const std::string &host : line.hosts)
                line.lookups.emplace_back(host);
        }
        const bool late = (now - line.asked_at) > 5000;
        for (auto lookup = line.lookups.begin(); lookup != line.lookups.end();) {
            const bool done = lookup->done();
            if (done && !lookup->address().empty())
                ask(line, lookup->address(), now);
            lookup = (done || late) ? line.lookups.erase(lookup) : lookup + 1;
        }
    }

    /* The other machine is gone, or cannot be waited for. */
    void lose(Line &line)
    {
        line.remote = false;
        line.enter((line.state == Line::RINGING) ? Line::ON_HOOK
                                                 : ((line.state == Line::CALLING) ? Line::BUSY : Line::LEFT));
        changed.notify_all();
    }

    void serve_trunk(Trunk &trunk, uint32_t now)
    {
        if (trunk.sock == NONE)
            return;
        /* Nobody is on this end any more. */
        if (trunk.line && !trunk.done && !(trunk.linked ? trunk.line->remote : (trunk.line->state == Line::ASKING))) {
            trunk.done = true;
            trunk.born = now;
        }
        if (!trunk.linked && ((now - trunk.born) > 3000)) {
            close(trunk);
            return;
        }
        if (!trunk.open) {
            const int state = plat_netsocket_connected(trunk.sock);
            if ((state < 0) || trunk.done)
                close(trunk);
            if ((state <= 0) || trunk.done)
                return;
            trunk.open = true;
            const std::string hello = std::string("CL1") + char(trunk.line->direct) + trunk.line->dialed;
            trunk.say('H', hello.data(), hello.size());
        }

        uint8_t data[4096];
        bool    gone = false;
        while (!trunk.done && (trunk.in.size() < 65536)) {
            int       wouldblock = 0;
            const int got        = plat_netsocket_receive(trunk.sock, data, sizeof(data), &wouldblock);
            if (got > 0)
                trunk.in.insert(trunk.in.end(), data, data + got);
            else {
                gone = (got == 0) || !wouldblock;
                break;
            }
        }
        size_t used = 0;
        while (!trunk.done && !gone && (trunk.in.size() - used >= 3)) {
            const uint8_t *message = &trunk.in[used];
            const size_t   len     = message[1] | (message[2] << 8);
            if (trunk.in.size() - used < 3 + len)
                break;
            /* It waits for the computer behind the modem. */
            if ((message[0] == 'D') && trunk.linked && (trunk.line->to_modem.size() > QUEUE))
                break;
            gone = !hear(trunk, char(message[0]), message + 3, len);
            used += 3 + len;
        }
        trunk.in.erase(trunk.in.begin(), trunk.in.begin() + used);

        if (!gone && trunk.linked && !trunk.done)
            tell(trunk);
        if (!trunk.out.empty()) {
            int       wouldblock = 0;
            const int sent = plat_netsocket_send(trunk.sock, trunk.out.data(), (unsigned) trunk.out.size(), &wouldblock);
            if (sent > 0)
                trunk.out.erase(trunk.out.begin(), trunk.out.begin() + sent);
            else if (!wouldblock)
                gone = true;
        }
        gone = gone || (trunk.done && (trunk.out.empty() || ((now - trunk.born) > 1000)));
        if (gone) {
            close(trunk);
            if (trunk.linked && !trunk.done)
                lose(*trunk.line);
        }
    }

    /* False if it makes no sense, or ends the call. */
    bool hear(Trunk &trunk, char what, const uint8_t *data, size_t len)
    {
        Line *line = trunk.line;

        if (line == nullptr) {
            if ((what != 'H') || (len < 4) || memcmp(data, "CL1", 3))
                return false;
            const std::string number(data + 4, data + len);
            bool busy = false;
            trunk.done = true;
            for (Line &other : lines) {
                if (!other.linked || other.number.empty() || (other.number != number))
                    continue;
                /* The one that asks, if this machine is among its own hosts. */
                if ((other.state == Line::ASKING) && (other.dialed == number))
                    continue;
                if ((other.state != Line::ON_HOOK) || rung(other)) {
                    busy = true;
                    continue;
                }
                trunk.done = false;
                trunk.line = &other;
                begin(trunk, Line::RINGING, data[3] & 1);
                other.ring("");
                const uint8_t can = uint8_t(other.direct | 2);
                trunk.say('R', &can, 1);
                return true;
            }
            trunk.say(busy ? 'B' : 'N');
            return true;
        }
        if (!trunk.linked) {
            if (what == 'B')
                line->enter(Line::BUSY);
            else if ((what == 'R') && (len == 1)) {
                begin(trunk, Line::CALLING, data[0] & 1);
                if ((data[0] & 2) && !line->number.empty())
                    trunk.say('I', line->number.data(), line->number.size());
                return true;
            }
            return false;
        }
        if (what == 'A') {
            if (!trunk.caller || (line->state != Line::CALLING))
                return false;
            start_far(*line);
            return true;
        }
        if ((what == 'I') && !trunk.caller) {
            line->caller = std::string(data, data + std::min<size_t>(len, 20));
            line->caller.erase(std::remove_if(line->caller.begin(), line->caller.end(),
                                              [](char c) { return (c < '0') || (c > '9'); }),
                               line->caller.end());
            return true;
        }
        if (line->state != Line::REMOTE)
            return false;
        switch (what) {
            case 'S':
                if ((len % 2) || (line->heard.size() > SECOND))
                    return false;
                for (size_t i = 0; i < len; i += 2)
                    line->heard.push_back(int16_t(data[i] | (data[i + 1] << 8)));
                changed.notify_all();
                return true;
            case 'Y':
                if (len != 4)
                    return false;
                line->far_ready_at = data[0] | (data[1] << 8) | (data[2] << 16) | (uint32_t(data[3]) << 24);
                line->far_ready    = true;
                return true;
            case 'F':
                line->refused = true;
                return true;
            case 'D':
                line->to_modem.insert(line->to_modem.end(), data, data + len);
                return true;
            default:
                return false;
        }
    }

    static void begin(Trunk &trunk, Line::State state, bool direct)
    {
        trunk.linked           = true;
        trunk.line->remote        = true;
        trunk.line->far_direct = direct;
        trunk.line->enter(state);
    }

    /* What the line has for the other end, in this order. */
    static void tell(Trunk &trunk)
    {
        Line &line = *trunk.line;

        if (line.state != Line::REMOTE)
            return;
        if (!trunk.caller && !trunk.answered) {
            trunk.answered = true;
            trunk.say('A');
        }
        std::vector<uint8_t> bytes;
        for (const int16_t sample : line.said) {
            bytes.push_back(uint8_t(sample));
            bytes.push_back(uint8_t(sample >> 8));
        }
        line.said.clear();
        for (size_t i = 0; i < bytes.size(); i += 4096)
            trunk.say('S', &bytes[i], std::min<size_t>(4096, bytes.size() - i));
        if (line.ready && !trunk.ready) {
            const uint8_t at[4] = { uint8_t(line.ready_at), uint8_t(line.ready_at >> 8), uint8_t(line.ready_at >> 16),
                                    uint8_t(line.ready_at >> 24) };
            trunk.ready = true;
            trunk.say('Y', at, sizeof(at));
        }
        if (!line.to_outside.empty() && (trunk.out.size() < 16384)) {
            bytes.assign(line.to_outside.begin(), line.to_outside.end());
            line.to_outside.clear();
            trunk.say('D', bytes.data(), bytes.size());
        }
        if (line.refused && !trunk.refused && line.to_outside.empty()) {
            trunk.refused = true;
            trunk.say('F');
        }
    }

    static void start_far(Line &line)
    {
        line.said.clear();
        line.heard.assign(REMOTE_DELAY, 0);
        line.clear_direct();
        line.enter(Line::REMOTE);
    }

    /* No machine has the number dialed. */
    static void not_here(Line &line)
    {
        if (line.dialed == line.number)
            line.enter(Line::BUSY);
        else if (line.sip) {
            line.enter(Line::SERVICE);
            line.sip->call(line.dialed, line.data());
        } else if (line.outside)
            go_outside(line);
        else {
            line.cause = NO_SUCH_NUMBER;
            line.enter(Line::BUSY);
        }
    }

    enum { NO_SUCH_NUMBER = 1, NORMAL_CLEARING = 16, USER_BUSY = 17, NO_ANSWER = 18, INCOMPATIBLE = 88 }; /* of Q.850 */

    /* Why a call failed, from its SIP status. */
    static unsigned cause_of(int status)
    {
        switch (status) {
            case 0: /* none came */
            case 408:
            case 480:
                return NO_ANSWER;
            case 404:
            case 484:
            case 604:
                return NO_SUCH_NUMBER;
            case 415:
            case 488:
            case 606:
                return INCOMPATIBLE;
            default:
                return USER_BUSY;
        }
    }

    /* What a B channel has while there is nothing. */
    static int16_t silence(const Line &line) { return !line.digital ? 0 : line.data() ? 0xff : 0xd5; }

    /* From one line to another of this exchange. Between two digital ones nothing may
       change, as it need not be sound. */
    static int16_t carry(const Line &from, const Line &to, int16_t sample)
    {
        if (from.digital == to.digital)
            return from.digital ? sample : int16_t(sample * LOSS);
        return from.digital ? scale(alaw_decode(sample), LOSS * FROM_G711) : alaw_encode(scale(sample, LOSS * TO_G711));
    }

    static constexpr uint64_t SECOND  = COURIER_LINE_RATE;
    static constexpr uint64_t CADENCE = 6 * SECOND;
    static constexpr double   LOSS    = 0.708; /* 3 dB, two short loops */
    static constexpr size_t   DELAY   = 80;    /* samples, each way */
    static constexpr size_t   THERE_AND_BACK = 320; /* samples, to the software modem */
    static constexpr size_t   QUEUE   = 2048;  /* bytes */
    /* Each way to another machine. This and the other way together have to cover
       the network there and back, and that machines work in steps of 10 ms. */
    static constexpr size_t REMOTE_DELAY = 480;

    std::mutex              mutex;
    std::condition_variable changed;
    std::list<Line>         lines;

    static void tone(const courier_board::Tone &tone, uint64_t time, int16_t *to)
    {
        for (int i = 0; i < BLOCK; i++)
            to[i] = tone.sample(time + i);
    }

    static void refuse_both(Line &line)
    {
        line.refused = true;
        if ((line.state == Line::TALKING) && line.peer)
            line.peer->refused = true;
    }

    static void take_direct(Line &line, std::vector<uint8_t> &down, size_t len)
    {
        len = std::min(len, line.to_modem.size());
        down.insert(down.end(), line.to_modem.begin(), line.to_modem.begin() + len);
        line.to_modem.erase(line.to_modem.begin(), line.to_modem.begin() + len);
    }

    /* The software modem's side of pass(). It is quick, so the lock is kept. */
    static void serve_direct(Line &line)
    {
        uint8_t data[QUEUE];

        line.online = softmodem_online(line.outside);
        softmodem_hold(line.outside, !line.refused);
        if (line.refused || !line.online || !line.stopped)
            return;
        const size_t up = std::min(line.to_outside.size(), QUEUE);
        std::copy_n(line.to_outside.begin(), up, data);
        const int taken = softmodem_data_write(line.outside, data, int(up));
        line.to_outside.erase(line.to_outside.begin(), line.to_outside.begin() + taken);
        const int got = softmodem_data_read(line.outside, data, int(QUEUE - std::min(QUEUE, line.to_modem.size())));
        line.to_modem.insert(line.to_modem.end(), data, data + got);
    }

    /* To the number dialed, or to whoever is calling if there is none. */
    static void go_outside(Line &line)
    {
        line.said.clear();
        line.heard.assign(THERE_AND_BACK, 0);
        line.clear_direct();
        line.enter(Line::OUTSIDE);
    }

    /* Russian Caller ID, in the first seconds of a call: the packet comes 80 ms after
       the request was heard, when that is over. */
    static void tell_who_asks(Line &line, const int16_t *from, int16_t *to)
    {
        if ((line.state != Line::TALKING) && (line.state != Line::REMOTE) && (line.state != Line::SERVICE))
            return;
        for (int i = 0; i < BLOCK; i++) {
            if (!line.request.listen(from[i]))
                continue;
            const std::string caller = line.sip ? line.sip->caller() : "";
            std::string       number = (line.state == Line::SERVICE) ? caller : line.caller;
            if (number.empty() || (number.find_first_not_of("0123456789") != std::string::npos)) /* "P" too */
                continue;
            /* Seven digits. Exchanges fill up short numbers with twos. */
            number     = (number.size() < 7) ? std::string(7 - number.size(), '2') + number : number.substr(number.size() - 7);
            line.id    = courier_board::russian_caller_id(number, '1');
            line.pause = 80;
        }
        if (line.pause > 0)
            line.pause--;
        else if (!line.id.empty())
            send_id(line, to);
    }

    /* Caller ID, once in a call, after its first ring. */
    static void say_caller(Line &line)
    {
        line.told = true;
        if (line.russian || line.digital)
            return;

        const std::time_t now = std::time(nullptr);
        std::tm           local {};
        char              date[16];

#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        std::strftime(date, sizeof(date), "%m%d%H%M", &local);
        line.id = courier_board::caller_id(date, line.caller.empty() ? "O" : line.caller, "");
    }

    static void send_id(Line &line, int16_t *to)
    {
        const size_t len = std::min(line.id.size(), size_t(BLOCK));

        std::copy_n(line.id.begin(), len, to);
        line.id.erase(line.id.begin(), line.id.begin() + len);
    }

    /* Between two rings as well. */
    static bool rung(const Line &line)
    {
        return (line.outside || line.sip) && line.rang && ((line.time - line.rang) < CADENCE);
    }

    void hang_up(Line &line)
    {
        if (Line *peer = line.peer) {
            peer->peer = nullptr;
            peer->enter((peer->state == Line::RINGING) ? Line::ON_HOOK
                                                       : ((peer->state == Line::CALLING) ? Line::BUSY : Line::LEFT));
            changed.notify_all();
        }
        line.peer = nullptr;
        line.remote  = false;
        line.answered = false;
        if (line.sip && (line.state != Line::ON_HOOK))
            line.sip->hang_up();
        line.enter(Line::ON_HOOK);
    }

    /* The loop opens for good, or for the 60 ms or so of a dial pulse. */
    void hook(Line &line, bool off_hook)
    {
        const bool     dialing = (line.state == Line::DIAL_TONE) || (line.state == Line::DIALING);
        const uint64_t steady  = line.time - line.turned;

        if (off_hook != line.loop) {
            if (off_hook && ((line.state == Line::RINGING) || ((line.state == Line::ON_HOOK) && rung(line)))) {
                line.answered = true;
                line.id.clear();
                line.pause   = 0;
                line.request = {};
            }
            line.loop = off_hook;
            line.turned = line.time;
            if (off_hook && (line.state == Line::ON_HOOK)) {
                line.dialed.clear();
                line.pulses = 0;
                line.receiver.reset();
                if (rung(line) && line.sip) {
                    line.enter(Line::SERVICE);
                    line.sip->answer();
                } else if (rung(line))
                    go_outside(line);
                else
                    line.enter(line.digital ? Line::LEFT : Line::DIAL_TONE); /* it took a call that is gone */
                line.rang = 0;
            } else if (off_hook && (line.state == Line::RINGING) && line.remote) {
                start_far(line);
            } else if (off_hook && (line.state == Line::RINGING)) {
                for (Line *end : { &line, line.peer }) {
                    end->heard.assign(DELAY, silence(*end));
                    end->clear_direct();
                    end->enter(Line::TALKING);
                }
            } else if (off_hook && dialing)
                line.pulses++;
        } else if (!off_hook && (line.state != Line::ON_HOOK) && (line.state != Line::RINGING) &&
                   (!dialing || (steady > SECOND / 4)))
            hang_up(line);
        else if (off_hook && line.pulses && (steady > SECOND / 8)) {
            dial(line, char('0' + line.pulses % 10));
            line.pulses = 0;
        }
    }

    void dial(Line &line, char digit)
    {
        if (line.state == Line::DIAL_TONE)
            line.enter(Line::DIALING);
        if (line.state != Line::DIALING)
            return;
        line.dialed += digit;
        line.last = line.time;
        connect(line);
    }

    /* Calls the number dialed so far, if it is known. False if not. */
    bool connect(Line &line)
    {
        /* If the user left all numbers as they were, the number of this line is that
           of another as well. */
        bool found = false;
        line.there = false;
        for (Line &other : lines) {
            if ((&other == &line) || other.number.empty() || (other.number != line.dialed))
                continue;
            found = true;
            if (line.data() && !other.digital) {
                line.cause = INCOMPATIBLE;
                continue;
            }
            if ((other.state == Line::ON_HOOK) && !rung(other)) {
                line.peer  = &other;
                other.peer = &line;
                line.enter(Line::CALLING);
                other.ring(line.number, line.digital ? line.wants : SOUND);
                return true;
            }
        }
        if (found)
            line.enter(Line::BUSY);
        else if (line.outside && !line.data() && (line.dialed == line.internet)) {
            go_outside(line);
            return true;
        }
        return found;
    }
};

Exchange &
exchange()
{
    static Exchange the;
    return the;
}

std::vector<uint8_t>
load(FILE *fp, size_t size)
{
    std::vector<uint8_t> data(size);

    if (fp == nullptr)
        return {};
    if (fread(data.data(), 1, size, fp) != size)
        data.clear();
    fclose(fp);
    return data;
}

/* A Megahertz PC Card. */
bool
is_card(int model)
{
    return (model == COURIER_MODEL_MEGAHERTZ) || (model == COURIER_MODEL_XJ1560);
}

/* The ROM of the signal processor that goes with a model, empty if it is not there. */
std::vector<uint8_t>
load_dsp(int model)
{
    const auto from = [](const char *name, size_t size) { return load(rom_fopen(name, const_cast<char *>("rb")), size); };

    if (model != COURIER_MODEL_HST)
        return from(is_card(model) ? MEGAHERTZ_ROM_DSP : COURIER_ROM_DSP, COURIER_DSP_ROM_SIZE);

    const auto           low  = from(COURIER_HST_ROM_DSP_LOW, COURIER_HST_DSP_ROM_SIZE / 2);
    const auto           high = from(COURIER_HST_ROM_DSP_HIGH, COURIER_HST_DSP_ROM_SIZE / 2);
    std::vector<uint8_t> both;
    for (size_t i = 0; (i < low.size()) && (i < high.size()); i++) {
        both.push_back(low[i]);
        both.push_back(high[i]);
    }
    return both;
}

/* A cellular telephone, at the end of a Megahertz card's cable. How the card tells it to
   make or end a call is not known, so it goes by the sound: a card that is calling dials
   at once, and then sends its calling tone every few seconds until it hears a modem. */
class CellPhone {
public:
    bool fitted = false;

    /* A millisecond. Returns whether it is in a call, or making one. */
    bool step(const int16_t *said, bool carrier, bool answered)
    {
        const bool sound = std::any_of(said, said + BLOCK, [](int16_t s) { return std::abs(int(s)) > 20; });

        silent = sound ? 0 : silent + 1;
        lost   = !carrier && (lost || had);
        had    = carrier;
        if (sound && !calling)
            calling = true;
        else if (calling && (silent > (lost ? 500 : answered ? 60000 : 5000)))
            calling = false;
        if (!calling || carrier)
            lost = false;
        return calling;
    }

private:
    bool calling = false;
    bool had     = false; /* a carrier */
    bool lost    = false; /* and has it no more */
    int  silent  = 0;     /* ms */
};

uint8_t
ulaw_encode(int sample)
{
    const int sign  = (sample < 0) ? 0x80 : 0;
    const int value = std::min(sign ? -sample : sample, 32635) + 0x84;
    int       top   = 7;

    while ((top > 0) && !(value & (0x80 << top)))
        top--;
    return uint8_t(~(sign | (top << 4) | ((value >> (top + 3)) & 0x0f)));
}

} // namespace

struct courier_board_t {
    /* The emulated machine may get this far ahead, in ms. */
    static constexpr int    AHEAD = 100;
    static constexpr size_t FULL  = 256 * 1024;
    /* Bytes that the machine has not taken yet: with more than MUCH the modem's
       RTS goes off, and with less than LITTLE it is as the machine has it. */
    static constexpr size_t MUCH   = 1024;
    static constexpr size_t LITTLE = 256;
    /* But what comes while the machine is paused is kept for it, as an I-modem that is
       held up for more than 5 seconds loses data. That is for so long, in ms, and for
       as much as the port can take in that time. */
    static constexpr int    LONGEST = 5 * 60 * 1000;
    static constexpr size_t MOST    = LONGEST / 1000 * 11520;
    static constexpr int    PAUSED  = 250; /* without a tick, in ms */

    courier_t              *modem = nullptr;
    Exchange::Line         *line  = nullptr;
    CellPhone               phone;
    std::string             path; /* of the settings */
    std::vector<uint8_t>    saved;
    std::string             rom_path; /* of the flash, once the modem has rewritten it */
    size_t                  rom_size    = 0;
    int                     model       = -1;
    uint64_t                rom_changes = 0;
    uint64_t                rom_saved   = 0;
    int                     rom_still   = 0; /* ms since it last changed */
    int                     unsaved = 0; /* ms since the settings changed */
    bool                    lost    = false; /* they could not be written */
    std::thread             thread;
    std::mutex              mutex;
    std::condition_variable changed;
    std::atomic<bool>       quit { false };
    int                     due  = 0;
    bool                    live = false; /* in a call that goes on without the machine */
    std::chrono::steady_clock::time_point pace; /* when its next millisecond is */
    bool                    failed = false; /* the signal processor, at least once */
    std::vector<uint8_t>    in;
    std::deque<uint8_t>     out;
    size_t                  waiting = 0; /* bytes of data in out */
    size_t                  unread  = 0; /* and in the port */
    std::chrono::steady_clock::time_point ticked; /* when the machine last ran */
    bool                    keeping = false; /* from a pause until the machine has it all */
    bool                    asks    = false; /* it had RTS on then, so off means wait */
    bool                    wait    = false; /* and it is off */

    std::atomic<uint32_t> speed { 9600 }; /* of the port */

    uint8_t  format[7] = { 8, 0, 1, 0x80, 0x25, 0, 0 };
    int16_t  heard[BLOCK] {};
    unsigned status  = ~0u;
    unsigned lamps   = ~0u;
    bool     ringing = false;
    int      silence = 0; /* samples */

    /* For a line whose data need not go through the modems. Times in ms. */
    static constexpr int SETTLED = 1000;  /* after the CONNECT; with less, it is slow to see a carrier go */
    static constexpr int SILENT  = 5000;  /* the same if it does not say so, with ATQ1 */
    static constexpr int PATIENT = 10000; /* for the other end to connect as well */
    static constexpr int GUARD   = 900;   /* before +++ and after it */
    static constexpr int DROWSY  = 5000;
    static constexpr int AWAKE   = 15000; /* it starts in half of that */

    enum { MODEM, HOLDING, DIRECT } data_way = MODEM;
    std::deque<uint8_t>  up;                /* data that is not to go to the modem now */
    std::vector<uint8_t> down;
    double               credit  = 0;       /* bytes that the port has time for */
    int                  held    = 0;       /* since HOLDING began */
    int                  quiet   = 0;       /* since the modem sent anything */
    int                  typed   = 0;       /* since the computer did */
    int                  pluses  = 0;
    int                  pause   = 0;       /* before up goes to the modem */
    bool                 carrier = true;    /* as it last was */
    bool                 spoke   = false;   /* when it came, or since: that can take a while */
    bool                 no_rts  = false;   /* when the modem was stopped */
    uint8_t              signals = 0;
    bool                 behind  = false;   /* the machine does not take what the modem sends */
    bool                 wake    = false;
    int                  idle    = -AWAKE;

    /* An I-modem's calls. */
    int  call    = COURIER_CALL_NONE;
    bool offered = false; /* one is at the modem, or was refused by it */

    void put(uint8_t tag, uint8_t val)
    {
        if (out.size() < 2 * MOST + FULL) {
            out.push_back(tag);
            out.push_back(val);
            waiting += (tag == 0);
        }
    }

    void set_signals()
    {
        courier_set_signals(modem, signals & (behind ? COURIER_DTR : (COURIER_DTR | COURIER_RTS)));
    }

    /* Whether the modem has the far end wait, as it does for a computer that is busy. */
    bool hold_up()
    {
        const size_t size   = waiting + unread;
        const auto   since  = std::chrono::steady_clock::now() - ticked;
        const bool   paused = since > std::chrono::milliseconds(PAUSED);

        if (!live || (size <= LITTLE))
            keeping = false;
        else if (paused && !keeping) {
            keeping = true;
            asks    = signals & COURIER_RTS;
        }
        wait = keeping && asks && !(signals & COURIER_RTS);
        if (keeping)
            return (size > MOST) || (since > std::chrono::milliseconds(LONGEST));
        return live && (size > (behind ? LITTLE : MUCH));
    }

    void take(uint8_t tag, uint8_t val)
    {
        if (tag == 0) {
            pluses = ((val == '+') && (pluses || (typed >= GUARD))) ? pluses + 1 : 0;
            typed  = 0;
            if ((data_way == MODEM) && up.empty())
                courier_write(modem, &val, 1);
            else if (up.size() < FULL)
                up.push_back(val);
        } else if (tag == 1) {
            if ((val ^ signals) & ~COURIER_RTS) /* DTR or a break */
                wake = true;
            signals = val;
            set_signals();
        }
        else if ((tag >= 2) && (tag <= 8)) {
            format[tag - 2] = val;
            if ((tag == 4) || (tag == 8))
                courier_set_line(modem, speed = format[3] | (format[4] << 8) | (format[5] << 16) | (uint32_t(format[6]) << 24),
                                 format[0], (format[1] == 1) ? 'O' : ((format[1] == 3) ? 'E' : 'N'), format[2]);
        }
    }

    void save(bool now)
    {
        if (!memcmp(saved.data(), courier_settings(modem), saved.size())) {
            unsaved = 0;
            return;
        }
        /* The firmware writes the EEPROM a word at a time. */
        if (!now && (++unsaved < 250))
            return;
        FILE *fp      = plat_fopen(path.c_str(), "wb");
        bool  written = fp && (fwrite(courier_settings(modem), 1, saved.size(), fp) == saved.size());
        if (fp)
            written = !fclose(fp) && written;
        if (!written) {
            if (!lost)
                pclog("Courier: the settings could not be written to %s\n", path.c_str());
            lost    = true;
            unsaved = -10000; /* later once more */
            return;
        }
        lost    = false;
        unsaved = 0;
        std::copy_n(courier_settings(modem), saved.size(), saved.begin());
    }

    /* New firmware takes minutes to arrive. What an update leaves half done is
       kept only if the modem can start from it, to be sent the rest. The I-modem
       cannot: that takes its loader, which is not in its ROM file. */
    void save_rom(bool now)
    {
        uint64_t       changes;
        const uint8_t *rom = courier_rom(modem, &changes);

        if (changes == rom_saved)
            return;
        if (changes != rom_changes) {
            rom_changes = changes;
            rom_still   = 0;
        }
        /* An update ends with the checksum. Switched off right after that, the
           modem has its new firmware; before that, it keeps the old. */
        const bool imodem   = model == COURIER_MODEL_IMODEM;
        const auto finished = [&] {
            if (imodem)
                return courier_rom_whole(rom, rom_size) != 0;
            return !is_card(model) && (rom_size == COURIER_ROM_SIZE) && ((rom[0x77ffe] & rom[0x77fff]) != 0xff) && (rom[0x7fff0] != 0xff);
        };
        if ((++rom_still < 5000) && !(now && finished()))
            return;
        rom_saved = changes;
        if (imodem ? !finished() : (courier_rom_model(rom, rom_size) < 0))
            return;
        FILE *fp      = plat_fopen(rom_path.c_str(), "wb");
        bool  written = fp && (fwrite(rom, 1, rom_size, fp) == rom_size);
        if (fp)
            written = !fclose(fp) && written;
        if (!written)
            pclog("Courier: the new firmware could not be written to %s\n", rom_path.c_str());
    }

    /* The modem is stopped, and data goes past it. */
    void pass_data()
    {
        const bool escape = (pluses == 3) && (typed >= GUARD);

        /* A modem that takes no notice of RTS was connected without it. */
        credit = std::min(credit + speed / 10000.0, 64.0);
        if (!(signals & COURIER_RTS) && !no_rts)
            credit = 0;
        if (wake || escape)
            exchange().refuse(*line);
        const bool on = exchange().pass(*line, up, down, size_t(credit));
        if (!on) {
            data_way = MODEM;
            exchange().rest(*line, down);
            if (escape) {
                /* The other end has had these, and has them again. */
                up.insert(up.end(), 3, '+');
                pause = GUARD + 200;
            }
        }
        credit -= std::min(credit, double(down.size()));

        std::lock_guard<std::mutex> lock(mutex);
        const unsigned now = courier_status(modem) & ~(up.empty() ? 0u : unsigned(COURIER_CTS));
        if (now != status)
            put(1, uint8_t(status = now));
        for (const uint8_t val : down)
            put(0, val);
        down.clear();
    }

    /* After a millisecond of the modem. */
    void watch(bool sent)
    {
        const bool dcd = courier_status(modem) & COURIER_DCD;

        quiet = sent ? 0 : quiet + 1;
        if (data_way == HOLDING) {
            held++;
            spoke = spoke || sent;
            if (!dcd || wake || (held > PATIENT) || !exchange().can_go_direct(*line)) {
                exchange().refuse(*line);
                data_way = MODEM;
            } else if ((std::min(quiet, held) >= (spoke ? SETTLED : SILENT)) && exchange().stop(*line)) {
                data_way = DIRECT;
                no_rts   = !(signals & COURIER_RTS);
                credit   = 0;
            }
        } else if (dcd && courier_off_hook(modem) && exchange().can_go_direct(*line)) {
            /* If it was on before there was a call, it says nothing. */
            if (carrier)
                exchange().refuse(*line);
            else {
                data_way = HOLDING;
                held     = 0;
                spoke    = quiet < 100;
            }
        }
        carrier = dcd;

        if ((data_way == MODEM) && !up.empty()) {
            if (pause > 0)
                pause--;
            else
                while (!up.empty() && (courier_status(modem) & COURIER_CTS) && courier_write(modem, &up.front(), 1))
                    up.pop_front();
        }
    }

    /* On hook with nothing to do, the modem only waits. */
    bool asleep(bool stirred)
    {
        if (stirred || ringing || (unsaved > 0) || (rom_changes != rom_saved) || courier_off_hook(modem))
            idle = std::min(idle, 0);
        else if (idle < DROWSY)
            idle++;
        return idle >= DROWSY;
    }

    /* A millisecond of an ISDN line, after that of its modem. */
    void step_isdn()
    {
        courier_isdn_call_t is {};
        const int           was = call;
        uint8_t             octets[BLOCK];
        int16_t             said[BLOCK];

        call               = courier_isdn_call(modem, &is);
        const bool   data  = is_data(is);
        const size_t count = courier_isdn_read(modem, octets, BLOCK);
        for (size_t i = 0; i < BLOCK; i++)
            said[i] = (i < count) ? octets[i] : (data ? 0xff : 0xd5);

        if ((call == COURIER_CALL_DIALLED) && (was != COURIER_CALL_DIALLED))
            exchange().place(*line, is);
        const bool taken = (call == COURIER_CALL_DIALLED) || (call == COURIER_CALL_CONNECTING) || (call == COURIER_CALL_ACTIVE);
        ringing          = exchange().step(*line, taken, said, heard, quit) && (call == COURIER_CALL_RINGING);

        unsigned cause = 0;
        if (taken)
            switch (exchange().progress(*line, cause)) {
                case Exchange::TRYING:
                    break;
                case Exchange::RINGS:
                    courier_isdn_ringing(modem);
                    break;
                case Exchange::THERE:
                    if (call == COURIER_CALL_DIALLED)
                        courier_isdn_answer(modem);
                    break;
                case Exchange::OVER:
                    courier_isdn_clear(modem, cause);
                    break;
            }

        std::string         from;
        courier_isdn_call_t offer {};
        const bool          calls = exchange().offered(*line, offer, from);
        if (calls && !offered)
            offered = !courier_isdn_offer(modem, from.c_str(), &offer);
        else if (calls && (call == COURIER_CALL_NONE))
            exchange().decline(*line, is.cause);
        else if (!calls && offered) {
            if ((call == COURIER_CALL_OFFERED) || (call == COURIER_CALL_RINGING))
                courier_isdn_clear(modem, 16);
            offered = false;
        }
    }

    void millisecond(const std::vector<uint8_t> &records)
    {
        int16_t said[BLOCK] {};
        int16_t sound[BLOCK] {};
        uint8_t data[256];

        wake = false;
        typed++;
        for (size_t i = 0; i + 1 < records.size(); i += 2)
            take(records[i], records[i + 1]);
        if (data_way == DIRECT) {
            pass_data();
            return;
        }
        if (line && line->direct && asleep(!records.empty())) {
            ringing = exchange().step(*line, false, said, heard, quit);
            return;
        }
        const bool isdn = line && line->digital;
        if (isdn) {
            uint8_t octets[BLOCK];
            std::copy_n(heard, BLOCK, octets);
            courier_isdn_write(modem, octets, BLOCK);
        } else {
            courier_line_write(modem, heard, BLOCK);
            courier_set_ring(modem, ringing);
        }
        courier_run(modem, 1000);
        if (!failed) {
            courier_stats_t stats;
            courier_stats(modem, &stats);
            failed = stats.dsp_faults != 0;
            if (failed)
                pclog("Courier: the signal processor stopped at an unknown instruction, near %04X\n", stats.dsp_pc);
        }
        courier_line_read(modem, said, BLOCK);
        const size_t samples = courier_speaker_read(modem, sound, BLOCK);
        const size_t bytes   = courier_read(modem, data, sizeof(data));
        if (isdn)
            step_isdn();
        else if (line) {
            const bool up = phone.fitted ? phone.step(said, courier_status(modem) & COURIER_DCD, exchange().in_call(*line)) :
                                           courier_off_hook(modem);
            ringing       = exchange().step(*line, up, said, heard, quit);
        }
        save(false);
        save_rom(false);
        if (line && line->direct) {
            watch(bytes > 0);
            if (bytes || std::any_of(sound, sound + samples, [](int16_t s) { return s != 0; }))
                idle = std::min(idle, 0);
            if (data_way == MODEM)
                exchange().rest(*line, down);
        }

        std::lock_guard<std::mutex> lock(mutex);
        const unsigned now = courier_status(modem) | (ringing ? 0x40 : 0);
        if (now != status)
            put(1, uint8_t(status = now));
        if (const unsigned lit = courier_lamps(modem); lit != lamps) {
            put(9, uint8_t(lit));
            if ((lit ^ lamps) >> 8)
                put(11, uint8_t(lit >> 8));
            lamps = lit;
        }
        for (size_t i = 0; i < bytes; i++)
            put(0, data[i]);
        for (const uint8_t val : down)
            put(0, val);
        down.clear();
        for (size_t i = 0; i < samples; i++) {
            silence = sound[i] ? 0 : silence + 1;
            /* The pauses in a sound are part of it. */
            if ((silence < COURIER_LINE_RATE / 2) && (out.size() < FULL / 4))
                put(10, ulaw_encode(sound[i]));
        }
    }

    /* A real modem at the other end of a call hangs up if this one stops, so in
       a call through a SIP server the modem does not wait for the machine, which
       may be paused or slow. The sound from there gives the time, or else the clock. */
    void keep_pace()
    {
        const auto now = std::chrono::steady_clock::now();

        pace += std::chrono::milliseconds(1);
        if (line->paced || (now - pace > std::chrono::milliseconds(500)))
            pace = now;
        else if (pace > now)
            std::this_thread::sleep_until(pace);
    }

    void run()
    {
        std::vector<uint8_t> records;

        for (;;) {
            {
                std::unique_lock<std::mutex> lock(mutex);
                changed.wait(lock, [this] { return quit || live || (due > 0); });
                if (quit)
                    break;
                if (behind != hold_up()) {
                    behind = !behind;
                    set_signals();
                }
                records.clear();
                records.swap(in);
            }
            millisecond(records);
            const bool call = line && line->sip && exchange().in_service(*line);
            {
                std::lock_guard<std::mutex> lock(mutex);
                if (due > 0)
                    due--;
                if (call && !live)
                    pace = std::chrono::steady_clock::now();
                live = call;
            }
            changed.notify_all();
            if (call)
                keep_pace();
        }
    }
};

namespace {

std::string
digits(const char *number)
{
    std::string result;

    for (const char *c = number; (c != nullptr) && *c; c++)
        if (((*c >= '0') && (*c <= '9')) || (*c == '*') || (*c == '#'))
            result += *c;
    return result;
}

std::string
trimmed(const char *text)
{
    const std::string s    = text ? text : "";
    const size_t      from = s.find_first_not_of(" \t\r\n");

    return (from == std::string::npos) ? "" : s.substr(from, s.find_last_not_of(" \t\r\n") - from + 1);
}

std::vector<std::string>
words(const char *text)
{
    std::vector<std::string> result(1);

    for (const char *c = text; (c != nullptr) && *c; c++)
        if ((*c != ' ') && (*c != ',') && (*c != ';'))
            result.back() += *c;
        else if (!result.back().empty())
            result.emplace_back();
    if (result.back().empty())
        result.pop_back();
    return result;
}

/* The file with the firmware that a modem was sent, for the one it came with. */
std::string
updated_name(const std::string &nvr_name, const std::string &firmware)
{
    const size_t from = firmware.find_last_of("/\\") + 1;

    return nvr_name.substr(0, nvr_name.rfind('.')) + "_" + firmware.substr(from);
}

/* Bit 1 of the software modem's inputs is its ring detector. */
void
outside_inputs(void *priv, uint16_t inputs)
{
    static_cast<Exchange::Line *>(priv)->bell = (inputs & 0x0002) != 0;
}

} // namespace

/* The firmware as the modem that keeps its settings in nvr_name has it. */
static std::vector<uint8_t>
load_firmware(const char *firmware, const char *nvr_name)
{
    /* The I-modem's is the largest, and the 1991 HST's the smallest. */
    std::vector<uint8_t> rom;
    for (const size_t size : { COURIER_IMODEM_ROM_SIZE, COURIER_ROM_SIZE, COURIER_XJ1560_ROM_SIZE, COURIER_HST_ROM_SIZE })
        if (rom.empty())
            rom = load(rom_fopen(firmware, const_cast<char *>("rb")), size);
    const auto updated = load(nvr_fopen(const_cast<char *>(updated_name(nvr_name, firmware).c_str()), const_cast<char *>("rb")), rom.size());

    const int  model   = courier_rom_model(rom.data(), rom.size());

    if (!rom.empty() && !updated.empty() && (courier_rom_model(updated.data(), updated.size()) == model) &&
        ((model != COURIER_MODEL_IMODEM) || courier_rom_whole(updated.data(), updated.size())))
        return updated;
    return rom;
}

size_t
courier_board_firmware(const char *firmware, const char *nvr_name, uint8_t *rom, size_t size)
{
    const auto data = load_firmware(firmware, nvr_name);

    if (data.size() > size)
        return 0;
    std::copy(data.begin(), data.end(), rom);
    return data.size();
}

courier_board_t *
courier_board_open(const char *firmware, const char *nvr_name, int internal, unsigned switches, int cable, const courier_line_t *line)
{
    const auto   rom           = load_firmware(firmware, nvr_name);
    const int    model         = courier_rom_model(rom.data(), rom.size());
    const size_t settings_size = courier_settings_size(model);
    const auto   dsp           = load_dsp(model);
    auto         settings      = load(nvr_fopen(const_cast<char *>(nvr_name), const_cast<char *>("rb")), settings_size);

    if (rom.empty() || dsp.empty() || (model < 0))
        return nullptr;
    if (settings.empty()) {
        settings.resize(settings_size);
        courier_settings_factory(settings.data(), settings.size());
    }

    /* Firmware without that country would not obey any command. */
    char country[COURIER_COUNTRY_LENGTH + 1] = "";
    if ((model != COURIER_MODEL_IMODEM) && (model != COURIER_MODEL_HST) && !is_card(model) &&
        courier_rom_country(rom.data(), rom.size(), courier_settings_get(settings.data(), settings.size(), "COUNTRY"), country)) {
        courier_settings_set_country(settings.data(), settings.size(), rom.data(), rom.size(), 0);
        courier_rom_country(rom.data(), rom.size(), 0, country);
    }

    courier_t *modem = courier_new(rom.data(), rom.size(), dsp.data(), dsp.size(), settings.data(),
                                   internal ? COURIER_BOARD_INTERNAL : COURIER_BOARD_EXTERNAL);
    if (modem == nullptr)
        return nullptr;
    courier_set_switches(modem, switches);
    courier_reset(modem);
    const bool cellular = (cable != 0) && (courier_set_cable(modem, cable) == 0);

    auto *board     = new courier_board_t;
    board->phone.fitted = cellular;
    board->modem = modem;
    board->path  = nvr_path(const_cast<char *>(nvr_name));
    board->saved = settings;
    board->rom_path = nvr_path(const_cast<char *>(updated_name(nvr_name, firmware).c_str()));
    board->rom_size = rom.size();
    board->model    = model;
    if (line != nullptr) {
        board->line         = exchange().attach(digits(line->number));
        board->line->sound  = &courier_board::country_tones(line->russian ? "Russia" : country);
        board->line->digital = model == COURIER_MODEL_IMODEM;
        board->line->direct = (line->direct != 0) && !board->line->digital;
        board->line->russian = line->russian != 0;
        if (line->internet != nullptr) {
            board->line->internet = digits(line->internet);
            board->line->outside  = softmodem_init(outside_inputs, board->line);
        }
        if (line->sip_server != nullptr) {
            SipLine::Account account;
            account.server   = trimmed(line->sip_server);
            account.user     = trimmed(line->sip_user);
            account.password = line->sip_password ? line->sip_password : "";
            account.port     = line->sip_port;
            account.alaw     = line->sip_alaw != 0;
            account.octets   = board->line->digital;
            if (!account.server.empty())
                board->line->sip.reset(new SipLine(account, board->line->bell));
        }
        if (line->others != COURIER_OTHERS_NONE) {
            const bool network = line->others == COURIER_OTHERS_NETWORK;
            exchange().link(*board->line, network, words(network ? line->hosts : nullptr));
        }
    }
    board->thread = std::thread([board] { board->run(); });
    return board;
}

void
courier_board_close(courier_board_t *board)
{
    {
        std::lock_guard<std::mutex> lock(board->mutex);
        board->quit = true;
    }
    if ((board->line != nullptr) && board->line->sip)
        board->line->sip->quit();
    board->changed.notify_all();
    board->thread.join();
    if (board->line != nullptr) {
        if (board->line->outside != nullptr)
            softmodem_close(board->line->outside);
        board->line->sip.reset(); /* without the exchange waiting for it */
        exchange().detach(board->line);
    }
    board->save(true);
    board->save_rom(true);
    courier_free(board->modem);
    delete board;
}

void
courier_board_tick(courier_board_t *board)
{
    if ((board->line != nullptr) && (board->line->outside != nullptr))
        exchange().serve(*board->line, board->speed);
    if ((board->line != nullptr) && board->line->linked)
        exchange().serve_links();

    std::unique_lock<std::mutex> lock(board->mutex);

    board->due++;
    board->ticked = std::chrono::steady_clock::now();
    board->changed.notify_all();
    /* Two modems in a call can only go on if both are given time, so this
       does not wait for ever. */
    if (board->due > courier_board_t::AHEAD)
        board->changed.wait_for(lock, std::chrono::milliseconds(20),
                                [board] { return board->due <= courier_board_t::AHEAD; });
}

void
courier_board_send(courier_board_t *board, const uint8_t *records, size_t len)
{
    std::lock_guard<std::mutex> lock(board->mutex);

    board->in.insert(board->in.end(), records, records + len);
}

int
courier_board_account(const courier_board_t *board)
{
    return (board->line && board->line->sip) ? board->line->sip->registration() : COURIER_ACCOUNT_NONE;
}

size_t
courier_board_receive(courier_board_t *board, uint8_t *records, size_t len, size_t unread)
{
    std::lock_guard<std::mutex> lock(board->mutex);

    len = std::min(len, board->out.size()) & ~size_t(1);
    /* From what was kept, only a little that is on its way when RTS goes off. */
    if (board->keeping) {
        size_t room = (board->wait || (unread >= 16)) ? 0 : 16 - unread;
        for (size_t i = 0; i < len; i += 2)
            if ((board->out[i] == 0) && !room--)
                len = i;
    }
    std::copy_n(board->out.begin(), len, records);
    board->out.erase(board->out.begin(), board->out.begin() + len);
    for (size_t i = 0; i < len; i += 2)
        if (records[i] == 0) {
            board->waiting--;
            unread++;
        }
    board->unread = unread;
    return len;
}
