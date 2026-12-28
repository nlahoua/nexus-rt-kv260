# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
# NEXUS-RT — Vivado 2026.2 Block Design, Synth, Impl @ 200.000 MHz (Scratch on F:!)
#   M_AXI_HPM0_FPD -> nexus_axilite_profiler (0xA001_0000, 64K), BRAM_CH0 (0xA004_0000, 32K), BRAM_CH1 (0xA005_0000, 32K)
#   M_AXI_HPM0_LPD -> nexus_axilite_profiler (0x8000_0000, 64K), BRAM_CH0 (0x8001_0000, 32K), BRAM_CH1 (0x8002_0000, 32K)

set viv_dir   [file normalize [file dirname [info script]]]
set hw_dir    [file normalize "$viv_dir/.."]
set root_dir  [file normalize "$hw_dir/.."]
set build_dir "F:/vivado_tmp_nexus_20261226"
set prj_dir   "$build_dir/p"
set pkg_dir   [file normalize "$hw_dir/package"]
set rpt_dir   [file normalize "$root_dir/docs/assets/reports"]
set xdc_file  [file normalize "$viv_dir/nexus_kv260.xdc"]

set target_mhz 200
file mkdir $build_dir
file mkdir $pkg_dir
file mkdir $rpt_dir

set vivado_bin_root [file normalize [file join $::env(XILINX_VIVADO) "data/xhub/boards/XilinxBoardStore/boards"]]
if {[file isdirectory $vivado_bin_root]} {
    set_param board.repoPaths [list $vivado_bin_root]
}

set prj_name "nexus_pl"
create_project $prj_name $prj_dir -part xck26-sfvc784-2LV-c -force
set_property XPM_LIBRARIES {XPM_MEMORY} [current_project]

set kv_board [lindex [get_board_parts -quiet -latest_file_version *kv260_som*] 0]
if {$kv_board ne ""} {
    puts "INFO: Using board part: $kv_board"
    set_property board_part $kv_board [current_project]
}

add_files -norecurse [list \
    "$hw_dir/rtl/nexus_hist_lutram64.v" \
    "$hw_dir/rtl/nexus_tdp_bram32k.v" \
    "$hw_dir/rtl/nexus_axilite_profiler.v" \
]
add_files -fileset constrs_1 -norecurse $xdc_file
update_compile_order -fileset sources_1

set bd_name "nexus_bd"
create_bd_design $bd_name

set ps_ip [create_bd_cell -type ip -vlnv xilinx.com:ip:zynq_ultra_ps_e zynq_ultra_ps_e_0]
if {$kv_board ne ""} {
    apply_bd_automation -rule xilinx.com:bd_rule:zynq_ultra_ps_e -config {apply_board_preset "1"} $ps_ip
}

set_property -dict [list \
    CONFIG.PSU__USE__M_AXI_GP0 {1} \
    CONFIG.PSU__MAXIGP0__DATA_WIDTH {32} \
    CONFIG.PSU__USE__M_AXI_GP1 {0} \
    CONFIG.PSU__USE__M_AXI_GP2 {1} \
    CONFIG.PSU__MAXIGP2__DATA_WIDTH {32} \
    CONFIG.PSU__USE__S_AXI_ACP {0} \
    CONFIG.PSU__USE__IRQ0 {1} \
    CONFIG.PSU__FPGA_PL0_ENABLE {1} \
    CONFIG.PSU__CRL_APB__PL0_REF_CTRL__FREQMHZ $target_mhz \
] $ps_ip

set rst_ip  [create_bd_cell -type ip -vlnv xilinx.com:ip:proc_sys_reset proc_sys_reset_0]
set prof_ip [create_bd_cell -type module -reference nexus_axilite_profiler nexus_prof_0]
set_property CONFIG.PL_CLK_HZ [expr {$target_mhz * 1000000}] $prof_ip
set bram0   [create_bd_cell -type module -reference nexus_tdp_bram32k nexus_bram_ch0]
set bram1   [create_bd_cell -type module -reference nexus_tdp_bram32k nexus_bram_ch1]

