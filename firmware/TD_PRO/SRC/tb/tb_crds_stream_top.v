`timescale 1ns/1ps

module tb_crds_stream_top #(
    parameter integer NM_ITERATIONS = 1
);
    parameter integer N_SAMPLE = 1200;
    parameter integer N_TRACE = 30;

    reg clk;
    reg rst_n;
    reg clear_averages;
    reg capture_start;
    reg [1:0] capture_wavelength_index;
    reg signed [31:0] capture_reference_tau_us_q20;
    reg sample_valid;
    reg signed [31:0] sample_data_q20;
    wire sample_ready;
    wire [10:0] sample_count;
    wire busy;
    wire trace_result_valid;
    wire [1:0] trace_wavelength_index;
    wire signed [31:0] trace_tau_us_q20;
    wire signed [31:0] trace_lambda_nano_cm_inv;
    wire mean_valid;
    wire [1:0] mean_wavelength_index;
    wire signed [31:0] mean_lambda_nano_cm_inv;

    reg signed [31:0] sample_memory [0:N_TRACE*N_SAMPLE-1];
    reg signed [63:0] expected_lambda [0:N_TRACE-1];
    reg signed [31:0] observed_mean [0:2];
    reg signed [63:0] lambda_difference;
    integer active_trace_id;
    integer result_count;
    integer mean_count;
    integer error_count;
    integer output_file;
    integer i;

    crds_stream_top #(
        .N_SAMPLE(N_SAMPLE),
        .N_REPEAT(10),
        .NM_ITERATIONS(NM_ITERATIONS)
    ) dut (
        .clk(clk),
        .rst_n(rst_n),
        .clear_averages(clear_averages),
        .capture_start(capture_start),
        .capture_wavelength_index(capture_wavelength_index),
        .capture_reference_tau_us_q20(capture_reference_tau_us_q20),
        .sample_valid(sample_valid),
        .sample_data_q20(sample_data_q20),
        .sample_ready(sample_ready),
        .sample_count(sample_count),
        .busy(busy),
        .trace_result_valid(trace_result_valid),
        .trace_wavelength_index(trace_wavelength_index),
        .trace_tau_us_q20(trace_tau_us_q20),
        .trace_lambda_nano_cm_inv(trace_lambda_nano_cm_inv),
        .mean_valid(mean_valid),
        .mean_wavelength_index(mean_wavelength_index),
        .mean_lambda_nano_cm_inv(mean_lambda_nano_cm_inv)
    );

    always #5 clk = ~clk;

    task send_trace;
        input integer trace_number;
        input [1:0] wavelength_number;
        integer sample_number;
        begin
            active_trace_id = trace_number;
            @(negedge clk);
            capture_wavelength_index = wavelength_number;
            capture_start = 1'b1;
            @(negedge clk);
            capture_start = 1'b0;
            wait (sample_ready === 1'b1);

            for (sample_number = 0; sample_number < N_SAMPLE;
                 sample_number = sample_number + 1) begin
                @(negedge clk);
                sample_data_q20 = sample_memory[trace_number*N_SAMPLE + sample_number];
                sample_valid = 1'b1;
            end
            @(negedge clk);
            sample_valid = 1'b0;
            sample_data_q20 = 32'sd0;

            wait (trace_result_valid === 1'b1);
            wait (busy === 1'b0);
        end
    endtask

    always @(posedge clk) begin
        if (trace_result_valid) begin
            result_count = result_count + 1;
            lambda_difference = $signed(trace_lambda_nano_cm_inv) -
                                $signed(expected_lambda[active_trace_id]);
            $fwrite(output_file, "%0d,%0d,%0d,%0d,%0d,%0d\n",
                active_trace_id, trace_wavelength_index,
                $signed(trace_tau_us_q20),
                $signed(trace_lambda_nano_cm_inv),
                $signed(expected_lambda[active_trace_id]),
                $signed(lambda_difference));

            if ((^trace_tau_us_q20 === 1'bx) ||
                (^trace_lambda_nano_cm_inv === 1'bx)) begin
                $display("ERROR: unknown result on trace %0d", active_trace_id);
                error_count = error_count + 1;
            end

            if (NM_ITERATIONS == 160 &&
                (lambda_difference > 20 || lambda_difference < -20)) begin
                $display("ERROR: trace %0d lambda error %0d exceeds tolerance",
                    active_trace_id, $signed(lambda_difference));
                error_count = error_count + 1;
            end
        end

        if (mean_valid) begin
            mean_count = mean_count + 1;
            observed_mean[mean_wavelength_index] = mean_lambda_nano_cm_inv;
            $display("wavelength %0d final lambda = %0d nano-cm^-1",
                mean_wavelength_index, $signed(mean_lambda_nano_cm_inv));
        end
    end

    initial begin
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/samples_q20.mem", sample_memory);
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/expected_lambda_nano.mem", expected_lambda);
        clk = 1'b0;
        rst_n = 1'b0;
        clear_averages = 1'b0;
        capture_start = 1'b0;
        capture_wavelength_index = 2'd0;
        capture_reference_tau_us_q20 = 32'sd52428800;
        sample_valid = 1'b0;
        sample_data_q20 = 32'sd0;
        active_trace_id = 0;
        result_count = 0;
        mean_count = 0;
        error_count = 0;
        for (i = 0; i < 3; i = i + 1)
            observed_mean[i] = 32'sd0;

        output_file = $fopen("Z:/AI_TEST/TD_PRO/stream_results.csv", "w");
        $fwrite(output_file,
            "trace_id,wavelength_index,tau_us_q20,lambda_nano_cm_inv,expected_lambda_nano,error_nano\n");

        repeat (5) @(posedge clk);
        rst_n <= 1'b1;
        @(negedge clk);
        clear_averages = 1'b1;
        @(negedge clk);
        clear_averages = 1'b0;

        for (i = 0; i < N_TRACE; i = i + 1)
            send_trace(i, i / 10);

        repeat (4) @(posedge clk);
        $fclose(output_file);

        if (result_count != 30) begin
            $display("ERROR: result_count=%0d expected=30", result_count);
            error_count = error_count + 1;
        end
        if (mean_count != 3) begin
            $display("ERROR: mean_count=%0d expected=3", mean_count);
            error_count = error_count + 1;
        end

        if (error_count == 0)
            $display("PASS: streaming top processed one trace at a time and produced 3 means");
        else
            $display("FAIL: streaming top found %0d errors", error_count);
        $finish;
    end

    initial begin
        #2000000000;
        $display("ERROR: streaming simulation timeout");
        $finish;
    end
endmodule
