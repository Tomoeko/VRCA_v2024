// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include <filesystem>
namespace vrca {
// Atomically renames a sibling staging directory. An existing destination,
// including an empty directory or dangling symlink, is never replaced.
void publish_directory(const std::filesystem::path& staging,
                       const std::filesystem::path& destination);
class StagedDirectory {
  public:
    explicit StagedDirectory(const std::filesystem::path& destination);
    ~StagedDirectory();
    StagedDirectory(const StagedDirectory&) = delete;
    StagedDirectory& operator=(const StagedDirectory&) = delete;
    [[nodiscard]] const std::filesystem::path& path() const;
    void publish();

  private:
    std::filesystem::path destination_;
    std::filesystem::path staging_;
    bool published_ = false;
};
} // namespace vrca
