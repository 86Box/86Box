/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier modem: the network at the end of an ISDN line.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
// The other end of an I-modem's ISDN line: the network's half of Q.921 and Q.931
// on the D channel, and the B channel of one call. It knows the modem only by
// the frames that the ISDN chip gives and takes.
#pragma once
#include <algorithm>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

#include "isdn_controller.hpp"

namespace courier_board {

class IsdnExchange {
public:
    using Frame = IsdnController::Frame;
    enum Call { NONE, OFFERED, RINGING, DIALLED, CONNECTING, ACTIVE, CLEARING };
    // What a call carries, as Q.931's transfer capability has it.
    enum Bearer { SPEECH = 0x00, DATA = 0x08, DATA_56K = 0x09, AUDIO = 0x10 };
    enum { NORMAL_CLEARING = 16, BUSY = 17, NO_ANSWER = 19, REJECTED = 21 };

    // `clock` is what `now` counts, in Hz.
    IsdnExchange(IsdnController &chip, uint64_t clock) : chip_(chip), clock_(clock) {}

    Call call() const { return call_; }
    // Of the call the modem has made, or been offered.
    const std::string &number() const { return number_; }
    unsigned bearer() const { return bearer_; }
    unsigned cause() const { return cause_; }
    // How the caller will use it, which the network passes on as it is.
    const Frame &compatibility() const { return compatibility_; }

    // The modem starts again, so that its chip lets go of the line. There are no links
    // or call, and the network brings the line up once more.
    void restart() {
        chip_.line_state(0);
        step_ = 0;
        began_ = now_;
        links_.clear();
        terminals_.clear();
        outgoing_.clear();
        arrives_ = NEVER_;
        forget();
    }

    // Speech and audio calls are mu-law with American exchanges and A-law with European
    // ones, and the modem takes only what goes with its *W. GERMAN is what Germany had
    // before that, with a protocol of its own, 1TR6.
    enum Kind { AMERICAN, EUROPEAN, GERMAN };
    // Offer the modem a call. False if it has one.
    bool offer(const std::string &from, const std::string &to, unsigned bearer, const Frame &compatibility = {}, Kind kind = AMERICAN) {
        if (call_ != NONE || !chip_.activated()) return false;
        ours_ = true;
        reference_ = 1;
        call_ = OFFERED;
        channel_ = 0;
        number_ = to;
        bearer_ = bearer;
        cause_ = 0;
        ended_ = NORMAL_CLEARING;
        tries_ = 0;
        german_ = kind == GERMAN;
        if (german_) {
            setup_ = message(SETUP, true);
            add(setup_, CHANNEL, {0x89});
            add(setup_, CALLING, from.empty() ? Frame{} : text({0x81}, from));
            if (!to.empty()) add(setup_, CALLED, text({0x81}, to));
            setup_.push_back(OTHER_SET);
            add(setup_, SERVICE, service(bearer, compatibility));
            send_setup();
            return true;
        }
        Frame capability{uint8_t(0x80 | bearer), 0x90};
        if (bearer == SPEECH || bearer == AUDIO) capability.push_back(kind == AMERICAN ? 0xa2 : 0xa3);
        setup_ = message(SETUP, true);
        add(setup_, CAPABILITY, capability);
        add(setup_, CHANNEL, {0x89});
        // Of no numbering plan, or with a DMS-100 the modem does not show it.
        if (!from.empty()) add(setup_, CALLING, text({0x00, 0x83}, from));
        if (!to.empty()) add(setup_, CALLED, text({0x81}, to));
        if (!compatibility.empty()) add(setup_, COMPATIBILITY, compatibility);
        send_setup();
        return true;
    }
    // The far end rings.
    void ringing() {
        if (call_ != DIALLED || alerted_) return;
        alerted_ = true;
        Frame m = message(ALERTING, false);
        // With a DMS-100 the modem gives the call up if this is not said, and it says
        // RINGING only for this.
        if (!german_) add(m, SIGNAL, {0x01});
        say(m);
    }
    // The far end has answered the call the modem made.
    void answer() {
        if (call_ != DIALLED) return;
        Frame m = message(CONNECT, false);
        // The date and time, which the modem does not read but gives the call up without.
        if (german_) { m.push_back(OTHER_SET); add(m, DATE, {}); }
        say(m);
        // Not every modem acknowledges it, and by Q.931 the network does not wait for that:
        // with France's VNx this one does not.
        connected();
    }
    // The far end has cleared, or refused.
    void clear(unsigned cause = NORMAL_CLEARING) {
        if (call_ == NONE || call_ == CLEARING) return;
        cause_ = cause;
        ended_ = cause;
        if (call_ == OFFERED) { forget(); return; }
        Frame m = message(DISCONNECT, ours_);
        add_cause(m, cause);
        say(m);
        call_ = CLEARING;
        call_timer_ = now_ + T305 * clock_;
    }

