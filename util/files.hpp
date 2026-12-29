#pragma once

#include <cerrno>
#include <cstdio>
#include <string>

#include <fcntl.h>
#include <unistd.h>

namespace avsync {

// Writes a file for the state directory and syncs it, so that a rename afterwards never leaves an empty or half file.
inline bool write_synced(const std::string& path, const std::string& data)
{
    const int fd = ::open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) {
        return false;
    }
    size_t done = 0;
    while (done < data.size()) {
        const ssize_t count = ::write(fd, data.data() + done, data.size() - done);
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            break;
        }
        done += static_cast<size_t>(count);
    }
    const bool ok = done == data.size() && ::fsync(fd) == 0;
    return ::close(fd) == 0 && ok;
}

// Replaces a state file in one step: a full disk or a crash leaves the old one.
inline bool replace_file(const std::string& path, const std::string& data)
{
    const std::string temp = path + ".tmp";
    if (write_synced(temp, data) && std::rename(temp.c_str(), path.c_str()) == 0) {
        return true;
    }
    std::remove(temp.c_str());
    return false;
}

} // namespace avsync
