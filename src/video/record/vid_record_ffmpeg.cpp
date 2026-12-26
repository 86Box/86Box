/*
 * 86Box    A hypervisor and IBM PC system emulator that specializes in
 *          running old operating systems and software designed for IBM
 *          PC systems and compatibles from 1981 through fairly recent
 *          system designs based on the PCI bus.
 *
 *          This file is part of the 86Box distribution.
 *
 *          Video recording: through an FFmpeg process.
 *
 *          FFmpeg reads uncompressed video and sound from its standard input
 *          as one Matroska stream. Unlike raw video, that carries a time for
 *          each frame, which a variable frame rate needs, and it takes a
 *          single pipe for both. The few elements needed are written here,
 *          so that this output works without libwebm.
 */
#include <algorithm>
#include <atomic>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include "vid_record_internal.hpp"

#ifdef _WIN32
#    ifndef WIN32_LEAN_AND_MEAN
#        define WIN32_LEAN_AND_MEAN
#    endif
#    include <windows.h>
#else
#    include <csignal>
#    include <fcntl.h>
#    include <pthread.h>
#    include <spawn.h>
#    include <sys/wait.h>
#    include <unistd.h>
extern char **environ;
#endif

namespace vidrec {
namespace {

/* A child process with pipes to its standard input and from its standard
   error, the end of which is kept. */
class Process {
public:
    ~Process()
    {
        closeInput();
        if (started) {
            terminate();
            wait();
        }
    }

    bool start(const std::string &exe, const std::vector<std::string> &before, const std::string &options,
               const std::string &output, std::string &error);

    bool write(const uint8_t *data, size_t size)
    {
        while (size) {
#ifdef _WIN32
            DWORD done = 0;
            if (!WriteFile(input, data, static_cast<DWORD>(std::min<size_t>(size, 1u << 20)), &done, nullptr))
                return false;
#else
            const ssize_t done = ::write(input, data, size);
            if (done < 0) {
                if (errno == EINTR)
                    continue;
                return false;
            }
#endif
            data += done;
            size -= static_cast<size_t>(done);
        }
        return true;
    }

    void closeInput()
    {
#ifdef _WIN32
        if (input != INVALID_HANDLE_VALUE)
            CloseHandle(input);
        input = INVALID_HANDLE_VALUE;
#else
        if (input >= 0)
            ::close(input);
        input = -1;
#endif
    }

    /* Until it ends. Returns its exit code. */
    int wait()
    {
        int code = -1;

        if (reader.joinable())
            reader.join();
        if (!started)
            return code;
#ifdef _WIN32
        DWORD exitCode = 0;
        WaitForSingleObject(process, INFINITE);
        if (GetExitCodeProcess(process, &exitCode))
            code = static_cast<int>(exitCode);
        const std::lock_guard<std::mutex> guard(processLock);
        CloseHandle(process);
        started = false;
#else
        /* Wait without reaping first so pid cannot be recycled while another
           thread could still call terminate(). */
        siginfo_t info {};
        while ((waitid(P_PID, static_cast<id_t>(pid), &info, WEXITED | WNOWAIT) < 0) && (errno == EINTR)) { }

        const std::lock_guard<std::mutex> guard(processLock);
        int                               result = 0;
        while ((waitpid(pid, &result, 0) < 0) && (errno == EINTR)) { }
        if (WIFEXITED(result))
            code = WEXITSTATUS(result);
        started = false;
#endif
        return code;
    }

    void terminate()
    {
        const std::lock_guard<std::mutex> guard(processLock);

        if (started) {
#ifdef _WIN32
            TerminateProcess(process, 1);
#else
            ::kill(pid, SIGKILL);
#endif
        }
    }

    std::string messages()
    {
        const std::lock_guard<std::mutex> guard(textLock);

        return text;
    }

private:
    void keep(const char *data, const size_t size)
    {
        const std::lock_guard<std::mutex> guard(textLock);

        text.append(data, size);
        if (text.size() > 1500)
            text.erase(0, text.size() - 1500);
    }

