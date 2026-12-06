#ifndef OS_SERVICE_NOTIFY_H
#define OS_SERVICE_NOTIFY_H

#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string_view>

#include <sys/socket.h>
#include <sys/un.h>

#include "handles.h"
#include "logger.h"

/**
 * @brief Sends state lines (READY=1, WATCHDOG=1, STOPPING=1) to the service manager, the
 *        sd_notify protocol without libsystemd: one AF_UNIX datagram to the socket named by
 *        NOTIFY_SOCKET. Without that variable (a run by hand, a demo) it does nothing.
 */
class ServiceNotifier {
public:
    /**
     * @brief Reads NOTIFY_SOCKET. Call it before other threads start: getenv is not thread safe
     *        against setenv.
     * @param logger Reports an address that is not supported and a send that failed.
     */
    static ServiceNotifier fromEnvironment(const Logger& logger) noexcept {
        ServiceNotifier notifier{logger};
        const char* path{std::getenv("NOTIFY_SOCKET")};
        if (path == nullptr) {
            return notifier;
        }
        const std::size_t size{std::strlen(path)};
        // A path or an abstract name ('@' first) only; the room for the NUL byte is kept.
        if ((path[0] != '/' && path[0] != '@') || size >= sizeof(notifier.address.sun_path)) {
            logger.warn("NOTIFY_SOCKET ", path,
                        " is not supported, the service manager is not told");
            return notifier;
        }
        notifier.address.sun_family = AF_UNIX;
        std::memcpy(std::data(notifier.address.sun_path), path, size);
        if (notifier.address.sun_path[0] == '@') {
            notifier.address.sun_path[0] = '\0';
        }
        notifier.length = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + size);
        return notifier;
    }

    /** @brief Whether a service manager listens. */
    bool active() const noexcept {
        return length != 0;
    }

    /**
     * @brief Sends one state line. Does nothing when not active.
     * @return false when the datagram could not be sent (logged).
     */
    bool send(std::string_view state) const noexcept {
        if (!active()) {
            return true;
        }
        const FileDescriptor socket{::socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC, 0), log};
        if (!socket.valid()) {
            log.warn("service notify: socket failed: ", lastError());
            return false;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): the sockaddr C API.
        const auto* target{reinterpret_cast<const sockaddr*>(&address)};
        const ssize_t sent{
            ::sendto(socket.get(), state.data(), state.size(), MSG_NOSIGNAL, target, length)};
        if (sent != static_cast<ssize_t>(state.size())) {
            log.warn("service notify: ", state, " not sent: ", lastError());
            return false;
        }
        return true;
    }

private:
    explicit ServiceNotifier(const Logger& logger) noexcept : log{logger} {}

    sockaddr_un address{};
    socklen_t length{0};
    Logger log;
};

#endif // OS_SERVICE_NOTIFY_H
