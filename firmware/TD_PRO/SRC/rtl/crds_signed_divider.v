`timescale 1ns/1ps

// Iterative restoring signed divider. One quotient bit is produced per clock.
// WIDTH=64 is used by the CRDS datapath, giving a 64-cycle divide latency.
module crds_signed_divider #(
    parameter integer WIDTH = 64
) (
    input  wire                         clk,
    input  wire                         rst_n,
    input  wire                         start,
    input  wire signed [WIDTH-1:0]      dividend,
    input  wire signed [WIDTH-1:0]      divisor,
    output reg                          busy,
    output reg                          done,
    output reg                          divide_by_zero,
    output reg signed [WIDTH-1:0]       quotient
);
    reg [WIDTH:0] remainder_work;
    reg [WIDTH-1:0] quotient_work;
    reg [WIDTH-1:0] divisor_magnitude;
    reg quotient_negative;
    reg [15:0] bit_count;

    reg [WIDTH:0] remainder_next;
    reg [WIDTH-1:0] quotient_next;

    always @* begin
        remainder_next = {remainder_work[WIDTH-1:0],
                          quotient_work[WIDTH-1]};
        quotient_next = {quotient_work[WIDTH-2:0], 1'b0};
        if (remainder_next >= {1'b0, divisor_magnitude}) begin
            remainder_next = remainder_next - {1'b0, divisor_magnitude};
            quotient_next[0] = 1'b1;
        end
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            remainder_work <= {(WIDTH+1){1'b0}};
            quotient_work <= {WIDTH{1'b0}};
            divisor_magnitude <= {WIDTH{1'b0}};
            quotient_negative <= 1'b0;
            bit_count <= 16'd0;
            busy <= 1'b0;
            done <= 1'b0;
            divide_by_zero <= 1'b0;
            quotient <= {WIDTH{1'b0}};
        end else begin
            done <= 1'b0;
            divide_by_zero <= 1'b0;

            if (start && !busy) begin
                if (divisor == {WIDTH{1'b0}}) begin
                    quotient <= {WIDTH{1'b0}};
                    divide_by_zero <= 1'b1;
                    done <= 1'b1;
                end else begin
                    remainder_work <= {(WIDTH+1){1'b0}};
                    quotient_work <= dividend[WIDTH-1] ?
                        ((~dividend) + 1'b1) : dividend;
                    divisor_magnitude <= divisor[WIDTH-1] ?
                        ((~divisor) + 1'b1) : divisor;
                    quotient_negative <= dividend[WIDTH-1] ^
                                         divisor[WIDTH-1];
                    bit_count <= 16'd0;
                    busy <= 1'b1;
                end
            end else if (busy) begin
                remainder_work <= remainder_next;
                quotient_work <= quotient_next;
                if (bit_count == WIDTH-1) begin
                    quotient <= quotient_negative ?
                        -$signed(quotient_next) : $signed(quotient_next);
                    busy <= 1'b0;
                    done <= 1'b1;
                end else begin
                    bit_count <= bit_count + 1'b1;
                end
            end
        end
    end
endmodule
