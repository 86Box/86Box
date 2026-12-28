/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          A telephone line from a SIP server, for the built-in Courier:
 *          SIP over UDP (RFC 3261) with digest authentication, and G.711
 *          over RTP (RFC 3550, 3551).
 *
 *          A modem needs every sample, and in time. So there is no silence
 *          suppression, no concealment and no resampling: the modem gets the
 *          far end's samples one for one and gives as many, and the machine
 *          waits when it is ahead. What is lost on the way is replaced with
 *          as much silence, to keep the rest where it belongs.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#ifdef _WIN32
#    include <winsock2.h>
#    include <ws2tcpip.h>
#else
#    include <arpa/inet.h>
#    include <fcntl.h>
#    include <netdb.h>
#    include <netinet/in.h>
#    include <sys/select.h>
#    include <sys/socket.h>
#    include <unistd.h>
#    define SOCKET int
#endif

extern "C" {
#include <86box/86box.h>
}
#include <86box/char_courier.h>
#include <86box/modem/modem_crypto.h>

#include "char_courier_sip.hpp"

namespace {

using Clock  = std::chrono::steady_clock;
using Time   = Clock::time_point;
using Ms     = std::chrono::milliseconds;
using Header = std::pair<std::string, std::string>;

constexpr SOCKET NONE    = SOCKET(-1);
constexpr size_t PACKET  = 160; /* samples in one that is sent, 20 ms */
constexpr size_t CUSHION = 480; /* samples there before the first is used, each way */
constexpr size_t MOST    = 4000; /* beyond that some are dropped */
constexpr size_t RATE    = 8000;
constexpr int    CLEARMODE = 97; /* the payload type that this end offers for octets */

void
close_socket(SOCKET &sock)
{
    if (sock != NONE)
#ifdef _WIN32
        closesocket(sock);
#else
        close(sock);
#endif
    sock = NONE;
}

SOCKET
open_socket(int port)
{
    SOCKET      sock = socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in address {};

    if (sock == NONE)
        return NONE;
    address.sin_family = AF_INET;
    address.sin_port   = htons(uint16_t(port));
    if (bind(sock, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) {
        close_socket(sock);
        return NONE;
    }
#ifdef _WIN32
    u_long yes = 1;
    ioctlsocket(sock, FIONBIO, &yes);
#else
    fcntl(sock, F_SETFL, fcntl(sock, F_GETFL, 0) | O_NONBLOCK);
#endif
    return sock;
}

sockaddr_in
own_address(SOCKET sock)
{
    sockaddr_in address {};
    socklen_t   len = sizeof(address);

    getsockname(sock, reinterpret_cast<sockaddr *>(&address), &len);
    return address;
}

std::string
text(const in_addr &address)
{
    char buffer[INET_ADDRSTRLEN] = "";

    inet_ntop(AF_INET, const_cast<in_addr *>(&address), buffer, sizeof(buffer));
    return buffer;
}

uint32_t
chance()
{
    std::random_device device;
    return device();
}

std::string
token()
{
    char buffer[20];

    snprintf(buffer, sizeof(buffer), "%08x%08x", chance(), chance());
    return buffer;
}

std::string
md5(const std::string &data)
{
    uint8_t     digest[MD5_DIGEST_LENGTH];
    char        hex[3];
    std::string result;

    modem_md5(reinterpret_cast<const uint8_t *>(data.data()), data.size(), digest);
    for (const uint8_t byte : digest) {
        snprintf(hex, sizeof(hex), "%02x", byte);
        result += hex;
    }
    return result;
}

std::string
lower(std::string s)
{
    for (char &c : s)
        if ((c >= 'A') && (c <= 'Z'))
            c += 'a' - 'A';
    return s;
}

std::string
trim(const std::string &s)
{
    const size_t from = s.find_first_not_of(" \t\r");

    return (from == std::string::npos) ? "" : s.substr(from, s.find_last_not_of(" \t\r") - from + 1);
}

/* What follows a name and =, in quotes or not. */
std::string
parameter(const std::string &from, const std::string &name)
{
    bool   quoted = false;
    size_t start  = 0;

    for (size_t i = 0; i <= from.size(); i++) {
        if ((i < from.size()) && (from[i] == '"') && !(quoted && (from[i - 1] == '\\')))
            quoted = !quoted;
        if ((i < from.size()) && (quoted || !strchr(",; \t", from[i])))
            continue;
        const std::string part  = from.substr(start, i - start);
        const size_t      equal = part.find('=');
        start                   = i + 1;
        if ((equal == std::string::npos) || (lower(part.substr(0, equal)) != name))
            continue;
        std::string value = part.substr(equal + 1);
        if ((value.size() >= 2) && (value.front() == '"') && (value.back() == '"'))
            value = value.substr(1, value.size() - 2);
        return value;
    }
    return "";
}

/* The URI of a From, a Contact or the like. */
std::string
uri_of(const std::string &value)
{
    const size_t quote = (!value.empty() && (value[0] == '"')) ? value.find('"', 1) : 0;
    const size_t open  = value.find('<', (quote == std::string::npos) ? 0 : quote);
    const size_t close = value.find('>', open);

    if ((open != std::string::npos) && (close != std::string::npos))
        return value.substr(open + 1, close - open - 1);
    return trim(value.substr(0, value.find(';')));
}

struct Message {
    std::string         method; /* of a request */
    std::string         uri;
    int                 status = 0; /* of a response */
    std::vector<Header> headers;
    std::string         body;

    explicit Message(const std::string &data)
    {
        const size_t end  = data.find("\r\n\r\n");
        size_t       from = 0;
        bool         first = true;

        if (end == std::string::npos)
            return;
        body = data.substr(end + 4);
        while (from < end) {
            const size_t      to   = std::min(data.find("\r\n", from), end);
            const std::string line = data.substr(from, to - from);
            from                   = to + 2;
            if (first) {
                const size_t space = line.find(' ');
                first              = false;
                if (space == std::string::npos)
                    return;
                if (!line.compare(0, 8, "SIP/2.0 "))
                    status = atoi(line.c_str() + 8);
                else {
                    method = line.substr(0, space);
                    uri    = line.substr(space + 1, line.find(' ', space + 1) - space - 1);
                }
            } else if (!line.empty() && strchr(" \t", line[0]) && !headers.empty())
                headers.back().second += " " + trim(line);
            else if (const size_t colon = line.find(':'); colon != std::string::npos)
                headers.emplace_back(full(lower(trim(line.substr(0, colon)))), trim(line.substr(colon + 1)));
        }
    }

    static std::string full(const std::string &name)
    {
        /* No object that is destroyed at exit, when this thread can still be running. */
        static const char *const compact[][2] = {
            { "i", "call-id" }, { "m", "contact" }, { "l", "content-length" }, { "c", "content-type" },
            { "f", "from" }, { "t", "to" }, { "v", "via" }
        };

        for (const auto &form : compact)
            if (name == form[0])
                return form[1];
        return name;
    }

    std::string get(const std::string &name) const
    {
        for (const Header &header : headers)
            if (header.first == name)
                return header.second;
        return "";
    }

    std::vector<std::string> all(const std::string &name) const
    {
        std::vector<std::string> result;

        for (const Header &header : headers)
            if (header.first == name)
                result.push_back(header.second);
        return result;
    }

    unsigned number() const { return unsigned(strtoul(get("cseq").c_str(), nullptr, 10)); }

    std::string about() const
    {
        const std::string cseq  = get("cseq");
        const size_t      space = cseq.find_last_of(" \t");
        return (space == std::string::npos) ? "" : cseq.substr(space + 1);
    }
};

int16_t
expand(uint8_t code, bool alaw)
{
    if (alaw) {
        code ^= 0x55;
        const int segment = (code >> 4) & 7;
        int       value   = ((code & 15) << 4) + 8;
        if (segment)
            value = (value + 0x100) << (segment - 1);
        return int16_t((code & 0x80) ? value : -value);
    }
    code            = uint8_t(~code);
    const int value = ((((code & 15) << 3) + 0x84) << ((code >> 4) & 7)) - 0x84;
    return int16_t((code & 0x80) ? -value : value);
}

/* The nearest code. */
struct Compander {
    uint8_t codes[2][65536 / 4];

    Compander()
    {
        for (int law = 0; law < 2; law++) {
            std::vector<std::pair<int, uint8_t>> values;
            for (int code = 0; code < 256; code++)
                values.emplace_back(expand(uint8_t(code), law), uint8_t(code));
            std::sort(values.begin(), values.end());
            size_t at = 0;
            for (int i = 0; i < 65536 / 4; i++) {
                const int sample = i * 4 - 32768 + 2;
                while ((at + 1 < values.size()) &&
                       (abs(values[at + 1].first - sample) <= abs(values[at].first - sample)))
                    at++;
                /* Two codes are 0 in mu-law. */
                codes[law][i] = values[at].second;
                if (!law && (values[at].first == 0))
                    codes[law][i] = 0xff;
            }
        }
    }

    uint8_t operator()(int16_t sample, bool alaw) const { return codes[alaw][(sample + 32768) / 4]; }
};

std::string
escaped(const std::string &name)
{
    /* What may be in a URI as it is. */
    std::string result;
    char        hex[4];

    for (const char c : name)
        if (((c >= '0') && (c <= '9')) || ((lower({ c })[0] >= 'a') && (lower({ c })[0] <= 'z')) || strchr("-_.!~*'()&=+$,", c))
            result += c;
        else {
            snprintf(hex, sizeof(hex), "%%%02X", uint8_t(c));
            result += hex;
        }
    return result;
}

} // namespace

struct SipLine::Work {
    /* A call, or the registration, which is a dialog of the same kind. */
    struct Dialog {
        std::string              id;
        std::string              tag; /* this end's, of a call from there */
        std::string              local;  /* From, as this end sends it */
        std::string              remote; /* To */
        std::string              target; /* where requests go */
        std::vector<std::string> route;
        unsigned                 cseq = 0;

