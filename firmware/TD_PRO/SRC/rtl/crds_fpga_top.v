`timescale 1ns/1ps

module crds_fpga_top #(
    parameter integer N_SAMPLE = 1200,
    parameter integer N_TRACE = 30,
    parameter integer N_REPEAT = 10,
    parameter integer NM_ITERATIONS = 160,
    parameter integer TIME_STEP_Q20 = 139927,
    parameter signed [31:0] REFERENCE_TAU_US_Q20 = 32'sd52428800,
    parameter SAMPLE_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/samples_q20.mem",
    parameter INIT_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/init_params_q20.mem",
    parameter EXP_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem"
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    start,
    output reg                     busy,
    output reg                     all_done,
    output reg                     result_valid,
    output reg [4:0]               result_trace_index,
    output reg [1:0]               result_wavelength_index,
    output reg [3:0]               result_repeat_index,
    output reg signed [31:0]       result_tau_us_q20,
    output reg signed [63:0]       result_lambda_nano_cm_inv,
    output reg                     mean_valid,
    output reg [1:0]               mean_wavelength_index,
    output reg signed [63:0]       mean_lambda_nano_cm_inv,
    output reg signed [63:0]       mean_lambda_0_nano_cm_inv,
    output reg signed [63:0]       mean_lambda_1_nano_cm_inv,
    output reg signed [63:0]       mean_lambda_2_nano_cm_inv
);
    localparam [3:0] ST_IDLE          = 4'd0;
    localparam [3:0] ST_PREP_TRACE    = 4'd1;
    localparam [3:0] ST_NM_START      = 4'd2;
    localparam [3:0] ST_NM_WAIT       = 4'd3;
    localparam [3:0] ST_TAU_START     = 4'd4;
    localparam [3:0] ST_TAU_WAIT      = 4'd5;
    localparam [3:0] ST_LAMBDA_START  = 4'd6;
    localparam [3:0] ST_LAMBDA_WAIT   = 4'd7;
    localparam [3:0] ST_ACCUM_START   = 4'd8;
    localparam [3:0] ST_ACCUM_WAIT    = 4'd9;
    localparam [3:0] ST_NEXT_TRACE    = 4'd10;

    reg [3:0] state;
    reg [4:0] trace_index;
    reg [1:0] wavelength_index;
    reg [3:0] repeat_index;
    reg [15:0] sample_base_address;
    reg [6:0] init_base_address;

    wire [10:0] nm_sample_addr;
    wire [16:0] sample_address_sum;
    wire [15:0] sample_rom_address;
    wire signed [31:0] sample_q20;
    wire signed [31:0] rom_initial_log_amp_q20;
    wire signed [31:0] rom_initial_log_tau_q20;
    wire signed [31:0] rom_initial_baseline_q20;
    reg signed [31:0] initial_log_amp_q20;
    reg signed [31:0] initial_log_tau_q20;
    reg signed [31:0] initial_baseline_q20;

    reg nm_start;
    wire nm_done;
    wire signed [31:0] best_log_amp_q20;
    wire signed [31:0] best_log_tau_q20;
    wire signed [31:0] best_baseline_q20;
    wire [63:0] best_sse;
    wire [15:0] iteration_count;

    reg tau_exp_start;
    wire tau_exp_done;
    wire signed [31:0] tau_us_q20;
    reg lambda_start;
    wire lambda_done;
    wire signed [63:0] lambda_nano_cm_inv;

    reg accum_clear;
    reg accum_valid;
    wire accum_mean_valid;
    wire [1:0] accum_mean_wavelength_index;
    wire signed [63:0] accum_mean_lambda_nano_cm_inv;

    assign sample_address_sum = {1'b0, sample_base_address} +
                                {{6{1'b0}}, nm_sample_addr};
    assign sample_rom_address = sample_address_sum[15:0];

    crds_preset_rom #(
        .SAMPLE_COUNT(N_TRACE*N_SAMPLE),
        .INIT_COUNT(N_TRACE*3),
        .SAMPLE_ROM_FILE(SAMPLE_ROM_FILE),
        .INIT_ROM_FILE(INIT_ROM_FILE)
    ) u_preset_rom (
        .clk(clk),
        .sample_address(sample_rom_address),
        .sample_q20(sample_q20),
        .init_base_address(init_base_address),
        .initial_log_amp_q20(rom_initial_log_amp_q20),
        .initial_log_tau_q20(rom_initial_log_tau_q20),
        .initial_baseline_q20(rom_initial_baseline_q20)
    );

    crds_nelder_mead #(
        .N_SAMPLE(N_SAMPLE),
        .TIME_STEP_Q20(TIME_STEP_Q20),
        .NM_ITERATIONS(NM_ITERATIONS),
        .EXP_ROM_FILE(EXP_ROM_FILE)
    ) u_nelder_mead (
        .clk(clk),
        .rst_n(rst_n),
        .start(nm_start),
        .initial_log_amp_q20(initial_log_amp_q20),
        .initial_log_tau_q20(initial_log_tau_q20),
        .initial_baseline_q20(initial_baseline_q20),
        .sample_addr(nm_sample_addr),
        .sample_q20(sample_q20),
        .busy(),
        .done(nm_done),
        .best_log_amp_q20(best_log_amp_q20),
        .best_log_tau_q20(best_log_tau_q20),
        .best_baseline_q20(best_baseline_q20),
        .best_sse(best_sse),
        .iteration_count(iteration_count)
    );

    crds_exp_lut #(.ROM_FILE(EXP_ROM_FILE)) u_tau_exp (
        .clk(clk),
        .rst_n(rst_n),
        .start(tau_exp_start),
        .x_q20(best_log_tau_q20),
        .busy(),
        .done(tau_exp_done),
        .exp_q20(tau_us_q20)
    );

    crds_lambda_calc #(
        .DEFAULT_REFERENCE_TAU_US_Q20(REFERENCE_TAU_US_Q20)
    ) u_lambda (
        .clk(clk),
        .rst_n(rst_n),
        .start(lambda_start),
        .tau_us_q20(tau_us_q20),
        .reference_tau_us_q20(REFERENCE_TAU_US_Q20),
        .done(lambda_done),
        .lambda_nano_cm_inv(lambda_nano_cm_inv)
    );

    crds_lambda_accum #(.N_REPEAT(N_REPEAT)) u_accum (
        .clk(clk),
        .rst_n(rst_n),
        .clear(accum_clear),
        .valid(accum_valid),
        .wavelength_index(wavelength_index),
        .lambda_nano_cm_inv(lambda_nano_cm_inv),
        .mean_valid(accum_mean_valid),
        .mean_wavelength_index(accum_mean_wavelength_index),
        .mean_lambda_nano_cm_inv(accum_mean_lambda_nano_cm_inv)
    );

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= ST_IDLE;
            busy <= 1'b0;
            all_done <= 1'b0;
            result_valid <= 1'b0;
            mean_valid <= 1'b0;
            trace_index <= 5'd0;
            wavelength_index <= 2'd0;
            repeat_index <= 4'd0;
            sample_base_address <= 16'd0;
            init_base_address <= 7'd0;
            initial_log_amp_q20 <= 32'sd0;
            initial_log_tau_q20 <= 32'sd0;
            initial_baseline_q20 <= 32'sd0;
            nm_start <= 1'b0;
            tau_exp_start <= 1'b0;
            lambda_start <= 1'b0;
            accum_clear <= 1'b0;
            accum_valid <= 1'b0;
            result_trace_index <= 5'd0;
            result_wavelength_index <= 2'd0;
            result_repeat_index <= 4'd0;
            result_tau_us_q20 <= 32'sd0;
            result_lambda_nano_cm_inv <= 64'sd0;
            mean_wavelength_index <= 2'd0;
            mean_lambda_nano_cm_inv <= 64'sd0;
            mean_lambda_0_nano_cm_inv <= 64'sd0;
            mean_lambda_1_nano_cm_inv <= 64'sd0;
            mean_lambda_2_nano_cm_inv <= 64'sd0;
        end else begin
            nm_start <= 1'b0;
            tau_exp_start <= 1'b0;
            lambda_start <= 1'b0;
            accum_clear <= 1'b0;
            accum_valid <= 1'b0;
            result_valid <= 1'b0;
            mean_valid <= 1'b0;

            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                    if (start) begin
                        busy <= 1'b1;
                        all_done <= 1'b0;
                        trace_index <= 5'd0;
                        wavelength_index <= 2'd0;
                        repeat_index <= 4'd0;
                        sample_base_address <= 16'd0;
                        init_base_address <= 7'd0;
                        mean_lambda_0_nano_cm_inv <= 64'sd0;
                        mean_lambda_1_nano_cm_inv <= 64'sd0;
                        mean_lambda_2_nano_cm_inv <= 64'sd0;
                        accum_clear <= 1'b1;
                        state <= ST_PREP_TRACE;
                    end
                end

                ST_PREP_TRACE: begin
                    initial_log_amp_q20 <= rom_initial_log_amp_q20;
                    initial_log_tau_q20 <= rom_initial_log_tau_q20;
                    initial_baseline_q20 <= rom_initial_baseline_q20;
                    state <= ST_NM_START;
                end

                ST_NM_START: begin
                    nm_start <= 1'b1;
                    state <= ST_NM_WAIT;
                end

                ST_NM_WAIT: begin
                    if (nm_done)
                        state <= ST_TAU_START;
                end

                ST_TAU_START: begin
                    tau_exp_start <= 1'b1;
                    state <= ST_TAU_WAIT;
                end

                ST_TAU_WAIT: begin
                    if (tau_exp_done)
                        state <= ST_LAMBDA_START;
                end

                ST_LAMBDA_START: begin
                    lambda_start <= 1'b1;
                    state <= ST_LAMBDA_WAIT;
                end

                ST_LAMBDA_WAIT: begin
                    if (lambda_done) begin
                        result_valid <= 1'b1;
                        result_trace_index <= trace_index;
                        result_wavelength_index <= wavelength_index;
                        result_repeat_index <= repeat_index;
                        result_tau_us_q20 <= tau_us_q20;
                        result_lambda_nano_cm_inv <= lambda_nano_cm_inv;
                        state <= ST_ACCUM_START;
                    end
                end

                ST_ACCUM_START: begin
                    accum_valid <= 1'b1;
                    state <= ST_ACCUM_WAIT;
                end

                ST_ACCUM_WAIT: begin
                    state <= ST_NEXT_TRACE;
                end

                ST_NEXT_TRACE: begin
                    if (accum_mean_valid) begin
                        mean_valid <= 1'b1;
                        mean_wavelength_index <= accum_mean_wavelength_index;
                        mean_lambda_nano_cm_inv <= accum_mean_lambda_nano_cm_inv;
                        case (accum_mean_wavelength_index)
                            2'd0: mean_lambda_0_nano_cm_inv <= accum_mean_lambda_nano_cm_inv;
                            2'd1: mean_lambda_1_nano_cm_inv <= accum_mean_lambda_nano_cm_inv;
                            2'd2: mean_lambda_2_nano_cm_inv <= accum_mean_lambda_nano_cm_inv;
                            default: mean_lambda_0_nano_cm_inv <= mean_lambda_0_nano_cm_inv;
                        endcase
                    end

                    if (trace_index == N_TRACE-1) begin
                        busy <= 1'b0;
                        all_done <= 1'b1;
                        state <= ST_IDLE;
                    end else begin
                        trace_index <= trace_index + 1'b1;
                        sample_base_address <= sample_base_address + N_SAMPLE;
                        init_base_address <= init_base_address + 2'd3;
                        if (repeat_index == N_REPEAT-1) begin
                            repeat_index <= 4'd0;
                            wavelength_index <= wavelength_index + 1'b1;
                        end else begin
                            repeat_index <= repeat_index + 1'b1;
                        end
                        state <= ST_PREP_TRACE;
                    end
                end

                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
