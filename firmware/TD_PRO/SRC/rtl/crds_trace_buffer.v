`timescale 1ns/1ps

module crds_trace_buffer #(
    parameter integer N_SAMPLE = 1200,
    parameter integer SAMPLE_ADDR_WIDTH =
        (N_SAMPLE <= 2) ? 1 : (N_SAMPLE <= 4) ? 2 :
        (N_SAMPLE <= 8) ? 3 : (N_SAMPLE <= 16) ? 4 :
        (N_SAMPLE <= 32) ? 5 : (N_SAMPLE <= 64) ? 6 :
        (N_SAMPLE <= 128) ? 7 : (N_SAMPLE <= 256) ? 8 :
        (N_SAMPLE <= 512) ? 9 : (N_SAMPLE <= 1024) ? 10 :
        (N_SAMPLE <= 2048) ? 11 : (N_SAMPLE <= 4096) ? 12 :
        (N_SAMPLE <= 8192) ? 13 : (N_SAMPLE <= 16384) ? 14 :
        (N_SAMPLE <= 32768) ? 15 : 16
) (
    input  wire                    clk,
    input  wire                    write_enable,
    input  wire [SAMPLE_ADDR_WIDTH-1:0] write_address,
    input  wire signed [31:0]      write_data_q20,
    input  wire [SAMPLE_ADDR_WIDTH-1:0] read_address,
    output reg signed [31:0]       read_data_q20
);
    reg signed [31:0] sample_memory [0:N_SAMPLE-1];

    always @(posedge clk) begin
        if (write_enable && write_address < N_SAMPLE)
            sample_memory[write_address] <= write_data_q20;

        if (read_address < N_SAMPLE)
            read_data_q20 <= sample_memory[read_address];
        else
            read_data_q20 <= 32'sd0;
    end
endmodule