        /* The last request of this end, while it is on its way. */
        std::string method;
        std::string request;
        std::string branch;
        std::string uri;
        std::string body;
        std::string credentials;
        bool        tried   = false; /* the password */
        bool        waiting = false; /* for any response */
        Time        sent;
        Time        first;
        Ms          again { 500 };

        enum Phase { NEW, PENDING, UP, OVER } phase = NEW;
        bool        incoming = false;
        bool        dropped  = false; /* the line is through with it */
        std::string invite;   /* the branch of theirs, with its number */
        std::string response; /* the last one to it */
        bool        acked = false;
        Message     asked { "" };
        std::string ack; /* of this end, for repeated responses */

        sockaddr_in media {};
        bool        has_media = false;
        bool        alaw      = false;
        bool        clear     = false; /* octets, and nothing else will do for this call */
        int         type      = 0;     /* of the packets */
    };

    Account            account;
    std::atomic<bool> &bell;
    std::string        host;
    int                port = 5060;

    std::mutex              mutex;
    std::condition_variable heard;
    std::atomic<bool>       stop { false };
    bool                    stopped = false;
    std::list<Dialog>       calls;
    Dialog                 *current = nullptr;
    State                   state   = IDLE;
    int                     refused = 0;

    SOCKET      sip = NONE;
    SOCKET      rtp = NONE;
    sockaddr_in server {};
    std::string here; /* this end's address and port */
    std::string own;  /* the address */
    std::string tag;
    int         media_port = 0;
    Time        retry;
    Time        ping;
    Dialog      registration;
    bool        registered = false;
    bool        complained = false;
    bool        unreached  = false; /* so the way to the server may be another one now */
    Time        renew;
    std::atomic<int> standing { COURIER_ACCOUNT_NONE };
    unsigned    expires = 300;
    Time        rang;

