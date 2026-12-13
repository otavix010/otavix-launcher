#include "sysinfo.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>

#include <SDL3/SDL.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi.h>
#else
#include <algorithm>
#include <sys/utsname.h>
#endif

namespace launcher {

namespace {

#ifdef _WIN32
std::string Narrow(const wchar_t* w) {
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    std::string s(size_t(n > 0 ? n - 1 : 0), '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
    return s;
}

std::string RegString(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[512]{};
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return Narrow(buf);
}

DWORD RegDword(HKEY root, const wchar_t* key, const wchar_t* value) {
    DWORD v = 0, size = sizeof(v);
    RegGetValueW(root, key, value, RRF_RT_REG_DWORD, nullptr, &v, &size);
    return v;
}
#endif

std::string Trim(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '\n' || s.back() == '\r' || s.back() == '\t')) s.pop_back();
    size_t a = s.find_first_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a);
}

#ifndef _WIN32
// the value of the first line "key<blanks>sep value" (sep ':' in /proc, '=' in os-release), quotes taken off
std::string FileField(const char* file, const std::string& key, char sep) {
    std::ifstream in(file);
    for (std::string l; std::getline(in, l);) {
        if (l.rfind(key, 0) != 0) continue;
        size_t p = key.size();
        if (sep == ' ') {  // "oom_kill 3" (memory.events)
            if (p >= l.size() || (l[p] != ' ' && l[p] != '\t')) continue;
        } else if ((p = l.find_first_not_of(" \t", p)) == std::string::npos || l[p] != sep) {
            continue;
        }
        std::string v = Trim(l.substr(p + 1));
        if (v.size() >= 2 && v.front() == '"' && v.back() == '"') v = v.substr(1, v.size() - 2);
        return v;
    }
    return {};
}

std::string FirstLine(const fs::path& file) {
    std::ifstream in(file);
    std::string l;
    std::getline(in, l);
    return Trim(l);
}

// a PCI device's name from the system's pci.ids (hwdata); the vendor alone when the device is not listed, empty when
// there is no list
std::string PciName(unsigned vendor, unsigned device) {
    char v[8], d[8];
    std::snprintf(v, sizeof(v), "%04x", vendor);
    std::snprintf(d, sizeof(d), "%04x", device);
    for (const char* f : {"/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids"}) {
        std::ifstream in(f);
        if (!in) continue;
        std::string vname;
        for (std::string l; std::getline(in, l);) {
            if (l.empty() || l[0] == '#') continue;
            if (l[0] != '\t') {
                if (!vname.empty()) break;
                if (l.size() > 6 && l.compare(0, 4, v) == 0 && l[4] == ' ') vname = Trim(l.substr(4));
            } else if (!vname.empty() && l.size() > 6 && l[1] != '\t' && l.compare(1, 4, d) == 0 && l[5] == ' ') {
                return vname + " " + Trim(l.substr(5));
            }
        }
        if (!vname.empty()) return vname;
    }
    return {};
}

// the graphics cards in /sys/class/drm (the one the firmware booted with first): name, video memory (amdgpu says it),
// kernel driver; NVIDIA's own driver says its version in /proc
void LinuxGpus(std::vector<std::pair<std::string, std::string>>& out) {
    struct Card {
        std::string name, driver;
        bool boot = false;
    };
    std::vector<Card> cards;
    std::error_code ec;
    for (auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        const std::string n = e.path().filename().string();
        if (n.rfind("card", 0) != 0 || n.find('-') != std::string::npos) continue;  // card0, not card0-eDP-1
        const fs::path dev = e.path() / "device";
        const unsigned vendor = unsigned(std::strtoul(FirstLine(dev / "vendor").c_str(), nullptr, 16));
        const unsigned device = unsigned(std::strtoul(FirstLine(dev / "device").c_str(), nullptr, 16));
        if (!vendor) continue;
        Card c;
        c.name = PciName(vendor, device);
        char id[16];
        std::snprintf(id, sizeof(id), "%04x:%04x", vendor, device);
        c.name = c.name.empty() ? std::string(id) : c.name + " [" + id + "]";
        const std::string vram = FirstLine(dev / "mem_info_vram_total");
        if (!vram.empty()) {
            char b[32];
            const double bytes = double(std::strtoull(vram.c_str(), nullptr, 10));
            std::snprintf(b, sizeof(b), " (%.0f GB)", bytes / (1024.0 * 1024 * 1024));
            c.name += b;
        }
        c.driver = fs::read_symlink(dev / "driver", ec).filename().string();
        ec.clear();
        if (c.driver == "nvidia") {
            // "NVRM version: NVIDIA UNIX x86_64 Kernel Module  550.54.14  Thu Feb 22 01:44:30 UTC 2024"
            const std::string nv = FirstLine("/proc/driver/nvidia/version");
            size_t p = nv.find("Module");
            if (p != std::string::npos) {
                std::string ver = Trim(nv.substr(p + 6));
                c.driver += " " + ver.substr(0, ver.find(' '));
            }
        }
        c.boot = FirstLine(dev / "boot_vga") == "1";
        cards.push_back(c);
    }
    std::stable_sort(cards.begin(), cards.end(), [](const Card& a, const Card& b) { return a.boot > b.boot; });
    std::string others;
    for (size_t i = 0; i < cards.size(); i++) {
        if (i == 0) {
            out.push_back({"gpu", cards[i].name});
            if (!cards[i].driver.empty()) out.push_back({"driver", cards[i].driver});
        } else {
            others += (others.empty() ? "" : "; ") + cards[i].name;
        }
    }
    if (!others.empty()) out.push_back({"gpu_outras", others});
}
#endif

}  // namespace

