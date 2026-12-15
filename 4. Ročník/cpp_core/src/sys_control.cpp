#include "sys_control.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <sstream>

#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

namespace {

constexpr std::size_t MAX_CMD_OUTPUT_BYTES = 32768;

std::string trim(const std::string& s) {
    std::size_t b = 0;
    while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    std::size_t e = s.size();
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    return s.substr(b, e - b);
}

// Rozdělí řádek z `nmcli -t` podle neescapované dvojtečky ':' (nmcli escapuje ':' jako '\:')
std::vector<std::string> splitNmcliTerse(const std::string& line) {
    std::vector<std::string> fields;
    std::string cur;
    for (std::size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\\' && i + 1 < line.size() && (line[i + 1] == ':' || line[i + 1] == '\\')) {
            cur.push_back(line[i + 1]);
            ++i;
        } else if (line[i] == ':') {
            fields.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(line[i]);
        }
    }
    fields.push_back(cur);
    return fields;
}

bool isValidMac(const std::string& mac) {
    if (mac.size() != 17) return false;
    for (std::size_t i = 0; i < 17; ++i) {
        if (i % 3 == 2) {
            if (mac[i] != ':') return false;
        } else {
            if (!std::isxdigit(static_cast<unsigned char>(mac[i]))) return false;
        }
    }
    return true;
}

// Odstraní případné ANSI escape sekvence z výstupu bluetoothctl
std::string stripAnsi(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\x1b' && i + 1 < in.size() && in[i + 1] == '[') {
            i += 2;
            while (i < in.size() && !(in[i] >= '@' && in[i] <= '~')) ++i;
            continue;
        }
        if (in[i] == '\r') continue;
        out.push_back(in[i]);
    }
    return out;
}

std::string defaultCwd() {
    std::error_code ec;
    const auto cur = fs::current_path(ec);
    if (!ec) return cur.string();
    const char* home = std::getenv("HOME");
    return (home && home[0] != '\0') ? std::string(home) : std::string("/");
}

}  // namespace

namespace sys_ctrl {

CommandResult runArgv(const std::vector<std::string>& argv,
                      int timeout_ms,
                      const std::string& cwd) {
    CommandResult res;
    if (argv.empty()) return res;

    int pipefd[2]{-1, -1};
    if (::pipe(pipefd) < 0) {
        res.output = std::string("pipe() selhal: ") + std::strerror(errno);
        return res;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(pipefd[0]);
        ::close(pipefd[1]);
        res.output = std::string("fork() selhal: ") + std::strerror(errno);
        return res;
    }

    if (pid == 0) {
        // Potomek: nová process group kvůli čistému zabití při timeoutu
        (void)::setsid();
        ::close(pipefd[0]);
        (void)::dup2(pipefd[1], STDOUT_FILENO);
        (void)::dup2(pipefd[1], STDERR_FILENO);
        ::close(pipefd[1]);

        const int devnull = ::open("/dev/null", O_RDONLY);
        if (devnull >= 0) {
            (void)::dup2(devnull, STDIN_FILENO);
            ::close(devnull);
        }

        if (!cwd.empty()) {
            (void)::chdir(cwd.c_str());
        }

        std::vector<char*> c_argv;
        c_argv.reserve(argv.size() + 1);
        for (const auto& s : argv) {
            c_argv.push_back(const_cast<char*>(s.c_str()));
        }
        c_argv.push_back(nullptr);

        ::execvp(c_argv[0], c_argv.data());
        const char* err = std::strerror(errno);
        (void)::write(STDERR_FILENO, "execvp selhal: ", 15);
        (void)::write(STDERR_FILENO, err, std::strlen(err));
        (void)::write(STDERR_FILENO, "\n", 1);
        ::_exit(127);
    }

    ::close(pipefd[1]);
    res.launched = true;

    const int flags = ::fcntl(pipefd[0], F_GETFL, 0);
    if (flags >= 0) ::fcntl(pipefd[0], F_SETFL, flags | O_NONBLOCK);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    char buf[1024];
    bool truncated = false;

    while (true) {
        const auto now = std::chrono::steady_clock::now();
        const int remain_ms = static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        if (remain_ms <= 0) {
            res.timed_out = true;
            ::kill(-pid, SIGKILL);
            break;
        }

        struct pollfd pfd {};
        pfd.fd = pipefd[0];
        pfd.events = POLLIN;
        const int pr = ::poll(&pfd, 1, std::min(remain_ms, 100));
        if (pr > 0) {
            const ssize_t n = ::read(pipefd[0], buf, sizeof(buf));
            if (n > 0) {
                if (res.output.size() < MAX_CMD_OUTPUT_BYTES) {
                    const std::size_t take = std::min(
                        static_cast<std::size_t>(n), MAX_CMD_OUTPUT_BYTES - res.output.size());
                    res.output.append(buf, take);
                    if (take < static_cast<std::size_t>(n)) truncated = true;
                } else {
                    truncated = true;
                }
            } else if (n == 0) {
                break;  // EOF
            } else if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR) {
                break;
            }
        } else if (pr < 0 && errno != EINTR) {
            break;
        }
    }