    /* Sound from the far end. */
    std::deque<int16_t>                      in;
    std::map<int64_t, std::vector<int16_t>>  early; /* after a gap, by position */
    bool                                     flowing = false; /* a stream is known */
    bool                                     primed  = false;
    uint32_t                                 stream  = 0;
    uint32_t                                 stamp   = 0; /* of the last packet */
    int64_t                                  place   = 0; /* and its position */
    int64_t                                  next    = 0; /* the position after in */
    size_t                                   owed    = 0; /* silence given when there was nothing */
    Time                                     arrived;
    /* And to it. */
    std::deque<int16_t> out;
    bool                sending = false;
    Time                due;
    uint16_t            sequence  = uint16_t(chance());
    uint32_t            out_stamp = chance();
    uint32_t            source    = chance();
    Compander           compress;
    struct {
        unsigned received, sent, lost, late, dropped, starved;
    } count {};

    std::thread thread;

    Work(const Account &account, std::atomic<bool> &bell)
        : account(account), bell(bell), host(account.server), tag(token())
    {
        const size_t colon = host.rfind(':');

        if (colon != std::string::npos) {
            port = atoi(host.c_str() + colon + 1);
            host.erase(colon);
        }
        thread = std::thread([this] { run(); });
    }

    std::string identity() const
    {
        return "<sip:" + escaped(account.user.empty() ? "courier" : account.user) + "@" + host + ">";
    }

    std::string contact() const
    {
        return "<sip:" + escaped(account.user.empty() ? "courier" : account.user) + "@" + here + ">";
    }

    void transmit(const std::string &data) const
    {
        if ((sip != NONE) && !data.empty())
            send(sip, data.data(), int(data.size()), 0);
    }

    bool connect_server()
    {
        sip = open_socket(account.port);
        rtp = open_socket(0);
        if ((sip == NONE) || (rtp == NONE)) {
            pclog("Courier: no UDP port for SIP\n");
            return false;
        }
        /* Only the server can reach a socket that is connected to it. */
        if (connect(sip, reinterpret_cast<sockaddr *>(&server), sizeof(server)) != 0)
            return false;
        const sockaddr_in address = own_address(sip);
        own                       = text(address.sin_addr);
        here                      = own + ":" + std::to_string(ntohs(address.sin_port));
        media_port                = ntohs(own_address(rtp).sin_port);
        return true;
    }

    /* Whether this computer has another address now, as after a change of network. */
    bool moved() const
    {
        SOCKET probe = open_socket(0);
        bool   is    = false;

        if ((probe != NONE) && (connect(probe, reinterpret_cast<const sockaddr *>(&server), sizeof(server)) == 0))
            is = text(own_address(probe).sin_addr) != own;
        close_socket(probe);
        return is;
    }

    /* Requests. */

    std::string compose(const Dialog &d, const std::string &method, unsigned cseq, const std::string &branch,
                        const std::string &more, const std::string &body) const
    {
        std::string s = method + " " + d.uri + " SIP/2.0\r\nVia: SIP/2.0/UDP " + here + ";branch=" + branch +
            ";rport\r\nMax-Forwards: 70\r\n";
        for (const std::string &route : d.route)
            s += "Route: " + route + "\r\n";
        s += "From: " + d.local + "\r\nTo: " + d.remote + "\r\nCall-ID: " + d.id + "\r\nCSeq: " +
            std::to_string(cseq) + " " + method + "\r\nUser-Agent: 86Box\r\n" + more;
        if (!body.empty())
            s += "Content-Type: application/sdp\r\n";
        return s + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    }

    void request(Dialog &d, const std::string &method, const std::string &uri, const std::string &body = "")
    {
        d.method = method;
        d.uri    = uri;
        d.body   = body;
        d.tried  = false;
        d.credentials.clear();
        repeat(d);
    }

    void repeat(Dialog &d)
    {
        std::string more = d.credentials;

        d.branch = "z9hG4bK" + token();
        d.cseq++;
        if (d.method == "REGISTER")
            more += "Contact: " + contact() + "\r\nExpires: " + std::to_string(stop ? 0 : expires) + "\r\n";
        else if (d.method == "INVITE")
            more += "Contact: " + contact() + "\r\nAllow: INVITE, ACK, CANCEL, BYE, OPTIONS, NOTIFY\r\n";
        d.request = compose(d, d.method, d.cseq, d.branch, more, d.body);
        d.waiting = true;
        d.sent = d.first = Clock::now();
        d.again          = Ms(500);
        transmit(d.request);
    }

    /* False if that cannot help. */
    bool authenticate(Dialog &d, const Message &m)
    {
        const bool        proxy = m.status == 407;
        std::string       challenge;
        const std::string password = account.password;

        for (const std::string &offer : m.all(proxy ? "proxy-authenticate" : "www-authenticate")) {
            const std::string algorithm = lower(parameter(offer, "algorithm"));
            if (!lower(offer).compare(0, 7, "digest ") && (algorithm.empty() || (algorithm == "md5")))
                challenge = offer.substr(7);
        }
        const std::string nonce = parameter(challenge, "nonce");
        const std::string realm = parameter(challenge, "realm");
        if (nonce.empty() || account.user.empty() || (d.tried && (lower(parameter(challenge, "stale")) != "true")))
            return false;
        const std::string qop    = "," + lower(parameter(challenge, "qop")) + ",";
        const std::string opaque = parameter(challenge, "opaque");
        const std::string a1     = md5(account.user + ":" + realm + ":" + password);
        const std::string a2     = md5(d.method + ":" + d.uri);
        std::string       s      = "Digest username=\"" + account.user + "\", realm=\"" + realm + "\", nonce=\"" + nonce +
            "\", uri=\"" + d.uri + "\", algorithm=MD5";

        std::string plain = qop;
        plain.erase(std::remove(plain.begin(), plain.end(), ' '), plain.end());
        if (plain.find(",auth,") != std::string::npos) {
            const std::string cnonce = token();
            s += ", qop=auth, nc=00000001, cnonce=\"" + cnonce + "\", response=\"" +
                md5(a1 + ":" + nonce + ":00000001:" + cnonce + ":auth:" + a2) + "\"";
        } else
            s += ", response=\"" + md5(a1 + ":" + nonce + ":" + a2) + "\"";
        if (!opaque.empty())
            s += ", opaque=\"" + opaque + "\"";
        d.credentials = std::string(proxy ? "Proxy-Authorization: " : "Authorization: ") + s + "\r\n";
        d.tried       = true;
        repeat(d);
        return true;
    }