    // The octets of the call.
    void hear(uint8_t octet) { if (call_ == ACTIVE) chip_.b_in[channel_].push_back(octet); }
    size_t unheard() const { return chip_.b_in[channel_].size(); }
    bool said(uint8_t &octet) {
        auto &from = chip_.b_out[channel_];
        if (call_ != ACTIVE || from.empty()) return false;
        octet = from.front();
        from.pop_front();
        return true;
    }

    void advance(uint64_t now) {
        now_ = now;
        // The network brings the line up in steps, as the modem's chip sees them.
        static constexpr uint8_t steps[] = {0, 4, 5};
        if (step_ < 3 && now >= began_ + clock_ * 6 / 10 + step_ * (clock_ / 10)) chip_.line_state(steps[step_++]);
        if (!chip_.activated()) return;
        for (; !chip_.sent.empty(); chip_.sent.pop_front()) receive(chip_.sent.front());
        timers();
        transmit();
    }

private:
    enum { SABME = 0x6f, UA = 0x63, DISC = 0x43, DM = 0x0f, UI = 0x03, POLL = 0x10 };
    enum { RR = 1, RNR = 5, REJ = 9 };
    enum { ALERTING = 1, PROCEEDING = 2, SETUP = 5, CONNECT = 7, SETUP_ACKNOWLEDGE = 0x0d, CONNECT_ACKNOWLEDGE = 0x0f, DISCONNECT = 0x45,
           RELEASE = 0x4d, RELEASE_COMPLETE = 0x5a, STATUS_ENQUIRY = 0x75, INFORMATION = 0x7b, STATUS = 0x7d };
    enum { CAPABILITY = 0x04, CAUSE = 0x08, CALL_STATE = 0x14, CHANNEL = 0x18, KEYPAD = 0x2c, SIGNAL = 0x34, ENDPOINT = 0x3a, CALLING = 0x6c, CALLED = 0x70, COMPATIBILITY = 0x7c };
    enum { EVERYONE = 127, MANAGEMENT = 63 };
    enum { Q931 = 0x08, GERMANY = 0x41 };
    // 1TR6 says what a call is for in an element of the sixth set.
    enum { OTHER_SET = 0x9e, SERVICE = 0x01, DATE = 0x03, TELEPHONY = 1, FROM_ANALOG = 2, DATA_SERVICE = 7, V110_SERVICE = 0xc7 };
    // Seconds, and how often.
    enum { T200 = 1, N200 = 3, T303 = 4, T305 = 30 };

    // A terminal's data link. Only one frame waits for its answer at a time.
    struct Link {
        bool up = false, busy = false, waiting = false;
        uint8_t next = 0, expected = 0;
        int tries = 0;
        uint64_t timer = NEVER_;
        std::deque<Frame> queue;
    };
    static constexpr uint64_t NEVER_ = ~uint64_t(0);

    IsdnController &chip_;
    uint64_t clock_, now_ = 0, call_timer_ = NEVER_, arrives_ = NEVER_;
    int step_ = 0, tries_ = 0;
    uint64_t began_ = 0; // when it last had no line
    std::map<int, Link> links_;
    std::map<unsigned, int> terminals_; // the number each was given, by its own reference
    Call call_ = NONE;
    bool ours_ = false, german_ = false, alerted_ = false;
    unsigned reference_ = 0, bearer_ = 0, cause_ = 0, ended_ = NORMAL_CLEARING;
    int terminal_ = 0, channel_ = 0;
    std::string number_;
    Frame setup_, compatibility_;
    std::deque<Frame> outgoing_;

