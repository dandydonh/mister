// 80x32 text in 16x22 cells (16-bit-wide glyph rows) = 1280x704, at the top of a 1280x720 (16:9) frame.
// clk = 50 MHz video clock, one pixel per clock (ce_pix always 1): 1350 x 740 total = 50.05 Hz.
// cpu_clk = CPU clock (50 MHz): the CPU side of the text RAM is in that domain (dual-clock RAM).
module text_video(input wire clk, input wire cpu_clk,
 input wire [11:0] cpu_addr,input wire [7:0] cpu_data,input wire cpu_write,
 output reg [7:0] cpu_read,
 output wire ce_pix,output reg hblank,hsync,vblank,vsync,output reg [7:0] r,g,b);
  assign ce_pix=1'b1;
  reg [7:0] text[0:4095];reg [15:0] font[0:4095];
  initial begin
    $readmemh("rtl/text_blank.hex",text);
    $readmemh("rtl/font.hex",font);
  end
  always @(posedge cpu_clk)begin
    if(cpu_write)text[cpu_addr]<=cpu_data;
    cpu_read<=text[cpu_addr];
  end
  reg [10:0] hc=0;reg [9:0] vc=0;
  always @(posedge clk)begin
    if(hc==1349)begin hc<=0;vc<=(vc==739)?10'd0:vc+1'b1;end
    else hc<=hc+1'b1;
  end
  // Text row / pixel-row counters (22 is not a power of two): advance at the end of every line while in the text area.
  reg [4:0] trow=0,prow=0;
  always @(posedge clk) if(hc==1349)begin
    if(vc==739)begin trow<=0;prow<=0;end
    else if(prow==21)begin prow<=0;trow<=trow+1'b1;end
    else prow<=prow+1'b1;
  end
  // Stage 0 (from the counters): text address and timing flags. The whole stream is delayed 3 clocks.
  wire [11:0] address={trow,6'b0}+{trow,4'b0}+hc[10:4];   // row*80 + col (only meaningful while active)
  wire act0=hc<1280&&vc<704;
  wire hb0=!(hc<1280), vb0=!(vc<720);
  wire hs0=hc>=1300&&hc<1330, vs0=vc>=724&&vc<729;
  reg [7:0] character;reg [15:0] glyph;reg [4:0] row1;reg [3:0] bit1,bit2;reg inv2;
  reg act1,act2,hb1,hb2,vb1,vb2,hs1,hs2,vs1,vs2;
  always @(posedge clk)begin
    // stage 1: character code
    character<=text[address];row1<=prow;bit1<=hc[3:0];act1<=act0;hb1<=hb0;vb1<=vb0;hs1<=hs0;vs1<=vs0;
    // stage 2: glyph row bits
    glyph<=font[{character[6:0],row1}];inv2<=character[7];bit2<=bit1;act2<=act1;hb2<=hb1;vb2<=vb1;hs2<=hs1;vs2<=vs1;
    // stage 3: pixel
    {r,g,b}<=act2?((glyph[15-bit2]^inv2)?24'hc8e8c8:24'h101810):24'h101810;
    hblank<=hb2;vblank<=vb2;hsync<=hs2;vsync<=vs2;
  end
endmodule
