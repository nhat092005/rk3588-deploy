// ServiceNotifier: nothing without NOTIFY_SOCKET, one datagram to a path or an abstract socket,
// and an unsupported address is refused. Exit code 0 when every check passes.
#include <array>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string>
#include <string_view>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include "handles.h"
#include "logger.h"
#include "service_notify.h"

namespace {
class Check {
public:
    explicit Check(const Logger& logger) : log{logger} {}

    void expect(bool condition, const char* what) {
        if (!condition) {
            log.error("FAIL: ", what);
            passed = false;
        }
    }

    bool ok() const {
        return passed;
    }

private:
    Logger log;
    bool passed{true};
};

// A datagram socket bound to `name` (a path, or '@' then an abstract name), the service manager's
// end.
FileDescriptor listen(const std::string& name, const Logger& log) {
    FileDescriptor socket{::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0), log};
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    std::memcpy(std::data(address.sun_path), name.data(), name.size());
    if (address.sun_path[0] == '@') {
        address.sun_path[0] = '\0';
    }
    const auto length{static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + name.size())};
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockaddr C API.
    if (::bind(socket.get(), reinterpret_cast<const sockaddr*>(&address), length) != 0) {
        log.error("bind ", name, ": ", lastError());
        return {};
    }
    return socket;
}

std::string receive(const FileDescriptor& socket) {
    constexpr std::size_t bufferSize{64};
    std::array<char, bufferSize> buffer{};
    const ssize_t size{::recv(socket.get(), buffer.data(), buffer.size(), MSG_DONTWAIT)};
    return size > 0 ? std::string{buffer.data(), static_cast<std::size_t>(size)} : std::string{};
}

void checkUnset(Check& check, const Logger& log) {
    ::unsetenv("NOTIFY_SOCKET");
    const ServiceNotifier notifier{ServiceNotifier::fromEnvironment(log)};
    check.expect(!notifier.active(), "no NOTIFY_SOCKET: not active");
    check.expect(notifier.send("READY=1"), "no NOTIFY_SOCKET: send does nothing and succeeds");
}

void checkSend(Check& check, const Logger& log, const std::string& name) {
    const FileDescriptor manager{listen(name, log)};
    check.expect(manager.valid(), "the test socket is bound");
    ::setenv("NOTIFY_SOCKET", name.c_str(), 1);
    const ServiceNotifier notifier{ServiceNotifier::fromEnvironment(log)};
    check.expect(notifier.active(), "NOTIFY_SOCKET set: active");
    check.expect(notifier.send("WATCHDOG=1"), "the datagram is sent");
    check.expect(receive(manager) == "WATCHDOG=1", "the manager gets the state line");
}

void checkRefused(Check& check, const Logger& log) {
    ::setenv("NOTIFY_SOCKET", "vsock:2:1234", 1);
    check.expect(!ServiceNotifier::fromEnvironment(log).active(), "a vsock address is refused");
    ::setenv("NOTIFY_SOCKET", std::string(sizeof(sockaddr_un::sun_path), '/').c_str(), 1);
    check.expect(!ServiceNotifier::fromEnvironment(log).active(), "a too long path is refused");
    ::setenv("NOTIFY_SOCKET", "@test_service_notify_nobody", 1);
    const ServiceNotifier nobody{ServiceNotifier::fromEnvironment(log)};
    check.expect(!nobody.send("READY=1"), "a socket nobody listens on fails the send");
}
} // namespace

int main() {
    const Logger log{"TEST_SERVICE_NOTIFY", LogLevel::Debug};
    Check check{log};
    const std::string pid{std::to_string(::getpid())};
    std::string folder{"/tmp/test_service_notifyXXXXXX"};
    if (::mkdtemp(folder.data()) == nullptr) {
        log.error("mkdtemp: ", lastError());
        return EXIT_FAILURE;
    }
    const std::string path{folder + "/notify"};
    checkUnset(check, log);
    checkSend(check, log, path);
    checkSend(check, log, "@test_service_notify_" + pid);
    checkRefused(check, log);
    ::unlink(path.c_str());
    ::rmdir(folder.data());
    if (check.ok()) {
        log.info("PASS");
        return EXIT_SUCCESS;
    }
    log.error("FAIL");
    return EXIT_FAILURE;
}
