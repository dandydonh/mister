`timescale 1ns/1ps
module tb;
  reg clk=0; always #10 clk=~clk;
  reg reset=1; initial #200 reset=0;
  wire trap; wire [11:0] ta; wire [8:0] td,tr; wire tw;
  reg load_active=0, load_we=0; reg [18:0] load_addr=0; reg [7:0] load_data=0;
  reg [31:0] story_length=0; reg [7:0] load_count=0;
  zork_soc soc(.clk(clk),.reset(reset),.key_push(1'b0),.key_data(8'd0),
    .load_active(load_active),.load_we(load_we),.load_addr(load_addr),.load_data(load_data),
    .story_length(story_length),.load_count(load_count),.trap(trap),
    .text_addr(ta),.text_data(td),.text_write(tw),.text_read(tr));
  wire ce,hb,hs,vb,vs; wire [7:0] r,g,b;
  text_video v(.clk(clk),.cpu_addr(ta),.cpu_data(td),.cpu_write(tw),.cpu_read(tr),
    .ce_pix(ce),.hblank(hb),.hsync(hs),.vblank(vb),.vsync(vs),.r(r),.g(g),.b(b));
  integer i,row,col; reg [7:0] ch;
  task dump; begin
    for(row=0;row<32;row=row+1) begin
      for(col=0;col<80;col=col+1) begin ch=v.text[row*80+col]; $write("%c",(ch&127)<32?8'h20:(ch&127)); end
      $write("\n");
    end
  end endtask
  initial begin
    #3000000; $display("--- after 3 ms trap=%b", trap); dump;
    $finish;
  end
endmodule
