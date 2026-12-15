#include "app.h"

#include <fstream>
#include <sstream>
#include <unordered_map>

namespace {

std::wstring ConfigPath() { return DataDir() + L"\\config.json"; }

std::string Narrow(const std::wstring& s) {
    if (s.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring Widen(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring out(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), out.data(), n);
    return out;
}

std::string ReadAll(const std::wstring& path) {
    FILE* file = _wfopen(path.c_str(), L"rb");
    if (!file) return {};
    std::string data;
    char buf[4096];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), file)) > 0) data.append(buf, n);
    fclose(file);
    return data;
}

const char* FindKey(const std::string& json, const char* key) {
    std::string pat = std::string("\"") + key + "\"";
    auto at = json.find(pat);
    if (at == std::string::npos) return nullptr;
    at = json.find(':', at + pat.size());
    if (at == std::string::npos) return nullptr;
    return json.c_str() + at + 1;
}

bool ReadBool(const std::string& json, const char* key, bool def) {
    const char* p = FindKey(json, key);
    if (!p) return def;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (strncmp(p, "true", 4) == 0) return true;
    if (strncmp(p, "false", 5) == 0) return false;
    return def;
}

int ReadInt(const std::string& json, const char* key, int def) {
    const char* p = FindKey(json, key);
    if (!p) return def;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    return atoi(p);
}

std::wstring ReadStr(const std::string& json, const char* key, const wchar_t* def) {
    const char* p = FindKey(json, key);
    if (!p) return def;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (*p != '"') return def;
    p++;
    std::string raw;
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) p++;
        raw.push_back(*p++);
    }
    return Widen(raw);
}

std::string ReadRaw(const std::string& json, const char* key, const char* def) {
    const char* p = FindKey(json, key);
    if (!p) return def;
    while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
    if (*p != '[' && *p != '{') return def;
    const char* start = p;
    int depth = 0;
    bool quoted = false;
    for (; *p; p++) {
        if (quoted) {
            if (*p == '\\' && p[1]) p++;
            else if (*p == '"') quoted = false;
        } else if (*p == '"') quoted = true;
        else if (*p == '[' || *p == '{') depth++;
        else if ((*p == ']' || *p == '}') && --depth == 0) return std::string(start, p + 1);
    }
    return def;
}

AppSettings g_cfg;
std::string g_hidden = "[]", g_neverIdle = "[]";
std::unordered_map<std::wstring, std::wstring> g_alias, g_icon;
std::unordered_map<std::wstring, int> g_alert;
int64_t g_updateSeen = 0;

std::string Escape(const std::string& s) {
    std::string out;
    for (unsigned char c : s) {
        if (c == '\\' || c == '"') out.push_back('\\');
        out.push_back((char)c);
    }
    return out;
}

void ReadStrings(const std::string& obj, std::unordered_map<std::wstring, std::wstring>& into) {
    const char* p = obj.c_str();
    while (*p) {
        while (*p && *p != '"') p++;
        if (*p != '"') return;
        p++;
        std::string key;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p++;
            key.push_back(*p++);
        }
        if (*p == '"') p++;
        while (*p && *p != ':' && *p != '"') p++;
        if (*p != ':') return;
        p++;
        while (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t') p++;
        if (*p != '"') return;
        p++;
        std::string val;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p++;
            val.push_back(*p++);
        }
        if (*p == '"') p++;
        if (!key.empty() && !val.empty()) into[Widen(key)] = Widen(val);
    }
}

void ReadInts(const std::string& obj, std::unordered_map<std::wstring, int>& into) {
    const char* p = obj.c_str();
    while (*p) {
        while (*p && *p != '"') p++;
        if (*p != '"') return;
        p++;
        std::string key;
        while (*p && *p != '"') {
            if (*p == '\\' && p[1]) p++;
            key.push_back(*p++);
        }
        if (*p == '"') p++;
        while (*p && *p != ':') p++;
        if (*p != ':') return;
        p++;
        int n = atoi(p);
        if (!key.empty() && n >= 1 && n <= 100) into[Widen(key)] = n;
        while (*p && *p != ',' && *p != '}') p++;
    }
}

std::string WriteStrings(const std::unordered_map<std::wstring, std::wstring>& map) {
    std::string out = "{";
    bool first = true;
    for (auto& row : map) {
        if (row.second.empty()) continue;
        if (!first) out += ", ";
        first = false;
        out += "\"" + Escape(Narrow(row.first)) + "\": \"" + Escape(Narrow(row.second)) + "\"";
    }
    out += "}";
    return out;
}