set ic_fpd [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_interconnect axi_ic_fpd]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {3}] $ic_fpd

set ic_lpd [create_bd_cell -type ip -vlnv xilinx.com:ip:axi_interconnect axi_ic_lpd]
set_property -dict [list CONFIG.NUM_SI {1} CONFIG.NUM_MI {3}] $ic_lpd

set clk_pin [get_bd_pins zynq_ultra_ps_e_0/pl_clk0]
connect_bd_net $clk_pin \
    [get_bd_pins proc_sys_reset_0/slowest_sync_clk] \
    [get_bd_pins zynq_ultra_ps_e_0/maxihpm0_fpd_aclk] \
    [get_bd_pins zynq_ultra_ps_e_0/maxihpm0_lpd_aclk] \
    [get_bd_pins axi_ic_fpd/ACLK] \
    [get_bd_pins axi_ic_fpd/S00_ACLK] \
    [get_bd_pins axi_ic_fpd/M00_ACLK] \
    [get_bd_pins axi_ic_fpd/M01_ACLK] \
    [get_bd_pins axi_ic_fpd/M02_ACLK] \
    [get_bd_pins axi_ic_lpd/ACLK] \
    [get_bd_pins axi_ic_lpd/S00_ACLK] \
    [get_bd_pins axi_ic_lpd/M00_ACLK] \
    [get_bd_pins axi_ic_lpd/M01_ACLK] \
    [get_bd_pins axi_ic_lpd/M02_ACLK] \
    [get_bd_pins nexus_prof_0/clk] \
    [get_bd_pins nexus_bram_ch0/clk] \
    [get_bd_pins nexus_bram_ch1/clk]

connect_bd_net [get_bd_pins zynq_ultra_ps_e_0/pl_resetn0] [get_bd_pins proc_sys_reset_0/ext_reset_in]
set rst_pin [get_bd_pins proc_sys_reset_0/peripheral_aresetn]
connect_bd_net $rst_pin \
    [get_bd_pins axi_ic_fpd/ARESETN] \
    [get_bd_pins axi_ic_fpd/S00_ARESETN] \
    [get_bd_pins axi_ic_fpd/M00_ARESETN] \
    [get_bd_pins axi_ic_fpd/M01_ARESETN] \
    [get_bd_pins axi_ic_fpd/M02_ARESETN] \
    [get_bd_pins axi_ic_lpd/ARESETN] \
    [get_bd_pins axi_ic_lpd/S00_ARESETN] \
    [get_bd_pins axi_ic_lpd/M00_ARESETN] \
    [get_bd_pins axi_ic_lpd/M01_ARESETN] \
    [get_bd_pins axi_ic_lpd/M02_ARESETN] \
    [get_bd_pins nexus_prof_0/rst_n] \
    [get_bd_pins nexus_bram_ch0/rst_n] \
    [get_bd_pins nexus_bram_ch1/rst_n]

connect_bd_intf_net [get_bd_intf_pins zynq_ultra_ps_e_0/M_AXI_HPM0_FPD] [get_bd_intf_pins axi_ic_fpd/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins axi_ic_fpd/M00_AXI] [get_bd_intf_pins nexus_prof_0/s_axi_fpd]
connect_bd_intf_net [get_bd_intf_pins axi_ic_fpd/M01_AXI] [get_bd_intf_pins nexus_bram_ch0/s_axi_a]
connect_bd_intf_net [get_bd_intf_pins axi_ic_fpd/M02_AXI] [get_bd_intf_pins nexus_bram_ch1/s_axi_a]

