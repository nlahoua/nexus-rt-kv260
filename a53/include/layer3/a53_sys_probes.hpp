// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Layer 3: Cortex-A53 Linux System Probes (nvcsw/nivcsw, /proc/stat CPU0..3, INA260/AMS, RT FIFO)
#pragma once

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#if defined(__linux__)
#include <dirent.h>
#include <pthread.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <unistd.h>
#endif

namespace nexus::rt {

struct A53SysTelemetry {
    std::array<float, 4> cpu_pct{};
    std::uint64_t nvcsw = 0U;
    std::uint64_t nivcsw = 0U;
    std::uint64_t minflt = 0U;
    std::uint64_t majflt = 0U;
    float power_w = 0.0f;
    float temp_pl_c = 0.0f;
};

class A53SysProbes {
public:
    A53SysProbes() noexcept = default;

    static bool pin_and_rt(int cpu_id, int fifo_prio = 80) noexcept {
#if defined(__linux__)
        cpu_set_t cpus;
        CPU_ZERO(&cpus);
        CPU_SET(cpu_id, &cpus);
        (void)::pthread_setaffinity_np(::pthread_self(), sizeof(cpus), &cpus);
        (void)::mlockall(MCL_CURRENT | MCL_FUTURE);
        if (fifo_prio > 0) {
            struct sched_param sp{};
            sp.sched_priority = fifo_prio;
            return (::pthread_setschedparam(::pthread_self(), SCHED_FIFO, &sp) == 0);
        }
        return true;
#else
        (void)cpu_id; (void)fifo_prio;
        return false;
#endif
    }

    A53SysTelemetry sample() noexcept {
        A53SysTelemetry out{};
#if defined(__linux__)
        struct rusage ru{};
        if (::getrusage(RUSAGE_SELF, &ru) == 0) {
            out.nvcsw = static_cast<std::uint64_t>(ru.ru_nvcsw);
            out.nivcsw = static_cast<std::uint64_t>(ru.ru_nivcsw);
            out.minflt = static_cast<std::uint64_t>(ru.ru_minflt);
            out.majflt = static_cast<std::uint64_t>(ru.ru_majflt);
        }
        if (FILE* f = std::fopen("/proc/stat", "r")) {
            char line[256];
            while (std::fgets(line, sizeof(line), f)) {
                int idx = -1;
                unsigned long long u = 0, n = 0, s = 0, idle = 0, iow = 0, irq = 0, sirq = 0;
                if (std::sscanf(line, "cpu%d %llu %llu %llu %llu %llu %llu %llu",
                                &idx, &u, &n, &s, &idle, &iow, &irq, &sirq) == 8 &&
                    idx >= 0 && idx < 4) {
                    const std::uint64_t tot = u + n + s + idle + iow + irq + sirq;
                    const std::uint64_t id = idle + iow;
                    const std::uint64_t dt = tot - prev_tot_[idx];
                    const std::uint64_t di = id - prev_idle_[idx];
                    if (prev_tot_[idx] > 0U && dt > 0U) {
                        out.cpu_pct[idx] = static_cast<float>(100.0 * static_cast<double>(dt - di) /
                                                              static_cast<double>(dt));
                    }
                    prev_tot_[idx] = tot;
                    prev_idle_[idx] = id;
                }
            }
            std::fclose(f);
        }
        sample_hwmon(out.power_w, out.temp_pl_c);
#endif
        return out;
    }

private:
#if defined(__linux__)
    static void sample_hwmon(float& power_w, float& temp_pl_c) noexcept {
        DIR* d = ::opendir("/sys/class/hwmon");
        if (!d) return;
        while (struct dirent* de = ::readdir(d)) {
            if (std::strncmp(de->d_name, "hwmon", 5) != 0) continue;
            char p[256], nm[64];
            std::snprintf(p, sizeof(p), "/sys/class/hwmon/%.64s/name", de->d_name);
            FILE* fn = std::fopen(p, "r");
            if (!fn) continue;
            const bool got = (std::fgets(nm, sizeof(nm), fn) != nullptr);
            std::fclose(fn);
            if (!got) continue;
            if (std::strstr(nm, "ina260")) {
                std::snprintf(p, sizeof(p), "/sys/class/hwmon/%.64s/power1_input", de->d_name);
                if (FILE* fp = std::fopen(p, "r")) {
                    unsigned long uw = 0;
                    if (std::fscanf(fp, "%lu", &uw) == 1) power_w = static_cast<float>(uw) * 1e-6f;
                    std::fclose(fp);
                }
            } else if (std::strstr(nm, "ams")) {
                std::snprintf(p, sizeof(p), "/sys/class/hwmon/%.64s/temp3_input", de->d_name);
                if (FILE* ft = std::fopen(p, "r")) {
                    long mc = 0;
                    if (std::fscanf(ft, "%ld", &mc) == 1) temp_pl_c = static_cast<float>(mc) * 1e-3f;
                    std::fclose(ft);
                }
            }
        }
        ::closedir(d);
    }
    std::array<std::uint64_t, 4> prev_tot_{};
    std::array<std::uint64_t, 4> prev_idle_{};
#endif
};

} // namespace nexus::rt