std::string WriteInts(const std::unordered_map<std::wstring, int>& map) {
    std::string out = "{";
    bool first = true;
    for (auto& row : map) {
        if (row.second < 1 || row.second > 100) continue;
        if (!first) out += ", ";
        first = false;
        out += "\"" + Escape(Narrow(row.first)) + "\": " + std::to_string(row.second);
    }
    out += "}";
    return out;
}

bool IconOk(const std::wstring& kind) {
    return kind == L"mouse" || kind == L"keyboard" || kind == L"headset" || kind == L"gamepad" || kind == L"bluetooth" || kind == L"device";
}

}  // namespace

AppSettings& Cfg() { return g_cfg; }

void LoadSettings() {
    std::string json = ReadAll(ConfigPath());
    if (json.empty()) {
        SaveSettings();
        return;
    }
    g_cfg.dualsenseBluetoothBattery = ReadBool(json, "dualsenseBluetoothBattery", true);
    g_cfg.style = ReadStr(json, "style", L"icon");
    g_cfg.dimSleeping = ReadBool(json, "dimSleeping", true);
    g_cfg.showPercentSign = ReadBool(json, "showPercentSign", true);
    g_cfg.brandColors = ReadBool(json, "brandColors", true);
    g_cfg.textBackdrop = ReadBool(json, "textBackdrop", false);
    g_cfg.pollSeconds = ReadInt(json, "pollSeconds", 15);
    g_cfg.showDisconnected = ReadBool(json, "showDisconnected", false);
    g_cfg.along = ReadInt(json, "along", -1);
    g_cfg.monitor = ReadStr(json, "monitor", L"main");
    g_cfg.defaultAlert = ReadInt(json, "defaultAlert", 20);
    g_cfg.alertAgain = ReadBool(json, "alertAgain", true);
    g_cfg.notifyFull = ReadBool(json, "notifyFull", true);
    g_cfg.recordHistory = ReadBool(json, "recordHistory", true);
    g_cfg.idleDisconnectMinutes = ReadInt(json, "idleDisconnectMinutes", 0);
    g_cfg.nowPlaying = ReadBool(json, "nowPlaying", false);
    g_cfg.micInWidget = ReadBool(json, "micInWidget", false);
    g_cfg.micHotkeys = ReadBool(json, "micHotkeys", false);
    g_hidden = ReadRaw(json, "hidden", "[]");
    g_neverIdle = ReadRaw(json, "neverIdle", "[]");
    g_alias.clear();
    g_icon.clear();
    g_alert.clear();
    ReadStrings(ReadRaw(json, "aliases", "{}"), g_alias);
    ReadStrings(ReadRaw(json, "icons", "{}"), g_icon);
    for (auto it = g_icon.begin(); it != g_icon.end();)
        if (!IconOk(it->second)) it = g_icon.erase(it);
        else ++it;
    ReadInts(ReadRaw(json, "alertThresholds", "{}"), g_alert);
    const char* seen = FindKey(json, "lastUpdateCheck");
    g_updateSeen = seen ? _strtoi64(seen, nullptr, 10) : 0;
    if (g_cfg.style.empty()) g_cfg.style = L"icon";
    if (g_cfg.pollSeconds < 5) g_cfg.pollSeconds = 15;
    if (g_cfg.monitor.empty()) g_cfg.monitor = L"main";
    if (g_cfg.defaultAlert < 1 || g_cfg.defaultAlert > 100) g_cfg.defaultAlert = 20;
}