std::vector<std::pair<std::string, std::string>> SystemInfo() {
    std::vector<std::pair<std::string, std::string>> out;
#ifdef _WIN32
    const wchar_t* nt = L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    std::string build = RegString(HKEY_LOCAL_MACHINE, nt, L"CurrentBuild");
    int b = std::atoi(build.c_str());
    // the registry still calls 11 "Windows 10"
    std::string os = b >= 22000 ? "Windows 11" : "Windows 10";
    std::string disp = RegString(HKEY_LOCAL_MACHINE, nt, L"DisplayVersion");
    if (!disp.empty()) os += " " + disp;
    os += " (" + build + "." + std::to_string(RegDword(HKEY_LOCAL_MACHINE, nt, L"UBR")) + ")";
    out.push_back({"os", os});
    out.push_back({"cpu", Trim(RegString(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0",
                                         L"ProcessorNameString"))});
    // the first hardware adapter, with its driver's version; the other hardware adapters in "gpu_outras" (a laptop with two
    // graphics chips lists the integrated one first, so the report alone does not say whether a dedicated one exists; 1633)
    IDXGIFactory1* f = nullptr;
    if (SUCCEEDED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&f)))) {
        IDXGIAdapter1* a = nullptr;
        bool first = true;
        std::string others;
        for (UINT i = 0; f->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
            DXGI_ADAPTER_DESC1 d{};
            a->GetDesc1(&d);
            if (!(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                char vram[64];
                std::snprintf(vram, sizeof(vram), " (%.0f GB)", double(d.DedicatedVideoMemory) / (1024.0 * 1024 * 1024));
                if (first) {
                    out.push_back({"gpu", Narrow(d.Description) + vram});
                    LARGE_INTEGER v{};
                    if (SUCCEEDED(a->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v))) {
                        char ver[64];
                        std::snprintf(ver, sizeof(ver), "%u.%u.%u.%u", unsigned(HIWORD(v.HighPart)), unsigned(LOWORD(v.HighPart)),
                                      unsigned(HIWORD(v.LowPart)), unsigned(LOWORD(v.LowPart)));
                        out.push_back({"driver", ver});
                    }
                    first = false;
                } else {
                    if (!others.empty()) others += "; ";
                    others += Narrow(d.Description) + vram;
                }
            }
            a->Release();
        }
        if (!others.empty()) out.push_back({"gpu_outras", others});
        f->Release();
    }
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m)) {
        char ram[32];
        std::snprintf(ram, sizeof(ram), "%.0f GB", double(m.ullTotalPhys) / (1024.0 * 1024 * 1024));
        out.push_back({"ram", ram});
        // RAM + paging file: what programs may still commit, of the limit (report 1630: a game that commits ~8.5 GB at once)
        char commit[64];
        std::snprintf(commit, sizeof(commit), "%.1f GB livres de %.1f GB", double(m.ullAvailPageFile) / (1024.0 * 1024 * 1024),
                      double(m.ullTotalPageFile) / (1024.0 * 1024 * 1024));
        out.push_back({"commit", commit});
    }