    ::close(pipefd[0]);

    int wstatus = 0;
    while (::waitpid(pid, &wstatus, 0) < 0 && errno == EINTR) {}
    if (res.timed_out) {
        res.exit_code = 124;
        res.output += "\n[TIMEOUT — příkaz byl po limitu ukončen]\n";
    } else if (WIFEXITED(wstatus)) {
        res.exit_code = WEXITSTATUS(wstatus);
    } else if (WIFSIGNALED(wstatus)) {
        res.exit_code = 128 + WTERMSIG(wstatus);
    }
    if (truncated) {
        res.output += "\n[Výstup zkrácen na 32 KiB]\n";
    }
    return res;
}

WifiStatus getWifiStatus() {
    WifiStatus st;
    const auto dev = runArgv({"nmcli", "-t", "-f", "DEVICE,TYPE,STATE,CONNECTION", "device", "status"}, 4000);
    if (!dev.launched || dev.exit_code != 0) {
        st.error = dev.output.empty() ? "nmcli není dostupné" : trim(dev.output);
        return st;
    }
    st.nmcli_ok = true;

    std::istringstream iss(dev.output);
    std::string line;
    while (std::getline(iss, line)) {
        const auto f = splitNmcliTerse(line);
        if (f.size() >= 4 && f[1] == "wifi") {
            st.iface = f[0];
            st.state = f[2];
            st.active_ssid = (f[3] == "--") ? "" : f[3];
            st.ap_active = (st.active_ssid == "walle-ap");
            break;
        }
    }

    if (!st.iface.empty()) {
        const auto ipr = runArgv({"ip", "-4", "-o", "addr", "show", "dev", st.iface}, 2000);
        if (ipr.exit_code == 0) {
            std::istringstream iiss(ipr.output);
            std::string tok;
            while (iiss >> tok) {
                if (tok == "inet" && (iiss >> tok)) {
                    st.ip_addr = tok;
                    break;
                }
            }
        }
    }

    const auto cons = runArgv({"nmcli", "-t", "-f", "NAME,TYPE,DEVICE", "connection", "show"}, 4000);
    if (cons.exit_code == 0) {
        std::istringstream ciss(cons.output);
        while (std::getline(ciss, line)) {
            const auto f = splitNmcliTerse(line);
            if (f.size() >= 3 && (f[1] == "802-11-wireless" || f[1] == "wifi")) {
                WifiProfile p;
                p.name = f[0];
                p.device = (f[2] == "--") ? "" : f[2];
                p.active = !p.device.empty();
                st.profiles.push_back(std::move(p));
            }
        }
    }
    return st;
}

