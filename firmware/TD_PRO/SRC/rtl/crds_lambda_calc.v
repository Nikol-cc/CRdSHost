`timescale 1ns/1ps

module crds_lambda_calc #(
    parameter signed [31:0] DEFAULT_REFERENCE_TAU_US_Q20 = 32'sd52428800
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    start,
    input  wire signed [31:0]      tau_us_q20,
    input  wire signed [31:0]      reference_tau_us_q20,
    output reg                     done,
    output reg signed [63:0]       lambda_nano_cm_inv
);
    localparam signed [63:0] RATE_NUMERATOR = 64'sd68719476736000000;
    localparam signed [63:0] LAMBDA_DENOMINATOR = 64'sd1964719852748800;

    localparam [3:0] ST_IDLE          = 4'd0;
    localparam [3:0] ST_RATE_START    = 4'd1;
    localparam [3:0] ST_RATE_WAIT     = 4'd2;
    localparam [3:0] ST_REF_START     = 4'd3;
    localparam [3:0] ST_REF_WAIT      = 4'd4;
    localparam [3:0] ST_FINAL_START   = 4'd5;
    localparam [3:0] ST_FINAL_WAIT    = 4'd6;

    reg [3:0] state;
    reg signed [31:0] reference_tau_latched;
    reg signed [63:0] rate_q16;
    reg divider_start;
    reg signed [63:0] divider_dividend;
    reg signed [63:0] divider_divisor;
    wire divider_done;
    wire signed [63:0] divider_quotient;

    crds_signed_divider #(.WIDTH(64)) u_divider (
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

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= ST_IDLE;
            reference_tau_latched <= DEFAULT_REFERENCE_TAU_US_Q20;
            rate_q16 <= 64'sd0;
            divider_start <= 1'b0;
            divider_dividend <= 64'sd0;
            divider_divisor <= 64'sd1;
            done <= 1'b0;
            lambda_nano_cm_inv <= 64'sd0;
        end else begin
            divider_start <= 1'b0;
            done <= 1'b0;

            case (state)
                ST_IDLE: begin
                    if (start) begin
                        if ($signed(reference_tau_us_q20) > 0)
                            reference_tau_latched <= reference_tau_us_q20;
                        else
                            reference_tau_latched <=
                                DEFAULT_REFERENCE_TAU_US_Q20;

                        divider_dividend <= RATE_NUMERATOR;
                        if ($signed(tau_us_q20) > 0)
                            divider_divisor <= {{32{tau_us_q20[31]}},
                                                tau_us_q20};
                        else if ($signed(reference_tau_us_q20) > 0)
                            divider_divisor <=
                                {{32{reference_tau_us_q20[31]}},
                                  reference_tau_us_q20};
                        else
                            divider_divisor <=
                                {{32{DEFAULT_REFERENCE_TAU_US_Q20[31]}},
                                  DEFAULT_REFERENCE_TAU_US_Q20};
                        state <= ST_RATE_START;
                    end
                end

                ST_RATE_START: begin
                    divider_start <= 1'b1;
                    state <= ST_RATE_WAIT;
                end

                ST_RATE_WAIT: if (divider_done) begin
                    rate_q16 <= divider_quotient;
                    divider_dividend <= RATE_NUMERATOR;
                    divider_divisor <=
                        {{32{reference_tau_latched[31]}},
                          reference_tau_latched};
                    state <= ST_REF_START;
                end

                ST_REF_START: begin
                    divider_start <= 1'b1;
                    state <= ST_REF_WAIT;
                end

                ST_REF_WAIT: if (divider_done) begin
                    divider_dividend <=
                        ($signed(rate_q16) - $signed(divider_quotient)) *
                        64'sd1000000000;
                    divider_divisor <= LAMBDA_DENOMINATOR;
                    state <= ST_FINAL_START;
                end

                ST_FINAL_START: begin
                    divider_start <= 1'b1;
                    state <= ST_FINAL_WAIT;
                end

                ST_FINAL_WAIT: if (divider_done) begin
                    lambda_nano_cm_inv <= divider_quotient;
                    done <= 1'b1;
                    state <= ST_IDLE;
                end

                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
