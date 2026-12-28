// SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
`timescale 1ns / 1ps
/*
 * NEXUS-RT — 32 KiB True-Dual-Port AXI4-Lite BRAM (8192 x 32-bit words, RAMB36E2)
 * Port A (s_axi_a): Cortex-A53 FPD (0xA004_0000 / 0xA005_0000)
 * Port B (s_axi_b): Cortex-R5F LPD (0x8001_0000 / 0x8002_0000)
 */
module nexus_tdp_bram32k (
    (* X_INTERFACE_INFO = "xilinx.com:signal:clock:1.0 clk CLK" *)
    (* X_INTERFACE_PARAMETER = "ASSOCIATED_BUSIF s_axi_a:s_axi_b, ASSOCIATED_RESET rst_n" *)
    input  wire        clk,
    (* X_INTERFACE_INFO = "xilinx.com:signal:reset:1.0 rst_n RST" *)
    (* X_INTERFACE_PARAMETER = "POLARITY ACTIVE_LOW" *)
    input  wire        rst_n,

    /* AXI4-Lite Port A */
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a AWADDR" *)
    (* X_INTERFACE_PARAMETER = "PROTOCOL AXI4LITE, DATA_WIDTH 32, ADDR_WIDTH 15" *)
    input  wire [14:0] s_axi_a_awaddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a AWPROT" *)
    input  wire [2:0]  s_axi_a_awprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a AWVALID" *)
    input  wire        s_axi_a_awvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a AWREADY" *)
    output wire        s_axi_a_awready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a WDATA" *)
    input  wire [31:0] s_axi_a_wdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a WSTRB" *)
    input  wire [3:0]  s_axi_a_wstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a WVALID" *)
    input  wire        s_axi_a_wvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a WREADY" *)
    output wire        s_axi_a_wready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a BRESP" *)
    output wire [1:0]  s_axi_a_bresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a BVALID" *)
    output reg         s_axi_a_bvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a BREADY" *)
    input  wire        s_axi_a_bready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a ARADDR" *)
    input  wire [14:0] s_axi_a_araddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a ARPROT" *)
    input  wire [2:0]  s_axi_a_arprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a ARVALID" *)
    input  wire        s_axi_a_arvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a ARREADY" *)
    output wire        s_axi_a_arready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a RDATA" *)
    output reg  [31:0] s_axi_a_rdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a RRESP" *)
    output wire [1:0]  s_axi_a_rresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a RVALID" *)
    output reg         s_axi_a_rvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_a RREADY" *)
    input  wire        s_axi_a_rready,

    /* AXI4-Lite Port B */
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b AWADDR" *)
    (* X_INTERFACE_PARAMETER = "PROTOCOL AXI4LITE, DATA_WIDTH 32, ADDR_WIDTH 15" *)
    input  wire [14:0] s_axi_b_awaddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b AWPROT" *)
    input  wire [2:0]  s_axi_b_awprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b AWVALID" *)
    input  wire        s_axi_b_awvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b AWREADY" *)
    output wire        s_axi_b_awready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b WDATA" *)
    input  wire [31:0] s_axi_b_wdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b WSTRB" *)
    input  wire [3:0]  s_axi_b_wstrb,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b WVALID" *)
    input  wire        s_axi_b_wvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b WREADY" *)
    output wire        s_axi_b_wready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b BRESP" *)
    output wire [1:0]  s_axi_b_bresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b BVALID" *)
    output reg         s_axi_b_bvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b BREADY" *)
    input  wire        s_axi_b_bready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b ARADDR" *)
    input  wire [14:0] s_axi_b_araddr,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b ARPROT" *)
    input  wire [2:0]  s_axi_b_arprot,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b ARVALID" *)
    input  wire        s_axi_b_arvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b ARREADY" *)
    output wire        s_axi_b_arready,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b RDATA" *)
    output reg  [31:0] s_axi_b_rdata,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b RRESP" *)
    output wire [1:0]  s_axi_b_rresp,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b RVALID" *)
    output reg         s_axi_b_rvalid,
    (* X_INTERFACE_INFO = "xilinx.com:interface:aximm:1.0 s_axi_b RREADY" *)
    input  wire        s_axi_b_rready
);
    assign s_axi_a_awready = ~s_axi_a_bvalid;
    assign s_axi_a_wready  = ~s_axi_a_bvalid;
    assign s_axi_a_bresp   = 2'b00;
    assign s_axi_a_arready = ~s_axi_a_rvalid;
    assign s_axi_a_rresp   = 2'b00;

    assign s_axi_b_awready = ~s_axi_b_bvalid;
    assign s_axi_b_wready  = ~s_axi_b_bvalid;
    assign s_axi_b_bresp   = 2'b00;
    assign s_axi_b_arready = ~s_axi_b_rvalid;
    assign s_axi_b_rresp   = 2'b00;

    wire a_wr = s_axi_a_awvalid && s_axi_a_wvalid && !s_axi_a_bvalid;
    wire a_rd = s_axi_a_arvalid && !s_axi_a_rvalid;
    wire b_wr = s_axi_b_awvalid && s_axi_b_wvalid && !s_axi_b_bvalid;
    wire b_rd = s_axi_b_arvalid && !s_axi_b_rvalid;

    wire [12:0] a_addr = a_wr ? s_axi_a_awaddr[14:2] : s_axi_a_araddr[14:2];
    wire [12:0] b_addr = b_wr ? s_axi_b_awaddr[14:2] : s_axi_b_araddr[14:2];

    wire [31:0] a_dout, b_dout;
    reg         a_rd_d, b_rd_d;

    xpm_memory_tdpram #(
        .ADDR_WIDTH_A(13), .ADDR_WIDTH_B(13),
        .BYTE_WRITE_WIDTH_A(8), .BYTE_WRITE_WIDTH_B(8),
        .MEMORY_PRIMITIVE("block"),
        .MEMORY_SIZE(262144),
        .READ_DATA_WIDTH_A(32), .READ_DATA_WIDTH_B(32),
        .READ_LATENCY_A(1), .READ_LATENCY_B(1),
        .WRITE_DATA_WIDTH_A(32), .WRITE_DATA_WIDTH_B(32),
        .WRITE_MODE_A("read_first"), .WRITE_MODE_B("read_first")
    ) u_bram (
        .clka(clk), .rsta(~rst_n), .ena(a_wr || a_rd), .regcea(1'b1),
        .wea(a_wr ? s_axi_a_wstrb : 4'b0000), .addra(a_addr), .dina(s_axi_a_wdata), .douta(a_dout),
        .injectsbiterra(1'b0), .injectdbiterra(1'b0),
        .clkb(clk), .rstb(~rst_n), .enb(b_wr || b_rd), .regceb(1'b1),
        .web(b_wr ? s_axi_b_wstrb : 4'b0000), .addrb(b_addr), .dinb(s_axi_b_wdata), .doutb(b_dout),
        .injectsbiterrb(1'b0), .injectdbiterrb(1'b0),
        .sleep(1'b0)
    );

    always @(posedge clk) begin
        if (!rst_n) begin
            s_axi_a_bvalid <= 1'b0; s_axi_a_rvalid <= 1'b0; s_axi_a_rdata <= 32'd0; a_rd_d <= 1'b0;
            s_axi_b_bvalid <= 1'b0; s_axi_b_rvalid <= 1'b0; s_axi_b_rdata <= 32'd0; b_rd_d <= 1'b0;
        end else begin
            if (s_axi_a_bvalid && s_axi_a_bready) s_axi_a_bvalid <= 1'b0;
            if (a_wr) s_axi_a_bvalid <= 1'b1;
            if (s_axi_a_rvalid && s_axi_a_rready) s_axi_a_rvalid <= 1'b0;
            a_rd_d <= a_rd;
            if (a_rd_d) begin
                s_axi_a_rdata  <= a_dout;
                s_axi_a_rvalid <= 1'b1;
            end

            if (s_axi_b_bvalid && s_axi_b_bready) s_axi_b_bvalid <= 1'b0;
            if (b_wr) s_axi_b_bvalid <= 1'b1;
            if (s_axi_b_rvalid && s_axi_b_rready) s_axi_b_rvalid <= 1'b0;
            b_rd_d <= b_rd;
            if (b_rd_d) begin
                s_axi_b_rdata  <= b_dout;
                s_axi_b_rvalid <= 1'b1;
            end
        end
    end
endmodule
