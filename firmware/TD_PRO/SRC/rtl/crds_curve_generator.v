`timescale 1ns/1ps

module crds_curve_generator #(
    parameter integer N_SAMPLE = 1200,
    parameter integer TIME_STEP_Q20 = 139927,
    parameter EXP_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem"
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    start,
    input  wire signed [31:0]      p_log_amp_q20,
    input  wire signed [31:0]      p_log_tau_q20,
    input  wire signed [31:0]      p_baseline_q20,
    output reg                     busy,
    output reg                     sample_valid,
    output reg [10:0]              sample_index,
    output reg signed [31:0]       fitted_sample_q20,
    output reg                     done
);
    localparam integer Q = 20;
    localparam [3:0] ST_IDLE         = 4'd0;
    localparam [3:0] ST_AMP_START    = 4'd1;
    localparam [3:0] ST_AMP_WAIT     = 4'd2;
    localparam [3:0] ST_TAU_START    = 4'd3;
    localparam [3:0] ST_TAU_WAIT     = 4'd4;
    localparam [3:0] ST_SAMPLE_PREP  = 4'd5;
    localparam [3:0] ST_SAMPLE_START = 4'd6;
    localparam [3:0] ST_SAMPLE_WAIT  = 4'd7;

    reg [3:0] state;
    reg signed [31:0] log_amp_q20;
    reg signed [31:0] log_tau_q20;
    reg signed [31:0] amp_q20;
    reg signed [31:0] tau_q20;
    reg signed [31:0] baseline_q20;
    reg [10:0] index;
    reg exp_start;
    reg signed [31:0] exp_arg_q20;
    wire exp_busy;
    wire exp_done;
    wire signed [31:0] exp_result_q20;

    reg signed [63:0] time_q20_wide;
    reg signed [63:0] ratio_numerator;
    reg signed [31:0] decay_arg_comb;
    reg signed [63:0] product_q40;
    reg signed [63:0] fitted_wide;

    crds_exp_lut #(.ROM_FILE(EXP_ROM_FILE)) u_exp (
        .clk(clk), .rst_n(rst_n), .start(exp_start), .x_q20(exp_arg_q20),
        .busy(exp_busy), .done(exp_done), .exp_q20(exp_result_q20)
    );

    always @* begin
        time_q20_wide = $signed({1'b0, index}) * TIME_STEP_Q20;
        ratio_numerator = time_q20_wide <<< Q;
        if ($signed(tau_q20) > 0)
            decay_arg_comb = -$signed(ratio_numerator / $signed(tau_q20));
        else
            decay_arg_comb = -32'sd8388608;
        product_q40 = $signed(amp_q20) * $signed(exp_result_q20);
        fitted_wide = $signed(baseline_q20) + (product_q40 >>> Q);
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= ST_IDLE;
            busy <= 1'b0;
            done <= 1'b0;
            sample_valid <= 1'b0;
            sample_index <= 11'd0;
            fitted_sample_q20 <= 32'sd0;
            index <= 11'd0;
            exp_start <= 1'b0;
            exp_arg_q20 <= 32'sd0;
            log_amp_q20 <= 32'sd0;
            log_tau_q20 <= 32'sd0;
            amp_q20 <= 32'sd0;
            tau_q20 <= 32'sd0;
            baseline_q20 <= 32'sd0;
        end else begin
            exp_start <= 1'b0;
            sample_valid <= 1'b0;
            done <= 1'b0;
            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                    if (start) begin
                        log_amp_q20 <= p_log_amp_q20;
                        log_tau_q20 <= p_log_tau_q20;
                        baseline_q20 <= p_baseline_q20;
                        index <= 11'd0;
                        busy <= 1'b1;
                        state <= ST_AMP_START;
                    end
                end
                ST_AMP_START: begin
                    exp_arg_q20 <= log_amp_q20;
                    exp_start <= 1'b1;
                    state <= ST_AMP_WAIT;
                end
                ST_AMP_WAIT: if (exp_done) begin
                    amp_q20 <= exp_result_q20;
                    state <= ST_TAU_START;
                end
                ST_TAU_START: begin
                    exp_arg_q20 <= log_tau_q20;
                    exp_start <= 1'b1;
                    state <= ST_TAU_WAIT;
                end
                ST_TAU_WAIT: if (exp_done) begin
                    tau_q20 <= exp_result_q20;
                    state <= ST_SAMPLE_PREP;
                end
                ST_SAMPLE_PREP: begin
                    exp_arg_q20 <= decay_arg_comb;
                    state <= ST_SAMPLE_START;
                end
                ST_SAMPLE_START: begin
                    exp_start <= 1'b1;
                    state <= ST_SAMPLE_WAIT;
                end
                ST_SAMPLE_WAIT: if (exp_done) begin
                    fitted_sample_q20 <= fitted_wide[31:0];
                    sample_index <= index;
                    sample_valid <= 1'b1;
                    if (index == N_SAMPLE-1) begin
                        busy <= 1'b0;
                        done <= 1'b1;
                        state <= ST_IDLE;
                    end else begin
                        index <= index + 1'b1;
                        state <= ST_SAMPLE_PREP;
                    end
                end
                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
