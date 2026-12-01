`timescale 1ns/1ps

module tb_crds_adc16_stream_top;
    parameter integer N_SAMPLE = 1200;
    parameter integer N_TRACE = 10;

    reg clk;
    reg rst_n;
    reg clear_averages;
    reg capture_start;
    reg [1:0] capture_wavelength_index;
    reg signed [31:0] capture_reference_tau_us_q20;
    reg adc_sample_valid;
    reg signed [15:0] adc_sample_s16;
    wire adc_sample_ready;
    wire busy;
    wire final_lambda_valid;
    wire [1:0] final_wavelength_index;
    wire signed [31:0] final_lambda_nano_cm_inv;

    reg signed [31:0] sample_memory [0:30*N_SAMPLE-1];
    integer trace_number;
    integer sample_number;
    integer result_count;
    integer error_count;

    // Shift by six in this test so that the simulated peaks (slightly above
    // 1.0) remain inside the signed 16-bit input range.
    crds_adc16_stream_top #(
        .N_SAMPLE(N_SAMPLE),
        .N_REPEAT(N_TRACE),
        .NM_ITERATIONS(1),
        .ADC_Q20_SHIFT(6)
    ) dut (
        .clk(clk),
        .rst_n(rst_n),
        .clear_averages(clear_averages),
        .capture_start(capture_start),
        .capture_wavelength_index(capture_wavelength_index),
        .capture_reference_tau_us_q20(capture_reference_tau_us_q20),
        .adc_sample_valid(adc_sample_valid),
        .adc_sample_s16(adc_sample_s16),
        .adc_sample_ready(adc_sample_ready),
        .busy(busy),
        .final_lambda_valid(final_lambda_valid),
        .final_wavelength_index(final_wavelength_index),
        .final_lambda_nano_cm_inv(final_lambda_nano_cm_inv)
    );

    always #5 clk = ~clk;

    always @(posedge clk) begin
        if (final_lambda_valid) begin
            result_count = result_count + 1;
            if (final_wavelength_index != 2'd0 ||
                ^final_lambda_nano_cm_inv === 1'bx) begin
                $display("ERROR: invalid final result");
                error_count = error_count + 1;
            end else begin
                $display("wavelength %0d final lambda = %0d nano-cm^-1",
                    final_wavelength_index,
                    $signed(final_lambda_nano_cm_inv));
            end
        end
    end

    initial begin
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/samples_q20.mem", sample_memory);
        clk = 1'b0;
        rst_n = 1'b0;
        clear_averages = 1'b0;
        capture_start = 1'b0;
        capture_wavelength_index = 2'd0;
        capture_reference_tau_us_q20 = 32'sd52428800;
        adc_sample_valid = 1'b0;
        adc_sample_s16 = 16'sd0;
        result_count = 0;
        error_count = 0;

        repeat (5) @(posedge clk);
        rst_n <= 1'b1;
        @(negedge clk);
        clear_averages = 1'b1;
        @(negedge clk);
        clear_averages = 1'b0;

        for (trace_number = 0; trace_number < N_TRACE;
             trace_number = trace_number + 1) begin
            @(negedge clk);
            capture_start = 1'b1;
            @(negedge clk);
            capture_start = 1'b0;
            wait (adc_sample_ready === 1'b1);

            for (sample_number = 0; sample_number < N_SAMPLE;
                 sample_number = sample_number + 1) begin
                @(negedge clk);
                adc_sample_s16 = $signed(
                    sample_memory[trace_number*N_SAMPLE + sample_number]) >>> 6;
                adc_sample_valid = 1'b1;
            end
            @(negedge clk);
            adc_sample_valid = 1'b0;
            adc_sample_s16 = 16'sd0;
            wait (busy === 1'b0);
        end

        repeat (4) @(posedge clk);
        if (result_count != 1) begin
            $display("ERROR: result_count=%0d expected=1", result_count);
            error_count = error_count + 1;
        end

        if (error_count == 0)
            $display("PASS: ADC16 stream processed 10 sequential traces and produced one mean");
        else
            $display("FAIL: ADC16 streaming top found %0d errors", error_count);
        $finish;
    end

    initial begin
        #1000000000;
        $display("ERROR: ADC16 streaming simulation timeout");
        $finish;
    end
endmodule
