// Copyright (C) 2024-2026 Vladislav Nepogodin
//
// This file is part of CachyOS GUCC.
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License along
// with this program; if not, write to the Free Software Foundation, Inc.,
// 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.

#include "pi/file_utils.hpp"

#include <cerrno>   // for errno
#include <cstring>  // for strerror

#include <fcntl.h>     // for open, O_*
#include <sys/stat.h>  // for fstat
#include <unistd.h>    // for close, read

#include <algorithm>     // for min
#include <filesystem>    // for create_directories, copy_file
#include <fstream>       // for ifstream, ofstream
#include <limits>        // for numeric_limits
#include <string>        // for getline
#include <system_error>  // for error_code
#include <utility>       // for move

#include <fmt/compile.h>
#include <fmt/format.h>
#include <spdlog/spdlog.h>

namespace fs = std::filesystem;

namespace {

class InputFile final {
 public:
    explicit InputFile(std::string_view path, int flags = 0) noexcept
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): POSIX open with read-only flags.
      : fd{::open(std::string{path}.c_str(), O_RDONLY | O_CLOEXEC | O_NOCTTY | flags)} { }
    ~InputFile() {
        if (fd >= 0) {
            ::close(fd);
        }
    }

    InputFile(const InputFile&)                    = delete;
    auto operator=(const InputFile&) -> InputFile& = delete;
    InputFile(InputFile&&)                         = delete;
    auto operator=(InputFile&&) -> InputFile&      = delete;

    const int fd;
};

constexpr auto kUnlimited   = std::numeric_limits<std::size_t>::max();
constexpr auto kBuffMaxRead = 8192;

enum class ReadMode : std::uint8_t {
    Whole,
    Prefix,
};

// TODO(vnepogodin): that should be also part of gucc and shared system lib
auto read_up_to(int fd, std::string_view path, std::size_t size_hint, std::size_t limit) noexcept -> pi::Result<std::string> {
    std::string bytes;
    auto target = std::min(size_hint, limit);
    if (target < limit) {
        // zero size hint can still use the inline
        target = std::min(limit, std::max(target + 1, bytes.capacity()));
    }
    while (bytes.size() < limit) {
        const auto offset = bytes.size();
        if (offset == target) {
            target += std::min<std::size_t>(kBuffMaxRead, limit - offset);
        }

        // fastpath
        int error{};
        bytes.resize_and_overwrite(target, [&](char* out, std::size_t) noexcept {
            const auto got = ::read(fd, out + offset, target - offset);
            if (got < 0) {
                error = errno;
                return offset;
            }
            return offset + static_cast<std::size_t>(got);
        });
        if (error == EINTR) {
            continue;
        }
        if (error != 0) {
            return pi::make_error(pi::ErrorCode::FileIo, FMT_COMPILE("failed to read {}: {}"), path, std::strerror(error));
        }
        if (bytes.size() == offset) {
            break;
        }
    }
    return bytes;
}

auto read_stream(int fd, std::string_view path, std::size_t size_hint, std::size_t limit, ReadMode mode) noexcept -> pi::Result<std::string> {
    if (mode == ReadMode::Prefix || limit == kUnlimited) {
        return read_up_to(fd, path, size_hint, limit);
    }
    if (size_hint <= limit) {
        // procfs reports zero and ordinary files can grow..
        auto bytes = read_up_to(fd, path, size_hint, limit + 1);
        if (!bytes || bytes->size() <= limit) {
            return bytes;
        }
    }
    return pi::make_error(pi::ErrorCode::InvalidArgument, FMT_COMPILE("{} is larger than {} bytes"), path, limit);
}

auto read_regular(std::string_view path, std::size_t limit, pi::file_utils::Links links, ReadMode mode) noexcept -> pi::Result<std::string> {
    // O_NONBLOCK lets us reject a FIFO without waiting for a writer.
    const int flags = O_NONBLOCK | (links == pi::file_utils::Links::Refuse ? O_NOFOLLOW : 0);
    const InputFile file{path, flags};
    if (file.fd < 0) {
        return pi::make_error(pi::ErrorCode::FileIo, FMT_COMPILE("failed to open {}: {}"), path, std::strerror(errno));
    }
    struct stat st{};
    if (::fstat(file.fd, &st) != 0) {
        return pi::make_error(pi::ErrorCode::FileIo, FMT_COMPILE("failed to stat {}: {}"), path, std::strerror(errno));
    }
    if (!S_ISREG(st.st_mode)) {
        return pi::make_error(pi::ErrorCode::InvalidArgument, FMT_COMPILE("{} is not a regular file"), path);
    }
    return read_stream(file.fd, path, static_cast<std::size_t>(st.st_size), limit, mode);
}

}  // namespace

namespace pi::file_utils {

auto read_whole_file(std::string_view filepath) noexcept -> std::string {
    const InputFile file{filepath};
    if (file.fd < 0) {
        spdlog::error("[READWHOLEFILE] '{}' read failed: {}", filepath, std::strerror(errno));
        return {};
    }
    struct stat st{};
    const auto size = ::fstat(file.fd, &st) == 0 && st.st_size > 0 ? static_cast<std::size_t>(st.st_size) : 0;
    auto bytes      = read_stream(file.fd, filepath, size, kUnlimited, ReadMode::Whole);
    if (!bytes) {
        spdlog::error("[READWHOLEFILE] {}", bytes.error().context);
        return {};
    }
    return *std::move(bytes);
}

auto read_first_line(std::string_view filepath) noexcept -> std::string {
    std::string line{};
    if (std::ifstream file{std::string{filepath}}; file) {
        std::getline(file, line);
    }
    return line;
}

auto write_to_file(std::string_view data, std::string_view filepath) noexcept -> bool {
    std::ofstream file{fs::path{filepath}};
    if (!file.is_open()) {
        spdlog::error("[WRITE_TO_FILE] '{}' open failed: {}", filepath, std::strerror(errno));
        return false;
    }
    file << data;
    return true;
}

auto create_file_for_overwrite(std::string_view filepath, std::string_view data) noexcept -> bool {
    std::ofstream file{fs::path{filepath}, std::ios::out | std::ios::trunc};
    if (!file.is_open()) {
        return false;
    }
    file << data;
    return true;
}

auto write_file(std::string_view filepath, std::string_view data) noexcept -> Result<void> {
    if (!create_file_for_overwrite(filepath, data)) {
        return make_error(ErrorCode::FileIo, FMT_COMPILE("failed to write {}: {}"), filepath, std::strerror(errno));
    }
    return {};
}

auto create_directories(std::string_view path) noexcept -> Result<void> {
    std::error_code err{};
    fs::create_directories(path, err);
    if (err) {
        return make_error(ErrorCode::FileIo, FMT_COMPILE("failed to create {}: {}"), path, err.message());
    }
    return {};
}

auto copy_file(std::string_view from, std::string_view to) noexcept -> Result<void> {
    std::error_code err{};
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, err);
    if (err) {
        return make_error(ErrorCode::FileIo, FMT_COMPILE("failed to copy {} to {}: {}"), from, to, err.message());
    }
    return {};
}

auto read_whole_file(std::string_view filepath, std::size_t max_size, Links links) noexcept -> Result<std::string> {
    return read_regular(filepath, max_size, links, ReadMode::Whole);
}

auto read_head(std::string_view filepath, std::size_t size, Links links) noexcept -> Result<std::string> {
    return read_regular(filepath, size, links, ReadMode::Prefix);
}

}  // namespace pi::file_utils