    std::mutex        processLock; /* Against terminate() from another thread. */
    std::mutex        textLock;
    std::string       text;
    std::thread       reader;
    std::atomic<bool> started { false };
#ifdef _WIN32
    HANDLE input   = INVALID_HANDLE_VALUE;
    HANDLE process = nullptr;
#else
    int   input = -1;
    pid_t pid   = -1;
#endif
};

/* Takes a command line apart at its spaces, minding quotes and backslashes. */
std::vector<std::string>
splitOptions(const std::string &s)
{
    std::vector<std::string> out;
    std::string              arg;
    bool                     have   = false;
    char                     quoted = 0;

    for (size_t i = 0; i < s.size(); i++) {
        const char c = s[i];

        if (quoted) {
            if (c == quoted)
                quoted = 0;
            else if ((c == '\\') && (quoted == '"') && (i + 1 < s.size()) && ((s[i + 1] == '"') || (s[i + 1] == '\\')))
                arg += s[++i];
            else
                arg += c;
        } else if ((c == '"') || (c == '\'')) {
            quoted = c;
            have   = true;
        } else if ((c == '\\') && (i + 1 < s.size())) {
            arg += s[++i];
            have = true;
        } else if (std::isspace(static_cast<unsigned char>(c))) {
            if (have)
                out.push_back(arg);
            arg.clear();
            have = false;
        } else {
            arg += c;
            have = true;
        }
    }
    if (have)
        out.push_back(arg);
    return out;
}

#ifdef _WIN32
std::wstring
toWide(const std::string &s)
{
    const int    size = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(size), L'\0');

    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], size);
    return w;
}

/* Quoted the way the C runtime takes command lines apart. */
std::string
quote(const std::string &arg)
{
    std::string out     = "\"";
    size_t      slashes = 0;

    for (const char c : arg) {
        if (c == '\\')
            slashes++;
        else {
            if (c == '"')
                out.append(slashes + 1, '\\');
            slashes = 0;
        }
        out += c;
    }
    out.append(slashes, '\\');
    return out + "\"";
}

