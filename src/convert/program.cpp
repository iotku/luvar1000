#include "program.h"
#include "audio/output.h"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace lv::convert {

using audio::Error;

std::vector<std::string> splitCommand(const std::string& command) {
    std::vector<std::string> out;
    bool inside = false; // a part, which may be empty if quoted
    char quote = 0;
    for (size_t i = 0; i < command.size(); ++i) {
        const char c = command[i];
        if (!quote && (c == ' ' || c == '\t' || c == '\n')) { inside = false; continue; }
        if (!inside) { out.emplace_back(); inside = true; }
        if (quote ? c == quote : c == '"' || c == '\'') quote = quote ? 0 : c;
        else if (c == '\\' && quote != '\'' && i + 1 < command.size()) out.back() += command[++i];
        else out.back() += c;
    }
    if (quote) throw Error(std::string("the command lacks a closing ") + quote);
    return out;
}

namespace {

// Replaces %s, %d and %%, and tells which there were
std::string fill(const std::string& part, const std::string& wav, const std::string& out, bool& reads, bool& writes) {
    std::string to;
    for (size_t i = 0; i < part.size(); ++i) {
        const char next = part[i] == '%' && i + 1 < part.size() ? part[i + 1] : 0;
        if (next == 's') { to += wav; reads = true; }
        else if (next == 'd') { to += out; writes = true; }
        else if (next != '%') { to += part[i]; continue; }
        else to += '%';
        ++i;
    }
    return to;
}

std::vector<std::string> prepare(const std::string& command, const std::string& wav, const std::string& out, bool& reads) {
    auto parts = splitCommand(command);
    if (parts.empty() || parts[0].empty()) throw Error("no command for the encoder");
    bool writes = false;
    for (size_t i = 1; i < parts.size(); ++i) parts[i] = fill(parts[i], wav, out, reads, writes);
    if (!writes) throw Error("the command of the encoder needs %d, the name of the new file");
    if (const char* home = std::getenv("HOME"); home && parts[0].rfind("~/", 0) == 0) parts[0].replace(0, 1, home);
    return parts;
}

// The last lines of what it said. Progress is written over itself with \r
std::string lastWords(const std::string& said) {
    std::vector<std::string> lines(1);
    int escape = 0; // colours and the like: ESC [ ... letter
    for (const char c : said) {
        if (c == 27) escape = 1;
        else if (escape == 1 && c == '[') escape = 2;
        else if (escape) escape = escape == 2 && !(c >= '@' && c <= '~') ? 2 : 0;
        else if (c == '\n' || c == '\r') { if (!lines.back().empty()) lines.emplace_back(); }
        else if (c == '\b') { if (!lines.back().empty()) lines.back().pop_back(); }
        else if (static_cast<unsigned char>(c) >= ' ') lines.back() += c;
    }
    std::erase_if(lines, [](auto& l) { return l.find_first_not_of(' ') == l.npos; });
    std::string out;
    for (size_t i = lines.size() > 4 ? lines.size() - 4 : 0; i < lines.size(); ++i) out += (out.empty() ? "" : "\n") + lines[i];
    return out;
}

// How much of the file a process has read: where it is in it. Below 0 if it does not have it open
double partRead(pid_t process, const std::string& file) {
    struct stat wanted{}, open{};
    if (stat(file.c_str(), &wanted) || !wanted.st_size) return -1;
    const std::string own = "/proc/" + std::to_string(process);
    double most = -1;
    DIR* all = opendir((own + "/fd").c_str());
    if (!all) return -1;
    while (const dirent* one = readdir(all)) {
        const std::string number = one->d_name;
        if (number[0] == '.' || stat((own + "/fd/" + number).c_str(), &open) || open.st_dev != wanted.st_dev || open.st_ino != wanted.st_ino) continue;
        FILE* info = std::fopen((own + "/fdinfo/" + number).c_str(), "re");
        long long at = 0;
        if (info && std::fscanf(info, "pos: %lld", &at) == 1) most = std::max(most, std::min(1.0, double(at) / double(wanted.st_size)));
        if (info) std::fclose(info);
    }
    closedir(all);
    return most;
}

} // namespace

