`timescale 1ns/1ps

module tb_crds_parameters;
    parameter integer TEST_N_SAMPLE = 17;
    parameter integer TEST_N_WAVELENGTH = 5;
    parameter integer TEST_N_REPEAT = 3;
    parameter integer TEST_SAMPLE_ADDR_WIDTH = 5;
    parameter integer TEST_WAVELENGTH_INDEX_WIDTH = 3;

    reg clk;
    reg rst_n;
    reg clear;
    reg valid;
    reg [TEST_WAVELENGTH_INDEX_WIDTH-1:0] wavelength_index;
    reg signed [63:0] lambda_value;
    wire mean_valid;
    wire [TEST_WAVELENGTH_INDEX_WIDTH-1:0] mean_wavelength_index;
    wire signed [63:0] mean_lambda;

    reg buffer_write_enable;
    reg [TEST_SAMPLE_ADDR_WIDTH-1:0] buffer_write_address;
    reg signed [31:0] buffer_write_data;
    reg [TEST_SAMPLE_ADDR_WIDTH-1:0] buffer_read_address;
    wire signed [31:0] buffer_read_data;

    integer wave_number;
    integer repeat_number;
    integer mean_count;
    integer error_count;
    reg signed [63:0] expected_mean;

    crds_lambda_accum #(
        .N_WAVELENGTH(TEST_N_WAVELENGTH),
        .N_REPEAT(TEST_N_REPEAT)
    ) u_accum (
        .clk(clk),
        .rst_n(rst_n),
        .clear(clear),
        .valid(valid),
        .wavelength_index(wavelength_index),
        .lambda_nano_cm_inv(lambda_value),
        .mean_valid(mean_valid),
        .mean_wavelength_index(mean_wavelength_index),
        .mean_lambda_nano_cm_inv(mean_lambda)
    );

    crds_trace_buffer #(
        .N_SAMPLE(TEST_N_SAMPLE)
    ) u_buffer (
        .clk(clk),
        .write_enable(buffer_write_enable),
        .write_address(buffer_write_address),
        .write_data_q20(buffer_write_data),
        .read_address(buffer_read_address),
        .read_data_q20(buffer_read_data)
    );

    always #5 clk = ~clk;

    always @(posedge clk) begin
        if (mean_valid) begin
            expected_mean = mean_wavelength_index * 64'd1000 + 64'd10;
            if ($signed(mean_lambda) != expected_mean) begin
                $display("ERROR: wave=%0d mean=%0d expected=%0d",
                    mean_wavelength_index, $signed(mean_lambda),
                    $signed(expected_mean));
                error_count = error_count + 1;
            end
            mean_count = mean_count + 1;
        end
    end

    initial begin
        clk = 1'b0;
        rst_n = 1'b0;
        clear = 1'b0;
        valid = 1'b0;
        wavelength_index = 0;
        lambda_value = 0;
        buffer_write_enable = 1'b0;
        buffer_write_address = 0;
        buffer_write_data = 0;
        buffer_read_address = 0;
        mean_count = 0;
        error_count = 0;

        repeat (3) @(posedge clk);
        rst_n <= 1'b1;

        // N_SAMPLE=17 must automatically create a 5-bit address interface.
        @(negedge clk);
        buffer_write_address = TEST_N_SAMPLE-1;
        buffer_write_data = 32'sd123456;
        buffer_write_enable = 1'b1;
        @(negedge clk);
        buffer_write_enable = 1'b0;
        buffer_read_address = TEST_N_SAMPLE-1;
        @(posedge clk);
        #1;
        if ($signed(buffer_read_data) != 32'sd123456) begin
            $display("ERROR: configurable trace buffer address failed");
            error_count = error_count + 1;
        end

        // Five wavelengths, three acquisitions per wavelength.
        for (wave_number = 0; wave_number < TEST_N_WAVELENGTH;
             wave_number = wave_number + 1) begin
            for (repeat_number = 0; repeat_number < TEST_N_REPEAT;
                 repeat_number = repeat_number + 1) begin
                @(negedge clk);
                wavelength_index = wave_number;
                lambda_value = wave_number*1000 + repeat_number*10;
                valid = 1'b1;
                @(negedge clk);
                valid = 1'b0;
            end
        end

        repeat (3) @(posedge clk);
        if (mean_count != TEST_N_WAVELENGTH) begin
            $display("ERROR: mean_count=%0d expected=%0d",
                mean_count, TEST_N_WAVELENGTH);
            error_count = error_count + 1;
        end

        if (error_count == 0)
            $display("PASS: N_WAVELENGTH, N_REPEAT and N_SAMPLE are configurable");
        else
            $display("FAIL: parameter test found %0d errors", error_count);
        $finish;
    end
endmodule
