// Compile: g++ -std=c++17 -Wall -Wextra main1.cpp -o main1 && ./main1
// Works on Linux (reads /proc, /etc/os-release and statvfs).

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <dirent.h>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <vector>

namespace {

// ---------- utility ----------

std::string trim(const std::string& s) {
    size_t begin = 0;
    while (begin < s.size() && std::isspace(static_cast<unsigned char>(s[begin]))) ++begin;
    size_t end = s.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
    return s.substr(begin, end - begin);
}

std::string readFile(const std::string& path) {
    std::ifstream file(path);
    if (!file) return {};
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

std::vector<std::string> splitLines(const std::string& text) {
    std::vector<std::string> lines;
    std::istringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) lines.push_back(line);
    return lines;
}

std::string formatBytes(unsigned long long bytes) {
    static const char* units[] = {"B", "KB", "MB", "GB", "TB", "PB"};
    double value = static_cast<double>(bytes);
    int unit = 0;
    while (value >= 1024.0 && unit < 5) {
        value /= 1024.0;
        ++unit;
    }
    std::ostringstream ss;
    ss << std::fixed << std::setprecision(unit == 0 ? 0 : 2) << value << ' ' << units[unit];
    return ss.str();
}

void printHeader(const std::string& title) {
    std::cout << "\n=== " << title << " ===\n";
}

// ---------- 1. CPU ----------

struct CpuInfo {
    std::string model = "Unknown";
    int logicalCores = 0;
};

std::string valueAfterColon(const std::string& line) {
    size_t pos = line.find(':');
    if (pos == std::string::npos) return {};
    return trim(line.substr(pos + 1));
}

CpuInfo getCpuInfo() {
    CpuInfo info;
    const std::string cpuinfo = readFile("/proc/cpuinfo");
    static const char* keys[] = {"model name", "cpu model", "Hardware", "Processor"};

    for (const std::string& line : splitLines(cpuinfo)) {
        const std::string key = trim(line.substr(0, line.find(':')));
        if (key == "processor") ++info.logicalCores;
        if (info.model == "Unknown") {
            for (const char* candidate : keys) {
                if (key == candidate) {
                    const std::string value = valueAfterColon(line);
                    if (!value.empty()) info.model = value;
                    break;
                }
            }
        }
    }
    return info;
}

// ---------- 2. Memory ----------

struct MemoryInfo {
    unsigned long long totalKB = 0;
    unsigned long long freeKB = 0;
    unsigned long long availableKB = 0;
    unsigned long long swapTotalKB = 0;
};

unsigned long long parseKbValue(const std::string& line) {
    const std::string value = valueAfterColon(line);
    std::istringstream ss(value);
    unsigned long long number = 0;
    ss >> number;
    return number;
}

MemoryInfo getMemoryInfo() {
    MemoryInfo info;
    for (const std::string& line : splitLines(readFile("/proc/meminfo"))) {
        const std::string key = trim(line.substr(0, line.find(':')));
        if (key == "MemTotal") info.totalKB = parseKbValue(line);
        else if (key == "MemFree") info.freeKB = parseKbValue(line);
        else if (key == "MemAvailable") info.availableKB = parseKbValue(line);
        else if (key == "SwapTotal") info.swapTotalKB = parseKbValue(line);
    }
    if (info.availableKB == 0) info.availableKB = info.freeKB;
    return info;
}

// ---------- 3. OS ----------

struct OsInfo {
    std::string name = "Unknown";
    std::string version = "Unknown";
    std::string prettyName = "Unknown";
    std::string kernelName;
    std::string kernelRelease;
};

std::string osReleaseValue(const std::string& text, const std::string& key) {
    const std::string prefix = key + "=";
    for (const std::string& line : splitLines(text)) {
        if (line.compare(0, prefix.size(), prefix) != 0) continue;
        std::string value = trim(line.substr(prefix.size()));
        if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
            value = value.substr(1, value.size() - 2);
        return value;
    }
    return {};
}

OsInfo getOsInfo() {
    OsInfo info;
    const std::string release = readFile("/etc/os-release");
    info.name = osReleaseValue(release, "NAME");
    info.version = osReleaseValue(release, "VERSION_ID");
    info.prettyName = osReleaseValue(release, "PRETTY_NAME");

    struct utsname uts{};
    if (uname(&uts) == 0) {
        info.kernelName = uts.sysname;
        info.kernelRelease = uts.release;
    }
    return info;
}

// ---------- 4. Storage ----------

struct StorageInfo {
    std::string mountPoint;
    std::string fileSystem;
    unsigned long long totalBytes = 0;
    unsigned long long freeBytes = 0;
    unsigned long long availableBytes = 0;
};

bool isRealFileSystem(const std::string& fs) {
    static const std::set<std::string> ignored = {
        "proc", "sysfs", "devpts", "cgroup", "cgroup2", "mqueue", "shm",
        "udev", "tmpfs", "ramfs", "securityfs", "debugfs", "tracefs", "bpf",
        "autofs", "binfmt_misc", "hugetlbfs", "pstore", "configfs", "fusectl", "nsfs"
    };
    return ignored.find(fs) == ignored.end();
}

std::vector<StorageInfo> getStorageInfo() {
    std::vector<StorageInfo> result;
    std::set<std::string> seenDevices;

    for (const std::string& line : splitLines(readFile("/proc/mounts"))) {
        std::istringstream ss(line);
        std::string device, mountPoint, fs, options, dummy;
        if (!(ss >> device >> mountPoint >> fs >> options >> dummy >> dummy)) continue;
        if (!isRealFileSystem(fs)) continue;

        // ข้าม mount ที่เป็นไฟล์เดี่ยว (เช่น bind mount ของ /usr/sbin/docker-init)
        struct stat mountStat{};
        if (stat(mountPoint.c_str(), &mountStat) != 0 || !S_ISDIR(mountStat.st_mode)) continue;

        struct statvfs vfs{};
        if (statvfs(mountPoint.c_str(), &vfs) != 0) continue;

        const unsigned long long blockSize = vfs.f_frsize ? vfs.f_frsize : vfs.f_bsize;
        const unsigned long long total = static_cast<unsigned long long>(vfs.f_blocks) * blockSize;
        const unsigned long long free = static_cast<unsigned long long>(vfs.f_bfree) * blockSize;

        // mount เดียวกันอาจปรากฏหลายจุด (bind mount) ให้แสดงเฉพาะอุปกรณ์ละ 1 รายการ
        const std::string deviceKey = device + "|" + fs + "|" + std::to_string(total);
        if (!seenDevices.insert(deviceKey).second) continue;

        StorageInfo entry;
        entry.mountPoint = mountPoint;
        entry.fileSystem = fs;
        entry.totalBytes = total;
        entry.freeBytes = free;
        entry.availableBytes = static_cast<unsigned long long>(vfs.f_bavail) * blockSize;
        result.push_back(entry);
    }

    std::sort(result.begin(), result.end(), [](const StorageInfo& a, const StorageInfo& b) {
        if (a.mountPoint.size() != b.mountPoint.size())
            return a.mountPoint.size() < b.mountPoint.size();
        return a.mountPoint < b.mountPoint;
    });
    if (result.size() > 30) result.resize(30);
    return result;
}

// ---------- 5. Processes ----------

struct ProcessInfo {
    int pid = 0;
    int ppid = 0;
    char state = '?';
    std::string name = "?";
    unsigned long long rssKB = 0;
};

std::string statusValue(const std::string& statusText, const std::string& key) {
    const std::string prefix = key + ":";
    for (const std::string& line : splitLines(statusText)) {
        if (line.compare(0, prefix.size(), prefix) == 0)
            return trim(line.substr(prefix.size()));
    }
    return {};
}

int toInt(const std::string& text, int fallback = 0) {
    try {
        return std::stoi(text);
    } catch (...) {
        return fallback;
    }
}

std::vector<ProcessInfo> getProcesses() {
    std::vector<ProcessInfo> processes;
    DIR* dir = opendir("/proc");
    if (!dir) return processes;

    struct dirent* entry = nullptr;
    while ((entry = readdir(dir)) != nullptr) {
        if (entry->d_type != DT_DIR && entry->d_type != DT_UNKNOWN) continue;

        std::string name = entry->d_name;
        if (name.empty() || !std::all_of(name.begin(), name.end(), [](unsigned char c) {
                return std::isdigit(c);
            }))
            continue;

        const std::string status = readFile("/proc/" + name + "/status");
        if (status.empty()) continue;  // process อาจจบระหว่างอ่าน

        ProcessInfo process;
        process.pid = toInt(name);
        process.ppid = toInt(statusValue(status, "PPid"));
        const std::string state = statusValue(status, "State");
        process.state = state.empty() ? '?' : state[0];
        process.name = statusValue(status, "Name");
        std::istringstream(statusValue(status, "VmRSS")) >> process.rssKB;
        processes.push_back(process);
    }
    closedir(dir);

    std::sort(processes.begin(), processes.end(), [](const ProcessInfo& a, const ProcessInfo& b) {
        return a.pid < b.pid;
    });
    return processes;
}

const char* stateDescription(char state) {
    switch (state) {
        case 'R': return "Running";
        case 'S': return "Sleeping";
        case 'D': return "Disk sleep";
        case 'T': return "Stopped";
        case 't': return "Traced";
        case 'Z': return "Zombie";
        case 'I': return "Idle";
        default: return "Unknown";
    }
}

}  // namespace

