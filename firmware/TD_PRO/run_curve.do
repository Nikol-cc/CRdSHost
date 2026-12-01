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
vlog -work work Z:/AI_TEST/TD_PRO/SRC/rtl/crds_curve_generator.v
vlog -work work Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_curve.v

vsim -t ps -voptargs=+acc work.tb_crds_curve

view wave
add wave -divider {Control}
add wave sim:/tb_crds_curve/clk
add wave sim:/tb_crds_curve/rst_n
add wave sim:/tb_crds_curve/start
add wave sim:/tb_crds_curve/busy
add wave sim:/tb_crds_curve/done
add wave -divider {Decay curve}
add wave -radix unsigned sim:/tb_crds_curve/sample_index
add wave sim:/tb_crds_curve/sample_valid
add wave -radix decimal sim:/tb_crds_curve/fitted_sample_q20

run -all
wave zoom full