bool
Process::start(const std::string &exe, const std::vector<std::string> &before, const std::string &options,
               const std::string &output, std::string &error)
{
    SECURITY_ATTRIBUTES sa     = { sizeof(sa), nullptr, TRUE };
    HANDLE              inRead = nullptr, inWrite = nullptr, errRead = nullptr, errWrite = nullptr;

    std::string line = quote(exe);
    for (const auto &arg : before)
        line += " " + quote(arg);
    for (const auto &arg : splitOptions(options))
        line += " " + quote(arg);
    line += " " + quote(output);

    if (!CreatePipe(&inRead, &inWrite, &sa, 4u << 20))
        return false;
    if (!CreatePipe(&errRead, &errWrite, &sa, 0)) {
        CloseHandle(inRead);
        CloseHandle(inWrite);
        return false;
    }
    SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

    /* Only these two, not every inheritable handle the emulator has open. */
    HANDLE            inherit[2] = { inRead, errWrite };
    SIZE_T            size       = 0;
    STARTUPINFOEXW    si         = {};
    PROCESS_INFORMATION pi       = {};

    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<uintptr_t> list((size + sizeof(uintptr_t) - 1) / sizeof(uintptr_t));
    si.StartupInfo.cb         = sizeof(si);
    si.StartupInfo.dwFlags    = STARTF_USESTDHANDLES;
    si.StartupInfo.hStdInput  = inRead;
    si.StartupInfo.hStdOutput = errWrite;
    si.StartupInfo.hStdError  = errWrite;
    si.lpAttributeList        = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(list.data());

    bool ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &size);
    if (ok) {
        std::wstring wide = toWide(line);

        ok = UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inherit, sizeof(inherit), nullptr, nullptr) &&
            CreateProcessW(toWide(exe).c_str(), &wide[0], nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT, nullptr, nullptr, &si.StartupInfo, &pi);
        if (!ok)
            error = exe + " (" + std::to_string(GetLastError()) + ")";
        DeleteProcThreadAttributeList(si.lpAttributeList);
    }

    CloseHandle(inRead);
    CloseHandle(errWrite);
    if (!ok) {
        CloseHandle(inWrite);
        CloseHandle(errRead);
        return false;
    }

    CloseHandle(pi.hThread);
    process = pi.hProcess;
    input   = inWrite;
    started = true;
    reader  = std::thread([this, errRead] {
        char  buf[512];
        DWORD got = 0;

        while (ReadFile(errRead, buf, sizeof(buf), &got, nullptr) && got)
            keep(buf, got);
        CloseHandle(errRead);
    });
    return true;
}
#else
bool
Process::start(const std::string &exe, const std::vector<std::string> &before, const std::string &options,
               const std::string &output, std::string &error)
{
    int in[2];
    int err[2];

    std::vector<std::string> args = { exe };
    args.insert(args.end(), before.begin(), before.end());
    for (const auto &arg : splitOptions(options))
        args.push_back(arg);
    args.push_back(output);

    std::vector<char *> argv;
    for (auto &arg : args)
        argv.push_back(&arg[0]);
    argv.push_back(nullptr);

    if (::pipe(in) < 0)
        return false;
    if (::pipe(err) < 0) {
        ::close(in[0]);
        ::close(in[1]);
        return false;
    }
    for (const int fd : { in[0], in[1], err[0], err[1] })
        ::fcntl(fd, F_SETFD, FD_CLOEXEC);

    /* Writing to a process that has quit is an error here, not a signal.
       Restore the original signal mask in the child so ffmpeg doesn't inherit
       a blocked SIGPIPE. */
    sigset_t set;
    sigset_t oldset;
    sigemptyset(&set);
    sigaddset(&set, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &set, &oldset);

    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
    posix_spawnattr_setsigmask(&attr, &oldset);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, in[0], 0);
    posix_spawn_file_actions_adddup2(&actions, err[1], 1);
    posix_spawn_file_actions_adddup2(&actions, err[1], 2);

    const int result = posix_spawnp(&pid, exe.c_str(), &actions, &attr, argv.data(), environ);

    posix_spawnattr_destroy(&attr);
    posix_spawn_file_actions_destroy(&actions);
    ::close(in[0]);
    ::close(err[1]);
    if (result) {
        error = exe + ": " + std::strerror(result);
        ::close(in[1]);
        ::close(err[0]);
        return false;
    }

    input   = in[1];
    started = true;
    reader  = std::thread([this, fd = err[0]] {
        char buf[512];

        for (;;) {
            const ssize_t got = ::read(fd, buf, sizeof(buf));

            if ((got < 0) && (errno == EINTR))
                continue;
            if (got <= 0)
                break;
            keep(buf, static_cast<size_t>(got));
        }
        ::close(fd);
    });
    return true;
}
#endif

/* Matroska elements. */
class Ebml {
public:
    void id(const uint32_t v)
    {
        for (int shift = 24; shift >= 0; shift -= 8) {
            if (v >> shift)
                data.push_back(static_cast<uint8_t>(v >> shift));
        }
    }

    void size(const uint64_t v)
    {
        data.push_back(0x01);
        for (int shift = 48; shift >= 0; shift -= 8)
            data.push_back(static_cast<uint8_t>(v >> shift));
    }

    void number(const uint32_t i, const uint64_t v)
    {
        id(i);
        data.push_back(0x88);
        for (int shift = 56; shift >= 0; shift -= 8)
            data.push_back(static_cast<uint8_t>(v >> shift));
    }

    void real(const uint32_t i, const double v)
    {
        uint64_t bits;

        std::memcpy(&bits, &v, sizeof(bits));
        number(i, bits);
    }

    void text(const uint32_t i, const std::string &s)
    {
        id(i);
        size(s.size());
        data.insert(data.end(), s.begin(), s.end());
    }

    void master(const uint32_t i, const Ebml &content)
    {
        id(i);
        size(content.data.size());
        data.insert(data.end(), content.data.begin(), content.data.end());
    }

    std::vector<uint8_t> data;
};

