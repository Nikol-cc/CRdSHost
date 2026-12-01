`timescale 1ns/1ps

module crds_exp_lut #(
    parameter ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem"
) (
    input  wire                     clk,
    input  wire                     rst_n,
    input  wire                     start,
    input  wire signed [31:0]       x_q20,
    output reg                      busy,
    output reg                      done,
    output reg signed [31:0]        exp_q20
);
    localparam signed [31:0] X_MIN_Q20 = -32'sd8388608;
    localparam signed [31:0] X_MAX_Q20 =  32'sd5242880;
    localparam signed [63:0] X_RANGE_Q20 = 64'sd13631488;
    localparam integer LUT_INTERVALS = 4096;
    localparam signed [31:0] EXP_MAX_Q20 = 32'sd155622477;
    localparam [1:0] ST_IDLE = 2'd0;
    localparam [1:0] ST_READ_Y0 = 2'd1;
    localparam [1:0] ST_READ_Y1 = 2'd2;
    localparam [1:0] ST_INTERPOLATE = 2'd3;

    reg [1:0] state;
    reg signed [31:0] rom [0:LUT_INTERVALS-1];
    reg [11:0] address;
    reg signed [63:0] remainder;
    reg signed [31:0] y0;
    reg signed [31:0] y1;
    reg signed [63:0] shifted_comb;
    reg signed [63:0] scaled_comb;
    reg [11:0] address_comb;
    reg signed [63:0] remainder_comb;
    reg signed [63:0] interpolation_comb;

`ifndef CRDS_NO_ROM_INIT
    initial begin
        $readmemh(ROM_FILE, rom);
    end
`endif

    always @* begin
        shifted_comb = $signed(x_q20) - X_MIN_Q20;
        scaled_comb = shifted_comb * LUT_INTERVALS;
        address_comb = scaled_comb / X_RANGE_Q20;
        remainder_comb = scaled_comb - address_comb * X_RANGE_Q20;
        interpolation_comb = $signed(y0) +
            (($signed(y1) - $signed(y0)) * remainder) / X_RANGE_Q20;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= ST_IDLE;
            busy <= 1'b0;
            done <= 1'b0;
            exp_q20 <= 32'sd0;
            address <= 12'd0;
            remainder <= 64'sd0;
            y0 <= 32'sd0;
            y1 <= 32'sd0;
        end else begin
            done <= 1'b0;
            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                    if (start) begin
                        busy <= 1'b1;
                        if ($signed(x_q20) <= X_MIN_Q20) begin
                            exp_q20 <= rom[0];
                            busy <= 1'b0;
                            done <= 1'b1;
                        end else if ($signed(x_q20) >= X_MAX_Q20) begin
                            exp_q20 <= EXP_MAX_Q20;
                            busy <= 1'b0;
                            done <= 1'b1;
                        end else begin
                            address <= address_comb;
                            remainder <= remainder_comb;
                            state <= ST_READ_Y0;
                        end
                    end
                end
                ST_READ_Y0: begin
                    y0 <= rom[address];
                    state <= ST_READ_Y1;
                end
                ST_READ_Y1: begin
                    if (address == LUT_INTERVALS-1)
                        y1 <= EXP_MAX_Q20;
                    else
                        y1 <= rom[address + 1'b1];
                    state <= ST_INTERPOLATE;
                end
                ST_INTERPOLATE: begin
                    exp_q20 <= interpolation_comb[31:0];
                    busy <= 1'b0;
                    done <= 1'b1;
                    state <= ST_IDLE;
                end
                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
