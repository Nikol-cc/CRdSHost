`timescale 1ns/1ps

module tb_crds_physical_parameters;
    reg clk;
    reg rst_n;

    reg lambda_start;
    reg signed [31:0] tau_us_q20;
    reg signed [31:0] reference_tau_us_q20;
    wire lambda_done;
    wire signed [63:0] lambda_nano;

    reg objective_start;
    wire objective_zero_done;
    wire objective_one_done;
    wire [63:0] sse_zero_step;
    wire [63:0] sse_one_us_step;
    wire sample_addr_zero;
    wire sample_addr_one;

    integer error_count;

    crds_lambda_calc u_lambda (
        .clk(clk),
        .rst_n(rst_n),
        .start(lambda_start),
        .tau_us_q20(tau_us_q20),
        .reference_tau_us_q20(reference_tau_us_q20),
        .done(lambda_done),
        .lambda_nano_cm_inv(lambda_nano)
    );

    // With a zero time step, two unit samples exactly match A=1, tau=50,
    // B=0.  With a 1 us step, the second modeled sample decays and SSE grows.
    crds_objective #(
        .N_SAMPLE(2),
        .TIME_STEP_Q20(0)
    ) u_objective_zero_step (
        .clk(clk),
        .rst_n(rst_n),
        .start(objective_start),
        .p_log_amp_q20(32'sd0),
        .p_log_tau_q20(32'sd4102053),
        .p_baseline_q20(32'sd0),
        .sample_addr(sample_addr_zero),
        .sample_q20(32'sd1048576),
        .busy(),
        .done(objective_zero_done),
        .sse(sse_zero_step)
    );

    crds_objective #(
        .N_SAMPLE(2),
        .TIME_STEP_Q20(1048576)
    ) u_objective_one_us_step (
        .clk(clk),
        .rst_n(rst_n),
        .start(objective_start),
        .p_log_amp_q20(32'sd0),
        .p_log_tau_q20(32'sd4102053),
        .p_baseline_q20(32'sd0),
        .sample_addr(sample_addr_one),
        .sample_q20(32'sd1048576),
        .busy(),
        .done(objective_one_done),
        .sse(sse_one_us_step)
    );

    always #5 clk = ~clk;

    task calculate_lambda;
        input signed [31:0] measured_tau;
        input signed [31:0] reference_tau;
        input signed [63:0] expected_lambda;
        begin
            @(negedge clk);
            tau_us_q20 = measured_tau;
            reference_tau_us_q20 = reference_tau;
            lambda_start = 1'b1;
            @(negedge clk);
            lambda_start = 1'b0;
            wait (lambda_done === 1'b1);
            if ($signed(lambda_nano) != $signed(expected_lambda)) begin
                $display("ERROR: tau=%0d reference=%0d lambda=%0d expected=%0d",
                    measured_tau, reference_tau, $signed(lambda_nano),
                    $signed(expected_lambda));
                error_count = error_count + 1;
            end
        end
    endtask

    initial begin
        clk = 1'b0;
        rst_n = 1'b0;
        lambda_start = 1'b0;
        tau_us_q20 = 32'sd0;
        reference_tau_us_q20 = 32'sd0;
        objective_start = 1'b0;
        error_count = 0;

        repeat (4) @(posedge clk);
        rst_n <= 1'b1;

        // tau=tau0 must produce zero; tau=40 us and tau0=50 us produces 166.
        calculate_lambda(32'sd41943040, 32'sd41943040, 64'sd0);
        calculate_lambda(32'sd41943040, 32'sd52428800, 64'sd166);
        // A non-positive reference selects the default 50 us fallback.
        calculate_lambda(32'sd41943040, 32'sd0, 64'sd166);

        @(negedge clk);
        objective_start = 1'b1;
        @(negedge clk);
        objective_start = 1'b0;
        wait (objective_zero_done === 1'b1 && objective_one_done === 1'b1);
        if (sse_one_us_step <= sse_zero_step) begin
            $display("ERROR: TIME_STEP_Q20 did not change objective SSE: %0d %0d",
                sse_zero_step, sse_one_us_step);
            error_count = error_count + 1;
        end

        if (error_count == 0)
            $display("PASS: TIME_STEP_Q20 and reference tau are configurable");
        else
            $display("FAIL: physical parameter test found %0d errors", error_count);
        $finish;
    end
endmodule