class FfmpegSink final : public Sink {
public:
    bool open(const video_record_params_t &params, const int w, const int h) override
    {
        std::vector<std::string> before = { "-hide_banner", "-loglevel", "warning", "-nostats", "-y",
                                            "-f", "matroska", "-i", "pipe:0" };
        std::string              text;

        /* Otherwise FFmpeg makes up a frame rate from the first few frames and
           moves all the others to its ticks. An option of the user's, which
           come later, still wins. */
        if (params.constant_fps <= 0.0)
            before.insert(before.end(), { "-enc_time_base:v", "1:90000" });

        bt709    = useBt709(h);
        rgb      = params.full_chroma;
        hasAudio = (params.audio != 0);

        if (!process.start(params.ffmpeg, before, params.ffmpeg_args, params.path, text))
            return fail(VIDEO_RECORD_ERROR_FFMPEG_START, text);

        Ebml ebml;
        ebml.text(0x4282, "matroska"); /* DocType */
        ebml.number(0x4287, 4);        /* DocTypeVersion */
        ebml.number(0x4285, 2);        /* DocTypeReadVersion */

        Ebml info;
        info.number(0x2ad7b1, 1000); /* TimestampScale: microseconds */
        info.text(0x4d80, "86Box");  /* MuxingApp */
        info.text(0x5741, "86Box");  /* WritingApp */

        Ebml video;
        video.number(0xb0, static_cast<uint64_t>(w)); /* PixelWidth */
        video.number(0xba, static_cast<uint64_t>(h)); /* PixelHeight */
        video.text(0x2eb524, rgb ? std::string("BGR\0", 4) : "I420"); /* UncompressedFourCC */
        if (!rgb) {
            Ebml colour;
            colour.number(0x55b1, bt709 ? 1 : 6); /* MatrixCoefficients */
            colour.number(0x55b9, 1);             /* Range: limited */
            colour.number(0x55ba, bt709 ? 1 : 6); /* TransferCharacteristics */
            colour.number(0x55bb, bt709 ? 1 : 6); /* Primaries */
            video.master(0x55b0, colour);
        }

        Ebml videoTrack;
        videoTrack.number(0xd7, 1);     /* TrackNumber */
        videoTrack.number(0x73c5, 1);   /* TrackUID */
        videoTrack.number(0x83, 1);     /* TrackType: video */
        videoTrack.number(0x9c, 0);     /* FlagLacing */
        videoTrack.text(0x86, "V_UNCOMPRESSED");
        if (params.constant_fps > 0.0)
            videoTrack.number(0x23e383, static_cast<uint64_t>(1000000000.0 / params.constant_fps)); /* DefaultDuration */
        videoTrack.master(0xe0, video);

        Ebml tracks;
        tracks.master(0xae, videoTrack);
        if (params.audio) {
            Ebml audio;
            audio.real(0xb5, AUDIO_RATE); /* SamplingFrequency */
            audio.number(0x9f, 2);        /* Channels */
            audio.number(0x6264, 16);     /* BitDepth */

            Ebml audioTrack;
            audioTrack.number(0xd7, 2);
            audioTrack.number(0x73c5, 2);
            audioTrack.number(0x83, 2); /* TrackType: audio */
            audioTrack.number(0x9c, 0);
            audioTrack.text(0x86, "A_PCM/INT/LIT");
            audioTrack.master(0xe1, audio);
            tracks.master(0xae, audioTrack);
        }

        Ebml head;
        head.master(0x1a45dfa3, ebml);
        head.id(0x18538067); /* Segment, up to the end of the stream */
        head.size(0xffffffffffffff);
        head.master(0x1549a966, info);
        head.master(0x1654ae6b, tracks);
        return send(head.data.data(), head.data.size());
    }