    std::string offer(const Dialog *answer, bool clear = false) const
    {
        if (answer ? answer->clear : clear) {
            const std::string type = std::to_string(answer ? answer->type : CLEARMODE);
            return "v=0\r\no=- " + std::to_string(source) + " 1 IN IP4 " + own + "\r\ns=isdn\r\nc=IN IP4 " + own +
                "\r\nt=0 0\r\nm=audio " + std::to_string(media_port) + " RTP/AVP " + type +
                "\r\na=rtpmap:" + type + " CLEARMODE/8000\r\na=ptime:20\r\na=sendrecv\r\n";
        }
        const bool        alaw = answer ? answer->alaw : account.alaw;
        const std::string laws = answer ? (alaw ? "8" : "0") : (alaw ? "8 0" : "0 8");

        return "v=0\r\no=- " + std::to_string(source) + " 1 IN IP4 " + own + "\r\ns=modem\r\nc=IN IP4 " + own +
            "\r\nt=0 0\r\nm=audio " + std::to_string(media_port) + " RTP/AVP " + laws +
            "\r\na=rtpmap:0 PCMU/8000\r\na=rtpmap:8 PCMA/8000\r\na=silenceSupp:off - - - -\r\na=ptime:20\r\na=sendrecv\r\n";
    }

    /* The far end's address and law. False if it has no G.711, nor CLEARMODE where
       that will do. */
    bool media_of(Dialog &d, const std::string &sdp) const
    {
        std::vector<int> types;
        int              clear = -1;
        std::string address;
        std::string stream;
        int         port  = 0;
        int         law   = -1;
        bool        audio = false;
        bool        any   = false;

        for (size_t from = 0; from < sdp.size();) {
            const size_t      to   = std::min(sdp.find('\n', from), sdp.size());
            const std::string line = trim(sdp.substr(from, to - from));
            from                   = to + 1;
            if (!line.compare(0, 2, "m=")) {
                audio = false;
                if (any || line.compare(0, 8, "m=audio "))
                    continue;
                char *end = nullptr;
                port      = int(strtol(line.c_str() + 8, &end, 10));
                end       = strstr(end, "RTP/AVP ");
                if (!end || (port <= 0) || (port > 65535))
                    continue;
                audio = any = true;
                for (end += 7; *end;) {
                    char      *after = nullptr;
                    const long type  = strtol(end, &after, 10);
                    if (after == end)
                        break;
                    end = after;
                    types.push_back(int(type));
                    if ((law < 0) && ((type == 0) || (type == 8)))
                        law = int(type);
                }
            } else if (audio && account.octets && !line.compare(0, 9, "a=rtpmap:")) {
                const int type = atoi(line.c_str() + 9);
                if ((lower(line).find(" clearmode/8000") != std::string::npos) &&
                    (std::find(types.begin(), types.end(), type) != types.end()))
                    clear = type;
            } else if (!line.compare(0, 9, "c=IN IP4 "))
                (audio ? stream : address) = line.substr(9, line.find('/', 9) - 9);
        }
        /* An incoming call is what it offers first (RFC 3264, 5.1), as Asterisk adds all
           else that it could do; one from here has said what it is. */
        const auto place   = [&types](int type) { return std::find(types.begin(), types.end(), type); };
        const bool offered = (clear >= 0) && ((law < 0) || (place(clear) < place(law)));
        const bool octets  = (d.incoming && (d.phase == Dialog::NEW)) ? offered : d.clear;
        if ((octets ? clear : law) < 0)
            return false;
        d.media            = {};
        d.media.sin_family = AF_INET;
        d.media.sin_port   = htons(uint16_t(port));
        if (inet_pton(AF_INET, (stream.empty() ? address : stream).c_str(), &d.media.sin_addr) != 1)
            return false;
        d.clear     = octets;
        d.type      = octets ? clear : law;
        d.alaw      = !octets && (law == 8);
        d.has_media = d.media.sin_addr.s_addr != 0; /* 0 is on hold */
        return true;
    }

    std::string respond(const Message &m, int status, const char *reason, const std::string &tagged = "",
                        const std::string &body = "") const
    {
        std::string s = "SIP/2.0 " + std::to_string(status) + " " + reason + "\r\n";

        for (const Header &header : m.headers) {
            if (header.first == "via")
                s += "Via: " + header.second + "\r\n";
            else if ((header.first == "record-route") && (status > 100) && (status < 300) && !tagged.empty())
                s += "Record-Route: " + header.second + "\r\n";
        }
        std::string to = m.get("to");
        if (!tagged.empty() && (lower(to).find(";tag=") == std::string::npos))
            to += ";tag=" + tagged;
        s += "From: " + m.get("from") + "\r\nTo: " + to + "\r\nCall-ID: " + m.get("call-id") + "\r\nCSeq: " +
            m.get("cseq") + "\r\n";
        if (!body.empty())
            s += "Contact: " + contact() + "\r\nAllow: INVITE, ACK, CANCEL, BYE, OPTIONS, NOTIFY\r\nContent-Type: application/sdp\r\n";
        return s + "Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body;
    }

    /* Calls. */

    void clear_sound()
    {
        in.clear();
        early.clear();
        out.clear();
        flowing = primed = sending = false;
        owed                       = 0;
        count                      = {};
    }

    void over(Dialog &d, State now)
    {
        d.phase = Dialog::OVER;
        d.first = Clock::now();
        if (&d == current) {
            state = now;
            heard.notify_all();
        }
    }

    void bye(Dialog &d)
    {
        over(d, ENDED);
        request(d, "BYE", d.target);
    }

    void cancel(Dialog &d)
    {
        Dialog c = d; /* the same branch and number */
        c.route.clear();
        transmit(compose(c, "CANCEL", d.cseq, d.branch, "", ""));
    }

