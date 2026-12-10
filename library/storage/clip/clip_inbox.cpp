#include "clip_inbox.h"

#include <utility>

bool ClipInbox::put(SavedViolation violation) {
    const std::lock_guard<std::mutex> lock{guard};
    if (finished || waiting.size() >= clipInboxCapacity) {
        ++refused;
        return false;
    }
    waiting.push_back(std::move(violation));
    ready.notify_one();
    return true;
}

std::vector<SavedViolation> ClipInbox::takeFor(std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock{guard};
    ready.wait_for(lock, timeout, [this] { return !waiting.empty() || finished; });
    std::vector<SavedViolation> taken;
    taken.swap(waiting);
    return taken;
}

void ClipInbox::close() {
    const std::lock_guard<std::mutex> lock{guard};
    finished = true;
    ready.notify_all();
}

bool ClipInbox::closed() const {
    const std::lock_guard<std::mutex> lock{guard};
    return finished;
}

std::size_t ClipInbox::refusedCount() const {
    const std::lock_guard<std::mutex> lock{guard};
    return refused;
}
