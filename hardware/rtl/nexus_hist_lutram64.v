// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
`timescale 1ns / 1ps
/*
 * NEXUS-RT — 64-Bin Hardware Latency Histogrammer (200 MHz RAM64M8 LUTRAM + 3-Stage Pipeline)
 * Dedicated reset-free synchronous write block for clean Vivado distributed LUTRAM inference.
 * Stage-3 same-bin forwarding prevents lost increments on back-to-back identical samples.
 */
module nexus_hist_lutram64 (
    input  wire        clk,
    input  wire        rst_n,
    input  wire        clear,
    input  wire [3:0]  bin_shift,
    input  wire        sample_valid,
    input  wire [31:0] sample_cycles,
    input  wire [5:0]  rd_addr,
    output wire [31:0] rd_data
);
    (* ram_style = "distributed" *) reg [31:0] h_bins [0:63];

    integer i;
    initial begin
        for (i = 0; i < 64; i = i + 1)
            h_bins[i] = 32'd0;
    end

    reg        clr_active;
    reg [5:0]  clr_idx;

    wire [31:0] shifted = sample_cycles >> bin_shift;
    wire [5:0]  wr_bin  = (shifted >= 32'd63) ? 6'd63 : shifted[5:0];

    reg        s1_valid;
    reg [5:0]  s1_bin;

    reg        s2_valid;
    reg [5:0]  s2_bin;
    reg [31:0] s2_cur;

    wire        ram_we    = clr_active || s2_valid;
    wire [5:0]  ram_waddr = clr_active ? clr_idx : s2_bin;
    wire [31:0] ram_wdata = clr_active ? 32'd0   : (s2_cur + 32'd1);

    always @(posedge clk) begin
        if (ram_we)
            h_bins[ram_waddr] <= ram_wdata;
    end

    assign rd_data = h_bins[rd_addr];

    always @(posedge clk) begin
        if (!rst_n || clear) begin
            clr_active <= 1'b1;
            clr_idx    <= 6'd0;
            s1_valid   <= 1'b0;
            s1_bin     <= 6'd0;
            s2_valid   <= 1'b0;
            s2_bin     <= 6'd0;
            s2_cur     <= 32'd0;
        end else if (clr_active) begin
            s1_valid <= 1'b0;
            s2_valid <= 1'b0;
            if (clr_idx == 6'd63)
                clr_active <= 1'b0;
            else
                clr_idx <= clr_idx + 6'd1;
        end else begin
            /* Stage 1 */
            s1_valid <= sample_valid;
            s1_bin   <= wr_bin;

            /* Stage 2 with same-bin forwarding from Stage 3 */
            s2_valid <= s1_valid;
            s2_bin   <= s1_bin;
            s2_cur   <= (s2_valid && s2_bin == s1_bin) ? (s2_cur + 32'd1) : h_bins[s1_bin];
        end
    end
endmodule
