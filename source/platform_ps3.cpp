// Console build of the platform layer (PSL1GHT): RSX frame buffer, controllers, system events, files.
#include <malloc.h>
#include <net/net.h>
#include <ppu-types.h>
#include <rsx/rsx.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <lv2/system.h>
#include <sys/mutex.h>
#include <sys/process.h>
#include <sys/systime.h>
#include <sys/thread.h>
#include <sysutil/sysutil.h>
#include <sysutil/video.h>
#include <time.h>
#include <unistd.h>

#include <atomic>

#include <io/pad.h>

#include "cacert_bin.h"
#include "fsx.h"
#include "http_curl.h"
#include "inter_bold_ttf.h"
#include "inter_regular_ttf.h"
#include "ntp_udp.h"
#include "platform.h"
#include "platform_ps3.h"

namespace {

constexpr u32 kCommandBuffer = 0x100000;
constexpr u32 kHostSize = 32 * 1024 * 1024;
constexpr u32 kLabel = 255;

// ---- video ----
gcmContextData* g_context = nullptr;
u32 g_width = 0, g_height = 0, g_pitch = 0;
u32 g_offset[2] = {0, 0};
u32* g_buffer[2] = {nullptr, nullptr};
u32 g_back = 0;
bool g_firstFlip = true;
u32 g_label = 1;

// ---- system events ----
volatile bool g_quit = false;
volatile bool g_redraw = false;

void onSysutil(u64 status, u64 /*param*/, void* /*usrdata*/) {
    switch (status) {
        case SYSUTIL_EXIT_GAME: g_quit = true; break;
        case SYSUTIL_DRAW_END:
        case SYSUTIL_MENU_CLOSE: g_redraw = true; break;
        default: break;
    }
}

void waitFinish() {
    rsxSetWriteBackendLabel(g_context, kLabel, g_label);
    rsxFlushBuffer(g_context);
    for (int i = 0; i < 100000 && *(vu32*)gcmGetLabelAddress(kLabel) != g_label; ++i) usleep(30);  // about 3 s at most
    ++g_label;
}

void waitIdle() {
    rsxSetWriteBackendLabel(g_context, kLabel, g_label);
    rsxSetWaitLabel(g_context, kLabel, g_label);
    ++g_label;
    waitFinish();
}

void waitFlip() {
    for (int i = 0; i < 10000 && gcmGetFlipStatus() != 0; ++i) usleep(200);  // about 2 s at most
    gcmResetFlipStatus();
}

// ---- controllers ----
bool g_padReady = false;
struct Held {
    bool now = false;
    int frames = 0;
};
Held g_held[12];  // up down left right a b x y l r l2 r2
bool g_circleConfirms = false;
padData g_lastPad[7];  // ioPadGetData only fills the data when the input changed: keep the last frame per port
bool g_lastValid[7] = {false, false, false, false, false, false, false};
std::string g_appDir;
FILE* g_log = nullptr;
// The log is written by the main thread and by the clock worker: one at a time, and never after the file is closed.
sys_mutex_t g_logLock = 0;
bool g_logLockReady = false;
struct LogGuard {
    LogGuard() {
        if (g_logLockReady) sysMutexLock(g_logLock, 0);
    }
    ~LogGuard() {
        if (g_logLockReady) sysMutexUnlock(g_logLock);
    }
};

// ---- clock ----
ntp::Clock g_clock;
std::atomic<bool> g_stopClock{false};
bool g_netUp = false;

// The background NTP worker: a lv2 thread that lives until the process ends.
void clockThread(void*) {
    const std::unique_ptr<ntp::Transport> net = ntp::makeUdpTransport();
    ntp::run(*net, []() { return platform::rawUnixMs(); }, []() { return platform::randomBits(); }, g_clock, []() { return g_stopClock.load(); },
             [](int ms) { usleep(static_cast<useconds_t>(ms) * 1000); }, [](const std::string& line) { platform::log("%s", line.c_str()); });
    sysThreadExit(0);
}

// Directions repeat after 20 frames, then every 5; buttons fire once per press.
bool fire(Held& h, bool down, bool repeat) {
    const bool was = h.now;
    h.now = down;
    if (!down) {
        h.frames = 0;
        return false;
    }
    if (!was) {
        h.frames = 0;
        return true;
    }
    ++h.frames;
    return repeat && h.frames >= 20 && (h.frames - 20) % 5 == 0;
}

}  // namespace

