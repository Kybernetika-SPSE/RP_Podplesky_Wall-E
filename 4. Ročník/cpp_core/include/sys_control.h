#pragma once

#include <string>
#include <vector>

struct CommandResult {
    bool launched = false;
    bool timed_out = false;
    int exit_code = -1;
    std::string output;
};

struct ShellExecResult {
    bool ok = false;
    bool timed_out = false;
    int exit_code = -1;
    std::string cwd;
    std::string output;
};

struct WifiNetwork {
    bool in_use = false;
    std::string ssid;
    int signal = 0;
    std::string security;
    std::string freq;
};

struct WifiProfile {
    std::string name;
    std::string device;
    bool active = false;
};

struct WifiStatus {
    bool nmcli_ok = false;
    std::string iface;
    std::string state;
    std::string active_ssid;
    std::string ip_addr;
    bool ap_active = false;
    std::vector<WifiProfile> profiles;
    std::string error;
};

struct BtDevice {
    std::string mac;
    std::string name;
    bool paired = false;
    bool trusted = false;
    bool connected = false;
};

struct BtStatus {
    bool bt_ok = false;
    bool powered = false;
    bool discovering = false;
    std::vector<BtDevice> devices;
    std::string error;
};

namespace sys_ctrl {

CommandResult runArgv(const std::vector<std::string>& argv,
                      int timeout_ms = 10000,
                      const std::string& cwd = {});

// Wi-Fi (NetworkManager / nmcli)
WifiStatus getWifiStatus();
std::vector<WifiNetwork> scanWifi(std::string& error_out);
CommandResult connectWifi(const std::string& ssid, const std::string& password);
CommandResult setWifiProfile(const std::string& name, bool up);
CommandResult setWifiAp(bool up, const std::string& ap_name = "walle-ap");

// Bluetooth (BlueZ / bluetoothctl)
BtStatus getBtStatus();
BtStatus scanBt(int duration_s = 6);
CommandResult btAction(const std::string& action, const std::string& mac);

// Webový terminál (neinteraktivní bash příkaz s přenosem cwd a timeoutem)
ShellExecResult execShellCommand(const std::string& cmd,
                                 const std::string& cwd,
                                 int timeout_ms = 15000);

}  // namespace sys_ctrl
