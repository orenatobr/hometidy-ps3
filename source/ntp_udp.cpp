#include "ntp_udp.h"

#include <cstring>
#include <map>

#ifdef __PPU__
#include <net/net.h>
#include <net/netdb.h>
#include <net/poll.h>
#include <netinet/in.h>
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace ntp {
namespace {

void closeSocket(int fd) {
#ifdef __PPU__
    netClose(fd);
#else
    ::close(fd);
#endif
}

class Udp : public Transport {
public:
    explicit Udp(int port) : port_(port) {}

    std::vector<std::uint8_t> exchange(const std::string& host, const Packet& request, int timeoutMs) override {
        in_addr_t ip = 0;
        if (!resolve(host, ip)) return {};

        sockaddr_in to;
        std::memset(&to, 0, sizeof to);
#ifdef __PPU__
        to.sin_len = sizeof to;
#endif
        to.sin_family = AF_INET;
        to.sin_port = htons(static_cast<in_port_t>(port_));
        to.sin_addr.s_addr = ip;

        const int fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (fd < 0) return {};
        std::vector<std::uint8_t> reply;
        if (sendto(fd, request.data(), request.size(), 0, reinterpret_cast<const sockaddr*>(&to), sizeof to) == ssize_t(request.size())) {
            for (int tries = 0; tries < 4 && reply.empty(); ++tries) {  // a datagram from anyone else does not end the wait
                pollfd p;
                p.fd = fd;
                p.events = POLLIN;
                p.revents = 0;
                if (poll(&p, 1, timeoutMs) <= 0 || !(p.revents & POLLIN)) break;
                std::uint8_t buf[512];
                sockaddr_in from;
                socklen_t len = sizeof from;
                std::memset(&from, 0, sizeof from);
                const ssize_t n = recvfrom(fd, buf, sizeof buf, 0, reinterpret_cast<sockaddr*>(&from), &len);
                if (n <= 0) break;
                if (from.sin_addr.s_addr == ip && from.sin_port == to.sin_port) reply.assign(buf, buf + n);
            }
        }
        closeSocket(fd);
        if (reply.empty()) cache_.erase(host);  // the address may be stale: look the name up again next time
        return reply;
    }

private:
    bool resolve(const std::string& host, in_addr_t& out) {
        const auto hit = cache_.find(host);
        if (hit != cache_.end()) {
            out = hit->second;
            return true;
        }
        in_addr a;
        if (inet_aton(host.c_str(), &a)) {
            out = a.s_addr;
        } else {
            const hostent* h = gethostbyname(host.c_str());  // the result is a shared buffer: copy it at once
            if (!h || h->h_addrtype != AF_INET || h->h_length != 4 || !h->h_addr_list || !h->h_addr_list[0]) return false;
            std::memcpy(&out, h->h_addr_list[0], 4);
        }
        cache_[host] = out;
        return true;
    }

    int port_;
    std::map<std::string, in_addr_t> cache_;
};

}  // namespace

std::unique_ptr<Transport> makeUdpTransport(int port) { return std::make_unique<Udp>(port); }

}  // namespace ntp
