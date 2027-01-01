// The NTP transport over a UDP socket (console and host).
#pragma once

#include <memory>

#include "ntp.h"

namespace ntp {

/// Sends each request to `host` on UDP `port` and waits for the answer.
///
/// The reply is only taken from the address and port the request went to. A host name is resolved once and the
/// address is kept for the next rounds (forgotten when the server stops answering), so the worker thread rarely
/// touches the system resolver that the HTTP client uses on the main thread.
///
/// Args:
///     port: 123 for NTP; the tests use a port of their own.
std::unique_ptr<Transport> makeUdpTransport(int port = 123);

}  // namespace ntp
