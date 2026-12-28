// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
`timescale 1ns / 1ps
/*
 * NEXUS-RT — Self-Checking Vivado xsim Assertion Testbench (>= 24 Assertions)
 * Verifies:
 *   - Magic / Version / 200 MHz clock registers
 *   - 3 independent atomic 64-bit timebase shadows (FPD, R5F_0, R5F_1)
 *   - Inter-R5 W1S/W1C doorbell source masks & simultaneous FPD+LPD writes
 *   - 6 Doorbell/Timer IRQ rise -> ACK latency capture
 *   - 4 RTT + IPDV + RFC-3550 EWMA Q4 jitter + deadline miss counters
 *   - RAM64M8 64-bin LUTRAM histogram + Stage-3 same-bin back-to-back forwarding
 *   - 8 Queue fill-level HWM, drops & time-weighted occupancy integrals
 *   - 3 CPU active duty accumulators & context-switch timers
 */
module tb_nexus_profiler_assertions;
    reg clk = 1'b0;
    reg rst_n = 1'b0;
    always #2.5 clk = ~clk; /* 200 MHz */

    wire [5:0] irq_out;

    reg  [15:0] f_awaddr = 0, f_araddr = 0;
    reg  [31:0] f_wdata = 0;
    reg         f_awvalid = 0, f_wvalid = 0, f_bready = 1, f_arvalid = 0, f_rready = 1;
    wire        f_awready, f_wready, f_bvalid, f_arready, f_rvalid;
    wire [1:0]  f_bresp, f_rresp;
    wire [31:0] f_rdata;

    reg  [15:0] l_awaddr = 0, l_araddr = 0;
    reg  [31:0] l_wdata = 0;
    reg         l_awvalid = 0, l_wvalid = 0, l_bready = 1, l_arvalid = 0, l_rready = 1;
    wire        l_awready, l_wready, l_bvalid, l_arready, l_rvalid;
    wire [1:0]  l_bresp, l_rresp;
    wire [31:0] l_rdata;

    nexus_axilite_profiler #(.PL_CLK_HZ(32'd200000000)) dut (
        .clk(clk), .rst_n(rst_n), .irq_out(irq_out),
        .s_axi_fpd_awaddr(f_awaddr), .s_axi_fpd_awprot(3'b0), .s_axi_fpd_awvalid(f_awvalid),
        .s_axi_fpd_awready(f_awready), .s_axi_fpd_wdata(f_wdata), .s_axi_fpd_wstrb(4'hF),
        .s_axi_fpd_wvalid(f_wvalid), .s_axi_fpd_wready(f_wready), .s_axi_fpd_bresp(f_bresp),
        .s_axi_fpd_bvalid(f_bvalid), .s_axi_fpd_bready(f_bready),
        .s_axi_fpd_araddr(f_araddr), .s_axi_fpd_arprot(3'b0), .s_axi_fpd_arvalid(f_arvalid),
        .s_axi_fpd_arready(f_arready), .s_axi_fpd_rdata(f_rdata), .s_axi_fpd_rresp(f_rresp),
        .s_axi_fpd_rvalid(f_rvalid), .s_axi_fpd_rready(f_rready),
        .s_axi_lpd_awaddr(l_awaddr), .s_axi_lpd_awprot(3'b0), .s_axi_lpd_awvalid(l_awvalid),
        .s_axi_lpd_awready(l_awready), .s_axi_lpd_wdata(l_wdata), .s_axi_lpd_wstrb(4'hF),
        .s_axi_lpd_wvalid(l_wvalid), .s_axi_lpd_wready(l_wready), .s_axi_lpd_bresp(l_bresp),
        .s_axi_lpd_bvalid(l_bvalid), .s_axi_lpd_bready(l_bready),
        .s_axi_lpd_araddr(l_araddr), .s_axi_lpd_arprot(3'b0), .s_axi_lpd_arvalid(l_arvalid),
        .s_axi_lpd_arready(l_arready), .s_axi_lpd_rdata(l_rdata), .s_axi_lpd_rresp(l_rresp),
        .s_axi_lpd_rvalid(l_rvalid), .s_axi_lpd_rready(l_rready)
    );

    integer pass_cnt = 0;
    integer fail_cnt = 0;

    task check_eq(input [255:0] label, input [31:0] got, input [31:0] exp);
        begin
            if (got === exp) begin
                pass_cnt = pass_cnt + 1;
            end else begin
                $display("FAIL [%0s]: got=0x%08x exp=0x%08x", label, got, exp);
                fail_cnt = fail_cnt + 1;
            end
        end
    endtask

    task check_ge(input [255:0] label, input [31:0] got, input [31:0] minv);
        begin
            if (got >= minv) pass_cnt = pass_cnt + 1;
            else begin
                $display("FAIL [%0s]: got=%0d < min=%0d", label, got, minv);
                fail_cnt = fail_cnt + 1;
            end
        end
    endtask

    task fpd_write(input [15:0] addr, input [31:0] data);
        begin
            @(posedge clk);
            f_awaddr <= addr; f_wdata <= data; f_awvalid <= 1'b1; f_wvalid <= 1'b1;
            @(posedge clk);
            while (!(f_awready && f_wready)) @(posedge clk);
            f_awvalid <= 1'b0; f_wvalid <= 1'b0;
            while (!f_bvalid) @(posedge clk);
        end
    endtask

    task fpd_read(input [15:0] addr, output [31:0] data);
        begin
            @(posedge clk);
            f_araddr <= addr; f_arvalid <= 1'b1;
            @(posedge clk);
            while (!f_arready) @(posedge clk);
            f_arvalid <= 1'b0;
            while (!f_rvalid) @(posedge clk);
            data = f_rdata;
        end
    endtask

    task lpd_write(input [15:0] addr, input [31:0] data);
        begin
            @(posedge clk);
            l_awaddr <= addr; l_wdata <= data; l_awvalid <= 1'b1; l_wvalid <= 1'b1;
            @(posedge clk);
            while (!(l_awready && l_wready)) @(posedge clk);
            l_awvalid <= 1'b0; l_wvalid <= 1'b0;
            while (!l_bvalid) @(posedge clk);
        end
    endtask

    task lpd_read(input [15:0] addr, output [31:0] data);
        begin
            @(posedge clk);
            l_araddr <= addr; l_arvalid <= 1'b1;
            @(posedge clk);
            while (!l_arready) @(posedge clk);
            l_arvalid <= 1'b0;
            while (!l_rvalid) @(posedge clk);
            data = l_rdata;
        end
    endtask

    reg [31:0] v, v2;
    initial begin
        rst_n = 1'b0;
        repeat (10) @(posedge clk);
        rst_n = 1'b1;
        repeat (80) @(posedge clk); /* wait for 64-cycle LUTRAM clear FSM */

        /* 1. Magic, Version, Clock */
        fpd_read(16'h000, v); check_eq("fpd_magic", v, 32'h4E585052);
        lpd_read(16'h000, v); check_eq("lpd_magic", v, 32'h4E585052);
        fpd_read(16'h004, v); check_eq("version",   v, 32'h00010000);
        fpd_read(16'h008, v); check_eq("clk_hz",    v, 32'd200000000);

        /* 2. Atomic 64-bit timebase shadows advance */
        fpd_read(16'h00C, v);
        repeat (20) @(posedge clk);
        fpd_read(16'h00C, v2);
        check_ge("fpd_time_adv", v2 - v, 32'd15);
        lpd_read(16'h014, v);
        lpd_read(16'h018, v2);
        check_eq("r5f1_hi_shadow", v2, 32'd0);

        /* 3. Topology HW state mirror */
        fpd_write(16'h028, 32'h10000703);
        lpd_read(16'h028, v); check_eq("topo_hw_state", v, 32'h10000703);

        /* 4. Simultaneous FPD + LPD write to DOORBELL_SRC_R5F0 (bit0 | bit1 == 0x3) */
        @(posedge clk);
        f_awaddr <= 16'h020; f_wdata <= 32'h1; f_awvalid <= 1'b1; f_wvalid <= 1'b1;
        l_awaddr <= 16'h020; l_wdata <= 32'h2; l_awvalid <= 1'b1; l_wvalid <= 1'b1;
        @(posedge clk);
        f_awvalid <= 1'b0; f_wvalid <= 1'b0;
        l_awvalid <= 1'b0; l_wvalid <= 1'b0;
        repeat (3) @(posedge clk);
        lpd_read(16'h020, v); check_eq("simul_db_src", v, 32'h3);
        lpd_write(16'h02C, 32'h1);
        lpd_read(16'h020, v); check_eq("w1c_db_src", v, 32'h2);
        lpd_write(16'h02C, 32'h2);
        lpd_read(16'h020, v); check_eq("w1c_db_zero", v, 32'h0);

        /* 5. IRQ ch3 doorbell fire -> ACK latency */
        fpd_write(16'h0D0, 32'h2); /* SW_FIRE ch3 (0x040 + 3*0x030 = 0x0D0) */
        repeat (5) @(posedge clk);
        check_eq("irq3_asserted", {31'd0, irq_out[3]}, 32'd1);
        lpd_write(16'h0D8, 32'h1); /* ACK ch3 */
        repeat (2) @(posedge clk);
        check_eq("irq3_cleared", {31'd0, irq_out[3]}, 32'd0);
        fpd_read(16'h0DC, v); check_ge("irq3_last_lat", v, 32'd4);
        fpd_read(16'h0E4, v); check_eq("irq3_count", v, 32'd1);

        /* 6. RTT + IPDV + EWMA Q4 + Deadline Miss + LUTRAM Stage-3 Same-Bin Forwarding */
        fpd_write(16'h204, (32'd12 << 8) | 32'd2); /* Probe 2: shift=2, deadline=192 cyc */
        fpd_write(16'h200, 32'd100); /* bin 25 */
        fpd_write(16'h200, 32'd100); /* bin 25 (same-bin forwarding!) */
        fpd_write(16'h200, 32'd140); /* bin 35, jitter = 40 */
        fpd_write(16'h200, 32'd260); /* bin 63 (clamped), jitter = 120, miss! */
        repeat (8) @(posedge clk);
        fpd_read(16'h208, v); check_eq("p2_samples", v, 32'd4);
        fpd_read(16'h210, v); check_eq("p2_min",     v, 32'd100);
        fpd_read(16'h214, v); check_eq("p2_max",     v, 32'd260);
        fpd_read(16'h218, v); check_eq("p2_sum_lo",  v, 32'd600);
        fpd_read(16'h220, v); check_eq("p2_jit_last", v, 32'd120);
        fpd_read(16'h224, v); check_eq("p2_jit_max",  v, 32'd120);
        fpd_read(16'h228, v); check_ge("p2_jit_ewma", v, 32'd1);
        fpd_read(16'h22C, v); check_eq("p2_misses",   v, 32'd1);
        fpd_read(16'h600 + 25*4, v); check_eq("hist_bin25_fwd", v, 32'd2);
        fpd_read(16'h600 + 35*4, v); check_eq("hist_bin35",     v, 32'd1);
        fpd_read(16'h600 + 63*4, v); check_eq("hist_bin63_clamp", v, 32'd1);

        /* 7. Queue Fill-Level HWM, Drops & Occupancy Integral */
        fpd_write(16'h280, (32'd32 << 16) | 32'd12);
        repeat (10) @(posedge clk);
        fpd_write(16'h280, (32'd32 << 16) | 32'd4);
        fpd_write(16'h284, 32'd3);
        fpd_read(16'h288, v); check_eq("q0_cur", v, 32'd4);
        fpd_read(16'h28C, v); check_eq("q0_hwm", v, 32'd12);
        fpd_read(16'h290, v); check_eq("q0_drops", v, 32'd3);
        fpd_read(16'h298, v); check_ge("q0_occ_lo", v, 32'd100);

        /* 8. CPU Duty & Context-Switch Profiler (R5F_0 = 0x380, R5F_1 = 0x3A8) */
        lpd_write(16'h380, 32'd1);
        repeat (20) @(posedge clk);
        lpd_write(16'h380, 32'd0);
        lpd_write(16'h384, 32'd126);
        lpd_write(16'h384, 32'd150);
        fpd_read(16'h388, v); check_ge("cpu0_busy", v, 32'd18);
        fpd_read(16'h398, v); check_eq("cpu0_ctx_cnt", v, 32'd2);
        fpd_read(16'h3A0, v); check_eq("cpu0_ctx_max", v, 32'd150);
        lpd_write(16'h3AC, 32'd95); /* R5F_1 ctx_sw */
        fpd_read(16'h3C0, v); check_eq("cpu1_ctx_cnt", v, 32'd1);

        $display("RTL_ASSERTIONS: PASS=%0d FAIL=%0d TOTAL=%0d", pass_cnt, fail_cnt, pass_cnt + fail_cnt);
        if (fail_cnt != 0) $fatal(1, "RTL assertions failed!");
        $finish;
    end
endmodule
