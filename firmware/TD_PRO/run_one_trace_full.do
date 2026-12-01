transcript on

set env(MGLS_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}
set env(LM_LICENSE_FILE) {D:/modeltech64_2020.4/LICENSE.TXT}

cd Z:/AI_TEST/TD_PRO

if {[file exists work_one_trace]} {
    vdel -lib work_one_trace -all
}
vlib work_one_trace
vmap work_one_trace work_one_trace

vlog -work work_one_trace Z:/AI_TEST/TD_PRO/SRC/rtl/crds_exp_lut.v
vlog -work work_one_trace Z:/AI_TEST/TD_PRO/SRC/rtl/crds_signed_divider.v
vlog -work work_one_trace Z:/AI_TEST/TD_PRO/SRC/rtl/crds_objective.v
vlog -work work_one_trace Z:/AI_TEST/TD_PRO/SRC/rtl/crds_nelder_mead.v
vlog -work work_one_trace Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_calc.v
vlog -work work_one_trace Z:/AI_TEST/TD_PRO/SRC/rtl/crds_lambda_accum.v
vlog -work work_one_trace Z:/AI_TEST/TD_PRO/SRC/tb/tb_crds_fpga.v

vsim -onfinish stop -t ps -voptargs=+acc -gN_EXECUTE=1 work_one_trace.tb_crds_fpga
run -all
quit -f