    void drop(Dialog &d, int status = 486, const char *reason = "Busy Here")
    {
        if (&d == current)
            current = nullptr;
        if (d.dropped)
            return;
        d.dropped = true;
        if (count.received || count.sent)
            pclog("Courier: SIP call over, packets received %u, sent %u, lost %u, late %u; samples dropped %u, missing %u\n",
                  count.received, count.sent, count.lost, count.late, count.dropped, count.starved);
        if (d.phase == Dialog::UP)
            bye(d);
        else if (d.incoming && (d.phase == Dialog::NEW)) {
            d.response = respond(d.asked, status, reason, d.tag);
            transmit(d.response);
            over(d, ENDED);
        } else if (d.phase == Dialog::PENDING) {
            d.sent = d.first = Clock::now();
            cancel(d);
        }
        /* In NEW nothing has come back, and a CANCEL has to wait for that. */
    }

    Dialog *find(const Message &m)
    {
        const std::string id = m.get("call-id");

        for (Dialog &d : calls)
            if (d.id == id)
                return &d;
        return nullptr;
    }

    void got_response(const Message &m)
    {
        if (m.get("call-id") == registration.id) {
            got_registered(m);
            return;
        }
        Dialog *d = find(m);
        if (!d || (m.get("via").find(d->branch) == std::string::npos) || (m.number() != d->cseq))
            return;
        const std::string about = m.about();
        if (about == "CANCEL")
            return;
        if (about != d->method)
            return;
        if (d->method != "INVITE") {
            if (m.status >= 200) {
                d->waiting = false;
                if ((m.status == 401) || (m.status == 407))
                    authenticate(*d, m);
            }
            return;
        }
        d->waiting = false;
        if (m.status < 200) {
            if (d->phase == Dialog::NEW) {
                d->phase = Dialog::PENDING;
                if (d->dropped)
                    cancel(*d);
            }
            if (d->phase != Dialog::PENDING)
                return;
            if (!m.body.empty())
                media_of(*d, m.body);
            if ((d == current) && (m.status == 180) && (state == CALLING))
                state = RINGING;
            return;
        }
        if (m.status < 300) {
            const bool again = d->phase == Dialog::UP;
            if (!again && (d->phase != Dialog::OVER)) {
                d->remote           = m.get("to");
                const std::string c = m.get("contact");
                d->target           = c.empty() ? d->uri : uri_of(c);
                d->route            = m.all("record-route");
                std::reverse(d->route.begin(), d->route.end());
                Dialog a = *d;
                a.uri    = d->target;
                d->ack   = compose(a, "ACK", d->cseq, "z9hG4bK" + token(), d->credentials, "");
            }
            transmit(d->ack);
            if (again || (d->phase == Dialog::OVER))
                return;
            d->phase = Dialog::UP;
            if (d->dropped || !media_of(*d, m.body)) {
                if (!d->dropped)
                    pclog("Courier: the SIP call has no codec for this\n");
                bye(*d);
            } else if (d == current)
                state = TALKING;
            return;
        }
        /* A refusal is acknowledged in its own transaction. */
        Dialog a = *d;
        a.remote = m.get("to");
        a.route.clear();
        transmit(compose(a, "ACK", d->cseq, d->branch, "", ""));
        if (d->phase == Dialog::OVER)
            return;
        if (((m.status == 401) || (m.status == 407)) && !d->dropped && authenticate(*d, m)) {
            d->phase = Dialog::NEW;
            return;
        }
        if (!d->dropped)
            pclog("Courier: SIP call refused, %d\n", m.status);
        if (d == current)
            refused = m.status;
        over(*d, FAILED);
    }

    void got_registered(const Message &m)
    {
        if ((m.number() != registration.cseq) || (m.status < 200))
            return;
        registration.waiting = false;
        if (((m.status == 401) || (m.status == 407)) && authenticate(registration, m))
            return;
        if (m.status == 423) { /* too short */
            expires = std::clamp<unsigned>(unsigned(atoi(m.get("min-expires").c_str())), expires, 86400);
            renew   = Clock::now() + Ms(1000);
            return;
        }
        if (stop) {
            registered = false;
            return;
        }
        if (m.status < 300) {
            unsigned lifetime = 0;
            for (const std::string &c : m.all("contact"))
                if (c.find(here) != std::string::npos)
                    lifetime = unsigned(atoi(parameter(c, "expires").c_str()));
            if (!lifetime)
                lifetime = m.get("expires").empty() ? expires : unsigned(atoi(m.get("expires").c_str()));
            if (!registered)
                pclog("Courier: SIP registered\n");
            registered = true;
            complained = false;
            standing   = COURIER_ACCOUNT_REGISTERED;
            renew      = Clock::now() + std::chrono::seconds(std::clamp(lifetime, 20u, 3600u) * 4 / 5);
            return;
        }
        if (!complained)
            pclog("Courier: SIP registration refused, %d\n", m.status);
        complained = true;
        registered = false;
        standing   = COURIER_ACCOUNT_REFUSED;
        renew      = Clock::now() + std::chrono::seconds(60);
    }

