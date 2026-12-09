#include "demo_video_writer.h"

#include <cstdio>
#include <filesystem>
#include <system_error>
#include <utility>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "volume.h"

namespace {
namespace fs = std::filesystem;

constexpr std::string_view partSuffix{".part"};
constexpr double bytesPerGb{1e9};

// Flushes a directory entry (a created or renamed name) to disk.
void syncDirectory(const std::string& path, const Logger& log) noexcept {
    const FileDescriptor directory{::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC), log};
    if (directory.valid() && ::fsync(directory.get()) != 0) {
        log.warn("fsync ", path, ": ", lastError());
    }
}
} // namespace

DemoVideoWriter::DemoVideoWriter(const DemoVideoConfig& config, Logger logger)
    : root{config.root}, name{config.fileName}, minFreeBytes{config.minFreeBytes},
      fileMode{config.fileMode},
      freeSpace{config.freeSpace != nullptr ? config.freeSpace : &volumeFreeBytes},
      output{config.output}, log{logger} {}

std::optional<DemoVideoWriter> DemoVideoWriter::create(const DemoVideoConfig& config,
                                                       const Logger& log) {
    if (config.fileName.empty()) {
        log.error("demo video: file name is empty");
        return std::nullopt;
    }
    const std::string root{config.root};
    std::error_code created;
    fs::create_directories(root, created);
    if (created) {
        log.error("demo video folder ", root, ": ", created.message());
        return std::nullopt;
    }
    struct stat info{};
    if (::stat(root.c_str(), &info) != 0) {
        log.error("demo video folder ", root, ": ", lastError());
        return std::nullopt;
    }
    if (!S_ISDIR(info.st_mode)) {
        log.error("demo video folder ", root, " is not a directory");
        return std::nullopt;
    }
    if (::access(root.c_str(), W_OK | X_OK) != 0) {
        log.error("demo video folder ", root, " is not writable: ", lastError());
        return std::nullopt;
    }
    if (config.output.open == nullptr) {
        log.error("demo video: no writer for the format ", config.output.suffix);
        return std::nullopt;
    }
    DemoVideoWriter writer{config, log};
    if (!writer.hasRoom()) {
        const std::optional<std::uint64_t> free{writer.freeSpace(root)};
        log.error(
            "the volume of ", root, " has ", static_cast<double>(free.value_or(0)) / bytesPerGb,
            " GB free, below the floor of ", static_cast<double>(config.minFreeBytes) / bytesPerGb,
            " GB (--demo-min-free-gb, source.demo.min_free_gb): no demo video can be written");
        return std::nullopt;
    }
    log.info("demo video folder ", root);
    return std::optional<DemoVideoWriter>{std::move(writer)};
}

// Whether the volume keeps at least the floor. Unknown free space counts as room.
bool DemoVideoWriter::hasRoom() const {
    if (minFreeBytes == 0) {
        return true;
    }
    const std::optional<std::uint64_t> free{freeSpace(root)};
    return !free || *free >= minFreeBytes;
}

// Opens `<root>/<name><suffix>.part`, which replaces the leftover of an earlier run.
bool DemoVideoWriter::open() {
    std::string candidate{root};
    candidate += '/';
    candidate += name;
    candidate += output.suffix;
    candidate += partSuffix;
    file = FileDescriptor{
        ::open(candidate.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, fileMode), log};
    if (!file.valid()) {
        log.error("open ", candidate, ": ", lastError());
        return false;
    }
    if (::fchmod(file.get(), fileMode) != 0) {
        log.warn("fchmod ", candidate, ": ", lastError());
    }
    video = output.open(file.get(), log);
    if (!video) {
        const std::error_code ignored{file.close()};
        (void)ignored;
        (void)::unlink(candidate.c_str());
        return false;
    }
    filePath = candidate;
    syncDirectory(root, log);
    log.info("demo video ", filePath);
    return true;
}

// Pushes what was written to the disk. false when the disk refuses.
bool DemoVideoWriter::flush() {
    if (!video->flush()) {
        log.error("writing ", filePath);
        return false;
    }
    if (::fsync(file.get()) != 0) {
        log.error("fsync ", filePath, ": ", lastError());
        return false;
    }
    return true;
}

// Flushes and closes the file, which is kept in any case. false when the end of the file, its
// fsync or its close failed: the file may then be cut short.
bool DemoVideoWriter::close() {
    if (!file.valid()) {
        return true;
    }
    bool complete{true};
    if (!video->finish()) {
        log.error("finishing ", filePath);
        complete = false;
    }
    if (::fsync(file.get()) != 0) {
        log.error("fsync ", filePath, ": ", lastError());
        complete = false;
    }
    video.reset();
    const std::error_code closing{file.close()};
    if (closing) {
        log.error("closing ", filePath, ": ", closing.message());
        complete = false;
    }
    syncDirectory(fs::path{filePath}.parent_path().string(), log);
    return complete;
}

// Closes the file with what it has and stops for the rest of the run. Logs the reason once.
void DemoVideoWriter::stop(const std::string& why) {
    if (isStopped) {
        return;
    }
    (void)close();
    isStopped = true;
    reason = why;
    log.error("demo video stopped: ", why, " (", written, " bytes kept in ",
              filePath.empty() ? "no file" : filePath, "); the rest goes on");
}

bool DemoVideoWriter::consume(const QueuedPacket& packet) {
    if (isStopped) {
        return true;
    }
    bool flushAfter{false};
    if (!file.valid()) {
        if (!packet.keyFrame) {
            ++skipped;
            return true;
        }
        if (!hasRoom()) {
            stop("the free space of the volume is below the floor");
            return true;
        }
        if (!open()) {
            stop("the file could not be opened");
            return false;
        }
    } else if (packet.keyFrame) {
        if (packet.afterGap) {
            ++gaps;
        }
        if (!hasRoom()) {
            stop("the free space of the volume fell below the floor");
            return true;
        }
        flushAfter = true;
    }
    if (!video->write(packet.bytes.data(), packet.bytes.size(), packet.keyFrame, packet.seconds)) {
        stop("the disk refused a write");
        return false;
    }
    written += packet.bytes.size();
    // The frames before this key frame go to the disk now: the key frame closes the group of the
    // frames that an MP4 keeps, and the raw stream has it with them.
    if (flushAfter && !flush()) {
        stop("the disk refused to flush the file");
        return false;
    }
    return true;
}

// A file whose end did not reach the disk is not complete: the writer stops, so that publish()
// leaves the `.part`.
void DemoVideoWriter::finish() {
    if (!close()) {
        stop("the end of the file did not reach the disk");
    }
}

bool DemoVideoWriter::publish() {
    if (isStopped || published || filePath.empty() || file.valid()) {
        return false;
    }
    const std::string final{filePath.substr(0, filePath.size() - partSuffix.size())};
    if (::rename(filePath.c_str(), final.c_str()) != 0) {
        log.error("rename ", filePath, " to ", final, ": ", lastError());
        return false;
    }
    syncDirectory(root, log);
    filePath = final;
    published = true;
    log.info("demo video ", filePath, " is complete");
    return true;
}
