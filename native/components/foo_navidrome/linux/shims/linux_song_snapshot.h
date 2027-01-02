#pragma once

// Streaming snapshot reader/writer for Linux foo_navidrome.
// Avoids slurping the entire ~200 MB song snapshot into memory or accumulating all raw JSON pages in RAM.

#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <system_error>

namespace navidrome {

class SongSnapshotWriter {
public:
    SongSnapshotWriter(const std::string& file, const std::string& key, const std::string& stamp)
        : m_file(file), m_tmp(file + ".tmp") {
        if (file.empty() || key.find('\n') != std::string::npos || stamp.find('\n') != std::string::npos) return;
        std::error_code ec;
        const auto path = offline::fsPath(file);
        if (!path.parent_path().empty()) std::filesystem::create_directories(path.parent_path(), ec);
        m_out.open(offline::fsPath(m_tmp), std::ios::binary | std::ios::trunc);
        if (!m_out) return;
        m_opened = true;
        m_out << kSongSnapshotMagic << '\n' << key << '\n' << stamp << '\n';
        m_ok = static_cast<bool>(m_out);
    }

    ~SongSnapshotWriter() {
        if (m_opened && !m_committed) {
            m_out.close();
            std::error_code ec;
            std::filesystem::remove(offline::fsPath(m_tmp), ec);
        }
    }

    SongSnapshotWriter(const SongSnapshotWriter&) = delete;
    SongSnapshotWriter& operator=(const SongSnapshotWriter&) = delete;

    void addPage(const std::string& page) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_ok) return;
        m_out << page.size() << '\n';
        if (!page.empty()) m_out.write(page.data(), static_cast<std::streamsize>(page.size()));
        m_ok = static_cast<bool>(m_out);
    }

    bool commit() {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_opened) return false;
        m_out.flush();
        const bool good = m_ok && static_cast<bool>(m_out);
        m_out.close();
        std::error_code ec;
        const auto tmp = offline::fsPath(m_tmp);
        if (!good) {
            std::filesystem::remove(tmp, ec);
            m_committed = true;
            return false;
        }
        std::filesystem::rename(tmp, offline::fsPath(m_file), ec);
        if (ec) std::filesystem::remove(tmp, ec);
        m_committed = true;
        return !ec;
    }

private:
    std::string   m_file;
    std::string   m_tmp;
    std::ofstream m_out;
    std::mutex    m_mutex;
    bool          m_opened = false;
    bool          m_ok = false;
    bool          m_committed = false;
};

template <typename OnPage>
inline bool streamSongSnapshot(const std::string& file, const std::string& expectedKey,
                               const std::string* expectedStamp, std::string& outStamp, OnPage&& onPage) {
    if (file.empty()) return false;
    std::ifstream in(offline::fsPath(file), std::ios::binary);
    if (!in) return false;
    std::string magic, key, stamp;
    if (!std::getline(in, magic) || magic != kSongSnapshotMagic) return false;
    if (!std::getline(in, key) || key != expectedKey) return false;
    if (!std::getline(in, stamp)) return false;
    if (expectedStamp && stamp != *expectedStamp) return false;

    std::string sizeLine;
    std::string page;
    while (std::getline(in, sizeLine)) {
        if (sizeLine.empty() || sizeLine.find_first_not_of("0123456789") != std::string::npos) return false;
        errno = 0;
        const unsigned long long len = std::strtoull(sizeLine.c_str(), nullptr, 10);
        if (errno == ERANGE || len > 64ull * 1024 * 1024) return false;
        const std::size_t n = static_cast<std::size_t>(len);
        page.resize(n);
        if (n > 0 && !in.read(page.data(), static_cast<std::streamsize>(n))) return false;
        if (!onPage(page)) return false;
    }
    if (!in.eof()) return false;
    outStamp = std::move(stamp);
    return true;
}

} // namespace navidrome