std::vector<WifiNetwork> scanWifi(std::string& error_out) {
    std::vector<WifiNetwork> out;
    const auto r = runArgv(
        {"nmcli", "-t", "-f", "IN-USE,SSID,SIGNAL,SECURITY,FREQ", "device", "wifi", "list", "--rescan", "yes"},
        12000);
    if (!r.launched || r.exit_code != 0) {
        error_out = r.output.empty() ? "Skenování Wi-Fi selhalo" : trim(r.output);
        return out;
    }

    std::map<std::string, WifiNetwork> best_by_ssid;
    std::istringstream iss(r.output);
    std::string line;
    while (std::getline(iss, line)) {
        const auto f = splitNmcliTerse(line);
        if (f.size() < 5) continue;
        const std::string ssid = trim(f[1]);
        if (ssid.empty()) continue;

        WifiNetwork n;
        n.in_use = (f[0] == "*");
        n.ssid = ssid;
        n.signal = std::atoi(f[2].c_str());
        n.security = f[3].empty() ? "OPEN" : f[3];
        n.freq = f[4];

        auto it = best_by_ssid.find(ssid);
        if (it == best_by_ssid.end() || n.in_use || n.signal > it->second.signal) {
            best_by_ssid[ssid] = std::move(n);
        }
    }

    for (auto& kv : best_by_ssid) {
        out.push_back(std::move(kv.second));
    }
    std::sort(out.begin(), out.end(), [](const WifiNetwork& a, const WifiNetwork& b) {
        if (a.in_use != b.in_use) return a.in_use > b.in_use;
        return a.signal > b.signal;
    });
    return out;
}

CommandResult connectWifi(const std::string& ssid, const std::string& password) {
    if (ssid.empty()) {
        CommandResult r;
        r.output = "Prázdné SSID.";
        return r;
    }
    std::vector<std::string> argv = {"nmcli", "device", "wifi", "connect", ssid};
    if (!password.empty()) {
        argv.push_back("password");
        argv.push_back(password);
    }
    return runArgv(argv, 15000);
}

CommandResult setWifiProfile(const std::string& name, bool up) {
    if (name.empty()) {
        CommandResult r;
        r.output = "Prázdný název profilu.";
        return r;
    }
    return runArgv({"nmcli", "connection", up ? "up" : "down", name}, 12000);
}

CommandResult setWifiAp(bool up, const std::string& ap_name) {
    return setWifiProfile(ap_name, up);
}

BtStatus getBtStatus() {
    BtStatus st;
    const auto show = runArgv({"bluetoothctl", "show"}, 4000);
    if (!show.launched || show.exit_code != 0) {
        st.error = show.output.empty() ? "bluetoothctl není dostupné" : trim(stripAnsi(show.output));
        return st;
    }
    st.bt_ok = true;
    const std::string show_clean = stripAnsi(show.output);
    st.powered = (show_clean.find("Powered: yes") != std::string::npos);
    st.discovering = (show_clean.find("Discovering: yes") != std::string::npos);

    const auto devs = runArgv({"bluetoothctl", "devices"}, 4000);
    if (devs.exit_code != 0) return st;

    const std::string devs_clean = stripAnsi(devs.output);
    std::istringstream iss(devs_clean);
    std::string line;
    while (std::getline(iss, line)) {
        const auto pos = line.find("Device ");
        if (pos == std::string::npos) continue;
        const std::string rest = trim(line.substr(pos + 7));
        if (rest.size() < 17) continue;
        const std::string mac = rest.substr(0, 17);
        if (!isValidMac(mac)) continue;

        BtDevice d;
        d.mac = mac;
        d.name = (rest.size() > 18) ? trim(rest.substr(18)) : mac;

        const auto info = runArgv({"bluetoothctl", "info", mac}, 2500);
        if (info.exit_code == 0) {
            const std::string ic = stripAnsi(info.output);
            d.paired = (ic.find("Paired: yes") != std::string::npos);
            d.trusted = (ic.find("Trusted: yes") != std::string::npos);
            d.connected = (ic.find("Connected: yes") != std::string::npos);
        }
        st.devices.push_back(std::move(d));
    }

    // Seřaď: připojená nahoře, pak DualSense/spárovaná
    std::sort(st.devices.begin(), st.devices.end(), [](const BtDevice& a, const BtDevice& b) {
        if (a.connected != b.connected) return a.connected > b.connected;
        if (a.paired != b.paired) return a.paired > b.paired;
        return a.name < b.name;
    });
    return st;
}

