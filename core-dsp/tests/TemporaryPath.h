#pragma once

#include <cstdlib>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <system_error>

namespace dsp::test {

// One private directory per test object. `mkdtemp` is process- and thread-safe, unlike
// a per-process counter which collides when ctest runs several test binaries in
// parallel or repeats a test in the same process.
class UniqueTempDirectory {
  public:
    explicit UniqueTempDirectory(const std::string &prefix) {
        std::string pattern =
            (std::filesystem::temp_directory_path() / (prefix + "_XXXXXX")).string();
        if (::mkdtemp(pattern.data()) == nullptr) {
            throw std::runtime_error("Could not create a unique temporary directory");
        }
        directory_ = pattern;
    }

    ~UniqueTempDirectory() {
        std::error_code error;
        std::filesystem::remove_all(directory_, error);
    }

    UniqueTempDirectory(const UniqueTempDirectory &) = delete;
    UniqueTempDirectory &operator=(const UniqueTempDirectory &) = delete;

    [[nodiscard]] const std::filesystem::path &path() const noexcept { return directory_; }

  private:
    std::filesystem::path directory_;
};

} // namespace dsp::test