    void got_request(const Message &m)
    {
        Dialog *d = find(m);

        if (m.method == "ACK") {
            if (d && d->incoming)
                d->acked = true;
            return;
        }
        if (m.method == "INVITE") {
            const std::string key = m.get("cseq") + parameter(m.get("via"), "branch");
            if (d && (d->invite == key)) {
                transmit(d->response);
                return;
            }
            if (d) { /* a change during the call: other addresses, or fax, which cannot be */
                Dialog wanted = *d;
                if ((d->phase == Dialog::UP) && !d->dropped && (m.body.empty() || media_of(wanted, m.body))) {
                    d->media     = wanted.media;
                    d->has_media = wanted.has_media;
                    d->alaw      = wanted.alaw;
                    d->type      = wanted.type;
                    d->response  = respond(m, 200, "OK", d->tag, offer(d));
                    d->acked     = false;
                    d->sent = d->first = Clock::now();
                    d->again           = Ms(500);
                    d->asked           = m;
                } else
                    d->response = respond(m, 488, "Not Acceptable Here", d->tag);
                d->invite = key;
                transmit(d->response);
                return;
            }
            if (current || (calls.size() > 8)) {
                transmit(respond(m, 486, "Busy Here", token()));
                return;
            }
            Dialog incoming;
            incoming.id       = m.get("call-id");
            incoming.incoming = true;
            incoming.invite   = key;
            incoming.asked    = m;
            incoming.tag      = token();
            incoming.local    = m.get("to") + ";tag=" + incoming.tag;
            incoming.remote   = m.get("from");
            incoming.target   = uri_of(m.get("contact"));
            incoming.route    = m.all("record-route");
            incoming.first    = Clock::now();
            if (incoming.target.empty())
                incoming.target = uri_of(incoming.remote);
            if (!m.body.empty() && !media_of(incoming, m.body)) {
                transmit(respond(m, 488, "Not Acceptable Here", token()));
                return;
            }
            if (m.body.empty()) {
                incoming.alaw = account.alaw;
                incoming.type = account.alaw ? 8 : 0;
            }
            incoming.response = respond(m, 180, "Ringing", incoming.tag);
            transmit(incoming.response);
            calls.push_back(incoming);
            current = &calls.back();
            state   = IDLE;
            rang    = Clock::now();
            return;
        }
        if (m.method == "CANCEL") {
            if (!d || !d->incoming) {
                transmit(respond(m, 481, "Call Does Not Exist"));
                return;
            }
            transmit(respond(m, 200, "OK", d->tag));
            if (d->phase == Dialog::NEW) {
                d->response = respond(d->asked, 487, "Request Terminated", d->tag);
                transmit(d->response);
                over(*d, ENDED);
                gone_before_answer(*d);
            }
            return;
        }
        if (m.method == "BYE") {
            transmit(respond(m, d ? 200 : 481, d ? "OK" : "Call Does Not Exist"));
            if (d && (d->phase == Dialog::UP))
                over(*d, ENDED);
            return;
        }
        if ((m.method == "OPTIONS") || (m.method == "NOTIFY"))
            transmit(respond(m, 200, "OK", token()));
        else
            transmit(respond(m, 501, "Not Implemented", token()));
    }

    void gone_before_answer(Dialog &d)
    {
        if ((&d == current) && (d.phase == Dialog::OVER)) {
            d.dropped = true;
            current   = nullptr;
            state     = IDLE;
        }
    }

    /* Sound. */

    void push(std::vector<int16_t> samples)
    {
        const size_t skip = std::min(owed, samples.size());

        next += int64_t(samples.size());
        owed -= skip;
        in.insert(in.end(), samples.begin() + skip, samples.end());
        if (in.size() > MOST) { /* the machine lost time, or the far end's clock is faster */
            count.dropped += unsigned(in.size() - CUSHION);
            in.erase(in.begin(), in.end() - CUSHION);
        }
    }

    /* Ones are what an idle channel has. */
    int16_t silence() const { return (current && current->clear) ? 0xff : 0; }

    void got_sound(const uint8_t *data, size_t len, const sockaddr_in &from)
    {
        Dialog *d = current;

        if (!d || !d->has_media || ((d->phase != Dialog::UP) && (d->phase != Dialog::PENDING)) || (d->incoming && (d->phase != Dialog::UP)))
            return;
        if (from.sin_addr.s_addr != d->media.sin_addr.s_addr)
            return;
        if ((len < 12) || ((data[0] & 0xc0) != 0x80))
            return;
        const int type = data[1] & 0x7f;
        size_t    head = 12 + 4 * size_t(data[0] & 15);
        /* Octets can come by the number that this end offered, or the far end's own. */
        if (d->clear ? ((type != d->type) && (d->incoming || (type != CLEARMODE))) : ((type != 0) && (type != 8)))
            return;
        if ((data[0] & 0x10) && (len >= head + 4))
            head += 4 + 4 * size_t((data[head + 2] << 8) | data[head + 3]);
        if ((data[0] & 0x20) && (len > head))
            len -= std::min<size_t>(data[len - 1], len - head);
        if ((len <= head) || (len - head > 1600))
            return;
        const uint32_t at   = (uint32_t(data[4]) << 24) | (data[5] << 16) | (data[6] << 8) | data[7];
        const uint32_t ssrc = (uint32_t(data[8]) << 24) | (data[9] << 16) | (data[10] << 8) | data[11];

        std::vector<int16_t> samples;
        for (size_t i = head; i < len; i++)
            samples.push_back(d->clear ? int16_t(data[i]) : expand(data[i], type == 8));
        count.received++;

        int64_t position = place + int32_t(at - stamp);
        if (!flowing || (ssrc != stream) || (position > next + int64_t(RATE)) || (position < next - int64_t(RATE))) {
            for (auto &packet : early)
                push(std::move(packet.second));
            early.clear();
            flowing  = true;
            stream   = ssrc;
            position = next;
        }
        stamp   = at;
        place   = position;
        arrived = Clock::now();
        if (position < next) {
            count.late++;
            return;
        }
        early.emplace(position, std::move(samples));
        settle(false);
        heard.notify_all();
    }

    /* Puts what came in order. What is missing may still come, until it is needed. */
    void settle(bool hurry)
    {
        while (!early.empty()) {
            const int64_t gap = early.begin()->first - next;
            if (gap > 0) {
                if (!hurry && primed && (early.size() < 32))
                    return;
                count.lost += unsigned((gap + int64_t(PACKET) - 1) / int64_t(PACKET));
                push(std::vector<int16_t>(size_t(gap), silence()));
            }
            if (gap >= 0)
                push(std::move(early.begin()->second));
            early.erase(early.begin());
        }
    }

    void send_sound(Time now)
    {
        if (!current || (current->phase != Dialog::UP) || !current->has_media)
            return;
        if (!sending) {
            if (out.size() < CUSHION)
                return;
            sending = true;
            due     = now;
        }
        /* The far end has a buffer for some delay, so what is late is sent at once,
           unless that was too much. */
        if (now - due > Ms(500))
            due = now;
        while ((out.size() >= PACKET) && (now >= due)) {
            uint8_t data[12 + PACKET] = { 0x80, uint8_t(current->type), uint8_t(sequence >> 8), uint8_t(sequence),
                                          uint8_t(out_stamp >> 24), uint8_t(out_stamp >> 16), uint8_t(out_stamp >> 8), uint8_t(out_stamp),
                                          uint8_t(source >> 24), uint8_t(source >> 16), uint8_t(source >> 8), uint8_t(source) };
            for (size_t i = 0; i < PACKET; i++)
                data[12 + i] = current->clear ? uint8_t(out[i]) : compress(out[i], current->alaw);
            out.erase(out.begin(), out.begin() + PACKET);
            sendto(rtp, reinterpret_cast<const char *>(data), sizeof(data), 0,
                   reinterpret_cast<const sockaddr *>(&current->media), sizeof(current->media));
            sequence++;
            out_stamp += PACKET;
            due += Ms(20);
            count.sent++;
        }
    }