void checkCommand(const std::string& command) { bool reads = false; prepare(command, "", "", reads); }

void runProgram(const std::string& command, const std::string& wav, const std::string& out, const std::atomic<bool>* cancel, const std::function<void(double)>& read) {
    bool reads = false;
    auto parts = prepare(command, wav, out, reads);
    const std::string name = parts[0].substr(parts[0].rfind('/') + 1);
    int said[2];
    if (pipe2(said, O_CLOEXEC)) throw Error("cannot start " + name + ": " + std::strerror(errno));
    posix_spawn_file_actions_t files;
    posix_spawnattr_t attributes;
    posix_spawn_file_actions_init(&files);
    posix_spawnattr_init(&attributes);
    posix_spawn_file_actions_addopen(&files, 0, reads ? "/dev/null" : wav.c_str(), O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, said[1], 1);
    posix_spawn_file_actions_adddup2(&files, said[1], 2);
    sigset_t defaults, none; // it inherits what is ignored or blocked here
    sigemptyset(&none);
    sigemptyset(&defaults);
    for (const int s : {SIGPIPE, SIGINT, SIGTERM}) sigaddset(&defaults, s);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    posix_spawnattr_setsigmask(&attributes, &none);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP | POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK); // a group of its own, so that what it starts can be stopped, too
    std::vector<char*> arguments;
    for (auto& p : parts) arguments.push_back(p.data());
    arguments.push_back(nullptr);
    pid_t process = -1;
    const int failed = posix_spawnp(&process, arguments[0], &files, &attributes, arguments.data(), environ);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attributes);
    close(said[1]);
    if (failed) {
        close(said[0]);
        throw Error(failed == ENOENT ? "there is no program " + parts[0] : "cannot start " + parts[0] + ": " + std::strerror(failed));
    }
    std::string words;
    int status = 0;
    bool open = true, stopped = false;
    const auto listen = [&](int wait) { // false if there is nothing now
        pollfd p{said[0], POLLIN, 0};
        if (!open || poll(&p, 1, wait) <= 0) return false;
        char data[4096];
        const ssize_t n = ::read(said[0], data, sizeof data);
        if (n > 0) words.append(data, size_t(n));
        else if (!n || errno != EINTR) open = false;
        if (words.size() > 65536) words.erase(0, words.size() - 16384);
        return n > 0;
    };
    // Not until the pipe closes, as something that it left running may hold that
    auto looked = std::chrono::steady_clock::now();
    for (;;) {
        if (const auto now = std::chrono::steady_clock::now(); read && now - looked > std::chrono::milliseconds(200)) {
            looked = now;
            if (const double part = partRead(process, wav); part >= 0) read(part);
        }
        if (open) listen(50);
        else usleep(10000);
        const pid_t ended = waitpid(process, &status, WNOHANG);
        if (ended == process) break;
        if (ended < 0 && errno != EINTR) { status = -1; break; }
        if (!stopped && cancel && *cancel) { stopped = true; kill(-process, SIGKILL); }
    }
    for (int i = 0; i < 64 && listen(0); ++i) {}
    close(said[0]);
    if (stopped) throw Error("stopped");
    struct stat made{};
    std::string why;
    if (status == -1) why = "cannot be waited for";
    else if (WIFSIGNALED(status)) why = std::string("crashed (") + strsignal(WTERMSIG(status)) + ")";
    else if (WEXITSTATUS(status)) why = "failed with code " + std::to_string(WEXITSTATUS(status));
    else if (stat(out.c_str(), &made) || !made.st_size) why = "made no file";
    if (why.empty()) return;
    const std::string last = lastWords(words);
    throw Error(name + " " + why + (last.empty() ? "" : ": " + last));
}

} // namespace lv::convert
