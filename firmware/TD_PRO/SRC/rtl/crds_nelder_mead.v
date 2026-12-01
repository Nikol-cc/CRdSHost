`timescale 1ns/1ps

module crds_nelder_mead #(
    parameter integer N_SAMPLE = 1200,
    parameter integer SAMPLE_ADDR_WIDTH =
        (N_SAMPLE <= 2) ? 1 : (N_SAMPLE <= 4) ? 2 :
        (N_SAMPLE <= 8) ? 3 : (N_SAMPLE <= 16) ? 4 :
        (N_SAMPLE <= 32) ? 5 : (N_SAMPLE <= 64) ? 6 :
        (N_SAMPLE <= 128) ? 7 : (N_SAMPLE <= 256) ? 8 :
        (N_SAMPLE <= 512) ? 9 : (N_SAMPLE <= 1024) ? 10 :
        (N_SAMPLE <= 2048) ? 11 : (N_SAMPLE <= 4096) ? 12 :
        (N_SAMPLE <= 8192) ? 13 : (N_SAMPLE <= 16384) ? 14 :
        (N_SAMPLE <= 32768) ? 15 : 16,
    parameter integer TIME_STEP_Q20 = 139927,
    parameter integer NM_ITERATIONS = 160,
    parameter EXP_ROM_FILE = "Z:/AI_TEST/TD_PRO/vectors/exp_lut_q20.mem"
) (
    input  wire                    clk,
    input  wire                    rst_n,
    input  wire                    start,
    input  wire signed [31:0]      initial_log_amp_q20,
    input  wire signed [31:0]      initial_log_tau_q20,
    input  wire signed [31:0]      initial_baseline_q20,
    output wire [SAMPLE_ADDR_WIDTH-1:0] sample_addr,
    input  wire signed [31:0]      sample_q20,
    output reg                     busy,
    output reg                     done,
    output reg signed [31:0]       best_log_amp_q20,
    output reg signed [31:0]       best_log_tau_q20,
    output reg signed [31:0]       best_baseline_q20,
    output reg [63:0]              best_sse,
    output reg [15:0]              iteration_count
);
    localparam signed [31:0] ZERO_DELTA_Q20 = 32'sd262;
    localparam [4:0] ST_IDLE            = 5'd0;
    localparam [4:0] ST_INIT_START      = 5'd1;
    localparam [4:0] ST_INIT_WAIT       = 5'd2;
    localparam [4:0] ST_SORT1           = 5'd3;
    localparam [4:0] ST_SORT2           = 5'd4;
    localparam [4:0] ST_SORT3           = 5'd5;
    localparam [4:0] ST_SORT_DONE       = 5'd6;
    localparam [4:0] ST_CENTROID        = 5'd7;
    localparam [4:0] ST_REFLECT_CALC    = 5'd8;
    localparam [4:0] ST_CAND_START      = 5'd9;
    localparam [4:0] ST_REFLECT_WAIT    = 5'd10;
    localparam [4:0] ST_REFLECT_DECIDE  = 5'd11;
    localparam [4:0] ST_EXPAND_CALC     = 5'd12;
    localparam [4:0] ST_EXPAND_START    = 5'd13;
    localparam [4:0] ST_EXPAND_WAIT     = 5'd14;
    localparam [4:0] ST_EXPAND_APPLY    = 5'd15;
    localparam [4:0] ST_OUTSIDE_CALC    = 5'd16;
    localparam [4:0] ST_OUTSIDE_START   = 5'd17;
    localparam [4:0] ST_OUTSIDE_WAIT    = 5'd18;
    localparam [4:0] ST_OUTSIDE_APPLY   = 5'd19;
    localparam [4:0] ST_INSIDE_CALC     = 5'd20;
    localparam [4:0] ST_INSIDE_START    = 5'd21;
    localparam [4:0] ST_INSIDE_WAIT     = 5'd22;
    localparam [4:0] ST_INSIDE_APPLY    = 5'd23;
    localparam [4:0] ST_SHRINK_CALC     = 5'd24;
    localparam [4:0] ST_SHRINK_START    = 5'd25;
    localparam [4:0] ST_SHRINK_WAIT     = 5'd26;
    localparam [4:0] ST_NEXT            = 5'd27;
    localparam [4:0] ST_FINISH          = 5'd28;

    reg [4:0] state;
    // Flattened four vertices by three coordinates: vertex[v*3+p].
    reg signed [31:0] vertex [0:11];
    reg [63:0] value [0:3];
    reg signed [31:0] centroid [0:2];
    reg signed [31:0] candidate [0:2];
    reg signed [31:0] reflected_point [0:2];
    reg [63:0] reflected_value;
    reg [1:0] eval_index;
    reg candidate_select;
    reg final_sort;

    reg obj_start;
    wire obj_busy;
    wire obj_done;
    wire [63:0] obj_sse;
    wire signed [31:0] obj_p0;
    wire signed [31:0] obj_p1;
    wire signed [31:0] obj_p2;

    reg [63:0] swap_value;
    reg signed [31:0] swap_p0;
    reg signed [31:0] swap_p1;
    reg signed [31:0] swap_p2;
    integer i;
    integer j;

    assign obj_p0 = candidate_select ? candidate[0] : vertex[eval_index*3];
    assign obj_p1 = candidate_select ? candidate[1] : vertex[eval_index*3 + 1];
    assign obj_p2 = candidate_select ? candidate[2] : vertex[eval_index*3 + 2];

    function signed [31:0] average_three;
        input signed [31:0] a;
        input signed [31:0] b;
        input signed [31:0] c;
        reg signed [33:0] total;
        begin
            total = {{2{a[31]}}, a} + {{2{b[31]}}, b} + {{2{c[31]}}, c};
            average_three = total / 3;
        end
    endfunction

    function signed [31:0] reflect_coordinate;
        input signed [31:0] center;
        input signed [31:0] worst;
        reg signed [33:0] result_wide;
        begin
            result_wide = ({{2{center[31]}}, center} <<< 1) -
                          {{2{worst[31]}}, worst};
            reflect_coordinate = result_wide[31:0];
        end
    endfunction

    function signed [31:0] expand_coordinate;
        input signed [31:0] center;
        input signed [31:0] reflected;
        reg signed [32:0] difference;
        reg signed [34:0] result_wide;
        begin
            difference = {reflected[31], reflected} - {center[31], center};
            result_wide = {{3{center[31]}}, center} + (difference <<< 1);
            expand_coordinate = result_wide[31:0];
        end
    endfunction

    function signed [31:0] halfway_coordinate;
        input signed [31:0] first;
        input signed [31:0] second;
        reg signed [32:0] difference;
        reg signed [33:0] result_wide;
        begin
            difference = {second[31], second} - {first[31], first};
            result_wide = {{2{first[31]}}, first} + difference / 2;
            halfway_coordinate = result_wide[31:0];
        end
    endfunction

    task swap_vertices;
        input integer a;
        input integer b;
        begin
            swap_value = value[a];
            swap_p0 = vertex[a*3];
            swap_p1 = vertex[a*3 + 1];
            swap_p2 = vertex[a*3 + 2];
            value[a] <= value[b];
            vertex[a*3] <= vertex[b*3];
            vertex[a*3 + 1] <= vertex[b*3 + 1];
            vertex[a*3 + 2] <= vertex[b*3 + 2];
            value[b] <= swap_value;
            vertex[b*3] <= swap_p0;
            vertex[b*3 + 1] <= swap_p1;
            vertex[b*3 + 2] <= swap_p2;
        end
    endtask

    crds_objective #(
        .N_SAMPLE(N_SAMPLE), .SAMPLE_ADDR_WIDTH(SAMPLE_ADDR_WIDTH),
        .TIME_STEP_Q20(TIME_STEP_Q20),
        .EXP_ROM_FILE(EXP_ROM_FILE)
    ) u_objective (
        .clk(clk), .rst_n(rst_n), .start(obj_start),
        .p_log_amp_q20(obj_p0), .p_log_tau_q20(obj_p1),
        .p_baseline_q20(obj_p2), .sample_addr(sample_addr),
        .sample_q20(sample_q20), .busy(obj_busy), .done(obj_done), .sse(obj_sse)
    );

    always @(posedge clk or negedge rst_n) begin
        if (!rst_n) begin
            state <= ST_IDLE;
            obj_start <= 1'b0;
            busy <= 1'b0;
            done <= 1'b0;
            eval_index <= 2'd0;
            candidate_select <= 1'b0;
            final_sort <= 1'b0;
            iteration_count <= 16'd0;
            best_log_amp_q20 <= 32'sd0;
            best_log_tau_q20 <= 32'sd0;
            best_baseline_q20 <= 32'sd0;
            best_sse <= 64'd0;
            reflected_value <= 64'd0;
            for (i = 0; i < 12; i = i + 1)
                vertex[i] <= 32'sd0;
            for (i = 0; i < 4; i = i + 1)
                value[i] <= 64'd0;
            for (j = 0; j < 3; j = j + 1) begin
                centroid[j] <= 32'sd0;
                candidate[j] <= 32'sd0;
                reflected_point[j] <= 32'sd0;
            end
        end else begin
            obj_start <= 1'b0;
            done <= 1'b0;
            case (state)
                ST_IDLE: begin
                    busy <= 1'b0;
                    if (start) begin
                        busy <= 1'b1;
                        iteration_count <= 16'd0;
                        final_sort <= 1'b0;
                        candidate_select <= 1'b0;
                        eval_index <= 2'd0;
                        for (i = 0; i < 4; i = i + 1) begin
                            vertex[i*3] <= initial_log_amp_q20;
                            vertex[i*3 + 1] <= initial_log_tau_q20;
                            vertex[i*3 + 2] <= initial_baseline_q20;
                        end
                        vertex[3] <= (initial_log_amp_q20 != 0) ?
                            initial_log_amp_q20 + initial_log_amp_q20 / 20 : ZERO_DELTA_Q20;
                        vertex[7] <= (initial_log_tau_q20 != 0) ?
                            initial_log_tau_q20 + initial_log_tau_q20 / 20 : ZERO_DELTA_Q20;
                        vertex[11] <= (initial_baseline_q20 != 0) ?
                            initial_baseline_q20 + initial_baseline_q20 / 20 : ZERO_DELTA_Q20;
                        state <= ST_INIT_START;
                    end
                end
                ST_INIT_START: begin
                    candidate_select <= 1'b0;
                    obj_start <= 1'b1;
                    state <= ST_INIT_WAIT;
                end
                ST_INIT_WAIT: if (obj_done) begin
                    value[eval_index] <= obj_sse;
                    if (eval_index == 2'd3)
                        state <= ST_SORT1;
                    else begin
                        eval_index <= eval_index + 1'b1;
                        state <= ST_INIT_START;
                    end
                end
                ST_SORT1: begin
                    if (value[0] > value[1]) swap_vertices(0, 1);
                    if (value[2] > value[3]) swap_vertices(2, 3);
                    state <= ST_SORT2;
                end
                ST_SORT2: begin
                    if (value[0] > value[2]) swap_vertices(0, 2);
                    if (value[1] > value[3]) swap_vertices(1, 3);
                    state <= ST_SORT3;
                end
                ST_SORT3: begin
                    if (value[1] > value[2]) swap_vertices(1, 2);
                    state <= ST_SORT_DONE;
                end
                ST_SORT_DONE: begin
                    if (final_sort)
                        state <= ST_FINISH;
                    else
                        state <= ST_CENTROID;
                end
                ST_CENTROID: begin
                    centroid[0] <= average_three(vertex[0], vertex[3], vertex[6]);
                    centroid[1] <= average_three(vertex[1], vertex[4], vertex[7]);
                    centroid[2] <= average_three(vertex[2], vertex[5], vertex[8]);
                    state <= ST_REFLECT_CALC;
                end
                ST_REFLECT_CALC: begin
                    candidate[0] <= reflect_coordinate(centroid[0], vertex[9]);
                    candidate[1] <= reflect_coordinate(centroid[1], vertex[10]);
                    candidate[2] <= reflect_coordinate(centroid[2], vertex[11]);
                    candidate_select <= 1'b1;
                    state <= ST_CAND_START;
                end
                ST_CAND_START: begin
                    obj_start <= 1'b1;
                    state <= ST_REFLECT_WAIT;
                end
                ST_REFLECT_WAIT: if (obj_done) begin
                    reflected_value <= obj_sse;
                    reflected_point[0] <= candidate[0];
                    reflected_point[1] <= candidate[1];
                    reflected_point[2] <= candidate[2];
                    state <= ST_REFLECT_DECIDE;
                end
                ST_REFLECT_DECIDE: begin
                    if (reflected_value < value[0])
                        state <= ST_EXPAND_CALC;
                    else if (reflected_value < value[2]) begin
                        vertex[9] <= reflected_point[0];
                        vertex[10] <= reflected_point[1];
                        vertex[11] <= reflected_point[2];
                        value[3] <= reflected_value;
                        state <= ST_NEXT;
                    end else if (reflected_value < value[3])
                        state <= ST_OUTSIDE_CALC;
                    else
                        state <= ST_INSIDE_CALC;
                end
                ST_EXPAND_CALC: begin
                    for (j = 0; j < 3; j = j + 1)
                        candidate[j] <= expand_coordinate(
                            centroid[j], reflected_point[j]);
                    state <= ST_EXPAND_START;
                end
                ST_EXPAND_START: begin
                    obj_start <= 1'b1;
                    state <= ST_EXPAND_WAIT;
                end
                ST_EXPAND_WAIT: if (obj_done) state <= ST_EXPAND_APPLY;
                ST_EXPAND_APPLY: begin
                    if (obj_sse < reflected_value) begin
                        vertex[9] <= candidate[0];
                        vertex[10] <= candidate[1];
                        vertex[11] <= candidate[2];
                        value[3] <= obj_sse;
                    end else begin
                        vertex[9] <= reflected_point[0];
                        vertex[10] <= reflected_point[1];
                        vertex[11] <= reflected_point[2];
                        value[3] <= reflected_value;
                    end
                    state <= ST_NEXT;
                end
                ST_OUTSIDE_CALC: begin
                    for (j = 0; j < 3; j = j + 1)
                        candidate[j] <= halfway_coordinate(
                            centroid[j], reflected_point[j]);
                    state <= ST_OUTSIDE_START;
                end
                ST_OUTSIDE_START: begin
                    obj_start <= 1'b1;
                    state <= ST_OUTSIDE_WAIT;
                end
                ST_OUTSIDE_WAIT: if (obj_done) state <= ST_OUTSIDE_APPLY;
                ST_OUTSIDE_APPLY: begin
                    if (obj_sse <= reflected_value) begin
                        vertex[9] <= candidate[0];
                        vertex[10] <= candidate[1];
                        vertex[11] <= candidate[2];
                        value[3] <= obj_sse;
                        state <= ST_NEXT;
                    end else
                        state <= ST_SHRINK_CALC;
                end
                ST_INSIDE_CALC: begin
                    candidate[0] <= halfway_coordinate(centroid[0], vertex[9]);
                    candidate[1] <= halfway_coordinate(centroid[1], vertex[10]);
                    candidate[2] <= halfway_coordinate(centroid[2], vertex[11]);
                    state <= ST_INSIDE_START;
                end
                ST_INSIDE_START: begin
                    obj_start <= 1'b1;
                    state <= ST_INSIDE_WAIT;
                end
                ST_INSIDE_WAIT: if (obj_done) state <= ST_INSIDE_APPLY;
                ST_INSIDE_APPLY: begin
                    if (obj_sse < value[3]) begin
                        vertex[9] <= candidate[0];
                        vertex[10] <= candidate[1];
                        vertex[11] <= candidate[2];
                        value[3] <= obj_sse;
                        state <= ST_NEXT;
                    end else
                        state <= ST_SHRINK_CALC;
                end
                ST_SHRINK_CALC: begin
                    for (i = 1; i < 4; i = i + 1)
                        for (j = 0; j < 3; j = j + 1)
                            vertex[i*3+j] <= halfway_coordinate(
                                vertex[j], vertex[i*3+j]);
                    eval_index <= 2'd1;
                    candidate_select <= 1'b0;
                    state <= ST_SHRINK_START;
                end
                ST_SHRINK_START: begin
                    obj_start <= 1'b1;
                    state <= ST_SHRINK_WAIT;
                end
                ST_SHRINK_WAIT: if (obj_done) begin
                    value[eval_index] <= obj_sse;
                    if (eval_index == 2'd3)
                        state <= ST_NEXT;
                    else begin
                        eval_index <= eval_index + 1'b1;
                        state <= ST_SHRINK_START;
                    end
                end
                ST_NEXT: begin
                    if (iteration_count == NM_ITERATIONS-1) begin
                        final_sort <= 1'b1;
                        iteration_count <= NM_ITERATIONS;
                    end else
                        iteration_count <= iteration_count + 1'b1;
                    state <= ST_SORT1;
                end
                ST_FINISH: begin
                    best_log_amp_q20 <= vertex[0];
                    best_log_tau_q20 <= vertex[1];
                    best_baseline_q20 <= vertex[2];
                    best_sse <= value[0];
                    busy <= 1'b0;
                    done <= 1'b1;
                    state <= ST_IDLE;
                end
                default: state <= ST_IDLE;
            endcase
        end
    end
endmodule
