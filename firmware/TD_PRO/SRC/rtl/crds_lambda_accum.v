`timescale 1ns/1ps

module crds_lambda_accum #(
    parameter integer N_WAVELENGTH = 3,
    parameter integer N_REPEAT = 10,
    parameter integer WAVELENGTH_INDEX_WIDTH =
        (N_WAVELENGTH <= 2) ? 1 : (N_WAVELENGTH <= 4) ? 2 :
        (N_WAVELENGTH <= 8) ? 3 : (N_WAVELENGTH <= 16) ? 4 :
        (N_WAVELENGTH <= 32) ? 5 : (N_WAVELENGTH <= 64) ? 6 :
        (N_WAVELENGTH <= 128) ? 7 : 8,
    parameter integer REPEAT_COUNT_WIDTH =
        (N_REPEAT <= 2) ? 1 : (N_REPEAT <= 4) ? 2 :
        (N_REPEAT <= 8) ? 3 : (N_REPEAT <= 16) ? 4 :
        (N_REPEAT <= 32) ? 5 : (N_REPEAT <= 64) ? 6 :
        (N_REPEAT <= 128) ? 7 : (N_REPEAT <= 256) ? 8 : 16
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    clear,
    input  wire                    valid,
    input  wire [WAVELENGTH_INDEX_WIDTH-1:0] wavelength_index,
    input  wire signed [63:0]      lambda_nano_cm_inv,
    output reg                     mean_valid,
    output reg [WAVELENGTH_INDEX_WIDTH-1:0] mean_wavelength_index,
    output reg signed [63:0]       mean_lambda_nano_cm_inv
);
    reg signed [63:0] sum [0:N_WAVELENGTH-1];
    reg [REPEAT_COUNT_WIDTH-1:0] count [0:N_WAVELENGTH-1];
    reg signed [63:0] new_sum;
    integer i;

    always @* begin
        if (wavelength_index < N_WAVELENGTH)
            new_sum = sum[wavelength_index] + lambda_nano_cm_inv;
        else
            new_sum = lambda_nano_cm_inv;
    end

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            mean_valid <= 1'b0;
            mean_wavelength_index <= {WAVELENGTH_INDEX_WIDTH{1'b0}};
            mean_lambda_nano_cm_inv <= 64'sd0;
            for (i = 0; i < N_WAVELENGTH; i = i + 1) begin
                sum[i] <= 64'sd0;
                count[i] <= {REPEAT_COUNT_WIDTH{1'b0}};
            end
        end else begin
            mean_valid <= 1'b0;
            if (clear) begin
                for (i = 0; i < N_WAVELENGTH; i = i + 1) begin
                    sum[i] <= 64'sd0;
                    count[i] <= {REPEAT_COUNT_WIDTH{1'b0}};
                end
            end else if (valid && wavelength_index < N_WAVELENGTH) begin
                sum[wavelength_index] <= new_sum;
                if (count[wavelength_index] == N_REPEAT-1) begin
                    mean_lambda_nano_cm_inv <= new_sum / N_REPEAT;
                    mean_wavelength_index <= wavelength_index;
                    mean_valid <= 1'b1;
                    count[wavelength_index] <= {REPEAT_COUNT_WIDTH{1'b0}};
                    sum[wavelength_index] <= 64'sd0;
                end else begin
                    count[wavelength_index] <= count[wavelength_index] + 1'b1;
                end
            end
        end
    end
endmodule
