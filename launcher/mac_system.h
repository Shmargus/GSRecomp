#pragma once
// macOS counterparts of what the Linux launcher reads from /proc.
#ifdef __APPLE__
#include <libproc.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <sys/sysctl.h>
#include <unistd.h>

#include <cstdint>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace gsr_mac {

inline std::filesystem::path executable_file() {
    std::uint32_t size = 0;
    _NSGetExecutablePath(nullptr, &size);
    std::string path(size, '\0');
    if (_NSGetExecutablePath(path.data(), &size) != 0) return {};
    std::error_code ec;
    const auto file = std::filesystem::canonical(path.c_str(), ec);
    return ec ? std::filesystem::path{} : file;
}

// Processor time used so far by each process of a group, in nanoseconds.
inline std::map<int, std::uint64_t> group_cpu_time(pid_t group) {
    static const mach_timebase_info_data_t base = [] {
        mach_timebase_info_data_t info{};
        mach_timebase_info(&info);
        return info;
    }();
    std::map<int, std::uint64_t> times;
    std::vector<pid_t> processes(4096);
    const int count = proc_listpgrppids(group, processes.data(),
                                        static_cast<int>(processes.size() * sizeof(pid_t)));
    for (int i = 0; i < count; ++i) {
        proc_taskinfo info{};
        if (proc_pidinfo(processes[i], PROC_PIDTASKINFO, 0, &info, sizeof(info)) != sizeof(info)) continue;
        times[processes[i]] = (info.pti_total_user + info.pti_total_system) * base.numer / base.denom;
    }
    return times;
}

struct Memory { std::uint64_t free = 0, total = 0; };
// `free` counts what macOS can hand out at once: unused and cached pages.
inline Memory memory() {
    Memory out;
    std::size_t size = sizeof(out.total);
    if (sysctlbyname("hw.memsize", &out.total, &size, nullptr, 0) != 0) return {};
    vm_statistics64_data_t pages{};
    mach_msg_type_number_t count = HOST_VM_INFO64_COUNT;
    if (host_statistics64(mach_host_self(), HOST_VM_INFO64,
                          reinterpret_cast<host_info64_t>(&pages), &count) != KERN_SUCCESS) return {};
    out.free = (std::uint64_t(pages.free_count) + pages.inactive_count) * std::uint64_t(getpagesize());
    return out;
}

inline std::string system_name() {
    char version[64] = "";
    std::size_t size = sizeof(version) - 1;
    if (sysctlbyname("kern.osproductversion", version, &size, nullptr, 0) != 0) return "macOS";
    return std::string("macOS ") + version;
}

}  // namespace gsr_mac
#endif
