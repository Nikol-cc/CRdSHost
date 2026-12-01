`timescale 1ns/1ps

// Converts one signed 16-bit acquisition sample to the Q20 format used by
// the CRDS fitting core.  With Q20_SHIFT=5, -32768 maps to -1.0 and
// +32767 maps to approximately +1.0.
module crds_adc16_to_q20 #(
    parameter integer Q20_SHIFT = 5,
    parameter signed [31:0] OFFSET_Q20 = 32'sd0
) (
    input  wire signed [15:0] sample_s16,
    output wire signed [31:0] sample_q20
);
    wire signed [31:0] sample_extended;

    assign sample_extended = {{16{sample_s16[15]}}, sample_s16};
    assign sample_q20 = (sample_extended <<< Q20_SHIFT) + OFFSET_Q20;
endmodule
