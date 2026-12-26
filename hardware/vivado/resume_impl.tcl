set build_dir "F:/vivado_tmp_nexus_20261226"
set prj_dir   "$build_dir/p"
set pkg_dir   "C:/Users/LahouagueNizar/workspace/20261226_Architecture_Benchmark/hardware/package"
set rpt_dir   "C:/Users/LahouagueNizar/workspace/20261226_Architecture_Benchmark/docs/assets/reports"

open_project "$prj_dir/nexus_pl.xpr"
set_param general.maxThreads 8
reset_run impl_1
launch_runs impl_1 -to_step write_bitstream -jobs 8
wait_on_run impl_1
if {[get_property PROGRESS [get_runs impl_1]] ne "100%"} {
    error "nexus_pl impl_1 failed!"
}

set wns [get_property STATS.WNS [get_runs impl_1]]
set whs [get_property STATS.WHS [get_runs impl_1]]
set tns [get_property STATS.TNS [get_runs impl_1]]
puts "INFO: nexus_pl Implementation @ 200 MHz done: WNS = $wns ns, TNS = $tns ns, WHS = $whs ns"

open_run impl_1
report_timing_summary -delay_type max -report_unconstrained -check_timing_verbose -max_paths 10 -file "$rpt_dir/nexus_timing_summary.rpt"
report_utilization -file "$rpt_dir/nexus_utilization.rpt"

if {$wns < 0.0} {
    error "Timing failed: WNS ($wns ns) < 0.0 ns!"
}

file copy -force "$prj_dir/nexus_pl.runs/impl_1/nexus_bd_wrapper.bit" "$build_dir/nexus_rt_arch.bit"
file copy -force "$prj_dir/nexus_pl.runs/impl_1/nexus_bd_wrapper.bit" "$pkg_dir/nexus_rt_arch.bit"
write_hw_platform -fixed -include_bit -force -file "$pkg_dir/nexus_rt_arch.xsa"
puts "SUCCESS: Exported nexus_rt_arch.bit/.xsa and reports @ 200 MHz (WNS=$wns ns, TNS=$tns ns, WHS=$whs ns)"
exit