namespace ps3 {

bool videoInit(int& width, int& height) {
    void* host = memalign(1024 * 1024, kHostSize);
    if (!host) return false;
    if (rsxInit(&g_context, kCommandBuffer, kHostSize, host) != 0) return false;

    videoState state;
    if (videoGetState(0, 0, &state) != 0) return false;
    videoResolution res;
    if (videoGetResolution(state.displayMode.resolution, &res) != 0) return false;
    if (res.width < 640 || res.height < 480) return false;

    videoConfiguration config;
    memset(&config, 0, sizeof config);
    config.resolution = state.displayMode.resolution;
    config.format = VIDEO_BUFFER_FORMAT_XRGB;
    config.pitch = res.width * sizeof(u32);

    waitIdle();
    if (videoConfigure(0, &config, nullptr, 0) != 0) return false;
    videoGetState(0, 0, &state);
    gcmSetFlipMode(GCM_FLIP_VSYNC);

    g_width = res.width;
    g_height = res.height;
    g_pitch = g_width * sizeof(u32);
    for (int i = 0; i < 2; ++i) {
        g_buffer[i] = static_cast<u32*>(rsxMemalign(64, g_height * g_pitch));
        if (!g_buffer[i]) return false;
        memset(g_buffer[i], 0, g_height * g_pitch);
        rsxAddressToOffset(g_buffer[i], &g_offset[i]);
        gcmSetDisplayBuffer(i, g_offset[i], g_pitch, g_width, g_height);
    }
    width = int(g_width);
    height = int(g_height);
    return true;
}

void videoPresent(const std::uint32_t* pixels) {
    if (!g_context) return;
    if (!g_firstFlip) waitFlip();  // the buffer we are about to write is no longer on screen
    else gcmResetFlipStatus();
    memcpy(g_buffer[g_back], pixels, std::size_t(g_height) * g_pitch);
    gcmSetFlip(g_context, g_back);
    rsxFlushBuffer(g_context);
    gcmSetWaitFlip(g_context);
    g_back ^= 1;
    g_firstFlip = false;
}

void videoShutdown() {
    if (!g_context) return;
    if (g_firstFlip) {  // no flip was ever queued: do not wait for one
        waitFinish();
        return;
    }
    waitFlip();
    gcmSetWaitFlip(g_context);
    rsxFinish(g_context, 1);
}

void pumpEvents() { sysUtilCheckCallback(); }

bool quitRequested() { return g_quit; }

bool takeRedraw() {
    const bool r = g_redraw;
    g_redraw = false;
    return r;
}

}  // namespace ps3

namespace platform {

Env init() {
    Env env;
    env.appDir = "/dev_hdd0/hometidy";
    env.xmlPath = "/dev_hdd0/xmlhost/game_plugin/mygames.xml";
    env.roots = {{"/dev_hdd0/PS3ISO", library::Platform::Ps3},
                 {"/dev_hdd0/PS2ISO", library::Platform::Ps2},
                 {"/dev_hdd0/PSXISO", library::Platform::Psx}};
    // Games on a FAT32 external drive. An NTFS drive is only readable by webMAN: its games come from wmtmpDir.
    for (int i = 0; i < 4; ++i) {
        char base[32];
        snprintf(base, sizeof base, "/dev_usb00%d", i);
        env.roots.push_back({std::string(base) + "/PS3ISO", library::Platform::Ps3});
        env.roots.push_back({std::string(base) + "/PS2ISO", library::Platform::Ps2});
        env.roots.push_back({std::string(base) + "/PSXISO", library::Platform::Psx});
    }
    env.wmtmpDir = "/dev_hdd0/tmp/wmtmp";
    env.bootFlag = env.appDir + "/boot.flag";
    env.storageOk = fsx::isDir("/dev_hdd0");

    s32 value = 0;
    if (sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_ENTER_BUTTON_ASSIGN, &value) == 0) env.circleConfirms = value == 0;
    g_circleConfirms = env.circleConfirms;
    g_appDir = env.appDir;

