`timescale 1ns/1ps

module tb_crds_signed_divider;
    reg clk;
    reg rst_n;
    reg start;
    reg signed [63:0] dividend;
    reg signed [63:0] divisor;
    wire busy;
    wire done;
    wire divide_by_zero;
    wire signed [63:0] quotient;

    integer error_count;

    crds_signed_divider #(.WIDTH(64)) dut (
        .clk(clk), .rst_n(rst_n), .start(start),
        .dividend(dividend), .divisor(divisor),
        .busy(busy), .done(done), .divide_by_zero(divide_by_zero),
        .quotient(quotient)
    );

    always #5 clk = ~clk;

    task check_divide;
        input signed [63:0] test_dividend;
        input signed [63:0] test_divisor;
        input signed [63:0] expected_quotient;
        input expected_divide_by_zero;
        begin
            @(posedge clk);
            dividend <= test_dividend;
            divisor <= test_divisor;
            start <= 1'b1;
            @(posedge clk);
            start <= 1'b0;
            wait (done === 1'b1);
            #1;
            if (($signed(quotient) !== expected_quotient) ||
                (divide_by_zero !== expected_divide_by_zero)) begin
                $display("ERROR: %0d / %0d got quotient=%0d div0=%0d, expected quotient=%0d div0=%0d",
                    test_dividend, test_divisor, $signed(quotient),
                    divide_by_zero, expected_quotient,
                    expected_divide_by_zero);
                error_count = error_count + 1;
            end
        end
    endtask

    initial begin
        clk = 1'b0;
        rst_n = 1'b0;
        start = 1'b0;
        dividend = 64'sd0;
        divisor = 64'sd1;
        error_count = 0;

        repeat (5) @(posedge clk);
        rst_n <= 1'b1;

        check_divide(64'sd100,  64'sd3,   64'sd33, 1'b0);
        check_divide(-64'sd100, 64'sd3,  -64'sd33, 1'b0);
        check_divide(64'sd100, -64'sd3,  -64'sd33, 1'b0);
        check_divide(-64'sd100,-64'sd3,   64'sd33, 1'b0);
        check_divide(-64'sd7,   64'sd2,   -64'sd3, 1'b0);
        check_divide(64'sd9223372036854775807, 64'sd1,
            64'sd9223372036854775807, 1'b0);
        check_divide(64'sd123, 64'sd0, 64'sd0, 1'b1);

        if (error_count == 0)
            $display("PASS: signed iterative divider cases passed");
        else
            $display("FAIL: signed iterative divider has %0d errors",
                error_count);
        $finish;
    end
endmodule