#else
    // Linux: the same lines as Windows (the Linux reports said only "Linux" and the display)
    std::string os = FileField("/etc/os-release", "PRETTY_NAME", '=');
    if (os.empty()) os = FileField("/usr/lib/os-release", "PRETTY_NAME", '=');
    if (os.empty()) os = SDL_GetPlatform();
    utsname u{};
    if (uname(&u) == 0) os += std::string(" (kernel ") + u.release + ")";
    out.push_back({"os", os});
    if (std::string cpu = FileField("/proc/cpuinfo", "model name", ':'); !cpu.empty()) out.push_back({"cpu", cpu});
    LinuxGpus(out);
    // kB in /proc/meminfo; what is still free: RAM the kernel can give without swapping, and the swap
    auto kb = [](const char* k) { return double(std::strtoull(FileField("/proc/meminfo", k, ':').c_str(), nullptr, 10)); };
    const double gb = 1024.0 * 1024;
    if (const double total = kb("MemTotal"); total > 0) {
        char ram[32];
        std::snprintf(ram, sizeof(ram), "%.0f GB", total / gb);
        out.push_back({"ram", ram});
        char livre[96];
        std::snprintf(livre, sizeof(livre), "%.1f GB de RAM livres, swap %.1f GB livres de %.1f GB", kb("MemAvailable") / gb,
                      kb("SwapFree") / gb, kb("SwapTotal") / gb);
        out.push_back({"memoria_livre", livre});
    }
#endif
    if (const SDL_DisplayMode* d = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay())) {
        char s[64];
        std::snprintf(s, sizeof(s), "%d x %d @ %.0f Hz", int(d->w * d->pixel_density), int(d->h * d->pixel_density),
                      double(d->refresh_rate));
        out.push_back({"display", s});
    }
    return out;
}

int64_t FreeCommitMb() {
    if (const char* t = SDL_getenv("LAUNCHER_COMMIT_MB")) return std::atoll(t);
#ifdef _WIN32
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m)) return int64_t(m.ullAvailPageFile >> 20);
#endif
    return -1;
}

int64_t OomKills() {
    if (const char* t = SDL_getenv("LAUNCHER_OOM_KILLS")) {  // tests: a file with the count, a fake game raises it
        std::ifstream in(t);
        long long n = -1;
        return (in >> n) ? int64_t(n) : -1;
    }
#ifndef _WIN32
    // "0::/user.slice/.../app.scope" in /proc/self/cgroup; memory.events counts the group's descendants too
    std::ifstream in("/proc/self/cgroup");
    for (std::string l; std::getline(in, l);) {
        if (l.rfind("0::", 0) != 0) continue;
        const std::string events = "/sys/fs/cgroup" + Trim(l.substr(3)) + "/memory.events";
        const std::string n = FileField(events.c_str(), "oom_kill", ' ');
        if (!n.empty()) return std::atoll(n.c_str());
    }
#endif
    return -1;
}

fs::path NewestFile(const fs::path& folder) {
    std::error_code ec;
    fs::path best;
    fs::file_time_type when{};
    for (auto& e : fs::directory_iterator(folder, ec)) {
        if (!e.is_regular_file(ec)) continue;
        auto t = e.last_write_time(ec);
        if (best.empty() || t > when) {
            best = e.path();
            when = t;
        }
    }
    return best;
}

std::string FileTail(const fs::path& file, size_t max_bytes) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return {};
    auto size = size_t(in.tellg());
    size_t from = size > max_bytes ? size - max_bytes : 0;
    in.seekg(std::streamoff(from));
    std::string s(size - from, '\0');
    in.read(s.data(), std::streamsize(s.size()));
    if (from) {
        size_t nl = s.find('\n');
        if (nl != std::string::npos) s.erase(0, nl + 1);
    }
    return s;
}

std::string FileHeadTail(const fs::path& file, size_t head, size_t tail) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return {};
    auto size = size_t(in.tellg());
    if (size <= head + tail) return FileTail(file, size);
    in.seekg(0);
    std::string start(head, '\0');
    in.read(start.data(), std::streamsize(head));
    size_t nl = start.rfind('\n');
    if (nl != std::string::npos) start.erase(nl + 1);
    std::string end = FileTail(file, tail);
    return start + "\n[... " + std::to_string(size - start.size() - end.size()) + " bytes do meio do log cortados ...]\n\n" + end;
}

}  // namespace launcher
