transcript on

set env(MGLS_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}
set env(LM_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}

cd Z:/AI_TEST/TD_PRO

if {[file exists work_top_full]} {
    vdel -lib work_top_full -all
}
vlib work_top_full
vmap work_top_full work_top_full

vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_exp_lut.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_signed_divider.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_objective.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_nelder_mead.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_calc.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_accum.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_preset_rom.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/rtl/crds_fpga_top.v
vlog -work work_top_full Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_fpga_top.v

vsim -t ps -voptargs=+acc -gNM_ITERATIONS=160 work_top_full.tb_crds_fpga_top

view wave
add wave -divider {Top control}
add wave sim:/tb_crds_fpga_top/clk
add wave sim:/tb_crds_fpga_top/rst_n
add wave sim:/tb_crds_fpga_top/start
add wave sim:/tb_crds_fpga_top/busy
add wave sim:/tb_crds_fpga_top/all_done
add wave -divider
add wave -divider {Per trace result}
add wave sim:/tb_crds_fpga_top/result_valid
add wave -radix unsigned sim:/tb_crds_fpga_top/result_trace_index
add wave -radix unsigned sim:/tb_crds_fpga_top/result_wavelength_index
add wave -radix unsigned sim:/tb_crds_fpga_top/result_repeat_index
add wave -radix decimal sim:/tb_crds_fpga_top/result_tau_us_q20
add wave -radix decimal sim:/tb_crds_fpga_top/result_lambda_nano_cm_inv
add wave -divider {Ten-trace means}
add wave sim:/tb_crds_fpga_top/mean_valid
add wave -radix unsigned sim:/tb_crds_fpga_top/mean_wavelength_index
add wave -radix decimal sim:/tb_crds_fpga_top/mean_lambda_nano_cm_inv
add wave -radix decimal sim:/tb_crds_fpga_top/mean_lambda_0_nano_cm_inv
add wave -radix decimal sim:/tb_crds_fpga_top/mean_lambda_1_nano_cm_inv
add wave -radix decimal sim:/tb_crds_fpga_top/mean_lambda_2_nano_cm_inv

run -all
wave zoom full
