transcript on

set env(MGLS_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}
set env(LM_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}

cd Z:/AI_TEST/TD_PRO

if {[file exists work]} {
    vdel -lib work -all
}
vlib work
vmap work work

vlog -work work Z:/AI_TEST/TD_PRO/SRC/rtl/crds_exp_lut.v
vlog -work work Z:/AI_TEST/TD_PRO/SRC/rtl/crds_signed_divider.v
vlog -work work Z:/AI_TEST/TD_PRO/SRC/rtl/crds_objective.v
vlog -work work Z:/AI_TEST/TD_PRO/SRC/rtl/crds_nelder_mead.v
vlog -work work Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_calc.v
vlog -work work Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_accum.v
vlog -work work Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_fpga.v

vsim -t ps -voptargs=+acc work.tb_crds_fpga

view wave
add wave -divider {Test control}
add wave sim:/tb_crds_fpga/clk
add wave sim:/tb_crds_fpga/rst_n
add wave -radix unsigned sim:/tb_crds_fpga/trace_id
add wave -radix unsigned sim:/tb_crds_fpga/wavelength_index
add wave -divider {Exponential fitting}
add wave sim:/tb_crds_fpga/nm_busy
add wave sim:/tb_crds_fpga/nm_done
add wave -radix decimal sim:/tb_crds_fpga/iteration_count
add wave -radix decimal sim:/tb_crds_fpga/best_log_tau_q20
add wave -radix decimal sim:/tb_crds_fpga/tau_us_q20
add wave -divider {Lambda result}
add wave sim:/tb_crds_fpga/lambda_done
add wave -radix decimal sim:/tb_crds_fpga/lambda_nano
add wave sim:/tb_crds_fpga/mean_valid
add wave -radix unsigned sim:/tb_crds_fpga/mean_wavelength_index
add wave -radix decimal sim:/tb_crds_fpga/mean_lambda_nano

run -all
wave zoom full