    /* The thread. */

    void receive()
    {
        static constexpr size_t SIZE = 65536;
        std::vector<char>       data(SIZE);

        /* On Windows, an answer that nobody listens there is an error for the next one. */
        for (int i = 0; i < 64; i++) {
            const int got = int(recv(sip, data.data(), int(SIZE), 0));
            if (got <= 0)
                break;
            const Message m(std::string(data.data(), size_t(got)));
            if (m.status)
                got_response(m);
            else if (!m.method.empty() && !m.get("call-id").empty() && !m.get("via").empty())
                got_request(m);
        }
        for (int i = 0; i < 256; i++) {
            sockaddr_in from {};
            socklen_t   len = sizeof(from);
            const int   got = int(recvfrom(rtp, data.data(), int(SIZE), 0, reinterpret_cast<sockaddr *>(&from), &len));
            if (got <= 0)
                break;
            got_sound(reinterpret_cast<const uint8_t *>(data.data()), size_t(got), from);
        }
    }

    void timers(Time now)
    {
        const auto resend = [&](Dialog &d) {
            if (d.waiting && (now - d.sent >= d.again)) {
                transmit(d.request);
                d.sent  = now;
                d.again = std::min(d.again * 2, Ms(4000));
            }
            return d.waiting && (now - d.first > std::chrono::seconds(32));
        };

        if (!account.user.empty() && !stop) {
            if (resend(registration)) {
                registration.waiting = false;
                if (!complained)
                    pclog("Courier: no answer from the SIP server\n");
                complained = unreached = true;
                registered = false;
                standing   = COURIER_ACCOUNT_NO_ANSWER;
                renew      = now + std::chrono::seconds(30);
            }
            if (!registration.waiting && (now >= renew)) {
                renew = now + std::chrono::seconds(60);
                request(registration, "REGISTER", "sip:" + host);
            }
            if (now >= ping) { /* for routers, which forget */
                ping = now + std::chrono::seconds(25);
                transmit("\r\n\r\n");
            }
        }
        for (Dialog &d : calls) {
            if (resend(d)) {
                d.waiting = false;
                over(d, FAILED);
            }
            if (d.dropped && !d.incoming && (d.phase == Dialog::PENDING)) {
                if (now - d.first > std::chrono::seconds(64))
                    over(d, FAILED);
                else if (now - d.sent >= Ms(1000)) {
                    d.sent = now;
                    cancel(d);
                }
            }
            if (d.incoming && (d.phase == Dialog::UP) && !d.acked && (now - d.sent >= d.again)) {
                transmit(d.response);
                d.sent  = now;
                d.again = std::min(d.again * 2, Ms(4000));
                if (now - d.first > std::chrono::seconds(32))
                    bye(d);
            }
            if (d.incoming && (d.phase == Dialog::NEW) && (now - d.first > std::chrono::seconds(180))) {
                d.response = respond(d.asked, 480, "Temporarily Unavailable", d.tag);
                transmit(d.response);
                over(d, ENDED);
                gone_before_answer(d);
            }
        }
        calls.remove_if([&](const Dialog &d) {
            return (&d != current) && (d.phase == Dialog::OVER) && !d.waiting && (now - d.first > std::chrono::seconds(32));
        });
        const bool rings = current && current->incoming && (current->phase == Dialog::NEW);
        bell             = rings && ((now - rang) % std::chrono::seconds(6) < std::chrono::seconds(2));
    }

    void run()
    {
        registration.id     = token();
        registration.local  = identity() + ";tag=" + tag;
        registration.remote = identity();
        if (!account.user.empty())
            standing = COURIER_ACCOUNT_TRYING;
        do {
            find_server();
            serve();
        } while (!stop);
    }

    void find_server()
    {
        while (!stop) {
            const HostLookup lookup(host);
            while (!lookup.done() && !stop)
                std::this_thread::sleep_for(Ms(10));
            if (stop)
                return;
            sockaddr_in address {};
            address.sin_family = AF_INET;
            address.sin_port   = htons(uint16_t(port));
            if (inet_pton(AF_INET, lookup.address().c_str(), &address.sin_addr) == 1) {
                std::lock_guard<std::mutex> lock(mutex);
                server = address;
                if (connect_server()) {
                    if (standing == COURIER_ACCOUNT_NO_ADDRESS)
                        standing = COURIER_ACCOUNT_TRYING;
                    break;
                }
                close_socket(sip);
                close_socket(rtp);
            } else {
                if (!complained)
                    pclog("Courier: no address for the SIP server\n");
                complained = true;
                if (!account.user.empty())
                    standing = COURIER_ACCOUNT_NO_ADDRESS;
            }
            for (int i = 0; (i < 300) && !stop; i++)
                std::this_thread::sleep_for(Ms(100));
        }
    }

