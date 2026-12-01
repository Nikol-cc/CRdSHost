`timescale 1ns/1ps

module tb_crds_fpga_top #(
    parameter integer NM_ITERATIONS = 1
);
    reg clk;
    reg rst_n;
    reg start;
    wire busy;
    wire all_done;
    wire result_valid;
    wire [4:0] result_trace_index;
    wire [1:0] result_wavelength_index;
    wire [3:0] result_repeat_index;
    wire signed [31:0] result_tau_us_q20;
    wire signed [63:0] result_lambda_nano_cm_inv;
    wire mean_valid;
    wire [1:0] mean_wavelength_index;
    wire signed [63:0] mean_lambda_nano_cm_inv;
    wire signed [63:0] mean_lambda_0_nano_cm_inv;
    wire signed [63:0] mean_lambda_1_nano_cm_inv;
    wire signed [63:0] mean_lambda_2_nano_cm_inv;

    integer result_count;
    integer mean_count;
    integer error_count;
    integer output_file;

    crds_fpga_top #(
        .N_SAMPLE(1200),
        .N_TRACE(30),
        .N_REPEAT(10),
        .NM_ITERATIONS(NM_ITERATIONS)
    ) dut (
        .clk(clk),
        .rst_n(rst_n),
        .start(start),
        .busy(busy),
        .all_done(all_done),
        .result_valid(result_valid),
        .result_trace_index(result_trace_index),
        .result_wavelength_index(result_wavelength_index),
        .result_repeat_index(result_repeat_index),
        .result_tau_us_q20(result_tau_us_q20),
        .result_lambda_nano_cm_inv(result_lambda_nano_cm_inv),
        .mean_valid(mean_valid),
        .mean_wavelength_index(mean_wavelength_index),
        .mean_lambda_nano_cm_inv(mean_lambda_nano_cm_inv),
        .mean_lambda_0_nano_cm_inv(mean_lambda_0_nano_cm_inv),
        .mean_lambda_1_nano_cm_inv(mean_lambda_1_nano_cm_inv),
        .mean_lambda_2_nano_cm_inv(mean_lambda_2_nano_cm_inv)
    );

    always #5 clk = ~clk;

    always @(posedge clk) begin
        if (result_valid) begin
            result_count = result_count + 1;
            $fwrite(output_file, "%0d,%0d,%0d,%0d,%0d\n",
                result_trace_index, result_wavelength_index,
                result_repeat_index, $signed(result_tau_us_q20),
                $signed(result_lambda_nano_cm_inv));
            if ((^result_tau_us_q20 === 1'bx) ||
                (^result_lambda_nano_cm_inv === 1'bx)) begin
                $display("ERROR: unknown result on trace %0d", result_trace_index);
                error_count = error_count + 1;
            end
        end

        if (mean_valid) begin
            mean_count = mean_count + 1;
            $display("wavelength %0d mean lambda = %0d nano-cm^-1",
                mean_wavelength_index, $signed(mean_lambda_nano_cm_inv));
        end
    end

    initial begin
        clk = 1'b0;
        rst_n = 1'b0;
        start = 1'b0;
        result_count = 0;
        mean_count = 0;
        error_count = 0;
        output_file = $fopen("Z:/AI_TEST/TD_PRO/top_smoke_results.csv", "w");
        $fwrite(output_file,
            "trace_id,wavelength_index,repeat_index,tau_us_q20,lambda_nano_cm_inv\n");

        repeat (5) @(posedge clk);
        rst_n <= 1'b1;
        @(posedge clk);
        start <= 1'b1;
        @(posedge clk);
        start <= 1'b0;

        wait (all_done === 1'b1);
        repeat (3) @(posedge clk);
        $fclose(output_file);

        if (result_count != 30) begin
            $display("ERROR: result_count=%0d expected=30", result_count);
            error_count = error_count + 1;
        end
        if (mean_count != 3) begin
            $display("ERROR: mean_count=%0d expected=3", mean_count);
            error_count = error_count + 1;
        end
        if ((^mean_lambda_0_nano_cm_inv === 1'bx) ||
            (^mean_lambda_1_nano_cm_inv === 1'bx) ||
            (^mean_lambda_2_nano_cm_inv === 1'bx)) begin
            $display("ERROR: one or more mean results are unknown");
            error_count = error_count + 1;
        end

        if (NM_ITERATIONS == 160) begin
            if ($signed(mean_lambda_0_nano_cm_inv) !== 64'sd156) begin
                $display("ERROR: wavelength 0 mean=%0d expected=156",
                    $signed(mean_lambda_0_nano_cm_inv));
                error_count = error_count + 1;
            end
            if ($signed(mean_lambda_1_nano_cm_inv) !== 64'sd613) begin
                $display("ERROR: wavelength 1 mean=%0d expected=613",
                    $signed(mean_lambda_1_nano_cm_inv));
                error_count = error_count + 1;
            end
            if ($signed(mean_lambda_2_nano_cm_inv) !== 64'sd246) begin
                $display("ERROR: wavelength 2 mean=%0d expected=246",
                    $signed(mean_lambda_2_nano_cm_inv));
                error_count = error_count + 1;
            end
        end

        if (error_count == 0)
            $display("PASS: synthesizable top processed 30 traces and produced 3 means");
        else
            $display("FAIL: synthesizable top found %0d errors", error_count);
        $finish;
    end

    initial begin
        #2000000000;
        $display("ERROR: top-level smoke simulation timeout");
        $finish;
    end
endmodule
