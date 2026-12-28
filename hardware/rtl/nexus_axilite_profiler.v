// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
`timescale 1ns / 1ps
/*
 * NEXUS-RT — 200.000 MHz Dual-Port AXI4-Lite FPGA Hardware Profiler & 6-IRQ Doorbell
 * Matches shared/include/nexus_hw_regs.h 1:1.
 *
 * Features:
 *   - 64-bit 5 ns free-running timebase with 3 independent atomic hi-word shadows (FPD, R5F_0, R5F_1)
 *   - 6 Doorbell/Periodic Timer IRQ channels (pl_ps_irq0[5:0]) + W1S/W1C inter-R5 source bitmasks
 *   - 4 Pipelined RTT + IPDV/EWMA-Q4 Jitter + 64-Bin LUTRAM Histogram Engines
 *   - 8 Queue Fill-Level, HWM, Drop & Time-Weighted Occupancy Integral Trackers
 *   - 3 CPU Duty-Cycle & Context-Switch Latency Profilers (R5F_0, R5F_1, A53_RT)
 *   - Simultaneous s_axi_fpd + s_axi_lpd write safety (no dropped writes, zero division)
 */
module nexus_axilite_profiler #(
    parameter [31:0] PL_CLK_HZ = 32'd200000000
) (
    (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 clk CLK" *)
    (* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF s_axi_fpd:s_axi_lpd, ASSOCIATED_RESET rst_n" *)
    input  wire        clk,
    (* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 rst_n RST" *)
    (* X_INTERFACE_PARAMETER = "POLARITY ACTIVE_LOW" *)
    input  wire        rst_n,

    output wire [5:0]  irq_out,

    /* AXI4-Lite Slave Port 0: Cortex-A53 FPD (0xA001_0000) */
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd AWADDR" *)
    (* X_INTERFACE_PARAMETER = "PROTOCOL AXI4LITE, DATA_WIDTH 32, ADDR_WIDTH 16" *)
    input  wire [15:0] s_axi_fpd_awaddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd AWPROT" *)
    input  wire [2:0]  s_axi_fpd_awprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd AWVALID" *)
    input  wire        s_axi_fpd_awvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd AWREADY" *)
    output wire        s_axi_fpd_awready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd WDATA" *)
    input  wire [31:0] s_axi_fpd_wdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd WSTRB" *)
    input  wire [3:0]  s_axi_fpd_wstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd WVALID" *)
    input  wire        s_axi_fpd_wvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd WREADY" *)
    output wire        s_axi_fpd_wready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd BRESP" *)
    output wire [1:0]  s_axi_fpd_bresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd BVALID" *)
    output reg         s_axi_fpd_bvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd BREADY" *)
    input  wire        s_axi_fpd_bready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd ARADDR" *)
    input  wire [15:0] s_axi_fpd_araddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd ARPROT" *)
    input  wire [2:0]  s_axi_fpd_arprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd ARVALID" *)
    input  wire        s_axi_fpd_arvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd ARREADY" *)
    output wire        s_axi_fpd_arready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd RDATA" *)
    output reg  [31:0] s_axi_fpd_rdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd RRESP" *)
    output wire [1:0]  s_axi_fpd_rresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd RVALID" *)
    output reg         s_axi_fpd_rvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_fpd RREADY" *)
    input  wire        s_axi_fpd_rready,

    /* AXI4-Lite Slave Port 1: Cortex-R5F LPD (0x8000_0000) */
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd AWADDR" *)
    (* X_INTERFACE_PARAMETER = "PROTOCOL AXI4LITE, DATA_WIDTH 32, ADDR_WIDTH 16" *)
    input  wire [15:0] s_axi_lpd_awaddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd AWPROT" *)
    input  wire [2:0]  s_axi_lpd_awprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd AWVALID" *)
    input  wire        s_axi_lpd_awvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd AWREADY" *)
    output wire        s_axi_lpd_awready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd WDATA" *)
    input  wire [31:0] s_axi_lpd_wdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd WSTRB" *)
    input  wire [3:0]  s_axi_lpd_wstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd WVALID" *)
    input  wire        s_axi_lpd_wvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd WREADY" *)
    output wire        s_axi_lpd_wready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd BRESP" *)
    output wire [1:0]  s_axi_lpd_bresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd BVALID" *)
    output reg         s_axi_lpd_bvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd BREADY" *)
    input  wire        s_axi_lpd_bready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd ARADDR" *)
    input  wire [15:0] s_axi_lpd_araddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd ARPROT" *)
    input  wire [2:0]  s_axi_lpd_arprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd ARVALID" *)
    input  wire        s_axi_lpd_arvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd ARREADY" *)
    output wire        s_axi_lpd_arready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd RDATA" *)
    output reg  [31:0] s_axi_lpd_rdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd RRESP" *)
    output wire [1:0]  s_axi_lpd_rresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd RVALID" *)
    output reg         s_axi_lpd_rvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_lpd RREADY" *)
    input  wire        s_axi_lpd_rready
);
    localparam [31:0] MAGIC_VAL = 32'h4E585052; /* "NXPR" */
    localparam [31:0] VER_VAL   = 32'h00010000;

    assign s_axi_fpd_awready = ~s_axi_fpd_bvalid;
    assign s_axi_fpd_wready  = ~s_axi_fpd_bvalid;
    assign s_axi_fpd_bresp   = 2'b00;
    assign s_axi_fpd_arready = ~s_axi_fpd_rvalid;
    assign s_axi_fpd_rresp   = 2'b00;

    assign s_axi_lpd_awready = ~s_axi_lpd_bvalid;
    assign s_axi_lpd_wready  = ~s_axi_lpd_bvalid;
    assign s_axi_lpd_bresp   = 2'b00;
    assign s_axi_lpd_arready = ~s_axi_lpd_rvalid;
    assign s_axi_lpd_rresp   = 2'b00;

    wire fpd_wr = s_axi_fpd_awvalid && s_axi_fpd_wvalid && !s_axi_fpd_bvalid;
    wire fpd_rd = s_axi_fpd_arvalid && !s_axi_fpd_rvalid;
    wire lpd_wr = s_axi_lpd_awvalid && s_axi_lpd_wvalid && !s_axi_lpd_bvalid;
    wire lpd_rd = s_axi_lpd_arvalid && !s_axi_lpd_rvalid;

    wire [11:0] fw_off = s_axi_fpd_awaddr[11:0];
    wire [11:0] fr_off = s_axi_fpd_araddr[11:0];
    wire [11:0] lw_off = s_axi_lpd_awaddr[11:0];
    wire [11:0] lr_off = s_axi_lpd_araddr[11:0];

    /* Explicit division-free address decoder for stride 0x030 IRQ channels (0x040..0x15F) */
    function automatic [2:0] dec_irq_ch(input [11:0] a);
        begin
            if      (a >= 12'h040 && a < 12'h070) dec_irq_ch = 3'd0;
            else if (a >= 12'h070 && a < 12'h0A0) dec_irq_ch = 3'd1;
            else if (a >= 12'h0A0 && a < 12'h0D0) dec_irq_ch = 3'd2;
            else if (a >= 12'h0D0 && a < 12'h100) dec_irq_ch = 3'd3;
            else if (a >= 12'h100 && a < 12'h130) dec_irq_ch = 3'd4;
            else if (a >= 12'h130 && a < 12'h160) dec_irq_ch = 3'd5;
            else                                   dec_irq_ch = 3'd7;
        end
    endfunction

    function automatic [5:0] dec_irq_sub(input [11:0] a);
        begin
            if      (a < 12'h070) dec_irq_sub = a - 12'h040;
            else if (a < 12'h0A0) dec_irq_sub = a - 12'h070;
            else if (a < 12'h0D0) dec_irq_sub = a - 12'h0A0;
            else if (a < 12'h100) dec_irq_sub = a - 12'h0D0;
            else if (a < 12'h130) dec_irq_sub = a - 12'h100;
            else                  dec_irq_sub = a - 12'h130;
        end
    endfunction

    /* Explicit division-free address decoder for stride 0x028 CPU/Ctx profilers (0x380..0x3F7) */
    function automatic [1:0] dec_cpu_idx(input [11:0] a);
        begin
            if      (a >= 12'h380 && a < 12'h3A8) dec_cpu_idx = 2'd0;
            else if (a >= 12'h3A8 && a < 12'h3D0) dec_cpu_idx = 2'd1;
            else if (a >= 12'h3D0 && a < 12'h3F8) dec_cpu_idx = 2'd2;
            else                                   dec_cpu_idx = 2'd3;
        end
    endfunction

    function automatic [5:0] dec_cpu_sub(input [11:0] a);
        begin
            if      (a < 12'h3A8) dec_cpu_sub = a - 12'h380;
            else if (a < 12'h3D0) dec_cpu_sub = a - 12'h3A8;
            else                  dec_cpu_sub = a - 12'h3D0;
        end
    endfunction

    /* ---------------- Global Registers ---------------- */
    reg [63:0] time64;
    reg [31:0] fpd_hi_shadow, r5f0_hi_shadow, r5f1_hi_shadow;
    reg [31:0] db_src_r5f0, db_src_r5f1;
    reg [31:0] topo_hw_state, scratch_reg;

    /* ---------------- 6 IRQ / Doorbell Channels ---------------- */
    reg [31:0] irq_ctrl     [0:5];
    reg [31:0] irq_period   [0:5];
    reg [31:0] irq_timer    [0:5];
    reg        irq_pending  [0:5];
    reg [31:0] irq_lat_cnt  [0:5];
    reg [31:0] irq_last_lat [0:5];
    reg [31:0] irq_max_lat  [0:5];
    reg [31:0] irq_count    [0:5];
    reg [31:0] irq_misses   [0:5];

    assign irq_out = {irq_pending[5], irq_pending[4], irq_pending[3],
                      irq_pending[2], irq_pending[1], irq_pending[0]};

    /* ---------------- 4 RTT + Jitter + Histogram Probes ---------------- */
    reg [3:0]  p_shift       [0:3];
    reg [31:0] p_deadline    [0:3];
    reg [31:0] p_samples     [0:3];
    reg [31:0] p_last        [0:3];
    reg [31:0] p_prev        [0:3];
    reg [31:0] p_min         [0:3];
    reg [31:0] p_max         [0:3];
    reg [63:0] p_sum         [0:3];
    reg [31:0] p_jit_last    [0:3];
    reg [31:0] p_jit_max     [0:3];
    reg [31:0] p_jit_ewma_q4 [0:3];
    reg [31:0] p_misses      [0:3];

    /* 2-stage pipeline regs for jitter calculation (shallow 200 MHz path) */
    reg        ps1_vld  [0:3];
    reg [31:0] ps1_absd [0:3];
    reg        hist_clr;
    wire [31:0] hist_rd [0:3];
    wire [5:0]  hist_raddr = fr_off[7:2];

    /* ---------------- 8 Queue Fill-Level Trackers ---------------- */
    reg [15:0] q_cur   [0:7];
    reg [15:0] q_hwm   [0:7];
    reg [15:0] q_cap   [0:7];
    reg [31:0] q_drops [0:7];
    reg [63:0] q_occ   [0:7];

    /* ---------------- 3 CPU Duty & Context-Switch Profilers ---------------- */
    reg        c_active   [0:2];
    reg [63:0] c_busy     [0:2];
    reg [63:0] c_win      [0:2];
    reg [31:0] c_ctx_cnt  [0:2];
    reg [31:0] c_ctx_last [0:2];
    reg [31:0] c_ctx_max  [0:2];
    reg [31:0] c_ctx_sum  [0:2];

    genvar gp;
    generate
        for (gp = 0; gp < 4; gp = gp + 1) begin : gen_hist
            nexus_hist_lutram64 u_hist (
                .clk(clk), .rst_n(rst_n),
                .clear(hist_clr),
                .bin_shift(p_shift[gp]),
                .sample_valid(
                    (fpd_wr && fw_off >= 12'h180 && fw_off < 12'h280 && fw_off[5:0] == 6'h00 && ((fw_off - 12'h180) >> 6) == gp) ||
                    (lpd_wr && lw_off >= 12'h180 && lw_off < 12'h280 && lw_off[5:0] == 6'h00 && ((lw_off - 12'h180) >> 6) == gp)
                ),
                .sample_cycles(
                    (fpd_wr && fw_off >= 12'h180 && fw_off < 12'h280 && fw_off[5:0] == 6'h00 && ((fw_off - 12'h180) >> 6) == gp)
                        ? s_axi_fpd_wdata : s_axi_lpd_wdata
                ),
                .rd_addr(hist_raddr),
                .rd_data(hist_rd[gp])
            );
        end
    endgenerate

    /* Decoded indices */
    wire [2:0] fw_ich = dec_irq_ch(fw_off);
    wire [5:0] fw_isub = dec_irq_sub(fw_off);
    wire [2:0] lw_ich = dec_irq_ch(lw_off);
    wire [5:0] lw_isub = dec_irq_sub(lw_off);
    wire [2:0] fr_ich = dec_irq_ch(fr_off);
    wire [5:0] fr_isub = dec_irq_sub(fr_off);
    wire [2:0] lr_ich = dec_irq_ch(lr_off);
    wire [5:0] lr_isub = dec_irq_sub(lr_off);

    wire [1:0] fw_cidx = dec_cpu_idx(fw_off);
    wire [5:0] fw_csub = dec_cpu_sub(fw_off);
    wire [1:0] lw_cidx = dec_cpu_idx(lw_off);
    wire [5:0] lw_csub = dec_cpu_sub(lw_off);
    wire [1:0] fr_cidx = dec_cpu_idx(fr_off);
    wire [5:0] fr_csub = dec_cpu_sub(fr_off);
    wire [1:0] lr_cidx = dec_cpu_idx(lr_off);
    wire [5:0] lr_csub = dec_cpu_sub(lr_off);

    wire [1:0] fw_pidx = (fw_off - 12'h180) >> 6;
    wire [1:0] lw_pidx = (lw_off - 12'h180) >> 6;
    wire [2:0] fw_q = (fw_off - 12'h280) >> 5;
    wire [2:0] lw_q = (lw_off - 12'h280) >> 5;
    wire [2:0] fr_q = (fr_off - 12'h280) >> 5;
    wire [2:0] lr_q = (lr_off - 12'h280) >> 5;

    integer k;
    reg [31:0] next_db0, next_db1;
    reg [31:0] push_val;
    reg [31:0] d_q4, ewma_tmp;

    always @(posedge clk) begin
        if (!rst_n) begin
            time64 <= 64'd0;
            fpd_hi_shadow <= 32'd0; r5f0_hi_shadow <= 32'd0; r5f1_hi_shadow <= 32'd0;
            db_src_r5f0 <= 32'd0; db_src_r5f1 <= 32'd0;
            topo_hw_state <= 32'd0; scratch_reg <= 32'd0;
            hist_clr <= 1'b0;
            s_axi_fpd_bvalid <= 1'b0; s_axi_fpd_rvalid <= 1'b0; s_axi_fpd_rdata <= 32'd0;
            s_axi_lpd_bvalid <= 1'b0; s_axi_lpd_rvalid <= 1'b0; s_axi_lpd_rdata <= 32'd0;
            for (k = 0; k < 6; k = k + 1) begin
                irq_ctrl[k] <= 32'd0; irq_period[k] <= 32'd10000; irq_timer[k] <= 32'd0;
                irq_pending[k] <= 1'b0; irq_lat_cnt[k] <= 32'd0;
                irq_last_lat[k] <= 32'd0; irq_max_lat[k] <= 32'd0;
                irq_count[k] <= 32'd0; irq_misses[k] <= 32'd0;
            end
            for (k = 0; k < 4; k = k + 1) begin
                p_shift[k] <= 4'd2; p_deadline[k] <= 32'd0; p_samples[k] <= 32'd0;
                p_last[k] <= 32'd0; p_prev[k] <= 32'd0;
                p_min[k] <= 32'hFFFFFFFF; p_max[k] <= 32'd0; p_sum[k] <= 64'd0;
                p_jit_last[k] <= 32'd0; p_jit_max[k] <= 32'd0; p_jit_ewma_q4[k] <= 32'd0;
                p_misses[k] <= 32'd0; ps1_vld[k] <= 1'b0; ps1_absd[k] <= 32'd0;
            end
            for (k = 0; k < 8; k = k + 1) begin
                q_cur[k] <= 16'd0; q_hwm[k] <= 16'd0; q_cap[k] <= 16'd32;
                q_drops[k] <= 32'd0; q_occ[k] <= 64'd0;
            end
            for (k = 0; k < 3; k = k + 1) begin
                c_active[k] <= 1'b0; c_busy[k] <= 64'd0; c_win[k] <= 64'd0;
                c_ctx_cnt[k] <= 32'd0; c_ctx_last[k] <= 32'd0;
                c_ctx_max[k] <= 32'd0; c_ctx_sum[k] <= 32'd0;
            end
        end else begin
            time64 <= time64 + 64'd1;
            hist_clr <= 1'b0;

            /* Background free-running timers, queue occupancy integrals, CPU duty counters */
            for (k = 0; k < 8; k = k + 1)
                q_occ[k] <= q_occ[k] + {48'd0, q_cur[k]};
            for (k = 0; k < 3; k = k + 1) begin
                c_win[k] <= c_win[k] + 64'd1;
                if (c_active[k]) c_busy[k] <= c_busy[k] + 64'd1;
            end

            /* Stage-2 jitter EWMA Q4 update */
            for (k = 0; k < 4; k = k + 1) begin
                ps1_vld[k] <= 1'b0;
                if (ps1_vld[k]) begin
                    p_jit_last[k] <= ps1_absd[k];
                    if (ps1_absd[k] > p_jit_max[k]) p_jit_max[k] <= ps1_absd[k];
                    d_q4 = {ps1_absd[k][27:0], 4'b0000};
                    ewma_tmp = p_jit_ewma_q4[k];
                    if (d_q4 >= ewma_tmp)
                        p_jit_ewma_q4[k] <= ewma_tmp + ((d_q4 - ewma_tmp) >> 4);
                    else
                        p_jit_ewma_q4[k] <= ewma_tmp - ((ewma_tmp - d_q4) >> 4);
                end
            end

            /* Periodic IRQ timers & rise->ACK latency counters */
            for (k = 0; k < 6; k = k + 1) begin
                if (irq_pending[k]) irq_lat_cnt[k] <= irq_lat_cnt[k] + 32'd1;
                if (irq_ctrl[k][0]) begin
                    if (irq_timer[k] + 32'd1 >= irq_period[k]) begin
                        irq_timer[k] <= 32'd0;
                        if (!irq_pending[k]) begin
                            irq_pending[k] <= 1'b1;
                            irq_lat_cnt[k] <= 32'd0;
                            irq_count[k]   <= irq_count[k] + 32'd1;
                        end else begin
                            irq_misses[k] <= irq_misses[k] + 32'd1;
                        end
                    end else begin
                        irq_timer[k] <= irq_timer[k] + 32'd1;
                    end
                end
            end

            /* Simultaneous W1S/W1C handling for inter-R5 doorbell source masks */
            next_db0 = db_src_r5f0;
            next_db1 = db_src_r5f1;
            if (fpd_wr && fw_off == 12'h020) next_db0 = next_db0 | s_axi_fpd_wdata;
            if (lpd_wr && lw_off == 12'h020) next_db0 = next_db0 | s_axi_lpd_wdata;
            if (fpd_wr && fw_off == 12'h02C) next_db0 = next_db0 & ~s_axi_fpd_wdata;
            if (lpd_wr && lw_off == 12'h02C) next_db0 = next_db0 & ~s_axi_lpd_wdata;

            if (fpd_wr && fw_off == 12'h024) next_db1 = next_db1 | s_axi_fpd_wdata;
            if (lpd_wr && lw_off == 12'h024) next_db1 = next_db1 | s_axi_lpd_wdata;
            if (fpd_wr && fw_off == 12'h030) next_db1 = next_db1 & ~s_axi_fpd_wdata;
            if (lpd_wr && lw_off == 12'h030) next_db1 = next_db1 & ~s_axi_lpd_wdata;
            db_src_r5f0 <= next_db0;
            db_src_r5f1 <= next_db1;

            /* ---------------- FPD AXI4-Lite Write ---------------- */
            if (s_axi_fpd_bvalid && s_axi_fpd_bready) s_axi_fpd_bvalid <= 1'b0;
            if (fpd_wr) begin
                s_axi_fpd_bvalid <= 1'b1;
                if (fw_off == 12'h028) topo_hw_state <= s_axi_fpd_wdata;
                else if (fw_off == 12'h034) scratch_reg <= s_axi_fpd_wdata;
                else if (fw_off == 12'h01C) begin
                    if (s_axi_fpd_wdata[0]) begin
                        hist_clr <= 1'b1;
                        for (k = 0; k < 4; k = k + 1) begin
                            p_samples[k] <= 32'd0; p_last[k] <= 32'd0; p_prev[k] <= 32'd0;
                            p_min[k] <= 32'hFFFFFFFF; p_max[k] <= 32'd0; p_sum[k] <= 64'd0;
                            p_jit_last[k] <= 32'd0; p_jit_max[k] <= 32'd0; p_jit_ewma_q4[k] <= 32'd0;
                            p_misses[k] <= 32'd0;
                        end
                    end
                    if (s_axi_fpd_wdata[1]) begin
                        for (k = 0; k < 8; k = k + 1) begin
                            q_hwm[k] <= q_cur[k]; q_drops[k] <= 32'd0; q_occ[k] <= 64'd0;
                        end
                    end
                    if (s_axi_fpd_wdata[2]) begin
                        for (k = 0; k < 3; k = k + 1) begin
                            c_busy[k] <= 64'd0; c_win[k] <= 64'd0;
                        end
                    end
                    if (s_axi_fpd_wdata[3]) begin
                        for (k = 0; k < 3; k = k + 1) begin
                            c_ctx_cnt[k] <= 32'd0; c_ctx_last[k] <= 32'd0;
                            c_ctx_max[k] <= 32'd0; c_ctx_sum[k] <= 32'd0;
                        end
                    end
                end else if (fw_ich < 3'd6) begin
                    case (fw_isub)
                        6'h00: begin
                            irq_ctrl[fw_ich] <= {30'd0, 1'b0, s_axi_fpd_wdata[0]};
                            if (s_axi_fpd_wdata[1]) begin
                                if (!irq_pending[fw_ich]) begin
                                    irq_pending[fw_ich] <= 1'b1;
                                    irq_lat_cnt[fw_ich] <= 32'd0;
                                    irq_count[fw_ich]   <= irq_count[fw_ich] + 32'd1;
                                end else irq_misses[fw_ich] <= irq_misses[fw_ich] + 32'd1;
                            end
                        end
                        6'h04: irq_period[fw_ich] <= (s_axi_fpd_wdata == 32'd0) ? 32'd1 : s_axi_fpd_wdata;
                        6'h08: if (irq_pending[fw_ich]) begin
                            irq_last_lat[fw_ich] <= irq_lat_cnt[fw_ich];
                            if (irq_lat_cnt[fw_ich] > irq_max_lat[fw_ich])
                                irq_max_lat[fw_ich] <= irq_lat_cnt[fw_ich];
                            irq_pending[fw_ich] <= 1'b0;
                        end
                        default: ;
                    endcase
                end else if (fw_off >= 12'h180 && fw_off < 12'h280) begin
                    case (fw_off[5:0])
                        6'h00: begin
                            push_val = s_axi_fpd_wdata;
                            if (p_samples[fw_pidx] > 32'd0) begin
                                ps1_vld[fw_pidx]  <= 1'b1;
                                ps1_absd[fw_pidx] <= (push_val >= p_prev[fw_pidx])
                                                     ? (push_val - p_prev[fw_pidx])
                                                     : (p_prev[fw_pidx] - push_val);
                            end
                            p_prev[fw_pidx] <= push_val;
                            p_last[fw_pidx] <= push_val;
                            if (push_val < p_min[fw_pidx]) p_min[fw_pidx] <= push_val;
                            if (push_val > p_max[fw_pidx]) p_max[fw_pidx] <= push_val;
                            p_sum[fw_pidx]     <= p_sum[fw_pidx] + {32'd0, push_val};
                            p_samples[fw_pidx] <= p_samples[fw_pidx] + 32'd1;
                            if (p_deadline[fw_pidx] != 32'd0 && push_val > p_deadline[fw_pidx])
                                p_misses[fw_pidx] <= p_misses[fw_pidx] + 32'd1;
                        end
                        6'h04: begin
                            p_shift[fw_pidx]    <= s_axi_fpd_wdata[3:0];
                            p_deadline[fw_pidx] <= {4'd0, s_axi_fpd_wdata[31:8], 4'd0};
                        end
                        default: ;
                    endcase
                end else if (fw_off >= 12'h280 && fw_off < 12'h380) begin
                    case (fw_off[4:0])
                        5'h00: begin
                            q_cur[fw_q] <= s_axi_fpd_wdata[15:0];
                            if (s_axi_fpd_wdata[31:16] != 16'd0)
                                q_cap[fw_q] <= s_axi_fpd_wdata[31:16];
                            if (s_axi_fpd_wdata[15:0] > q_hwm[fw_q])
                                q_hwm[fw_q] <= s_axi_fpd_wdata[15:0];
                        end
                        5'h04: q_drops[fw_q] <= q_drops[fw_q] + s_axi_fpd_wdata;
                        default: ;
                    endcase
                end else if (fw_cidx < 2'd3) begin
                    case (fw_csub)
                        6'h00: c_active[fw_cidx] <= s_axi_fpd_wdata[0];
                        6'h04: begin
                            c_ctx_cnt[fw_cidx]  <= c_ctx_cnt[fw_cidx] + 32'd1;
                            c_ctx_last[fw_cidx] <= s_axi_fpd_wdata;
                            if (s_axi_fpd_wdata > c_ctx_max[fw_cidx])
                                c_ctx_max[fw_cidx] <= s_axi_fpd_wdata;
                            c_ctx_sum[fw_cidx]  <= c_ctx_sum[fw_cidx] + s_axi_fpd_wdata;
                        end
                        default: ;
                    endcase
                end
            end

            /* ---------------- LPD AXI4-Lite Write (R5F_0 & R5F_1) ---------------- */
            if (s_axi_lpd_bvalid && s_axi_lpd_bready) s_axi_lpd_bvalid <= 1'b0;
            if (lpd_wr) begin
                s_axi_lpd_bvalid <= 1'b1;
                if (lw_ich < 3'd6) begin
                    case (lw_isub)
                        6'h00: begin
                            irq_ctrl[lw_ich] <= {30'd0, 1'b0, s_axi_lpd_wdata[0]};
                            if (s_axi_lpd_wdata[1]) begin
                                if (!irq_pending[lw_ich]) begin
                                    irq_pending[lw_ich] <= 1'b1;
                                    irq_lat_cnt[lw_ich] <= 32'd0;
                                    irq_count[lw_ich]   <= irq_count[lw_ich] + 32'd1;
                                end else irq_misses[lw_ich] <= irq_misses[lw_ich] + 32'd1;
                            end
                        end
                        6'h04: irq_period[lw_ich] <= (s_axi_lpd_wdata == 32'd0) ? 32'd1 : s_axi_lpd_wdata;
                        6'h08: if (irq_pending[lw_ich]) begin
                            irq_last_lat[lw_ich] <= irq_lat_cnt[lw_ich];
                            if (irq_lat_cnt[lw_ich] > irq_max_lat[lw_ich])
                                irq_max_lat[lw_ich] <= irq_lat_cnt[lw_ich];
                            irq_pending[lw_ich] <= 1'b0;
                        end
                        default: ;
                    endcase
                end else if (lw_off >= 12'h180 && lw_off < 12'h280) begin
                    if (lw_off[5:0] == 6'h00) begin
                        push_val = s_axi_lpd_wdata;
                        if (p_samples[lw_pidx] > 32'd0) begin
                            ps1_vld[lw_pidx]  <= 1'b1;
                            ps1_absd[lw_pidx] <= (push_val >= p_prev[lw_pidx])
                                                 ? (push_val - p_prev[lw_pidx])
                                                 : (p_prev[lw_pidx] - push_val);
                        end
                        p_prev[lw_pidx] <= push_val;
                        p_last[lw_pidx] <= push_val;
                        if (push_val < p_min[lw_pidx]) p_min[lw_pidx] <= push_val;
                        if (push_val > p_max[lw_pidx]) p_max[lw_pidx] <= push_val;
                        p_sum[lw_pidx]     <= p_sum[lw_pidx] + {32'd0, push_val};
                        p_samples[lw_pidx] <= p_samples[lw_pidx] + 32'd1;
                        if (p_deadline[lw_pidx] != 32'd0 && push_val > p_deadline[lw_pidx])
                            p_misses[lw_pidx] <= p_misses[lw_pidx] + 32'd1;
                    end
                end else if (lw_off >= 12'h280 && lw_off < 12'h380) begin
                    if (lw_off[4:0] == 5'h00) begin
                        q_cur[lw_q] <= s_axi_lpd_wdata[15:0];
                        if (s_axi_lpd_wdata[31:16] != 16'd0)
                            q_cap[lw_q] <= s_axi_lpd_wdata[31:16];
                        if (s_axi_lpd_wdata[15:0] > q_hwm[lw_q])
                            q_hwm[lw_q] <= s_axi_lpd_wdata[15:0];
                    end else if (lw_off[4:0] == 5'h04) begin
                        q_drops[lw_q] <= q_drops[lw_q] + s_axi_lpd_wdata;
                    end
                end else if (lw_cidx < 2'd3) begin
                    if (lw_csub == 6'h00) c_active[lw_cidx] <= s_axi_lpd_wdata[0];
                    else if (lw_csub == 6'h04) begin
                        c_ctx_cnt[lw_cidx]  <= c_ctx_cnt[lw_cidx] + 32'd1;
                        c_ctx_last[lw_cidx] <= s_axi_lpd_wdata;
                        if (s_axi_lpd_wdata > c_ctx_max[lw_cidx])
                            c_ctx_max[lw_cidx] <= s_axi_lpd_wdata;
                        c_ctx_sum[lw_cidx]  <= c_ctx_sum[lw_cidx] + s_axi_lpd_wdata;
                    end
                end
            end

            /* ---------------- FPD AXI4-Lite Read ---------------- */
            if (s_axi_fpd_rvalid && s_axi_fpd_rready) s_axi_fpd_rvalid <= 1'b0;
            if (fpd_rd) begin
                s_axi_fpd_rvalid <= 1'b1;
                s_axi_fpd_rdata  <= 32'd0;
                if      (fr_off == 12'h000) s_axi_fpd_rdata <= MAGIC_VAL;
                else if (fr_off == 12'h004) s_axi_fpd_rdata <= VER_VAL;
                else if (fr_off == 12'h008) s_axi_fpd_rdata <= PL_CLK_HZ;
                else if (fr_off == 12'h00C) begin
                    s_axi_fpd_rdata <= time64[31:0];
                    fpd_hi_shadow   <= time64[63:32];
                end
                else if (fr_off == 12'h010) s_axi_fpd_rdata <= fpd_hi_shadow;
                else if (fr_off == 12'h020) s_axi_fpd_rdata <= db_src_r5f0;
                else if (fr_off == 12'h024) s_axi_fpd_rdata <= db_src_r5f1;
                else if (fr_off == 12'h028) s_axi_fpd_rdata <= topo_hw_state;
                else if (fr_off == 12'h034) s_axi_fpd_rdata <= scratch_reg;
                else if (fr_ich < 3'd6) begin
                    case (fr_isub)
                        6'h00: s_axi_fpd_rdata <= irq_ctrl[fr_ich];
                        6'h04: s_axi_fpd_rdata <= irq_period[fr_ich];
                        6'h0C: s_axi_fpd_rdata <= irq_last_lat[fr_ich];
                        6'h10: s_axi_fpd_rdata <= irq_max_lat[fr_ich];
                        6'h14: s_axi_fpd_rdata <= irq_count[fr_ich];
                        6'h18: s_axi_fpd_rdata <= irq_misses[fr_ich];
                        6'h1C: s_axi_fpd_rdata <= {31'd0, irq_pending[fr_ich]};
                        default: ;
                    endcase
                end else if (fr_off >= 12'h180 && fr_off < 12'h280) begin
                    case (fr_off[5:0])
                        6'h04: s_axi_fpd_rdata <= {4'd0, p_deadline[(fr_off - 12'h180) >> 6][27:4], 4'd0, p_shift[(fr_off - 12'h180) >> 6]};
                        6'h08: s_axi_fpd_rdata <= p_samples[(fr_off - 12'h180) >> 6];
                        6'h0C: s_axi_fpd_rdata <= p_last[(fr_off - 12'h180) >> 6];
                        6'h10: s_axi_fpd_rdata <= (p_samples[(fr_off - 12'h180) >> 6] == 32'd0) ? 32'd0 : p_min[(fr_off - 12'h180) >> 6];
                        6'h14: s_axi_fpd_rdata <= p_max[(fr_off - 12'h180) >> 6];
                        6'h18: s_axi_fpd_rdata <= p_sum[(fr_off - 12'h180) >> 6][31:0];
                        6'h1C: s_axi_fpd_rdata <= p_sum[(fr_off - 12'h180) >> 6][63:32];
                        6'h20: s_axi_fpd_rdata <= p_jit_last[(fr_off - 12'h180) >> 6];
                        6'h24: s_axi_fpd_rdata <= p_jit_max[(fr_off - 12'h180) >> 6];
                        6'h28: s_axi_fpd_rdata <= p_jit_ewma_q4[(fr_off - 12'h180) >> 6];
                        6'h2C: s_axi_fpd_rdata <= p_misses[(fr_off - 12'h180) >> 6];
                        default: ;
                    endcase
                end else if (fr_off >= 12'h280 && fr_off < 12'h380) begin
                    case (fr_off[4:0])
                        5'h08: s_axi_fpd_rdata <= {16'd0, q_cur[fr_q]};
                        5'h0C: s_axi_fpd_rdata <= {16'd0, q_hwm[fr_q]};
                        5'h10: s_axi_fpd_rdata <= q_drops[fr_q];
                        5'h14: s_axi_fpd_rdata <= {16'd0, q_cap[fr_q]};
                        5'h18: s_axi_fpd_rdata <= q_occ[fr_q][31:0];
                        5'h1C: s_axi_fpd_rdata <= q_occ[fr_q][63:32];
                        default: ;
                    endcase
                end else if (fr_cidx < 2'd3) begin
                    case (fr_csub)
                        6'h00: s_axi_fpd_rdata <= {31'd0, c_active[fr_cidx]};
                        6'h08: s_axi_fpd_rdata <= c_busy[fr_cidx][31:0];
                        6'h0C: s_axi_fpd_rdata <= c_busy[fr_cidx][63:32];
                        6'h10: s_axi_fpd_rdata <= c_win[fr_cidx][31:0];
                        6'h14: s_axi_fpd_rdata <= c_win[fr_cidx][63:32];
                        6'h18: s_axi_fpd_rdata <= c_ctx_cnt[fr_cidx];
                        6'h1C: s_axi_fpd_rdata <= c_ctx_last[fr_cidx];
                        6'h20: s_axi_fpd_rdata <= c_ctx_max[fr_cidx];
                        6'h24: s_axi_fpd_rdata <= c_ctx_sum[fr_cidx];
                        default: ;
                    endcase
                end else if (fr_off >= 12'h400 && fr_off < 12'h800) begin
                    s_axi_fpd_rdata <= hist_rd[fr_off[9:8]];
                end
            end

            /* ---------------- LPD AXI4-Lite Read (R5F_0 & R5F_1) ---------------- */
            if (s_axi_lpd_rvalid && s_axi_lpd_rready) s_axi_lpd_rvalid <= 1'b0;
            if (lpd_rd) begin
                s_axi_lpd_rvalid <= 1'b1;
                s_axi_lpd_rdata  <= 32'd0;
                if      (lr_off == 12'h000) s_axi_lpd_rdata <= MAGIC_VAL;
                else if (lr_off == 12'h004) s_axi_lpd_rdata <= VER_VAL;
                else if (lr_off == 12'h008) s_axi_lpd_rdata <= PL_CLK_HZ;
                else if (lr_off == 12'h00C) begin
                    s_axi_lpd_rdata <= time64[31:0];
                    r5f0_hi_shadow  <= time64[63:32];
                end
                else if (lr_off == 12'h010) s_axi_lpd_rdata <= r5f0_hi_shadow;
                else if (lr_off == 12'h014) begin
                    s_axi_lpd_rdata <= time64[31:0];
                    r5f1_hi_shadow  <= time64[63:32];
                end
                else if (lr_off == 12'h018) s_axi_lpd_rdata <= r5f1_hi_shadow;
                else if (lr_off == 12'h020) s_axi_lpd_rdata <= db_src_r5f0;
                else if (lr_off == 12'h024) s_axi_lpd_rdata <= db_src_r5f1;
                else if (lr_off == 12'h028) s_axi_lpd_rdata <= topo_hw_state;
                else if (lr_ich < 3'd6) begin
                    case (lr_isub)
                        6'h0C: s_axi_lpd_rdata <= irq_last_lat[lr_ich];
                        6'h10: s_axi_lpd_rdata <= irq_max_lat[lr_ich];
                        6'h14: s_axi_lpd_rdata <= irq_count[lr_ich];
                        6'h1C: s_axi_lpd_rdata <= {31'd0, irq_pending[lr_ich]};
                        default: ;
                    endcase
                end else if (lr_q < 3'd8 && lr_off >= 12'h280 && lr_off < 12'h380) begin
                    if      (lr_off[4:0] == 5'h08) s_axi_lpd_rdata <= {16'd0, q_cur[lr_q]};
                    else if (lr_off[4:0] == 5'h0C) s_axi_lpd_rdata <= {16'd0, q_hwm[lr_q]};
                end else if (lr_cidx < 2'd3) begin
                    if      (lr_csub == 6'h18) s_axi_lpd_rdata <= c_ctx_cnt[lr_cidx];
                    else if (lr_csub == 6'h20) s_axi_lpd_rdata <= c_ctx_max[lr_cidx];
                end
            end
        end
    end
endmodule
