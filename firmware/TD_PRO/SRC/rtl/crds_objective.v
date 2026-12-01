`timescale 1ns/1ps

module crds_objective #(
    parameter integer N_SAMPLE = 1200,
    parameter integer SAMPLE_ADDR_WIDTH =
        (N_SAMPLE <= 2) ? 1 : (N_SAMPLE <= 4) ? 2 :
        (N_SAMPLE <= 8) ? 3 : (N_SAMPLE <= 16) ? 4 :
        (N_SAMPLE <= 32) ? 5 : (N_SAMPLE <= 64) ? 6 :
        (N_SAMPLE <= 128) ? 7 : (N_SAMPLE <= 256) ? 8 :
        (N_SAMPLE <= 512) ? 9 : (N_SAMPLE <= 1024) ? 10 :
        (N_SAMPLE <= 2048) ? 11 : (N_SAMPLE <= 4096) ? 12 :
        (N_SAMPLE <= 8192) ? 13 : (N_SAMPLE <= 16384) ? 14 :
        (N_SAMPLE <= 32768) ? 15 : 16,
    parameter integer TIME_STEP_Q20 = 139927,
    parameter EXP_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem"
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    start,
    input  wire signed [31:0]      p_log_amp_q20,
    input  wire signed [31:0]      p_log_tau_q20,
    input  wire signed [31:0]      p_baseline_q20,
    output wire [SAMPLE_ADDR_WIDTH-1:0] sample_addr,
    input  wire signed [31:0]      sample_q20,
    output reg                     busy,
    output reg                     done,
    output reg [63:0]              sse
);
    localparam integer Q = 20;
    localparam [3:0] ST_IDLE         = 4'd0;
    localparam [3:0] ST_AMP_START    = 4'd1;
    localparam [3:0] ST_AMP_WAIT     = 4'd2;
    localparam [3:0] ST_TAU_START    = 4'd3;
    localparam [3:0] ST_TAU_WAIT     = 4'd4;
    localparam [3:0] ST_SAMPLE_PREP  = 4'd5;
    localparam [3:0] ST_DIV_START    = 4'd6;
    localparam [3:0] ST_DIV_WAIT     = 4'd7;
    localparam [3:0] ST_SAMPLE_START = 4'd8;
    localparam [3:0] ST_SAMPLE_WAIT  = 4'd9;

    reg [3:0] state;
    reg signed [31:0] log_amp_q20;
    reg signed [31:0] log_tau_q20;
    reg signed [31:0] amp_q20;
    reg signed [31:0] tau_q20;
    reg signed [31:0] baseline_q20;
    reg [SAMPLE_ADDR_WIDTH-1:0] index;
    reg exp_start;
    wire exp_busy;
    wire exp_done;
    reg signed [31:0] exp_arg_q20;
    wire signed [31:0] exp_result_q20;

    reg signed [63:0] time_q20_wide;
    reg signed [63:0] ratio_numerator;
    reg divider_start;
    reg signed [63:0] divider_dividend;
    reg signed [63:0] divider_divisor;
    wire divider_done;
    wire signed [63:0] divider_quotient;
    reg signed [63:0] product_q40;
    reg signed [63:0] model_wide;
    reg signed [31:0] model_q20;
    reg signed [32:0] residual_q20;
    reg signed [65:0] residual_square;
    reg [63:0] next_sse;

    crds_exp_lut #(.ROM_FILE(EXP_ROM_FILE)) u_exp (
        .clk(clk), .rst_n(rst_n), .start(exp_start), .x_q20(exp_arg_q20),
        .busy(exp_busy), .done(exp_done), .exp_q20(exp_result_q20)
    );

    crds_signed_divider #(.WIDTH(64)) u_time_divider (
        .clk(clk),
        .rst_n(rst_n),
        .start(divider_start),
        .dividend(divider_dividend),
        .divisor(divider_divisor),
        .busy(),
        .done(divider_done),
        .divide_by_zero(),
        .quotient(divider_quotient)
    );

    assign sample_addr = index;

    always @* begin
        time_q20_wide = $signed({1'b0, index}) * TIME_STEP_Q20;
        ratio_numerator = time_q20_wide <<< Q;
        product_q40 = $signed(amp_q20) * $signed(exp_result_q20);
        model_wide = $signed(baseline_q20) + (product_q40 >>> Q);
        model_q20 = model_wide[31:0];
        residual_q20 = $signed(sample_q20) - $signed(model_q20);
        residual_square = residual_q20 * residual_q20;
        next_sse = sse + residual_square[63:0];
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= ST_IDLE;
            exp_start <= 1'b0;
            divider_start <= 1'b0;
            divider_dividend <= 64'sd0;
            divider_divisor <= 64'sd1;
            exp_arg_q20 <= 32'sd0;
            log_amp_q20 <= 32'sd0;
            log_tau_q20 <= 32'sd0;
            amp_q20 <= 32'sd0;
            tau_q20 <= 32'sd0;
            baseline_q20 <= 32'sd0;
            index <= {SAMPLE_ADDR_WIDTH{1'b0}};
            sse <= 64'd0;
            busy <= 1'b0;
            done <= 1'b0;
        end else begin
            exp_start <= 1'b0;
            divider_start <= 1'b0;
            done <= 1'b0;
            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                    if (start) begin
                        log_amp_q20 <= p_log_amp_q20;
                        log_tau_q20 <= p_log_tau_q20;
                        baseline_q20 <= p_baseline_q20;
                        index <= {SAMPLE_ADDR_WIDTH{1'b0}};
                        sse <= 64'd0;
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
                    if ($signed(tau_q20) > 0) begin
                        divider_dividend <= ratio_numerator;
                        divider_divisor <= {{32{tau_q20[31]}}, tau_q20};
                        state <= ST_DIV_START;
                    end else begin
                        exp_arg_q20 <= -32'sd8388608;
                        state <= ST_SAMPLE_START;
                    end
                end
                ST_DIV_START: begin
                    divider_start <= 1'b1;
                    state <= ST_DIV_WAIT;
                end
                ST_DIV_WAIT: if (divider_done) begin
                    exp_arg_q20 <= -$signed(divider_quotient[31:0]);
                    state <= ST_SAMPLE_START;
                end
                ST_SAMPLE_START: begin
                    exp_start <= 1'b1;
                    state <= ST_SAMPLE_WAIT;
                end
                ST_SAMPLE_WAIT: if (exp_done) begin
                    sse <= next_sse;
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
