transcript on
set env(MGLS_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}
set env(LM_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}
cd Z:/AI_TEST/TD_PRO

if {[file exists work_adc16]} {
    vdel -lib work_adc16 -all
}
vlib work_adc16
vmap work_adc16 work_adc16

vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_adc16_to_q20.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_exp_lut.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_signed_divider.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_objective.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_nelder_mead.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_calc.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_accum.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_trace_buffer.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_stream_top.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/rtl/crds_adc16_stream_top.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_adc16_to_q20.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_adc16_stream_top.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_parameters.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_physical_parameters.v
vlog -work work_adc16 Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_signed_divider.v

vsim -onfinish stop -t ps work_adc16.tb_crds_signed_divider
run -all

vsim -onfinish stop -t ps work_adc16.tb_crds_adc16_to_q20
run -all

vsim -onfinish stop -t ps -voptargs=+acc work_adc16.tb_crds_adc16_stream_top
run -all

vsim -onfinish stop -t ps work_adc16.tb_crds_parameters
run -all

vsim -onfinish stop -t ps work_adc16.tb_crds_physical_parameters
run -all
quit -f
