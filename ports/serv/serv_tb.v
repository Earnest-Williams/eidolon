/* Test harness only: a two-port 8 KiB SRAM, reset and write-only host console.
 * The CPU and register file are the unmodified upstream serv_rf_top. */
`timescale 1ns/1ps
`default_nettype none

module serv_tb;
    localparam [31:0] SRAM_BYTES = 32'd8192;
    localparam [31:0] CONSOLE = 32'h10000000;
    localparam [31:0] STATUS  = 32'h10000004;
    localparam [31:0] SHA_TRACE = 32'h10000008;
    reg clk = 0;
    reg reset = 1;
    always #5 clk = !clk;

    wire [31:0] iadr, dadr, ddat;
    wire [3:0] dsel;
    wire icyc, dcyc, dwe;
    reg [31:0] ram [0:2047];
    wire [31:0] irdt = iadr < SRAM_BYTES ? ram[iadr[12:2]] : 32'h0;
    wire [31:0] drdt = dadr < SRAM_BYTES ? ram[dadr[12:2]] : 32'h0;
    wire iack = !reset && icyc;
    wire dack = !reset && dcyc;
    integer cycle = 0;
    integer boots = 0;
    integer reset_cycle = 0;
    integer sha_start = 0;
    reg sha_finished = 0;
    integer expect_fail = 0;
    integer lane;
    reg first_fetch = 1;
    string image_file;

    serv_rf_top #(.RESET_PC(0), .RESET_STRATEGY("MINI"),
                  .WITH_CSR(0), .COMPRESSED(0), .ALIGN(0), .MDU(0), .W(1))
    cpu (
        .clk(clk), .i_rst(reset), .i_timer_irq(1'b0),
        .o_ibus_adr(iadr), .o_ibus_cyc(icyc), .i_ibus_rdt(irdt), .i_ibus_ack(iack),
        .o_dbus_adr(dadr), .o_dbus_dat(ddat), .o_dbus_sel(dsel), .o_dbus_we(dwe),
        .o_dbus_cyc(dcyc), .i_dbus_rdt(drdt), .i_dbus_ack(dack),
        .i_ext_rd(32'b0), .i_ext_ready(1'b0)
    );

    initial begin
        if (!$value$plusargs("image=%s", image_file))
            $fatal(1, "require +image=<SRAM hex>");
        if ($test$plusargs("expect-bad-hash"))
            expect_fail = 1;
        $readmemh(image_file, ram);
        repeat (8) @(negedge clk);
        reset = 0;
        if (!expect_fail) begin
            wait (boots == 1);
            @(negedge clk);
            reset = 1;
            repeat (8) @(negedge clk);
            reset = 0;
        end
    end

    always @(posedge clk) begin
        cycle <= cycle + 1;
        if (cycle > 3000000)
            $fatal(1, "SERV boot timed out");
        if (reset) begin
            first_fetch <= 1;
            reset_cycle <= cycle;
            sha_start <= 0;
            sha_finished <= 0;
        end
        if (iack) begin
            if (!(iadr < SRAM_BYTES && iadr[1:0] == 0))
                $fatal(1, "invalid instruction fetch %h", iadr);
            if (!(irdt[1:0] == 2'b11 && irdt[6:0] != 7'h73 &&
                  !(irdt[6:0] == 7'h33 && irdt[31:25] == 7'b0000001)))
                $fatal(1, "fetched a non-baseline instruction %h at %h", irdt, iadr);
            if (first_fetch) begin
                if (iadr != 0) $fatal(1, "wrong initial reset PC: %h", iadr);
                first_fetch <= 0;
            end
        end
        if (dack) begin
            if (dadr < SRAM_BYTES) begin
                if (dwe)
                    for (lane = 0; lane < 4; lane = lane + 1)
                        if (dsel[lane]) ram[dadr[12:2]][lane*8 +: 8] <= ddat[lane*8 +: 8];
            end else if (dwe && dsel == 4'hf && dadr == CONSOLE) begin
                $write("%c", ddat[7:0]);
            end else if (dwe && dsel == 4'hf && dadr == SHA_TRACE) begin
                if (ddat == 1 && sha_start == 0)
                    sha_start <= cycle;
                else if (ddat == 2 && sha_start != 0 && !sha_finished) begin
                    $display("serv-rtl: SHA-256 and comparison took %0d clocks", cycle-sha_start);
                    sha_finished <= 1;
                end else
                    $fatal(1, "unexpected SHA trace value %h", ddat);
            end else if (dwe && dsel == 4'hf && dadr == STATUS) begin
                if (!sha_finished)
                    $fatal(1, "boot status arrived before SHA-256 completed");
                if (expect_fail && ddat == 4) begin
                    $display("serv-rtl: corrupted SHA oracle rejected in %0d clocks", cycle-reset_cycle);
                    $finish;
                end
                if (expect_fail || ddat != 1)
                    $fatal(1, "unexpected boot status %h", ddat);
                $display("serv-rtl: reset %0d completed in %0d clocks", boots + 1, cycle-reset_cycle);
                if (boots == 1) $finish;
                boots <= boots + 1;
            end else begin
                $fatal(1, "invalid data transaction %h", dadr);
            end
        end
    end
endmodule
`default_nettype wire