    sysUtilRegisterCallback(SYSUTIL_EVENT_SLOT0, onSysutil, nullptr);
    ioPadInit(7);
    g_padReady = true;

    sys_mutex_attr_t lockAttr;
    sysMutexAttrInitialize(lockAttr);
    strncpy(lockAttr.name, "htlog", sizeof lockAttr.name);
    g_logLockReady = sysMutexCreate(&g_logLock, &lockAttr) == 0;

    // Keep the last two runs of the log: a crash leaves the previous one readable.
    fsx::makeDirs(env.appDir);
    // A boot run (the flag is there) writes its own log, so the log of the last normal run stays readable.
    if (fsx::exists(env.bootFlag)) {
        g_log = fopen((env.appDir + "/hometidy.boot.log").c_str(), "w");
    } else {
        fsx::removeFile(env.appDir + "/hometidy.prev.log");
        fsx::renameFile(env.appDir + "/hometidy.log", env.appDir + "/hometidy.prev.log");
        g_log = fopen((env.appDir + "/hometidy.log").c_str(), "w");
    }
    return env;
}

std::unique_ptr<http::Client> makeHttp(const Env& env) {
    networkUp();
    // curl 7.64 reads the trusted roots from a file: write the bundle that is built into the app.
    const std::string ca = env.appDir + "/cacert.pem";
    fsx::makeDirs(env.appDir);
    if (!fsx::writeBytes(ca, std::vector<std::uint8_t>(cacert_bin, cacert_bin + cacert_bin_size))) log("could not write %s", ca.c_str());
    return http::makeCurlClient(ca, std::string("HomeTidy-PS3/") + APP_VERSION);
}

void shutdown() {
    g_stopClock = true;  // the worker is not joined: it may be inside a name lookup, and the process ends anyway
    {
        LogGuard lock;  // the worker may still log: after this it finds no file and writes nothing
        if (g_log) fclose(g_log);
        g_log = nullptr;
    }
    if (g_padReady) ioPadEnd();
    g_padReady = false;
    sysUtilUnregisterCallback(SYSUTIL_EVENT_SLOT0);
}

Input poll() {
    bool up = false, down = false, left = false, right = false;
    bool cross = false, circle = false, tri = false, sq = false, l1 = false, r1 = false, l2 = false, r2 = false;
    if (g_padReady) {
        padInfo info;
        ioPadGetInfo(&info);
        for (int i = 0; i < 7; ++i) {
            if (!info.status[i]) {
                g_lastValid[i] = false;
                continue;
            }
            padData fresh;
            memset(&fresh, 0, sizeof fresh);
            if (ioPadGetData(i, &fresh) == 0 && fresh.len > 0) {
                g_lastPad[i] = fresh;
                g_lastValid[i] = true;
            }
            if (!g_lastValid[i]) continue;  // nothing read yet: treat as neutral
            const padData& d = g_lastPad[i];
            up |= d.BTN_UP;
            down |= d.BTN_DOWN;
            left |= d.BTN_LEFT;
            right |= d.BTN_RIGHT;
            cross |= d.BTN_CROSS;
            circle |= d.BTN_CIRCLE;
            tri |= d.BTN_TRIANGLE;
            sq |= d.BTN_SQUARE;
            l1 |= d.BTN_L1;
            r1 |= d.BTN_R1;
            l2 |= d.BTN_L2;
            r2 |= d.BTN_R2;
            // left stick as a d-pad (centre is about 128)
            left |= d.ANA_L_H < 60;
            right |= d.ANA_L_H > 200;
            up |= d.ANA_L_V < 60;
            down |= d.ANA_L_V > 200;
        }
    }
    Input in;
    in.up = fire(g_held[0], up, true);
    in.down = fire(g_held[1], down, true);
    in.left = fire(g_held[2], left, true);
    in.right = fire(g_held[3], right, true);
    in.a = fire(g_held[4], g_circleConfirms ? circle : cross, false);
    in.b = fire(g_held[5], g_circleConfirms ? cross : circle, false);
    in.x = fire(g_held[6], tri, false);
    in.y = fire(g_held[7], sq, false);
    in.l = fire(g_held[8], l1, false);
    in.r = fire(g_held[9], r1, false);
    in.l2 = fire(g_held[10], l2, true);
    in.r2 = fire(g_held[11], r2, true);
    return in;
}