    /* Until it is stopped, or the server has to be found again. */
    void serve()
    {
        Time last  = Clock::now();
        Time check = last + std::chrono::seconds(10);

        while (sip != NONE) {
            bool busy;
            {
                std::lock_guard<std::mutex> lock(mutex);
                const Time                  now = Clock::now();
                receive();
                if (stop) { /* a little time to say goodbye */
                    if (current)
                        drop(*current);
                    if (registered && (registration.method != "")) {
                        registered = false;
                        request(registration, "REGISTER", "sip:" + host);
                    }
                    bool waiting = registration.waiting && !account.user.empty();
                    for (const Dialog &d : calls)
                        waiting = waiting || d.waiting;
                    if (!waiting || (now - last > Ms(500)))
                        break;
                } else
                    last = now;
                if (!stop && calls.empty() && (now >= check)) {
                    check = now + std::chrono::seconds(10);
                    if (moved()) {
                        pclog("Courier: this computer's address has changed\n");
                        registration.waiting = registered = false;
                        renew                = now;
                        unreached            = true;
                    }
                    if (unreached) {
                        unreached = false;
                        close_socket(sip); /* no call from here can begin on it */
                        close_socket(rtp);
                        break;
                    }
                }
                timers(now);
                send_sound(now);
                busy = stop || (current != nullptr);
            }
            fd_set  set;
            timeval wait {};
            wait.tv_usec = busy ? 5000 : 50000;
            FD_ZERO(&set);
            FD_SET(sip, &set);
            FD_SET(rtp, &set);
            select(int(std::max(sip, rtp)) + 1, &set, nullptr, nullptr, &wait);
        }
        std::lock_guard<std::mutex> lock(mutex);
        bell = false;
        close_socket(sip);
        close_socket(rtp);
    }
};

HostLookup::HostLookup(const std::string &host)
    : found(std::make_shared<Found>())
{
    std::thread([host, found = found] {
        addrinfo  hints {};
        addrinfo *info = nullptr;

        hints.ai_family   = AF_INET;
        hints.ai_socktype = SOCK_DGRAM;
        if ((getaddrinfo(host.c_str(), nullptr, &hints, &info) == 0) && (info != nullptr)) {
            sockaddr_in address {};
            memcpy(&address, info->ai_addr, sizeof(address));
            found->address = text(address.sin_addr);
            freeaddrinfo(info);
        }
        found->done = true;
    }).detach();
}

SipLine::SipLine(const Account &account, std::atomic<bool> &bell)
    : work(new Work(account, bell))
{
}

SipLine::~SipLine()
{
    quit();
    work->thread.join();
}

int
SipLine::registration() const
{
    return work->standing;
}

void
SipLine::quit()
{
    work->stop = true;
    work->heard.notify_all();
}

void
SipLine::call(const std::string &number, bool clear)
{
    std::lock_guard<std::mutex> lock(work->mutex);
    Work                       &w = *work;

    if (w.current) /* one that rings is refused */
        w.drop(*w.current);
    w.clear_sound();
    w.refused = 0;
    if (w.sip == NONE) {
        w.state = FAILED;
        return;
    }
    w.calls.emplace_back();
    Work::Dialog     &d       = w.calls.back();
    const std::string address = w.host + ((w.port == 5060) ? "" : ":" + std::to_string(w.port));
    d.id                      = token();
    d.target                  = "sip:" + escaped(number) + "@" + address;
    d.local                   = w.identity() + ";tag=" + token();
    d.remote                  = "<" + d.target + ">";
    w.current                 = &d;
    w.state                   = CALLING;
    d.clear                   = clear;
    w.request(d, "INVITE", d.target, w.offer(nullptr, clear));
}

void
SipLine::answer()
{
    std::lock_guard<std::mutex> lock(work->mutex);
    Work                       &w = *work;
    Work::Dialog               *d = w.current;

    w.clear_sound();
    if (!d || !d->incoming || (d->phase != Work::Dialog::NEW)) {
        w.state = ENDED;
        return;
    }
    d->phase    = Work::Dialog::UP;
    d->response = w.respond(d->asked, 200, "OK", d->tag, w.offer(d));
    d->sent = d->first = Clock::now();
    d->again           = Ms(500);
    w.bell             = false;
    w.state            = TALKING;
    w.transmit(d->response);
}

std::string
SipLine::caller()
{
    std::lock_guard<std::mutex> lock(work->mutex);

    if (!work->current || !work->current->incoming)
        return "";
    const std::string uri  = uri_of(work->current->remote);
    const std::string user = uri.substr(uri.find(':') + 1, uri.find_first_of("@;", uri.find(':') + 1) - uri.find(':') - 1);
    std::string       number;
    for (const char c : user)
        if ((c >= '0') && (c <= '9'))
            number += c;
        else if (lower(user) == "anonymous")
            return "P";
        else if (!strchr("+-.()", c))
            return "";
    return (number.size() <= 20) ? number : "";
}

void
SipLine::hang_up()
{
    std::lock_guard<std::mutex> lock(work->mutex);

    if (work->current)
        work->drop(*work->current);
    work->state = IDLE;
}

void
SipLine::refuse()
{
    std::lock_guard<std::mutex> lock(work->mutex);

    if (work->current)
        work->drop(*work->current, 488, "Not Acceptable Here");
    work->state = IDLE;
}

bool
SipLine::clear()
{
    std::lock_guard<std::mutex> lock(work->mutex);
    return work->current && work->current->clear;
}

int
SipLine::refusal()
{
    std::lock_guard<std::mutex> lock(work->mutex);
    return work->refused;
}

SipLine::State
SipLine::state()
{
    std::lock_guard<std::mutex> lock(work->mutex);

    /* Sound from there is better than a ringing tone from here. */
    return ((work->state == RINGING) && work->primed) ? CALLING : work->state;
}

bool
SipLine::exchange(const int16_t *from, int16_t *to, size_t len)
{
    std::unique_lock<std::mutex> lock(work->mutex);
    Work                        &w = *work;

    std::fill_n(to, len, w.silence());
    if (w.state == TALKING) {
        w.out.insert(w.out.end(), from, from + len);
        if (w.out.size() > MOST)
            w.out.erase(w.out.begin(), w.out.end() - CUSHION);
    }
    if (!w.primed) {
        if (w.in.size() < CUSHION)
            return false;
        w.primed = true;
    }
    while ((w.in.size() < len) && !w.stop && (w.state != ENDED) && (w.state != FAILED)) {
        w.settle(true);
        if (w.in.size() >= len)
            break;
        if (Clock::now() - w.arrived > Ms(300)) {
            w.count.starved += unsigned(len);
            /* After a second it is a pause and not a delay. */
            w.owed = (w.owed < RATE) ? w.owed + len : 0;
            if (!w.owed)
                w.primed = w.flowing = false;
            return false;
        }
        w.heard.wait_for(lock, Ms(20));
    }
    if (w.in.size() < len)
        return false;
    std::copy_n(w.in.begin(), len, to);
    w.in.erase(w.in.begin(), w.in.begin() + len);
    return true;
}
