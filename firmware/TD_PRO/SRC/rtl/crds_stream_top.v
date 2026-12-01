`timescale 1ns/1ps

module crds_stream_top #(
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
    parameter EXP_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem",
    parameter signed [31:0] WL0_INIT_LOG_AMP_Q20 = -32'sd43877,
    parameter signed [31:0] WL0_INIT_LOG_TAU_Q20 =  32'sd4102053,
    parameter signed [31:0] WL0_INIT_BASELINE_Q20 = 32'sd41536,
    parameter signed [31:0] WL1_INIT_LOG_AMP_Q20 = -32'sd6972,
    parameter signed [31:0] WL1_INIT_LOG_TAU_Q20 =  32'sd4102053,
    parameter signed [31:0] WL1_INIT_BASELINE_Q20 = 32'sd18636,
    parameter signed [31:0] WL2_INIT_LOG_AMP_Q20 = -32'sd14964,
    parameter signed [31:0] WL2_INIT_LOG_TAU_Q20 =  32'sd4102053,
    parameter signed [31:0] WL2_INIT_BASELINE_Q20 = 32'sd32255
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    clear_averages,
    input  wire                    capture_start,
    input  wire [WAVELENGTH_INDEX_WIDTH-1:0] capture_wavelength_index,
    input  wire signed [31:0]      capture_reference_tau_us_q20,
    input  wire                    sample_valid,
    input  wire signed [31:0]      sample_data_q20,
    output reg                     sample_ready,
    output reg [SAMPLE_ADDR_WIDTH-1:0] sample_count,
    output reg                     busy,
    output reg                     trace_result_valid,
    output reg [WAVELENGTH_INDEX_WIDTH-1:0] trace_wavelength_index,
    output reg signed [31:0]       trace_tau_us_q20,
    output reg signed [31:0]       trace_lambda_nano_cm_inv,
    output reg                     mean_valid,
    output reg [WAVELENGTH_INDEX_WIDTH-1:0] mean_wavelength_index,
    output reg signed [31:0]       mean_lambda_nano_cm_inv
);
    localparam [3:0] ST_IDLE          = 4'd0;
    localparam [3:0] ST_ACQUIRE       = 4'd1;
    localparam [3:0] ST_NM_START      = 4'd2;
    localparam [3:0] ST_NM_WAIT       = 4'd3;
    localparam [3:0] ST_TAU_START     = 4'd4;
    localparam [3:0] ST_TAU_WAIT      = 4'd5;
    localparam [3:0] ST_LAMBDA_START  = 4'd6;
    localparam [3:0] ST_LAMBDA_WAIT   = 4'd7;
    localparam [3:0] ST_ACCUM_START   = 4'd8;
    localparam [3:0] ST_ACCUM_WAIT    = 4'd9;
    localparam [3:0] ST_FINISH         = 4'd10;

    reg [3:0] state;
    reg [WAVELENGTH_INDEX_WIDTH-1:0] active_wavelength_index;
    reg signed [31:0] active_reference_tau_us_q20;
    reg signed [31:0] initial_log_amp_q20;
    reg signed [31:0] initial_log_tau_q20;
    reg signed [31:0] initial_baseline_q20;

    wire trace_write_enable;
    wire [SAMPLE_ADDR_WIDTH-1:0] nm_sample_addr;
    wire signed [31:0] nm_sample_q20;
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
    wire signed [63:0] lambda_nano_wide;

    reg accum_valid;
    wire accum_mean_valid;
    wire [WAVELENGTH_INDEX_WIDTH-1:0] accum_mean_wavelength_index;
    wire signed [63:0] accum_mean_lambda_wide;

    assign trace_write_enable = (state == ST_ACQUIRE) &&
                                sample_ready && sample_valid;

    crds_trace_buffer #(
        .N_SAMPLE(N_SAMPLE),
        .SAMPLE_ADDR_WIDTH(SAMPLE_ADDR_WIDTH)
    ) u_trace_buffer (
        .clk(clk),
        .write_enable(trace_write_enable),
        .write_address(sample_count),
        .write_data_q20(sample_data_q20),
        .read_address(nm_sample_addr),
        .read_data_q20(nm_sample_q20)
    );

    crds_nelder_mead #(
        .N_SAMPLE(N_SAMPLE),
        .SAMPLE_ADDR_WIDTH(SAMPLE_ADDR_WIDTH),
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
        .sample_q20(nm_sample_q20),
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
        .DEFAULT_REFERENCE_TAU_US_Q20(DEFAULT_REFERENCE_TAU_US_Q20)
    ) u_lambda (
        .clk(clk),
        .rst_n(rst_n),
        .start(lambda_start),
        .tau_us_q20(tau_us_q20),
        .reference_tau_us_q20(active_reference_tau_us_q20),
        .done(lambda_done),
        .lambda_nano_cm_inv(lambda_nano_wide)
    );

    crds_lambda_accum #(
        .N_WAVELENGTH(N_WAVELENGTH),
        .N_REPEAT(N_REPEAT),
        .WAVELENGTH_INDEX_WIDTH(WAVELENGTH_INDEX_WIDTH)
    ) u_accum (
        .clk(clk),
        .rst_n(rst_n),
        .clear(clear_averages),
        .valid(accum_valid),
        .wavelength_index(active_wavelength_index),
        .lambda_nano_cm_inv(lambda_nano_wide),
        .mean_valid(accum_mean_valid),
        .mean_wavelength_index(accum_mean_wavelength_index),
        .mean_lambda_nano_cm_inv(accum_mean_lambda_wide)
    );

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= ST_IDLE;
            sample_ready <= 1'b0;
            sample_count <= {SAMPLE_ADDR_WIDTH{1'b0}};
            busy <= 1'b0;
            trace_result_valid <= 1'b0;
            trace_wavelength_index <= {WAVELENGTH_INDEX_WIDTH{1'b0}};
            trace_tau_us_q20 <= 32'sd0;
            trace_lambda_nano_cm_inv <= 32'sd0;
            mean_valid <= 1'b0;
            mean_wavelength_index <= {WAVELENGTH_INDEX_WIDTH{1'b0}};
            mean_lambda_nano_cm_inv <= 32'sd0;
            active_wavelength_index <= {WAVELENGTH_INDEX_WIDTH{1'b0}};
            active_reference_tau_us_q20 <= DEFAULT_REFERENCE_TAU_US_Q20;
            initial_log_amp_q20 <= 32'sd0;
            initial_log_tau_q20 <= 32'sd0;
            initial_baseline_q20 <= 32'sd0;
            nm_start <= 1'b0;
            tau_exp_start <= 1'b0;
            lambda_start <= 1'b0;
            accum_valid <= 1'b0;
        end else begin
            nm_start <= 1'b0;
            tau_exp_start <= 1'b0;
            lambda_start <= 1'b0;
            accum_valid <= 1'b0;
            trace_result_valid <= 1'b0;
            mean_valid <= 1'b0;

            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                    sample_ready <= 1'b0;
                    if (capture_start &&
                        capture_wavelength_index < N_WAVELENGTH) begin
                        busy <= 1'b1;
                        sample_ready <= 1'b1;
                        sample_count <= {SAMPLE_ADDR_WIDTH{1'b0}};
                        active_wavelength_index <= capture_wavelength_index;
                        if ($signed(capture_reference_tau_us_q20) > 0)
                            active_reference_tau_us_q20 <=
                                capture_reference_tau_us_q20;
                        else
                            active_reference_tau_us_q20 <=
                                DEFAULT_REFERENCE_TAU_US_Q20;
                        case (capture_wavelength_index)
                            0: begin
                                initial_log_amp_q20 <= WL0_INIT_LOG_AMP_Q20;
                                initial_log_tau_q20 <= WL0_INIT_LOG_TAU_Q20;
                                initial_baseline_q20 <= WL0_INIT_BASELINE_Q20;
                            end
                            1: begin
                                initial_log_amp_q20 <= WL1_INIT_LOG_AMP_Q20;
                                initial_log_tau_q20 <= WL1_INIT_LOG_TAU_Q20;
                                initial_baseline_q20 <= WL1_INIT_BASELINE_Q20;
                            end
                            default: begin
                                initial_log_amp_q20 <= WL2_INIT_LOG_AMP_Q20;
                                initial_log_tau_q20 <= WL2_INIT_LOG_TAU_Q20;
                                initial_baseline_q20 <= WL2_INIT_BASELINE_Q20;
                            end
                        endcase
                        state <= ST_ACQUIRE;
                    end
                end

                ST_ACQUIRE: begin
                    if (sample_valid && sample_ready) begin
                        if (sample_count == N_SAMPLE-1) begin
                            sample_ready <= 1'b0;
                            state <= ST_NM_START;
                        end else begin
                            sample_count <= sample_count + 1'b1;
                        end
                    end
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
                        trace_result_valid <= 1'b1;
                        trace_wavelength_index <= active_wavelength_index;
                        trace_tau_us_q20 <= tau_us_q20;
                        trace_lambda_nano_cm_inv <= lambda_nano_wide[31:0];
                        state <= ST_ACCUM_START;
                    end
                end

                ST_ACCUM_START: begin
                    accum_valid <= 1'b1;
                    state <= ST_ACCUM_WAIT;
                end

                ST_ACCUM_WAIT: begin
                    state <= ST_FINISH;
                end

                ST_FINISH: begin
                    if (accum_mean_valid) begin
                        mean_valid <= 1'b1;
                        mean_wavelength_index <= accum_mean_wavelength_index;
                        mean_lambda_nano_cm_inv <= accum_mean_lambda_wide[31:0];
                    end
                    busy <= 1'b0;
                    state <= ST_IDLE;
                end

                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