std::vector<std::uint8_t> fontBytes(bool bold) {
    if (bold) return std::vector<std::uint8_t>(inter_bold_ttf, inter_bold_ttf + inter_bold_ttf_size);
    return std::vector<std::uint8_t>(inter_regular_ttf, inter_regular_ttf + inter_regular_ttf_size);
}

long long rawUnixMs() {
    u64 sec = 0, nsec = 0;
    sysGetCurrentTime(&sec, &nsec);
    return static_cast<long long>(sec) * 1000 + static_cast<long long>(nsec / 1000000);
}

long long uptimeSeconds() { return static_cast<long long>(sysGetSystemTime()) / 1000000; }

long long tickMs() { return static_cast<long long>(sysGetSystemTime()) / 1000; }

// The console's random number generator; the timebase mixed in keeps the result unpredictable if it fails.
std::uint64_t randomBits() {
    std::uint64_t v = 0;
    if (sysGetRandomNumber(&v, sizeof v) != 0) v = 0;
    return v ^ (static_cast<std::uint64_t>(sysGetSystemTime()) * 0x9E3779B97F4A7C15ULL);
}

bool networkUp() {
    if (!g_netUp) g_netUp = netInitialize() == 0;
    return g_netUp;
}

bool setConsoleClock(long long utcMs) {
    if (utcMs <= 0) return false;  // never hand the system a negative time
    const s32 rc = sysSetCurrentTime(static_cast<u64>(utcMs / 1000), static_cast<u64>(utcMs % 1000) * 1000000);
    log("clock: sysSetCurrentTime rc=%d", int(rc));
    return rc == 0;
}

const ntp::Clock& clock() { return g_clock; }

ntp::Local localNow() {
    s32 tz = 0, summer = 0;
    sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_TIMEZONE, &tz);        // minutes from UTC, standard time
    sysUtilGetSystemParamInt(SYSUTIL_SYSTEMPARAM_ID_SUMMERTIME, &summer);  // the console's own switch (1 = daylight saving time)
    return ntp::toLocal(g_clock.utcMs(rawUnixMs()) / 1000, tz, summer != 0);
}

void startClock() {
    static bool started = false;
    if (started) return;
    started = true;
    networkUp();
    sys_ppu_thread_t id;
    char name[] = "hometidy_ntp";
    const s32 rc = sysThreadCreate(&id, clockThread, nullptr, 1500, 128 * 1024, 0, name);
    log("clock: worker %s (rc=%d)", rc == 0 ? "started" : "NOT started", int(rc));
}

std::string timestamp() { return ntp::stamp(localNow()); }

void sleepMs(int ms) {
    for (; ms > 0; ms -= 50) {  // keep serving system events (PS button, quit) while waiting
        sysUtilCheckCallback();
        usleep(static_cast<useconds_t>(ms < 50 ? ms : 50) * 1000);
    }
}

void log(const char* fmt, ...) {
    LogGuard lock;
    if (!g_log) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
}

}  // namespace platform