BtStatus scanBt(int duration_s) {
    const int sec = std::clamp(duration_s, 3, 12);
    (void)runArgv({"bluetoothctl", "--timeout", std::to_string(sec), "scan", "on"}, (sec + 4) * 1000);
    return getBtStatus();
}

CommandResult btAction(const std::string& action, const std::string& mac) {
    if (action == "power_on") return runArgv({"bluetoothctl", "power", "on"}, 5000);
    if (action == "power_off") return runArgv({"bluetoothctl", "power", "off"}, 5000);

    if (!isValidMac(mac)) {
        CommandResult r;
        r.output = "Neplatná Bluetooth MAC adresa.";
        return r;
    }

    if (action == "connect") return runArgv({"bluetoothctl", "connect", mac}, 12000);
    if (action == "disconnect") return runArgv({"bluetoothctl", "disconnect", mac}, 8000);
    if (action == "remove") return runArgv({"bluetoothctl", "remove", mac}, 8000);
    if (action == "pair") {
        // Kompletní spárování (ideální pro DualSense): pair -> trust -> connect
        CommandResult out;
        out.launched = true;
        const auto r1 = runArgv({"bluetoothctl", "pair", mac}, 12000);
        out.output += "[pair] " + trim(stripAnsi(r1.output)) + "\n";
        const auto r2 = runArgv({"bluetoothctl", "trust", mac}, 5000);
        out.output += "[trust] " + trim(stripAnsi(r2.output)) + "\n";
        const auto r3 = runArgv({"bluetoothctl", "connect", mac}, 12000);
        out.output += "[connect] " + trim(stripAnsi(r3.output)) + "\n";
        out.exit_code = r3.exit_code;
        return out;
    }

    CommandResult r;
    r.output = "Neznámá Bluetooth akce.";
    return r;
}

ShellExecResult execShellCommand(const std::string& cmd,
                                 const std::string& cwd,
                                 int timeout_ms) {
    ShellExecResult res;
    std::string work_dir = cwd.empty() ? defaultCwd() : cwd;
    std::error_code ec;
    if (!fs::is_directory(work_dir, ec)) {
        work_dir = defaultCwd();
    }
    res.cwd = work_dir;

    if (trim(cmd).empty()) {
        res.ok = true;
        res.exit_code = 0;
        return res;
    }

    // Spusť příkaz v bash a na konci si předej nové PWD přes unikátní marker (zachová původní exit code)
    static constexpr const char* kMarker = "__WALLE_PWD_MARKER__:";
    const std::string wrapped =
        "eval \"$1\"; __walle_rc=$?; printf '\\n" + std::string(kMarker) + "%s\\n' \"$PWD\"; exit $__walle_rc";

    const auto r = runArgv({"/bin/bash", "-c", wrapped, "walle_term", cmd}, timeout_ms, work_dir);
    res.ok = r.launched;
    res.timed_out = r.timed_out;
    res.exit_code = r.exit_code;
    res.output = stripAnsi(r.output);

    const auto mpos = res.output.rfind(kMarker);
    if (mpos != std::string::npos) {
        const std::size_t val_start = mpos + std::strlen(kMarker);
        const std::size_t nl = res.output.find('\n', val_start);
        const std::string new_pwd = trim(res.output.substr(
            val_start, (nl == std::string::npos) ? std::string::npos : (nl - val_start)));
        if (!new_pwd.empty() && fs::is_directory(new_pwd, ec)) {
            res.cwd = new_pwd;
        }
        // Odstraň marker řádek z viditelného výstupu
        std::size_t cut_start = mpos;
        if (cut_start > 0 && res.output[cut_start - 1] == '\n') --cut_start;
        res.output.erase(cut_start);
    }

    return res;
}

}  // namespace sys_ctrl
