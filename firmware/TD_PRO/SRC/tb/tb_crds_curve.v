`timescale 1ns/1ps

module tb_crds_curve;
    parameter N_SAMPLE = 1200;
    reg clk;
    reg rst_n;
    reg start;
    wire busy;
    wire sample_valid;
    wire [10:0] sample_index;
    wire signed [31:0] fitted_sample_q20;
    wire done;

    reg signed [31:0] best_params [0:89];
    reg signed [31:0] input_samples [0:35999];
    reg signed [31:0] expected_curve [0:N_SAMPLE-1];
    integer output_file;
    integer error_count;

    crds_curve_generator #(
        .N_SAMPLE(N_SAMPLE), .EXP_ROM_FILE("Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem")
    ) dut (
        .clk(clk), .rst_n(rst_n), .start(start),
        .p_log_amp_q20(best_params[0]),
        .p_log_tau_q20(best_params[1]),
        .p_baseline_q20(best_params[2]),
        .busy(busy), .sample_valid(sample_valid),
        .sample_index(sample_index), .fitted_sample_q20(fitted_sample_q20),
        .done(done)
    );

    always #5 clk = ~clk;

    always @(posedge clk) begin
        if (sample_valid) begin
            $fwrite(output_file, "%0d,%0d,%0d\n", sample_index,
                $signed(input_samples[sample_index]), $signed(fitted_sample_q20));
            if (fitted_sample_q20 !== expected_curve[sample_index]) begin
                $display("curve mismatch at %0d: got %0d expected %0d",
                    sample_index, $signed(fitted_sample_q20),
                    $signed(expected_curve[sample_index]));
                error_count = error_count + 1;
            end
        end
    end

    initial begin
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/expected_best_params_q20.mem", best_params);
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/samples_q20.mem", input_samples);
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/expected_curve_trace0_q20.mem", expected_curve);
        clk = 1'b0;
        rst_n = 1'b0;
        start = 1'b0;
        error_count = 0;
        output_file = $fopen("Z:/AI_TEST/TD_PRO/fpga_decay_curve.csv", "w");
        $fwrite(output_file, "sample_index,input_q20,fpga_fit_q20\n");
        repeat (5) @(posedge clk);
        rst_n <= 1'b1;
        @(posedge clk);
        start <= 1'b1;
        @(posedge clk);
        start <= 1'b0;
        wait (done === 1'b1);
        repeat (2) @(posedge clk);
        $fclose(output_file);
        if (error_count == 0)
            $display("PASS: 1200 FPGA fitted decay samples match reference");
        else
            $display("FAIL: %0d curve mismatches", error_count);
        $finish;
    end
endmodule