    // --- Frames ---
    void send(int sapi, int tei, bool command, Frame rest) {
        rest.insert(rest.begin(), {uint8_t(sapi << 2 | (command ? 2 : 0)), uint8_t(tei << 1 | 1)});
        outgoing_.push_back(rest);
    }
    // One frame after another at the D channel's 16 kbit/s, with a flag and the
    // two octets of its check.
    void transmit() {
        while (!outgoing_.empty()) {
            if (arrives_ == NEVER_) arrives_ = now_ + (outgoing_.front().size() + 3) * clock_ / 2000;
            if (now_ < arrives_) return;
            chip_.deliver(outgoing_.front());
            outgoing_.pop_front();
            arrives_ = NEVER_;
        }
    }
    void receive(const Frame &f) {
        if (f.size() < 3 || (f[0] & 1) || !(f[1] & 1)) return;
        const int sapi = f[0] >> 2, tei = f[1] >> 1;
        const bool command = !(f[0] & 2);
        const uint8_t control = f[2];
        if (sapi == MANAGEMENT) { if ((control & ~POLL) == UI) manage(f); return; }
        if (sapi != 0) return;
        if ((control & 3) == 3) { unnumbered(tei, uint8_t(control & ~POLL), control & POLL); return; }
        if (f.size() < 4) return;
        auto found = links_.find(tei);
        if (found == links_.end() || !found->second.up) return;
        Link &link = found->second;
        const uint8_t reached = f[3] >> 1;
        const bool poll = f[3] & 1;
        if (link.waiting && reached == link.next) { link.waiting = false; link.timer = NEVER_; link.queue.pop_front(); }
        else if (reached != (link.waiting ? (link.next + 127) & 127 : link.next)) return;
        if (control & 1) {
            const uint8_t kind = control & 0x0f;
            link.busy = kind == RNR;
            if (kind == RR && command && poll) supervise(tei, link, RR, false, true);
            if (kind == REJ && link.waiting) repeat(tei, link);
            flush(tei, link);
            return;
        }
        if (control >> 1 != link.expected) { supervise(tei, link, REJ, false, poll); return; }
        link.expected = (link.expected + 1) & 127;
        supervise(tei, link, RR, false, poll);
        if (f.size() > 7) message(tei, f);
        flush(tei, links_[tei]);
    }
    void unnumbered(int tei, uint8_t kind, bool poll) {
        if (kind == (SABME & ~POLL)) {
            Link &link = links_[tei];
            link = Link{};
            link.up = true;
            send(0, tei, false, {uint8_t(UA | (poll ? POLL : 0))});
        } else if (kind == DISC) {
            links_[tei] = Link{};
            if (call_ != NONE && tei == terminal_) forget();
            send(0, tei, false, {uint8_t(UA | (poll ? POLL : 0))});
        }
    }
    void supervise(int tei, const Link &link, int kind, bool command, bool poll) {
        send(0, tei, command, {uint8_t(kind), uint8_t(link.expected << 1 | poll)});
    }
    void repeat(int tei, Link &link) {
        Frame f{uint8_t(((link.next + 127) & 127) << 1), uint8_t(link.expected << 1)};
        f.insert(f.end(), link.queue.front().begin(), link.queue.front().end());
        send(0, tei, true, f);
        link.timer = now_ + T200 * clock_;
    }
    void flush(int tei, Link &link) {
        if (!link.up || link.busy || link.waiting || link.queue.empty()) return;
        link.waiting = true;
        link.tries = 0;
        link.next = (link.next + 1) & 127;
        repeat(tei, link);
    }
    // A terminal asks for its number, by a reference of its own choice.
    void manage(const Frame &f) {
        enum { REQUEST = 1, ASSIGNED = 2, DENIED = 3, CHECK = 4, VERIFY = 7 };
        if (f.size() < 8 || f[3] != 0x0f) return;
        const unsigned reference = f[4] << 8 | f[5];
        const int wanted = f[7] >> 1;
        const auto answer = [&](unsigned r, int kind, int tei) {
            send(MANAGEMENT, EVERYONE, true, {UI, 0x0f, uint8_t(r >> 8), uint8_t(r), uint8_t(kind), uint8_t(tei << 1 | 1)});
        };
        if (f[6] == VERIFY) { answer(0, CHECK, wanted); return; }
        if (f[6] != REQUEST) return;
        const auto taken = [&](int tei) {
            return std::any_of(terminals_.begin(), terminals_.end(), [&](const auto &t) { return t.second == tei; });
        };
        int tei = wanted;
        if (wanted == EVERYONE) for (tei = 64; tei < EVERYONE && taken(tei);) ++tei;
        if (tei == EVERYONE || taken(tei)) { answer(reference, DENIED, wanted); return; }
        terminals_[reference] = tei;
        answer(reference, ASSIGNED, tei);
    }

