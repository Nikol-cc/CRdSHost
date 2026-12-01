transcript on
set env(MGLS_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}
set env(LM_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}
if {![info exists NM_ITERATIONS]} {
    set NM_ITERATIONS 1
}
cd Z:/AI_TEST/TD_PRO

if {[file exists work_stream]} {
    vdel -lib work_stream -all
}
vlib work_stream
vmap work_stream work_stream

vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_exp_lut.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_signed_divider.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_objective.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_nelder_mead.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_calc.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_accum.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_trace_buffer.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/rtl/crds_stream_top.v
vlog -work work_stream Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_stream_top.v

vsim -t ps -voptargs=+acc -gNM_ITERATIONS=$NM_ITERATIONS work_stream.tb_crds_stream_top
view wave
add wave -divider {Acquisition}
add wave sim:/tb_crds_stream_top/clk
add wave sim:/tb_crds_stream_top/capture_start
add wave sim:/tb_crds_stream_top/sample_valid
add wave sim:/tb_crds_stream_top/sample_ready
add wave -radix unsigned sim:/tb_crds_stream_top/sample_count
add wave sim:/tb_crds_stream_top/busy
add wave -divider {Results}
add wave sim:/tb_crds_stream_top/trace_result_valid
add wave -radix unsigned sim:/tb_crds_stream_top/trace_wavelength_index
add wave -radix decimal sim:/tb_crds_stream_top/trace_tau_us_q20
add wave -radix decimal sim:/tb_crds_stream_top/trace_lambda_nano_cm_inv
add wave sim:/tb_crds_stream_top/mean_valid
add wave -radix unsigned sim:/tb_crds_stream_top/mean_wavelength_index
add wave -radix decimal sim:/tb_crds_stream_top/mean_lambda_nano_cm_inv

run -all
wave zoom full