    bool video(const Picture &canvas, const uint64_t pts, const uint64_t) override
    {
        if (!hasAudio) {
            const uint64_t us = std::max(pts, lastUs);

            lastUs = us;
            if (rgb)
                return block(1, us, reinterpret_cast<const uint8_t *>(canvas.px.data()), canvas.px.size() * sizeof(uint32_t));

            const size_t luma = canvas.px.size();
            yuv.resize((luma * 3) / 2);

            uint8_t *const planes[3]  = { yuv.data(), yuv.data() + luma, yuv.data() + luma + (luma / 4) };
            const int      strides[3] = { canvas.w, canvas.w / 2, canvas.w / 2 };
            toYuv(canvas, bt709, false, planes, strides);
            return block(1, us, yuv.data(), yuv.size());
        }

        Packet packet { 1, pts, {} };
        if (rgb) {
            const auto *raw = reinterpret_cast<const uint8_t *>(canvas.px.data());
            packet.data.assign(raw, raw + (canvas.px.size() * sizeof(uint32_t)));
        } else {
            const size_t luma = canvas.px.size();
            packet.data.resize((luma * 3) / 2);

            uint8_t *const planes[3]  = { packet.data.data(), packet.data.data() + luma, packet.data.data() + luma + (luma / 4) };
            const int      strides[3] = { canvas.w, canvas.w / 2, canvas.w / 2 };
            toYuv(canvas, bt709, false, planes, strides);
        }
        pictures.push_back(std::move(packet));
        return true;
    }

    bool audio(const int16_t *buf, const uint64_t first) override
    {
        const auto *raw = reinterpret_cast<const uint8_t *>(buf);

        sound.push_back({ 2, (first * 1000000) / AUDIO_RATE,
                          std::vector<uint8_t>(raw, raw + (AUDIO_FRAMES * 2 * sizeof(int16_t))) });
        return true;
    }

    /* Keep Matroska clusters in monotonic timestamp order. */
    bool advance(const uint64_t videoUs, const uint64_t audioUs) override
    {
        while (!pictures.empty() || !sound.empty()) {
            const bool     fromVideo = !pictures.empty() && (sound.empty() || (pictures.front().us <= sound.front().us));
            const uint64_t pktUs     = fromVideo ? pictures.front().us : sound.front().us;

            if (fromVideo ? (sound.empty() && (pktUs > audioUs)) : (pictures.empty() && (pktUs > videoUs)))
                break;

            std::deque<Packet> &from   = fromVideo ? pictures : sound;
            const Packet       &packet = from.front();
            const uint64_t      us     = std::max(packet.us, lastUs);

            if (!block(packet.track, us, packet.data.data(), packet.data.size()))
                return false;
            lastUs = us;
            from.pop_front();
        }
        return true;
    }

    bool finish(uint64_t) override
    {
        if (!advance(UINT64_MAX, UINT64_MAX))
            return false;
        process.closeInput();

        if (process.wait() != 0)
            return fail(VIDEO_RECORD_ERROR_FFMPEG_EXIT, process.messages());
        return true;
    }

    void abort() override
    {
        process.terminate();
    }

private:
    bool send(const uint8_t *data, const size_t size)
    {
        if (process.write(data, size))
            return true;

        /* It has quit; it will have said why. */
        process.closeInput();
        process.terminate();
        process.wait();
        return fail(VIDEO_RECORD_ERROR_FFMPEG_EXIT, process.messages());
    }

    /* Each in a cluster of its own, which can have any time. */
    bool block(const uint8_t track, const uint64_t us, const uint8_t *data, const size_t size)
    {
        const uint8_t start[4] = { static_cast<uint8_t>(0x80 | track), 0, 0, 0x80 };
        Ebml          content;
        Ebml          head;

        content.number(0xe7, us); /* Timestamp */
        content.id(0xa3);         /* SimpleBlock */
        content.size(size + sizeof(start));
        content.data.insert(content.data.end(), start, start + sizeof(start));

        head.id(0x1f43b675); /* Cluster */
        head.size(content.data.size() + size);
        head.data.insert(head.data.end(), content.data.begin(), content.data.end());
        return send(head.data.data(), head.data.size()) && send(data, size);
    }

    struct Packet {
        uint8_t              track;
        uint64_t             us;
        std::vector<uint8_t> data;
    };

    Process              process;
    bool                 bt709    = false;
    bool                 rgb      = false;
    bool                 hasAudio = false;
    uint64_t             lastUs   = 0;
    std::vector<uint8_t> yuv;
    std::deque<Packet>   pictures;
    std::deque<Packet>   sound;
};

}

std::unique_ptr<Sink>
createFfmpegSink()
{
    return std::make_unique<FfmpegSink>();
}

}