connect_bd_intf_net [get_bd_intf_pins zynq_ultra_ps_e_0/M_AXI_HPM0_LPD] [get_bd_intf_pins axi_ic_lpd/S00_AXI]
connect_bd_intf_net [get_bd_intf_pins axi_ic_lpd/M00_AXI] [get_bd_intf_pins nexus_prof_0/s_axi_lpd]
connect_bd_intf_net [get_bd_intf_pins axi_ic_lpd/M01_AXI] [get_bd_intf_pins nexus_bram_ch0/s_axi_b]
connect_bd_intf_net [get_bd_intf_pins axi_ic_lpd/M02_AXI] [get_bd_intf_pins nexus_bram_ch1/s_axi_b]

connect_bd_net [get_bd_pins nexus_prof_0/irq_out] [get_bd_pins zynq_ultra_ps_e_0/pl_ps_irq0]

proc map_seg {path offset range} {
    set sseg [get_bd_addr_segs $path]
    if {$sseg eq ""} { error "Address segment not found: $path" }
    assign_bd_address -target_address_space [get_bd_addr_spaces zynq_ultra_ps_e_0/Data] $sseg -offset $offset -range $range
    puts "INFO: Mapped $path -> $offset ($range)"
}
map_seg "/nexus_prof_0/s_axi_fpd/reg0"     0xA0010000 64K
map_seg "/nexus_bram_ch0/s_axi_a/reg0"     0xA0040000 32K
map_seg "/nexus_bram_ch1/s_axi_a/reg0"     0xA0050000 32K
map_seg "/nexus_prof_0/s_axi_lpd/reg0"     0x80000000 64K
map_seg "/nexus_bram_ch0/s_axi_b/reg0"     0x80010000 32K
map_seg "/nexus_bram_ch1/s_axi_b/reg0"     0x80020000 32K

assign_bd_address
save_bd_design
validate_bd_design

set bd_file [get_files ${bd_name}.bd]
set_property synth_checkpoint_mode None $bd_file
make_wrapper -files $bd_file -top
add_files -norecurse [file normalize "$prj_dir/${prj_name}.gen/sources_1/bd/${bd_name}/hdl/${bd_name}_wrapper.v"]
set_property top ${bd_name}_wrapper [current_fileset]
update_compile_order -fileset sources_1

set_param general.maxThreads 8
launch_runs synth_1 -jobs 8
wait_on_run synth_1
if {[get_property PROGRESS [get_runs synth_1]] ne "100%"} {
    error "nexus_pl Synthesis failed!"
}

launch_runs impl_1 -to_step write_bitstream -jobs 8
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] ne "100%"} {
    error "nexus_pl Implementation/Bitstream failed!"
}

set wns [get_property STATS.WNS [get_runs impl_1]]
set whs [get_property STATS.WHS [get_runs impl_1]]
set tns [get_property STATS.TNS [get_runs impl_1]]
puts "INFO: nexus_pl Implementation @ ${target_mhz} MHz done: WNS = $wns ns, TNS = $tns ns, WHS = $whs ns"

open_run impl_1
report_timing_summary -delay_type max -report_unconstrained -check_timing_verbose -max_paths 10 -file "$rpt_dir/nexus_timing_summary.rpt"
report_utilization -file "$rpt_dir/nexus_utilization.rpt"

if {$wns < 0.0} {
    error "Timing failed: WNS ($wns ns) < 0.0 ns!"
}

file copy -force "$prj_dir/${prj_name}.runs/impl_1/${bd_name}_wrapper.bit" "$build_dir/nexus_rt_arch.bit"
file copy -force "$prj_dir/${prj_name}.runs/impl_1/${bd_name}_wrapper.bit" "$pkg_dir/nexus_rt_arch.bit"
write_hw_platform -fixed -include_bit -force -file "$pkg_dir/nexus_rt_arch.xsa"
puts "SUCCESS: Exported nexus_rt_arch.bit/.xsa and reports @ ${target_mhz} MHz (WNS=$wns ns, TNS=$tns ns, WHS=$whs ns)"
exit
