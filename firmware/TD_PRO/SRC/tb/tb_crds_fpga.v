`timescale 1ns/1ps

module tb_crds_fpga;
    parameter N_SAMPLE = 1200;
    parameter N_TRACE = 30;
    parameter N_EXECUTE = N_TRACE;
    parameter Q_SCALE = 1048576;
    parameter LOG_TAU_TOLERANCE_Q20 = 256;

    reg clk;
    reg rst_n;
    reg start;
    reg signed [31:0] initial_log_amp_q20;
    reg signed [31:0] initial_log_tau_q20;
    reg signed [31:0] initial_baseline_q20;
    wire [10:0] sample_addr;
    reg signed [31:0] sample_q20;
    wire nm_busy;
    wire nm_done;
    wire signed [31:0] best_log_amp_q20;
    wire signed [31:0] best_log_tau_q20;
    wire signed [31:0] best_baseline_q20;
    wire [63:0] best_sse;
    wire [15:0] iteration_count;

    wire signed [31:0] tau_us_q20;
    reg tau_exp_start;
    wire tau_exp_busy;
    wire tau_exp_done;
    reg lambda_start;
    wire lambda_done;
    wire signed [63:0] lambda_nano;
    reg accum_clear;
    reg accum_valid;
    reg [1:0] wavelength_index;
    wire mean_valid;
    wire [1:0] mean_wavelength_index;
    wire signed [63:0] mean_lambda_nano;

    reg signed [31:0] sample_memory [0:N_TRACE*N_SAMPLE-1];
    reg signed [31:0] init_memory [0:N_TRACE*3-1];
    reg signed [31:0] expected_log_tau [0:N_TRACE-1];
    reg signed [63:0] expected_lambda [0:N_TRACE-1];

    integer trace_id;
    integer output_file;
    integer error_count;
    integer log_tau_error;
    real tau_us_real;

    always #5 clk = ~clk;
    always @* sample_q20 = sample_memory[trace_id*N_SAMPLE + sample_addr];

    crds_nelder_mead #(
        .N_SAMPLE(N_SAMPLE), .NM_ITERATIONS(160),
        .EXP_ROM_FILE("Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem")
    ) dut (
        .clk(clk), .rst_n(rst_n), .start(start),
        .initial_log_amp_q20(initial_log_amp_q20),
        .initial_log_tau_q20(initial_log_tau_q20),
        .initial_baseline_q20(initial_baseline_q20),
        .sample_addr(sample_addr), .sample_q20(sample_q20),
        .busy(nm_busy), .done(nm_done),
        .best_log_amp_q20(best_log_amp_q20),
        .best_log_tau_q20(best_log_tau_q20),
        .best_baseline_q20(best_baseline_q20),
        .best_sse(best_sse), .iteration_count(iteration_count)
    );

    crds_exp_lut #(.ROM_FILE("Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem")) u_tau_exp (
        .clk(clk), .rst_n(rst_n), .start(tau_exp_start),
        .x_q20(best_log_tau_q20), .busy(tau_exp_busy),
        .done(tau_exp_done), .exp_q20(tau_us_q20)
    );

    crds_lambda_calc u_lambda (
        .clk(clk), .rst_n(rst_n), .start(lambda_start),
        .tau_us_q20(tau_us_q20),
        .reference_tau_us_q20(32'sd52428800), .done(lambda_done),
        .lambda_nano_cm_inv(lambda_nano)
    );

    crds_lambda_accum u_accum (
        .clk(clk), .rst_n(rst_n), .clear(accum_clear),
        .valid(accum_valid), .wavelength_index(wavelength_index),
        .lambda_nano_cm_inv(lambda_nano), .mean_valid(mean_valid),
        .mean_wavelength_index(mean_wavelength_index),
        .mean_lambda_nano_cm_inv(mean_lambda_nano)
    );

    initial begin
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/samples_q20.mem", sample_memory);
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/init_params_q20.mem", init_memory);
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/expected_log_tau_q20.mem", expected_log_tau);
        $readmemh("Z:/AI_TEST/TD_PRO/vectors/expected_lambda_nano.mem", expected_lambda);
        clk = 1'b0;
        rst_n = 1'b0;
        start = 1'b0;
        tau_exp_start = 1'b0;
        lambda_start = 1'b0;
        accum_clear = 1'b0;
        accum_valid = 1'b0;
        trace_id = 0;
        error_count = 0;
        initial_log_amp_q20 = 32'sd0;
        initial_log_tau_q20 = 32'sd0;
        initial_baseline_q20 = 32'sd0;
        wavelength_index = 2'd0;
        if (N_EXECUTE == 1)
            output_file = $fopen("sim_results_one_trace.csv", "w");
        else
            output_file = $fopen("sim_results.csv", "w");
        $fwrite(output_file,
            "trace_id,wavelength_index,repeat,tau_us,lambda_nano_cm_inv,expected_lambda_nano,error_nano\n");

        repeat (5) @(posedge clk);
        rst_n <= 1'b1;
        @(posedge clk);
        accum_clear <= 1'b1;
        @(posedge clk);
        accum_clear <= 1'b0;

        for (trace_id = 0; trace_id < N_EXECUTE; trace_id = trace_id + 1) begin
            initial_log_amp_q20 = init_memory[trace_id*3];
            initial_log_tau_q20 = init_memory[trace_id*3 + 1];
            initial_baseline_q20 = init_memory[trace_id*3 + 2];
            wavelength_index = trace_id / 10;
            @(posedge clk);
            start <= 1'b1;
            @(posedge clk);
            start <= 1'b0;
            wait (nm_done === 1'b1);
            #1;
            log_tau_error = $signed(best_log_tau_q20) -
                            $signed(expected_log_tau[trace_id]);
            if ((log_tau_error > LOG_TAU_TOLERANCE_Q20) ||
                (log_tau_error < -LOG_TAU_TOLERANCE_Q20)) begin
                $display("ERROR trace %0d log_tau got %0d expected %0d",
                    trace_id, $signed(best_log_tau_q20),
                    $signed(expected_log_tau[trace_id]));
                error_count = error_count + 1;
            end

            @(posedge clk);
            tau_exp_start <= 1'b1;
            @(posedge clk);
            tau_exp_start <= 1'b0;
            wait (tau_exp_done === 1'b1);
            #1;
            @(posedge clk);
            lambda_start <= 1'b1;
            @(posedge clk);
            lambda_start <= 1'b0;
            wait (lambda_done === 1'b1);
            #1;
            tau_us_real = $itor($signed(tau_us_q20)) / Q_SCALE;
            if ($signed(lambda_nano) !== $signed(expected_lambda[trace_id])) begin
                $display("ERROR trace %0d lambda got %0d expected %0d",
                    trace_id, $signed(lambda_nano),
                    $signed(expected_lambda[trace_id]));
                error_count = error_count + 1;
            end
            $fwrite(output_file, "%0d,%0d,%0d,%.9f,%0d,%0d,%0d\n",
                trace_id, wavelength_index, (trace_id % 10) + 1,
                tau_us_real, $signed(lambda_nano),
                $signed(expected_lambda[trace_id]),
                $signed(lambda_nano) - $signed(expected_lambda[trace_id]));
            @(posedge clk);
            accum_valid <= 1'b1;
            @(posedge clk);
            accum_valid <= 1'b0;
            #1;
            if (mean_valid)
                $display("wavelength %0d mean lambda = %0d nano-cm^-1",
                    mean_wavelength_index, $signed(mean_lambda_nano));
        end

        repeat (3) @(posedge clk);
        $fclose(output_file);
        if (error_count == 0)
            $display("PASS: all %0d traces passed; lambda exact and log_tau within %0d Q20 LSB",
                N_EXECUTE, LOG_TAU_TOLERANCE_Q20);
        else
            $display("FAIL: %0d mismatches", error_count);
        $finish;
    end

    initial begin
        #2000000000;
        $display("ERROR: simulation timeout");
        $finish;
    end
endmodule
