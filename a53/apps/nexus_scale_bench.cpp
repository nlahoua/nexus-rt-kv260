// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
// NEXUS-RT — Empirical Topology Scaling & Saturation Sweep CLI
// Outputs complete JSON dataset comparing topologies, node counts, hop counts,
// OS mode (Bare-Metal vs FreeRTOS V10.6.1), and transport mode (IRQ vs Hybrid Poll).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "a53_sys_probes.hpp"
#include "nexus_runtime.hpp"

static std::string result_to_json(const nexus::rt::SweepPointResult& r) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2)
        << "  {"
        << "\"topo\":\"" << r.topo_name << "\","
        << "\"os_mode\":\"" << r.os_mode << "\","
        << "\"transport\":\"" << r.transport_mode << "\","
        << "\"nodes\":" << r.node_count << ","
        << "\"hops\":" << r.hop_count << ","
        << "\"target_rate_hz\":" << r.target_rate_hz << ","
        << "\"delivered_msg_s\":" << r.delivered_msg_s << ","
        << "\"sent\":" << r.sent_packets << ","
        << "\"completed\":" << r.completed_packets << ","
        << "\"dropped\":" << r.dropped_packets << ","
        << "\"drop_pct\":" << r.drop_pct << ","
        << "\"rtt_min_ns\":" << r.rtt_min_ns << ","
        << "\"rtt_avg_ns\":" << r.rtt_avg_ns << ","
        << "\"rtt_p50_ns\":" << r.rtt_p50_ns << ","
        << "\"rtt_p99_ns\":" << r.rtt_p99_ns << ","
        << "\"rtt_exact_p50_ns\":" << r.rtt_exact_p50_ns << ","
        << "\"rtt_exact_p99_ns\":" << r.rtt_exact_p99_ns << ","
        << "\"rtt_max_ns\":" << r.rtt_max_ns << ","
        << "\"deadline_misses\":" << r.deadline_misses << ","
        << "\"r5f0_queue_drops\":" << r.r5f0_queue_drops << ","
        << "\"r5f1_queue_drops\":" << r.r5f1_queue_drops << ","
        << "\"stale_epoch_drops\":" << r.stale_epoch_drops << ","
        << "\"crc_errors\":" << r.crc_errors << ","
        << "\"switch_ok\":" << (r.switch_ok ? "true" : "false") << ","
        << "\"jitter_last_ns\":" << r.jitter_last_ns << ","
        << "\"jitter_ewma_ns\":" << r.jitter_ewma_ns << ","
        << "\"jitter_max_ns\":" << r.jitter_max_ns << ","
        << "\"cpu_a53_pct\":" << r.cpu_a53_pct << ","
        << "\"cpu_r5f0_pct\":" << r.cpu_r5f0_pct << ","
        << "\"cpu_r5f1_pct\":" << r.cpu_r5f1_pct << ","
        << "\"ctx_sw_r5f0\":" << r.ctx_sw_r5f0 << ","
        << "\"ctx_sw_r5f1\":" << r.ctx_sw_r5f1 << ","
        << "\"ctx_sw_a53\":" << r.ctx_sw_a53 << ","
        << "\"ctx_sw_max_ns\":" << r.ctx_sw_max_ns << ","
        << "\"q_hwm_pct\":[";
    for (std::size_t q = 0U; q < r.q_hwm_pct.size(); ++q) {
        if (q > 0U) oss << ",";
        oss << r.q_hwm_pct[q];
    }
    oss << "],"
        << "\"openamp_rebuilds\":" << r.openamp_rebuilds
        << "}";
    return oss.str();
}