    // --- Messages ---
    Frame message(int kind, bool originator) const { return {uint8_t(german_ ? GERMANY : Q931), 0x01, uint8_t((originator ? 0 : 0x80) | reference_), uint8_t(kind)}; }
    static void add(Frame &m, int element, const Frame &contents) {
        m.push_back(uint8_t(element));
        m.push_back(uint8_t(contents.size()));
        m.insert(m.end(), contents.begin(), contents.end());
    }
    // 1TR6 has its own numbers for the causes.
    struct Cause { uint8_t q850, german; };
    static constexpr Cause CAUSES[] = {{NORMAL_CLEARING, 0x5a}, {BUSY, 0x3b}, {NO_ANSWER, 0x3a}, {18, 0x3a}, {REJECTED, 0x3e},
                                       {1, 0x35}, {22, 0x38}, {27, 0x39}, {34, 0x0a}, {65, 0x03}, {88, 0x03}};
    void add_cause(Frame &m, unsigned cause) const {
        if (!german_) { add(m, CAUSE, {0x82, uint8_t(0x80 | cause)}); return; }
        uint8_t german = 0x59; // the network's fault
        for (const Cause &c : CAUSES) if (c.q850 == cause) german = c.german;
        add(m, CAUSE, {uint8_t(0x80 | german)});
    }
    static unsigned german_cause(unsigned cause) {
        for (const Cause &c : CAUSES) if (c.german == cause) return c.q850;
        return NORMAL_CLEARING;
    }
    static Frame service(unsigned bearer, const Frame &compatibility) {
        if (bearer == AUDIO) return {TELEPHONY, FROM_ANALOG};
        if (bearer == SPEECH) return {TELEPHONY, 1};
        return {DATA_SERVICE, uint8_t(compatibility.size() > 2 && compatibility[2] == v110()[2] ? V110_SERVICE : 0)};
    }
    // What the modem says of its V.110 on the other kinds of line.
    static Frame v110() { return {0x88, 0x90, 0x21, 0x4b, 0x60, 0xbb}; }
    static Frame text(Frame start, const std::string &s) { start.insert(start.end(), s.begin(), s.end()); return start; }
    void say(const Frame &m) {
        Link &link = links_[terminal_];
        link.queue.push_back(m);
        flush(terminal_, link);
    }
    // To a terminal that has a link, or to all of them.
    void send_setup() {
        call_timer_ = now_ + T303 * clock_;
        for (auto &l : links_) if (l.second.up) { l.second.queue.push_back(setup_); flush(l.first, l.second); return; }
        Frame f{UI};
        f.insert(f.end(), setup_.begin(), setup_.end());
        send(0, EVERYONE, true, f);
    }
    void forget() { call_ = NONE; call_timer_ = NEVER_; for (int b = 0; b < 2; ++b) chip_.b_in[b].clear(); }
    void connected() {
        call_ = ACTIVE;
        call_timer_ = NEVER_;
        chip_.b_in[channel_].clear();
        chip_.b_out[channel_].clear();
    }
    void message(int tei, const Frame &f) {
        size_t at = 4;
        const uint8_t protocol = f[at++];
        if (protocol != Q931 && protocol != GERMANY) return;
        const size_t length = f[at++] & 15;
        if (at + length >= f.size()) return;
        unsigned reference = 0;
        const bool theirs = length && !(f[at] & 0x80);
        for (size_t i = 0; i < length; ++i) reference = reference << 8 | (i ? f[at + i] : f[at] & 0x7f);
        at += length;
        const int kind = f[at++];
        std::map<int, Frame> elements;
        while (at < f.size()) {
            if (f[at] & 0x80) { ++at; continue; }
            if (at + 2 > f.size() || at + 2 + f[at + 1] > f.size()) break;
            elements[f[at]].assign(f.begin() + long(at) + 2, f.begin() + long(at) + 2 + f[at + 1]);
            at += 2u + f[at + 1];
        }
        if (kind == INFORMATION) {
            // A terminal gives its service profile, and is told that it will do.
            if (elements.count(ENDPOINT)) {
                // It may have asked without a reference, and then it has the answer so.
                Frame m{Q931, uint8_t(length ? 1 : 0)};
                if (length) m.push_back(uint8_t((theirs ? 0x80 : 0) | reference));
                m.push_back(INFORMATION);
                add(m, ENDPOINT, {0, 0});
                links_[tei].queue.push_back(m);
            }
            return;
        }
        if (kind == SETUP) {
            const bool free = call_ == NONE;
            const unsigned current = reference_;
            const int terminal = terminal_;
            const bool german = german_;
            reference_ = reference;
            terminal_ = tei;
            german_ = protocol == GERMANY;
            if (!free) {
                Frame m = message(RELEASE_COMPLETE, false);
                add_cause(m, BUSY);
                say(m);
                reference_ = current;
                terminal_ = terminal;
                german_ = german;
                return;
            }
            const Frame &capability = elements[CAPABILITY], &channel = elements[CHANNEL], &called = elements[CALLED], &keypad = elements[KEYPAD];
            ours_ = false;
            cause_ = 0;
            ended_ = NORMAL_CLEARING;
            bearer_ = capability.empty() ? unsigned(AUDIO) : capability[0] & 0x1fu;
            channel_ = !channel.empty() && (channel[0] & 3) == 2 ? 1 : 0;
            compatibility_ = elements[COMPATIBILITY];
            const Frame &use = elements[SERVICE];
            if (german_ && use.size() > 1) {
                bearer_ = use[0] == DATA_SERVICE ? DATA : use[1] == FROM_ANALOG ? AUDIO : SPEECH;
                if (use[0] == DATA_SERVICE && use[1] == V110_SERVICE) compatibility_ = v110();
            }
            number_.clear();
            if (called.size() > 1) number_.assign(called.begin() + (called[0] & 0x80 ? 1 : 2), called.end());
            else number_.assign(keypad.begin(), keypad.end());
            call_ = DIALLED;
            alerted_ = false;
            Frame m = message(german_ ? SETUP_ACKNOWLEDGE : PROCEEDING, false);
            add(m, CHANNEL, {uint8_t(0x89 + channel_)});
            say(m);
            if (german_) say(message(PROCEEDING, false));
            return;
        }
        if (kind == STATUS_ENQUIRY) {
            Frame m{0x08, 0x01, uint8_t((theirs ? 0x80 : 0) | reference), STATUS};
            add(m, CAUSE, {0x82, 0x80 | 30});
            add(m, CALL_STATE, {uint8_t(call_ == ACTIVE ? 10 : 0)});
            links_[tei].queue.push_back(m);
            return;
        }
        if (call_ == NONE || !reference || reference != reference_ || theirs == ours_) {
            // A call that is over here has to be over there.
            if (kind == RELEASE || kind == DISCONNECT)
                links_[tei].queue.push_back({protocol, 0x01, uint8_t((theirs ? 0x80 : 0) | reference), RELEASE_COMPLETE});
            return;
        }
        if (call_ == OFFERED) terminal_ = tei;
        if (elements.count(CAUSE) && elements[CAUSE].size() > 1 && !german_) cause_ = elements[CAUSE].back() & 0x7f;
        if (elements.count(CAUSE) && !elements[CAUSE].empty() && german_) cause_ = german_cause(elements[CAUSE][0] & 0x7f);
        switch (kind) {
        case ALERTING: case PROCEEDING:
            if (call_ == OFFERED || call_ == RINGING) { call_ = RINGING; call_timer_ = NEVER_; }
            break;
        case CONNECT:
            if (elements.count(CHANNEL) && !elements[CHANNEL].empty()) channel_ = (elements[CHANNEL][0] & 3) == 2;
            connected();
            say(message(CONNECT_ACKNOWLEDGE, true));
            break;
        case CONNECT_ACKNOWLEDGE: break;
        case DISCONNECT:
            say(message(RELEASE, ours_));
            call_ = CLEARING;
            call_timer_ = now_ + T303 * clock_;
            break;
        case RELEASE: {
            Frame m = message(RELEASE_COMPLETE, ours_);
            if (german_) add_cause(m, ended_); // where the modem looks for it
            say(m);
            forget();
            break;
        }
        case RELEASE_COMPLETE: forget(); break;
        }
    }

    void timers() {
        for (auto &l : links_) {
            Link &link = l.second;
            if (now_ < link.timer) continue;
            if (++link.tries > N200) {
                link = Link{};
                if (call_ != NONE && l.first == terminal_) forget();
            } else if (link.busy) { supervise(l.first, link, RR, true, true); link.timer = now_ + T200 * clock_; }
            else repeat(l.first, link);
        }
        if (now_ < call_timer_) return;
        // Nothing has answered the offer: once more, and then it is over.
        if (call_ == OFFERED && !tries_++) send_setup();
        else forget();
    }
};

} // namespace courier_board
