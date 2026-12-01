`timescale 1ns/1ps

module tb_crds_adc16_to_q20;
    reg signed [15:0] sample_s16;
    wire signed [31:0] sample_q20;
    integer error_count;

    crds_adc16_to_q20 dut (
        .sample_s16(sample_s16),
        .sample_q20(sample_q20)
    );

    task check_sample;
        input signed [15:0] input_value;
        input signed [31:0] expected_value;
        begin
            sample_s16 = input_value;
            #1;
            if ($signed(sample_q20) !== $signed(expected_value)) begin
                $display("ERROR: input=%0d output=%0d expected=%0d",
                    $signed(input_value), $signed(sample_q20),
                    $signed(expected_value));
                error_count = error_count + 1;
            end
        end
    endtask

    initial begin
        error_count = 0;
        check_sample( 16'sd0,      32'sd0);
        check_sample( 16'sd1,      32'sd32);
        check_sample(-16'sd1,     -32'sd32);
        check_sample( 16'sd1234,   32'sd39488);
        check_sample(-16'sd1234,  -32'sd39488);
        check_sample( 16'sd32767,  32'sd1048544);
        check_sample(-16'sd32768, -32'sd1048576);

        if (error_count == 0)
            $display("PASS: signed ADC16 to Q20 conversion");
        else
            $display("FAIL: ADC16 conversion found %0d errors", error_count);
        $finish;
    end
endmodule
