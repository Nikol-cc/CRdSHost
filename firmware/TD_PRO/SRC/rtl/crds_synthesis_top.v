`timescale 1ns/1ps

module crds_synthesis_top #(
    parameter integer NM_ITERATIONS = 160,
    parameter SAMPLE_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/samples_q20.mem",
    parameter INIT_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/init_params_q20.mem",
    parameter EXP_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem"
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    start,
    output wire                    busy,
    output wire                    all_done,
    output wire                    mean_valid,
    output wire [1:0]              mean_wavelength_index,
    output wire signed [31:0]      mean_lambda_nano_cm_inv
);
    wire result_valid;
    wire [4:0] result_trace_index;
    wire [1:0] result_wavelength_index;
    wire [3:0] result_repeat_index;
    wire signed [31:0] result_tau_us_q20;
    wire signed [63:0] result_lambda_nano_cm_inv;
    wire signed [63:0] mean_lambda_wide;
    wire signed [63:0] mean_lambda_0_unused;
    wire signed [63:0] mean_lambda_1_unused;
    wire signed [63:0] mean_lambda_2_unused;

    assign mean_lambda_nano_cm_inv = mean_lambda_wide[31:0];

    crds_fpga_top #(
        .N_SAMPLE(1200),
        .N_TRACE(30),
        .N_REPEAT(10),
        .NM_ITERATIONS(NM_ITERATIONS),
        .SAMPLE_ROM_FILE(SAMPLE_ROM_FILE),
        .INIT_ROM_FILE(INIT_ROM_FILE),
        .EXP_ROM_FILE(EXP_ROM_FILE)
    ) u_core (
        .clk(clk),
        .rst_n(rst_n),
        .start(start),
        .busy(busy),
        .all_done(all_done),
        .result_valid(result_valid),
        .result_trace_index(result_trace_index),
        .result_wavelength_index(result_wavelength_index),
        .result_repeat_index(result_repeat_index),
        .result_tau_us_q20(result_tau_us_q20),
        .result_lambda_nano_cm_inv(result_lambda_nano_cm_inv),
        .mean_valid(mean_valid),
        .mean_wavelength_index(mean_wavelength_index),
        .mean_lambda_nano_cm_inv(mean_lambda_wide),
        .mean_lambda_0_nano_cm_inv(mean_lambda_0_unused),
        .mean_lambda_1_nano_cm_inv(mean_lambda_1_unused),
        .mean_lambda_2_nano_cm_inv(mean_lambda_2_unused)
    );
endmodule