void SaveSettings() {
    std::ostringstream o;
    auto b = [](bool v) { return v ? "true" : "false"; };
    auto s = [](const std::wstring& v) { return Narrow(v); };
    o << "{\n";
    o << "  \"dualsenseBluetoothBattery\": " << b(g_cfg.dualsenseBluetoothBattery) << ",\n";
    o << "  \"style\": \"" << s(g_cfg.style) << "\",\n";
    o << "  \"dimSleeping\": " << b(g_cfg.dimSleeping) << ",\n";
    o << "  \"showPercentSign\": " << b(g_cfg.showPercentSign) << ",\n";
    o << "  \"brandColors\": " << b(g_cfg.brandColors) << ",\n";
    o << "  \"textBackdrop\": " << b(g_cfg.textBackdrop) << ",\n";
    o << "  \"pollSeconds\": " << g_cfg.pollSeconds << ",\n";
    o << "  \"showDisconnected\": " << b(g_cfg.showDisconnected) << ",\n";
    o << "  \"along\": " << g_cfg.along << ",\n";
    o << "  \"monitor\": \"" << s(g_cfg.monitor) << "\",\n";
    o << "  \"hidden\": " << g_hidden << ",\n";
    o << "  \"aliases\": " << WriteStrings(g_alias) << ",\n";
    o << "  \"icons\": " << WriteStrings(g_icon) << ",\n";
    o << "  \"defaultAlert\": " << g_cfg.defaultAlert << ",\n";
    o << "  \"alertAgain\": " << b(g_cfg.alertAgain) << ",\n";
    o << "  \"notifyFull\": " << b(g_cfg.notifyFull) << ",\n";
    o << "  \"alertThresholds\": " << WriteInts(g_alert) << ",\n";
    o << "  \"recordHistory\": " << b(g_cfg.recordHistory) << ",\n";
    o << "  \"idleDisconnectMinutes\": " << g_cfg.idleDisconnectMinutes << ",\n";
    o << "  \"neverIdle\": " << g_neverIdle << ",\n";
    o << "  \"nowPlaying\": " << b(g_cfg.nowPlaying) << ",\n";
    o << "  \"micInWidget\": " << b(g_cfg.micInWidget) << ",\n";
    o << "  \"micHotkeys\": " << b(g_cfg.micHotkeys) << ",\n";
    o << "  \"lastUpdateCheck\": " << g_updateSeen << "\n";
    o << "}\n";
    std::string text = o.str();
    std::wstring path = ConfigPath();
    FILE* file = _wfopen(path.c_str(), L"wb");
    if (!file) return;
    fwrite(text.data(), 1, text.size(), file);
    fclose(file);
}

std::wstring NameOf(const Device& device) {
    auto it = g_alias.find(device.key);
    if (it != g_alias.end() && !it->second.empty()) return it->second;
    return device.name;
}

std::wstring IconOf(const std::wstring& key) {
    auto it = g_icon.find(key);
    return it == g_icon.end() ? L"" : it->second;
}

void AliasPut(const std::wstring& key, const std::wstring& name) {
    if (name.empty()) g_alias.erase(key);
    else g_alias[key] = name;
    SaveSettings();
}

void IconPut(const std::wstring& key, const std::wstring& kind) {
    if (kind.empty() || !IconOk(kind)) g_icon.erase(key);
    else g_icon[key] = kind;
    SaveSettings();
}

int AlertFor(const std::wstring& key) {
    auto it = g_alert.find(key);
    if (it != g_alert.end() && it->second >= 1 && it->second <= 100) return it->second;
    int n = Cfg().defaultAlert;
    return n >= 1 && n <= 100 ? n : 20;
}

void AlertPut(const std::wstring& key, int percent) {
    if (percent < 1 || percent > 100) g_alert.erase(key);
    else g_alert[key] = percent;
    SaveSettings();
}

bool AlertCustom(const std::wstring& key) { return g_alert.count(key) != 0; }

int64_t UpdateSeen() { return g_updateSeen; }

void UpdateSeenSet(int64_t unix) {
    g_updateSeen = unix;
    SaveSettings();
}

bool StartupEnabled() {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_QUERY_VALUE, &key) != 0)
        return false;
    wchar_t buf[MAX_PATH * 2];
    DWORD size = sizeof(buf);
    DWORD type = 0;
    bool on = RegQueryValueExW(key, L"TaskbarBattery", nullptr, &type, (BYTE*)buf, &size) == 0 && type == REG_SZ;
    RegCloseKey(key);
    return on;
}

void StartupSet(bool on) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE, &key) != 0)
        return;
    if (!on) RegDeleteValueW(key, L"TaskbarBattery");
    else {
        std::wstring cmd = L"\"" + ExePath() + L"\"";
        RegSetValueExW(key, L"TaskbarBattery", 0, REG_SZ, (BYTE*)cmd.c_str(), (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    }
    RegCloseKey(key);
}

int OsBuild() {
    using RtlGetVersionFn = LONG(WINAPI*)(OSVERSIONINFOW*);
    auto fn = (RtlGetVersionFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion");
    OSVERSIONINFOW info{};
    info.dwOSVersionInfoSize = sizeof(info);
    if (fn) fn(&info);
    return (int)info.dwBuildNumber;
}

const wchar_t* IconFontName() { return OsBuild() >= 22000 ? L"Segoe Fluent Icons" : L"Segoe MDL2 Assets"; }
