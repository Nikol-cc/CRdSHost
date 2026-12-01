`timescale 1ns/1ps

module crds_preset_rom #(
    parameter integer SAMPLE_COUNT = 36000,
    parameter integer INIT_COUNT = 90,
    parameter SAMPLE_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/samples_q20.mem",
    parameter INIT_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/init_params_q20.mem"
) (
    input  wire                    clk,
    input  wire [15:0]             sample_address,
    output reg signed [31:0]       sample_q20,
    input  wire [6:0]              init_base_address,
    output wire signed [31:0]      initial_log_amp_q20,
    output wire signed [31:0]      initial_log_tau_q20,
    output wire signed [31:0]      initial_baseline_q20
);
    reg signed [31:0] sample_memory [0:SAMPLE_COUNT-1];
    reg signed [31:0] init_memory [0:INIT_COUNT-1];

    initial begin
        $readmemh(SAMPLE_ROM_FILE, sample_memory);
        $readmemh(INIT_ROM_FILE, init_memory);
    end

    always @(posedge clk) begin
        if (sample_address < SAMPLE_COUNT)
            sample_q20 <= sample_memory[sample_address];
        else
            sample_q20 <= 32'sd0;
    end

    assign initial_log_amp_q20 = init_memory[init_base_address];
    assign initial_log_tau_q20 = init_memory[init_base_address + 1'b1];
    assign initial_baseline_q20 = init_memory[init_base_address + 2'd2];
endmodule
