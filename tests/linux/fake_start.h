// A running game as `flatline` and the layer leave it in Data/Frames. For the tests of the store and the window.
#pragma once

#include "../check.h"
#include "linux/frame_log.h"

#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

// A start of `game` with a log of `frames` frames of 10 ms up to now. Returns the lock its `flatline` holds.
inline int FakeStart(const std::string& data, const std::string& game, size_t frames) {
    const std::string start = data + "/Frames/abc";
    std::filesystem::create_directories(start);
    const int lock = open((start + "/game").c_str(), O_CREAT | O_WRONLY, 0600);
    CHECK(write(lock, game.data(), game.size()) > 0);
    CHECK_EQ(flock(lock, LOCK_EX), 0);
    std::vector<char> bytes(offsetof(flatline::linux_app::FrameLog, releasedNs) + frames * sizeof(int64_t));
    auto* log = new (bytes.data()) flatline::linux_app::FrameLog{};
    log->magic = flatline::linux_app::kFrameLogMagic;
    log->count = frames;
    log->capFps = 100;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const int64_t end = static_cast<int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
    for (size_t i = 0; i < frames; ++i) {
        const int64_t time = end - static_cast<int64_t>(frames - i) * 10'000'000;
        std::memcpy(bytes.data() + offsetof(flatline::linux_app::FrameLog, releasedNs) + i * sizeof time, &time, sizeof time);
    }
    std::ofstream(start + "/frames-1", std::ios::binary).write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    std::filesystem::resize_file(start + "/frames-1", flatline::linux_app::kFrameLogBytes);
    return lock;
}
