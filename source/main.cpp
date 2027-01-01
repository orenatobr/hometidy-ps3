// Console entry point.
#include <sys/process.h>

#include "app.h"
#include "bootsync.h"
#include "gfx.h"
#include "platform.h"
#include "ntp_udp.h"
#include "platform_ps3.h"

SYS_PROCESS_PARAM(1001, 0x200000);

namespace {

// The boot run: no screen, one NTP sync, the console clock set, back to the XMB.
void bootRun(bool force) {
    platform::log("boot run: syncing the console clock (up %lld s)", platform::uptimeSeconds());
    platform::networkUp();
    const auto net = ntp::makeUdpTransport();
    const bootsync::Result r = bootsync::run(
        *net, platform::rawUnixMs, platform::randomBits, platform::tickMs, platform::setConsoleClock, platform::sleepMs,
        [](const std::string& line) { platform::log("%s", line.c_str()); }, force);
    platform::log("boot run: end synced=%d set=%d setFailed=%d offset=%lld ms rounds=%d", r.synced, r.set, r.setFailed, r.offsetMs, r.rounds);
}

}  // namespace

int main(int, char**) {
    platform::Env env = platform::init();
    platform::log("HomeTidy start: storageOk=%d circleConfirms=%d", env.storageOk, env.circleConfirms);
    bool force = false;
    if (bootsync::wanted(env.bootFlag, platform::uptimeSeconds(), &force) == bootsync::Wanted::Yes) {
        bootRun(force);
        platform::shutdown();
        return 0;
    }
    platform::startClock();

    int width = 0, height = 0;
    if (!ps3::videoInit(width, height)) {
        platform::log("video init FAILED");
        platform::shutdown();
        return 1;
    }
    platform::log("video %dx%d", width, height);

    {
        gfx::Canvas canvas(width, height, platform::fontBytes(false), platform::fontBytes(true));
        platform::log("canvas ready, font=%d", canvas.hasFont());
        App app(canvas, env);
        int idle = 0;
        while (!app.wantsQuit() && !ps3::quitRequested()) {
            ps3::pumpEvents();
            app.update(platform::poll());
            // Draw when something changed; also refresh about twice a second so the system menu can
            // draw over the frame and leave it clean again.
            if (app.takeDirty() || ps3::takeRedraw() || ++idle >= 30) {
                idle = 0;
                app.draw();
                ps3::videoPresent(canvas.pixels());
            }
            platform::sleepMs(16);
        }
    }

    platform::log("main loop ended");
    ps3::videoShutdown();
    platform::shutdown();
    return 0;
}
