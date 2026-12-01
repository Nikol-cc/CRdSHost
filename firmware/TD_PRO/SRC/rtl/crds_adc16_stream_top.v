`timescale 1ns/1ps

// Compact application-side top level for a 16-bit acquisition stream.
//
// This module is intentionally not a PCIe physical-layer implementation.
// For an M2p.59xx card, a PCIe Root Complex, card configuration/driver and
// DMA sample unpacker must provide the adc_* ready/valid stream below.
module crds_adc16_stream_top #(
    parameter integer N_SAMPLE = 1200,
    parameter integer N_WAVELENGTH = 3,
    parameter integer N_REPEAT = 10,
    parameter integer SAMPLE_ADDR_WIDTH =
        (N_SAMPLE <= 2) ? 1 : (N_SAMPLE <= 4) ? 2 :
        (N_SAMPLE <= 8) ? 3 : (N_SAMPLE <= 16) ? 4 :
        (N_SAMPLE <= 32) ? 5 : (N_SAMPLE <= 64) ? 6 :
        (N_SAMPLE <= 128) ? 7 : (N_SAMPLE <= 256) ? 8 :
        (N_SAMPLE <= 512) ? 9 : (N_SAMPLE <= 1024) ? 10 :
        (N_SAMPLE <= 2048) ? 11 : (N_SAMPLE <= 4096) ? 12 :
        (N_SAMPLE <= 8192) ? 13 : (N_SAMPLE <= 16384) ? 14 :
        (N_SAMPLE <= 32768) ? 15 : 16,
    parameter integer WAVELENGTH_INDEX_WIDTH =
        (N_WAVELENGTH <= 2) ? 1 : (N_WAVELENGTH <= 4) ? 2 :
        (N_WAVELENGTH <= 8) ? 3 : (N_WAVELENGTH <= 16) ? 4 :
        (N_WAVELENGTH <= 32) ? 5 : (N_WAVELENGTH <= 64) ? 6 :
        (N_WAVELENGTH <= 128) ? 7 : 8,
    parameter integer TIME_STEP_Q20 = 139927,
    parameter signed [31:0] DEFAULT_REFERENCE_TAU_US_Q20 = 32'sd52428800,
    parameter integer NM_ITERATIONS = 160,
    parameter integer ADC_Q20_SHIFT = 5,
    parameter signed [31:0] ADC_OFFSET_Q20 = 32'sd0,
    parameter EXP_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem"
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    clear_averages,

    input  wire                    capture_start,
    input  wire [WAVELENGTH_INDEX_WIDTH-1:0] capture_wavelength_index,
    input  wire signed [31:0]      capture_reference_tau_us_q20,
    input  wire                    adc_sample_valid,
    input  wire signed [15:0]      adc_sample_s16,
    output wire                    adc_sample_ready,
    output wire                    busy,

    output wire                    final_lambda_valid,
    output wire [WAVELENGTH_INDEX_WIDTH-1:0] final_wavelength_index,
    output wire signed [31:0]      final_lambda_nano_cm_inv
);
    wire signed [31:0] sample_q20;
    wire [SAMPLE_ADDR_WIDTH-1:0] unused_sample_count;
    wire unused_trace_result_valid;
    wire [WAVELENGTH_INDEX_WIDTH-1:0] unused_trace_wavelength_index;
    wire signed [31:0] unused_trace_tau_us_q20;
    wire signed [31:0] unused_trace_lambda_nano_cm_inv;

    crds_adc16_to_q20 #(
        .Q20_SHIFT(ADC_Q20_SHIFT),
        .OFFSET_Q20(ADC_OFFSET_Q20)
    ) u_adc16_to_q20 (
        .sample_s16(adc_sample_s16),
        .sample_q20(sample_q20)
    );

    crds_stream_top #(
        .N_SAMPLE(N_SAMPLE),
        .N_WAVELENGTH(N_WAVELENGTH),
        .N_REPEAT(N_REPEAT),
        .SAMPLE_ADDR_WIDTH(SAMPLE_ADDR_WIDTH),
        .WAVELENGTH_INDEX_WIDTH(WAVELENGTH_INDEX_WIDTH),
        .TIME_STEP_Q20(TIME_STEP_Q20),
        .DEFAULT_REFERENCE_TAU_US_Q20(DEFAULT_REFERENCE_TAU_US_Q20),
        .NM_ITERATIONS(NM_ITERATIONS),
        .EXP_ROM_FILE(EXP_ROM_FILE)
    ) u_crds_stream_top (
        .clk(clk),
        .rst_n(rst_n),
        .clear_averages(clear_averages),
        .capture_start(capture_start),
        .capture_wavelength_index(capture_wavelength_index),
        .capture_reference_tau_us_q20(capture_reference_tau_us_q20),
        .sample_valid(adc_sample_valid),
        .sample_data_q20(sample_q20),
        .sample_ready(adc_sample_ready),
        .sample_count(unused_sample_count),
        .busy(busy),
        .trace_result_valid(unused_trace_result_valid),
        .trace_wavelength_index(unused_trace_wavelength_index),
        .trace_tau_us_q20(unused_trace_tau_us_q20),
        .trace_lambda_nano_cm_inv(unused_trace_lambda_nano_cm_inv),
        .mean_valid(final_lambda_valid),
        .mean_wavelength_index(final_wavelength_index),
        .mean_lambda_nano_cm_inv(final_lambda_nano_cm_inv)
    );
endmodule
