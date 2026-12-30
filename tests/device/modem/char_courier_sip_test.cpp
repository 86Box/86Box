/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          USRobotics Courier SIP line tests, against a server made of one
 *          UDP socket.
 *
 * Authors: Cryan209
 *
 *          Copyright 2026 Cryan209.
 */
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>
#include <gtest/gtest.h>

#include <86box/char_courier.h>
#include <86box/modem/modem_crypto.h>
#include "../../../src/char/char_courier_sip.hpp"

extern "C" void
pclog(const char *, ...)
{
}

namespace {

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
between(const std::string &text, const std::string &from, const std::string &to)
{
    const size_t start = text.find(from);

    if (start == std::string::npos)
        return "";
    return text.substr(start + from.size(), text.find(to, start + from.size()) - start - from.size());
}

std::string
header(const std::string &message, const std::string &name)
{
    return between(message, "\r\n" + name + ": ", "\r\n");
}

bool
eventually(const std::function<bool()> &condition)
{
    for (int i = 0; i < 300; i++) {
        if (condition())
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

class Socket {
public:
    Socket()
    {
        const timeval patience { 3, 0 };

        sock = socket(AF_INET, SOCK_DGRAM, 0);
        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &patience, sizeof(patience));
        address.sin_family      = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        socklen_t len           = sizeof(address);
        EXPECT_EQ(bind(sock, reinterpret_cast<sockaddr *>(&address), len), 0);
        getsockname(sock, reinterpret_cast<sockaddr *>(&address), &len);
    }
    ~Socket() { close(sock); }

    int port() const { return ntohs(address.sin_port); }

    std::string receive()
    {
        char      data[4096];
        socklen_t len = sizeof(peer);
        const auto got = recvfrom(sock, data, sizeof(data), 0, reinterpret_cast<sockaddr *>(&peer), &len);
        return std::string(data, (got > 0) ? size_t(got) : 0);
    }

    void send(const std::string &data) const
    {
        sendto(sock, data.data(), data.size(), 0, reinterpret_cast<const sockaddr *>(&peer), sizeof(peer));
    }

    sockaddr_in peer {};

private:
    int         sock;
    sockaddr_in address {};
};

class CourierSip : public ::testing::Test {
protected:
    Socket                   server;
    Socket                   media;
    std::atomic<bool>        bell { false };
    std::unique_ptr<SipLine> line;

    void open(const std::string &user = "", const std::string &password = "", bool octets = false)
    {
        SipLine::Account account;
        account.server   = "127.0.0.1:" + std::to_string(server.port());
        account.user     = user;
        account.password = password;
        account.octets   = octets;
        line.reset(new SipLine(account, bell));
    }

    /* The next message that starts so. Others are repeated ones. */
    std::string expect(const std::string &start)
    {
        for (int i = 0; i < 20; i++) {
            const std::string message = server.receive();
            if (message.empty())
                break;
            if (!message.compare(0, start.size(), start))
                return message;
        }
        ADD_FAILURE() << "no " << start;
        return "";
    }

    void reply(const std::string &request, const std::string &status, const std::string &more = "", const std::string &body = "")
    {
        server.send("SIP/2.0 " + status + "\r\nVia: " + header(request, "Via") + "\r\nFrom: " + header(request, "From") +
                    "\r\nTo: " + header(request, "To") + ";tag=there\r\nCall-ID: " + header(request, "Call-ID") +
                    "\r\nCSeq: " + header(request, "CSeq") + "\r\nContact: <sip:far@127.0.0.1:" +
                    std::to_string(server.port()) + ">\r\n" + more + "Content-Length: " + std::to_string(body.size()) +
                    "\r\n\r\n" + body);
    }

    /* The session description of a far end that has mu-law only. */
    std::string sdp(const std::string &types = "0\r\n") const
    {
        return "v=0\r\no=- 1 1 IN IP4 127.0.0.1\r\ns=-\r\nc=IN IP4 127.0.0.1\r\nt=0 0\r\nm=audio " +
            std::to_string(media.port()) + " RTP/AVP " + types;
    }

    void ring(const std::string &body)
    {
        server.send("INVITE sip:alice@127.0.0.1 SIP/2.0\r\nVia: SIP/2.0/UDP 127.0.0.1;branch=z9hG4bKone\r\nFrom: <sip:5551234@127.0.0.1>;tag=far\r\n"
                    "To: <sip:alice@127.0.0.1>\r\nCall-ID: incoming\r\nContact: <sip:far@127.0.0.1:" + std::to_string(server.port()) +
                    ">\r\nCSeq: 1 INVITE\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    }

    void challenge(const std::string &request)
    {
        reply(request, "401 Unauthorized", "WWW-Authenticate: Digest realm=\"test\", nonce=\"abc\", algorithm=MD5, qop=\"auth\"\r\n");
    }

    void sign_in(bool octets = false)
    {
        open("alice", "secret", octets);
        challenge(expect("REGISTER "));
        reply(expect("REGISTER "), "200 OK");
        EXPECT_TRUE(eventually([this] { return line->registration() == COURIER_ACCOUNT_REGISTERED; }));
    }
};

} // namespace

TEST_F(CourierSip, RegistersWithItsPassword)
{
    open("alice", "secret");
    std::string request = expect("REGISTER ");
    EXPECT_EQ(header(request, "Authorization"), "");
    EXPECT_EQ(line->registration(), COURIER_ACCOUNT_TRYING);
    challenge(request);

    request                = expect("REGISTER ");
    const std::string auth = header(request, "Authorization");
    const std::string uri  = between(auth, "uri=\"", "\"");
    EXPECT_EQ(between(auth, "response=\"", "\""),
              md5(md5("alice:test:secret") + ":abc:00000001:" + between(auth, "cnonce=\"", "\"") + ":auth:" + md5("REGISTER:" + uri)));
    reply(request, "200 OK");
    EXPECT_TRUE(eventually([this] { return line->registration() == COURIER_ACCOUNT_REGISTERED; }));

    line->quit();
    EXPECT_EQ(header(expect("REGISTER "), "Expires"), "0");
}

TEST_F(CourierSip, TellsOfARefusedPassword)
{
    open("alice", "wrong");
    challenge(expect("REGISTER "));
    challenge(expect("REGISTER "));
    EXPECT_TRUE(eventually([this] { return line->registration() == COURIER_ACCOUNT_REFUSED; }));
}

TEST_F(CourierSip, CallsAndCarriesSound)
{
    open();
    EXPECT_EQ(line->registration(), COURIER_ACCOUNT_NONE);
    EXPECT_TRUE(eventually([this] {
        line->call("5551234");
        return line->state() == SipLine::CALLING;
    }));
    const std::string invite = expect("INVITE sip:5551234@127.0.0.1:");
    reply(invite, "180 Ringing");
    EXPECT_TRUE(eventually([this] { return line->state() == SipLine::RINGING; }));
    reply(invite, "200 OK", "", sdp());
    expect("ACK ");
    EXPECT_TRUE(eventually([this] { return line->state() == SipLine::TALKING; }));

    /* 0x80 and 0x00 are the largest samples of mu-law. */
    sockaddr_in to {};
    to.sin_family      = AF_INET;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port        = htons(uint16_t(std::stoi(between(invite, "m=audio ", " "))));
    media.peer         = to;
    for (int i = 0; i < 8; i++) {
        std::string packet(12 + 160, char(0x80));
        packet[1]         = 0;
        packet[2]         = 0;
        packet[3]         = char(i);
        const uint32_t at = uint32_t(i) * 160;
        packet[4] = packet[5] = 0;
        packet[6]             = char(at >> 8);
        packet[7]             = char(at);
        media.send(packet);
    }
    int16_t loud[80];
    int16_t heard[80];
    int     most = 0;
    int     sent = 0;
    int     timed = 0; /* by the far end's sound */
    std::fill_n(loud, 80, int16_t(-32124));
    EXPECT_TRUE(eventually([&] {
        timed += line->exchange(loud, heard, 80);
        for (const int16_t sample : heard)
            most = std::max<int>(most, sample);
        sent += 80;
        return (most == 32124) && (sent >= 960);
    }));
    EXPECT_GT(timed, 0);
    /* All of it is used up and no more comes, so the caller has to keep the time. */
    EXPECT_TRUE(eventually([&] { return !line->exchange(loud, heard, 80); }));
    const std::string packet = media.receive();
    ASSERT_EQ(packet.size(), 172u);
    EXPECT_EQ(packet[1] & 0x7f, 0);
    EXPECT_EQ(uint8_t(packet[12]), 0x00);

    line->hang_up();
    reply(expect("BYE "), "200 OK");
    EXPECT_EQ(line->state(), SipLine::IDLE);
}

TEST_F(CourierSip, AcknowledgesARefusal)
{
    open();
    EXPECT_TRUE(eventually([this] {
        line->call("5559999");
        return line->state() == SipLine::CALLING;
    }));
    reply(expect("INVITE "), "404 Not Found");
    expect("ACK ");
    EXPECT_TRUE(eventually([this] { return line->state() == SipLine::FAILED; }));
    EXPECT_EQ(line->refusal(), 404);
}

TEST_F(CourierSip, RingsAndAnswers)
{
    sign_in();
    const std::string head = " sip:alice@127.0.0.1 SIP/2.0\r\nVia: SIP/2.0/UDP 127.0.0.1;branch=z9hG4bKone\r\nFrom: <sip:far@127.0.0.1>;tag=far\r\n"
                             "To: <sip:alice@127.0.0.1>\r\nCall-ID: incoming\r\nContact: <sip:far@127.0.0.1:" +
        std::to_string(server.port()) + ">\r\n";
    const std::string body = sdp();
    server.send("INVITE" + head + "CSeq: 1 INVITE\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body);
    expect("SIP/2.0 180 ");
    EXPECT_TRUE(eventually([this] { return bell.load(); }));

    line->answer();
    const std::string answer = expect("SIP/2.0 200 ");
    EXPECT_NE(answer.find("m=audio "), std::string::npos);
    EXPECT_FALSE(bell);
    EXPECT_EQ(line->state(), SipLine::TALKING);
    server.send("ACK" + head + "CSeq: 1 ACK\r\nContent-Length: 0\r\n\r\n");
    server.send("BYE" + head + "CSeq: 2 BYE\r\nContent-Length: 0\r\n\r\n");
    expect("SIP/2.0 200 ");
    EXPECT_TRUE(eventually([this] { return line->state() == SipLine::ENDED; }));
}

TEST_F(CourierSip, CarriesOctets)
{
    open("", "", true);
    EXPECT_TRUE(eventually([this] {
        line->call("5551234", true);
        return line->state() == SipLine::CALLING;
    }));
    const std::string invite = expect("INVITE ");
    const std::string type   = between(invite, "RTP/AVP ", "\r\n");
    EXPECT_NE(invite.find("a=rtpmap:" + type + " CLEARMODE/8000"), std::string::npos);
    /* This far end has another number for it, and may use either. */
    reply(invite, "200 OK", "", sdp("98\r\na=rtpmap:98 CLEARMODE/8000\r\n"));
    expect("ACK ");
    EXPECT_TRUE(eventually([this] { return line->state() == SipLine::TALKING; }));
    EXPECT_TRUE(line->clear());

    sockaddr_in to {};
    to.sin_family      = AF_INET;
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    to.sin_port        = htons(uint16_t(std::stoi(between(invite, "m=audio ", " "))));
    media.peer         = to;
    for (int i = 0; i < 1280; i += 160) {
        std::string packet(12, 0);
        packet[0] = char(0x80);
        packet[1] = char((i / 160) % 2 ? 98 : 97);
        packet[3] = char(i / 160);
        packet[6] = char(i >> 8);
        packet[7] = char(i);
        for (int j = 0; j < 160; j++)
            packet += char(i + j);
        media.send(packet);
    }
    int16_t from[80];
    int16_t heard[80];
    size_t  next = 0;
    bool    all  = true;
    EXPECT_TRUE(eventually([&] {
        for (int i = 0; i < 80; i++)
            from[i] = int16_t((next + i) & 0xff);
        if (!line->exchange(from, heard, 80)) {
            all = all && std::all_of(heard, heard + 80, [](int16_t octet) { return octet == 0xff; });
            return false;
        }
        for (const int16_t octet : heard)
            all = all && (octet == int16_t(next++ & 0xff));
        return next == 1280;
    }));
    EXPECT_TRUE(all);
    const std::string packet = media.receive();
    ASSERT_EQ(packet.size(), 172u);
    EXPECT_EQ(packet[1] & 0x7f, 98);
    for (int i = 1; i < 80; i++)
        EXPECT_EQ(uint8_t(packet[12 + i]), uint8_t(packet[12] + i));
}

TEST_F(CourierSip, TakesACallForWhatItOffersFirst)
{
    sign_in(true);
    ring(sdp("97 0\r\na=rtpmap:97 CLEARMODE/8000\r\n"));
    expect("SIP/2.0 180 ");
    EXPECT_TRUE(line->clear());
    line->refuse();
    expect("SIP/2.0 488 ");
}

TEST_F(CourierSip, TakesSoundThatComesFirst)
{
    sign_in(true);
    ring(sdp("0 97\r\na=rtpmap:97 CLEARMODE/8000\r\n"));
    expect("SIP/2.0 180 ");
    EXPECT_FALSE(line->clear());
}

TEST_F(CourierSip, RefusesOctetsOnATelephoneLine)
{
    sign_in();
    ring(sdp("97\r\na=rtpmap:97 CLEARMODE/8000\r\n"));
    expect("SIP/2.0 488 ");
    EXPECT_FALSE(bell);
}

TEST(CourierHostLookup, FindsAddresses)
{
    const HostLookup address("127.0.0.1");
    const HostLookup name("localhost");
    const HostLookup nothing("no such host");

    for (int i = 0; (i < 1000) && !(address.done() && name.done() && nothing.done()); i++)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    ASSERT_TRUE(address.done() && name.done() && nothing.done());
    EXPECT_EQ(address.address(), "127.0.0.1");
    EXPECT_EQ(name.address(), "127.0.0.1");
    EXPECT_EQ(nothing.address(), "");
}