int main() {
    std::cout << "========================================\n"
              << " System Information Report (Linux)\n"
              << "========================================\n";

    // 1. CPU
    const CpuInfo cpu = getCpuInfo();
    printHeader("1. CPU");
    std::cout << "CPU name       : " << cpu.model << '\n'
              << "Logical cores  : " << cpu.logicalCores << '\n';

    // 2. Memory
    const MemoryInfo memory = getMemoryInfo();
    printHeader("2. Memory (RAM)");
    std::cout << "Total memory   : " << formatBytes(memory.totalKB * 1024ULL) << '\n'
              << "Free memory    : " << formatBytes(memory.freeKB * 1024ULL) << '\n'
              << "Available      : " << formatBytes(memory.availableKB * 1024ULL) << '\n'
              << "Total swap     : " << formatBytes(memory.swapTotalKB * 1024ULL) << '\n';

    // 3. OS
    const OsInfo os = getOsInfo();
    printHeader("3. Operating System");
    std::cout << "OS name        : " << os.name << '\n'
              << "OS version     : " << os.version << '\n'
              << "Pretty name    : " << os.prettyName << '\n'
              << "Kernel         : " << os.kernelName << ' ' << os.kernelRelease << '\n';

    // 4. Storage
    printHeader("4. Storage");
    const std::vector<StorageInfo> storages = getStorageInfo();
    if (storages.empty()) {
        std::cout << "No storage information available.\n";
    } else {
        std::cout << std::left << std::setw(24) << "Mount point"
                  << std::setw(12) << "Filesystem"
                  << std::setw(14) << "Total"
                  << std::setw(14) << "Used"
                  << std::setw(14) << "Available" << '\n'
                  << std::string(78, '-') << '\n';
        for (const StorageInfo& storage : storages) {
            const unsigned long long used = storage.totalBytes > storage.freeBytes
                                                ? storage.totalBytes - storage.freeBytes
                                                : 0;
            std::cout << std::left << std::setw(24) << storage.mountPoint
                      << std::setw(12) << storage.fileSystem
                      << std::setw(14) << formatBytes(storage.totalBytes)
                      << std::setw(14) << formatBytes(used)
                      << std::setw(14) << formatBytes(storage.availableBytes) << '\n';
        }
    }

    // 5. Processes
    const std::vector<ProcessInfo> processes = getProcesses();
    printHeader("5. Running processes");
    std::cout << "Total processes: " << processes.size() << "\n\n"
              << std::left << std::setw(10) << "PID"
              << std::setw(10) << "PPID"
              << std::setw(10) << "State"
              << std::setw(14) << "Memory(RSS)"
              << "Name\n"
              << std::string(70, '-') << '\n';
    for (const ProcessInfo& process : processes) {
        std::cout << std::left << std::setw(10) << process.pid
                  << std::setw(10) << process.ppid
                  << std::setw(10) << stateDescription(process.state)
                  << std::setw(14) << formatBytes(process.rssKB * 1024ULL)
                  << process.name << '\n';
    }

    return 0;
}