int main(int argc, char** argv) {
    bool try_hw = false;
    bool quick = false;
    bool freertos_mode = false;
    bool irq_mode = false;
    bool poisson_mode = false;
    int pin_cpu = -1;
    std::string out_path = "data/measured/sil_saturation_sweep.json";

    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--hw") == 0) try_hw = true;
        else if (std::strcmp(argv[i], "--quick") == 0) quick = true;
        else if (std::strcmp(argv[i], "--freertos") == 0) freertos_mode = true;
        else if (std::strcmp(argv[i], "--irq") == 0) irq_mode = true;
        else if (std::strcmp(argv[i], "--poisson") == 0) poisson_mode = true;
        else if (std::strcmp(argv[i], "--pin") == 0 && i + 1 < argc) pin_cpu = std::atoi(argv[++i]);
        else if (std::strcmp(argv[i], "--out") == 0 && i + 1 < argc) out_path = argv[++i];
    }

    if (pin_cpu >= 0) {
        nexus::rt::A53SysProbes::pin_and_rt(pin_cpu, 80);
    }

    nexus::rt::NexusRuntime rt{};
    const bool is_sil = !rt.init(try_hw);

    const std::vector<std::uint32_t> rates = quick
        ? std::vector<std::uint32_t>{ 5000, 15000, 30000, 60000, 100000, 150000, 220000 }
        : std::vector<std::uint32_t>{ 2000, 5000, 10000, 20000, 30000, 45000, 60000, 80000,
                                      100000, 125000, 150000, 180000, 220000, 280000, 350000, 450000 };

    const std::vector<NexusTopoState> topos = {
        NEXUS_TOPO_STAR_HUB_SPOKE,
        NEXUS_TOPO_RING_3CORE,
        NEXUS_TOPO_PIPELINE_DAISY,
        NEXUS_TOPO_MESH_BITMASK
    };

    const std::vector<std::uint32_t> hops_list = quick
        ? std::vector<std::uint32_t>{ 2, 4, 8, 16 }
        : std::vector<std::uint32_t>{ 2, 3, 4, 8, 16, 32 };

    const std::vector<std::uint32_t> node_list = quick
        ? std::vector<std::uint32_t>{ 4, 16, 32, 64 }
        : std::vector<std::uint32_t>{ 4, 8, 16, 32, 48, 64 };

    std::vector<nexus::rt::SweepPointResult> results;
    const std::uint32_t dur_ms = quick ? 80U : 150U;

    // 1) Rate saturation sweeps across all 4 core topologies
    for (auto t : topos) {
        const std::uint32_t h = (t == NEXUS_TOPO_PIPELINE_DAISY) ? 8U :
                                (t == NEXUS_TOPO_STAR_HUB_SPOKE) ? 2U : 3U;
        for (auto rate : rates) {
            nexus::rt::SweepConfig cfg{};
            cfg.topo = t;
            cfg.node_count = 16U;
            cfg.hop_count = h;
            cfg.rate_hz = rate;
            cfg.duration_ms = dur_ms;
            cfg.irq_mode = irq_mode;
            cfg.r5_freertos_model = freertos_mode;
            cfg.poisson_arrivals = poisson_mode;
            results.push_back(rt.run_sweep_point(cfg));
        }
    }

    // 2) Hop-count scaling sweep (PIPELINE_DAISY H = 2..32)
    for (auto h : hops_list) {
        nexus::rt::SweepConfig cfg{};
        cfg.topo = NEXUS_TOPO_PIPELINE_DAISY;
        cfg.node_count = std::min<std::uint32_t>(64U, h + 2U);
        cfg.hop_count = h;
        cfg.rate_hz = 20000U;
        cfg.duration_ms = dur_ms;
        cfg.irq_mode = irq_mode;
        cfg.r5_freertos_model = freertos_mode;
        cfg.poisson_arrivals = poisson_mode;
        results.push_back(rt.run_sweep_point(cfg));
    }

    // 3) Node-count scaling sweep (MESH_BITMASK N = 4..64)
    for (auto n : node_list) {
        nexus::rt::SweepConfig cfg{};
        cfg.topo = NEXUS_TOPO_MESH_BITMASK;
        cfg.node_count = n;
        cfg.hop_count = 3U;
        cfg.rate_hz = 20000U;
        cfg.duration_ms = dur_ms;
        cfg.irq_mode = irq_mode;
        cfg.r5_freertos_model = freertos_mode;
        cfg.poisson_arrivals = poisson_mode;
        results.push_back(rt.run_sweep_point(cfg));
    }

    // 4) Bare-Metal vs FreeRTOS comparison point if running SIL single-shot
    if (is_sil && !freertos_mode) {
        for (auto rate : { 10000U, 40000U, 80000U, 120000U, 160000U }) {
            nexus::rt::SweepConfig cfg{};
            cfg.topo = NEXUS_TOPO_RING_3CORE;
            cfg.node_count = 16U;
            cfg.hop_count = 3U;
            cfg.rate_hz = rate;
            cfg.duration_ms = 60U;
            cfg.r5_freertos_model = true;
            results.push_back(rt.run_sweep_point(cfg));
        }
    }

    std::ofstream ofs(out_path);
    if (!ofs.is_open()) {
        std::fprintf(stderr, "[nexus_scale_bench] cannot open output: %s\n", out_path.c_str());
        return 1;
    }
    ofs << "{\n"
        << "  \"provenance\": \"" << (is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON") << "\",\n"
        << "  \"openamp_rebuilds_total\": " << rt.openamp_rebuilds() << ",\n"
        << "  \"points\": [\n";
    for (std::size_t i = 0U; i < results.size(); ++i) {
        ofs << result_to_json(results[i]) << (i + 1U < results.size() ? ",\n" : "\n");
    }
    ofs << "  ]\n}\n";
    ofs.close();

    std::printf("[nexus_scale_bench] %s: %zu points written to %s (openamp_rebuilds=%u)\n",
                is_sil ? "HOST_SIL_TWIN" : "KV260_SILICON",
                results.size(), out_path.c_str(), rt.openamp_rebuilds());
    rt.shutdown();
    return (rt.openamp_rebuilds() == 0U) ? 0 : 2;
}
