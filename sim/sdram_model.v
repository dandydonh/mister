`timescale 1ns/1ps
// Behavioural SDR SDRAM (16-bit, 4 banks), CL2, BL2 only. Checks basic protocol timing.
// Models ~9 ns clock-to-DQ delay so the controller's capture point is exercised realistically.
module sdram_model(input clk, input cke, input ncs, input nras, input ncas, input nwe,
  input [12:0] a, input [1:0] ba, inout [15:0] dq, input dqml, input dqmh);
  reg [15:0] mem[0:4*8192*256-1];   // bank,row(13),col(8) -- only low columns/rows used
  reg [12:0] row[0:3]; reg open[0:3]; time act_t[0:3];
  reg nodqm; initial nodqm=$test$plusargs("nodqm");   // +nodqm: ignore DQM on writes (as the real module appeared to)
  reg [15:0] dq_o; reg dq_en; assign dq=dq_en?dq_o:16'hzzzz;
  reg mode_set; reg [12:0] mode; integer errors=0; integer refreshes=0;
  time last_ref; reg init_ref_ok; integer ref_count=0;
  // pipelines
  reg rd_p1,rd_p2,rd_p3; reg [1:0] rd_ba; reg [12:0] rd_row; reg [7:0] rd_col;
  reg wr_p1; reg [1:0] wr_ba; reg [12:0] wr_row; reg [7:0] wr_col;
  wire [3:0] c={ncs,nras,ncas,nwe};
  reg [4:0] warm=0; always @(posedge clk) if(warm!=5'd31) warm<=warm+1'b1;
  integer i,j; initial begin for(j=0;j<4*8192*256;j=j+1) mem[j]=0; for(i=0;i<4;i=i+1)begin open[i]=0;row[i]=0;act_t[i]=0;end
    rd_p1=0;rd_p2=0;rd_p3=0;wr_p1=0;dq_en=0;mode_set=0;last_ref=0;
  end
  always @(posedge clk) begin
    rd_p3<=rd_p2; rd_p2<=rd_p1; rd_p1<=0;
    // second write word arrives on the cycle after the command
    if(wr_p1) begin
      if(!dqml||nodqm) mem[{wr_ba,wr_row,wr_col+8'd1}][7:0]<=dq[7:0];
      if(!dqmh||nodqm) mem[{wr_ba,wr_row,wr_col+8'd1}][15:8]<=dq[15:8];
      wr_p1<=0;
    end
    if(cke && !ncs && warm==5'd31) begin
      case(c[2:0])
        3'b011: begin // ACTIVE
          if(open[ba]) begin errors=errors+1; $display("SDRAM ERR: ACT to open bank %0d @%t",ba,$time); end
          if(act_t[ba]!=0 && $time-act_t[ba]<60) begin errors=errors+1; $display("SDRAM ERR: tRC violation @%t",$time); end
          open[ba]<=1; row[ba]<=a; act_t[ba]=$time;
        end
        3'b101: begin // READ
          if(!open[ba]) begin errors=errors+1; $display("SDRAM ERR: READ closed bank @%t",$time); end
          if($time-act_t[ba]<19) begin errors=errors+1; $display("SDRAM ERR: tRCD violation @%t",$time); end
          rd_p1<=1; rd_ba<=ba; rd_row<=row[ba]; rd_col<=a[7:0];
          if(a[10]) open[ba]<=0;
        end
        3'b100: begin // WRITE (word0 on DQ now)
          if(!open[ba]) begin errors=errors+1; $display("SDRAM ERR: WRITE closed bank @%t",$time); end
          if($time-act_t[ba]<19) begin errors=errors+1; $display("SDRAM ERR: tRCD violation @%t",$time); end
          if(!dqml||nodqm) mem[{ba,row[ba],a[7:0]}][7:0]<=dq[7:0];
          if(!dqmh||nodqm) mem[{ba,row[ba],a[7:0]}][15:8]<=dq[15:8];
          wr_p1<=1; wr_ba<=ba; wr_row<=row[ba]; wr_col<=a[7:0];
          if(a[10]) open[ba]<=0;
        end
        3'b010: begin // PRECHARGE
          if(a[10]) begin open[0]<=0;open[1]<=0;open[2]<=0;open[3]<=0; end else open[ba]<=0;
        end
        3'b001: begin // AUTO REFRESH
          if(open[0]||open[1]||open[2]||open[3]) begin errors=errors+1; $display("SDRAM ERR: REFRESH with open bank @%t",$time); end
          if(last_ref!=0 && $time-last_ref>7800*2) begin errors=errors+1; $display("SDRAM ERR: refresh interval too long @%t",$time); end
          last_ref=$time; ref_count=ref_count+1;
        end
        3'b000: begin mode_set<=1; mode<=a; if(a!==13'h0021) begin errors=errors+1; $display("SDRAM ERR: unexpected mode %h",a); end end
        default: ;
      endcase
    end
  end
  // DQ driver: word0 at C+2 clocks, word1 at C+3, each ~9 ns after the clock edge
  always @(posedge clk) begin
    if(rd_p2) begin dq_o <= #9 mem[{rd_ba,rd_row,rd_col}];      dq_en <= #9 1'b1; end
    else if(rd_p3) begin dq_o <= #9 mem[{rd_ba,rd_row,rd_col+8'd1}]; dq_en <= #9 1'b1; end
    else dq_en <= #9 1'b0;
  end
endmodule
