// SPDX-License-Identifier: GPL-3.0-only
#include "vrca/publication.hpp"
#include "vrca/binary.hpp"
#include <cerrno>
#include <system_error>
#if defined(__APPLE__)
#include <stdio.h>
#elif defined(__linux__)
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/syscall.h>
#include <unistd.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace vrca {
StagedDirectory::StagedDirectory(const std::filesystem::path& destination)
    : destination_(std::filesystem::absolute(destination).lexically_normal()),
      staging_(destination_.parent_path() / (destination_.filename().string() + ".staging")) {
    if (destination_.filename().empty() ||
        std::filesystem::symlink_status(destination_).type() !=
            std::filesystem::file_type::not_found ||
        std::filesystem::symlink_status(staging_).type() != std::filesystem::file_type::not_found) {
        throw Error("destination or staging path already exists or has no filename");
    }
    std::filesystem::create_directories(staging_.parent_path());
    if (!std::filesystem::create_directory(staging_)) {
        throw Error("cannot exclusively create staging directory");
    }
}
StagedDirectory::~StagedDirectory() {
    if (!published_) {
        std::error_code error;
        std::filesystem::remove_all(staging_, error);
    }
}
const std::filesystem::path& StagedDirectory::path() const {
    return staging_;
}
void StagedDirectory::publish() {
    if (published_) {
        throw Error("output directory was already published");
    }
    publish_directory(staging_, destination_);
    published_ = true;
}
void publish_directory(const std::filesystem::path& staging,
                       const std::filesystem::path& destination) {
    if (staging.parent_path() != destination.parent_path()) {
        throw Error("staging directory must be beside destination");
    }
#if defined(__APPLE__)
    if (renamex_np(staging.c_str(), destination.c_str(), RENAME_EXCL) == 0) {
        return;
    }
    const auto error = std::error_code(errno, std::generic_category());
#elif defined(__linux__)
    if (syscall(SYS_renameat2, AT_FDCWD, staging.c_str(), AT_FDCWD, destination.c_str(),
                RENAME_NOREPLACE) == 0) {
        return;
    }
    const auto error = std::error_code(errno, std::generic_category());
#elif defined(_WIN32)
    if (MoveFileExW(staging.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH)) {
        return;
    }
    const auto error = std::error_code(static_cast<int>(GetLastError()), std::system_category());
#else
    const auto error = std::make_error_code(std::errc::function_not_supported);
#endif
    throw Error("cannot publish project without replacement: " + error.message());
}
} // namespace vrca
