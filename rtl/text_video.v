// Cell = 12 bits (see below). 80x32 text in 16x22 cells (16-bit-wide glyph rows) = 1280x704, at the top of a 1280x720 (16:9) frame.
// clk = 50 MHz video clock, one pixel per clock (ce_pix always 1): 1350 x 740 total = 50.05 Hz.
// cpu_clk = CPU clock (50 MHz): the CPU side of the text RAM is in that domain (dual-clock RAM).
module text_video(input wire clk, input wire cpu_clk,
 input wire [11:0] cpu_addr,input wire [11:0] cpu_data,input wire cpu_write,
 output reg [11:0] cpu_read,
 input wire [14:0] g_addr,input wire [15:0] g_data,input wire g_write,   // glyph-cache RAM write port (CPU clock)
 output wire ce_pix,output reg hblank,hsync,vblank,vsync,output reg [7:0] r,g,b);
  assign ce_pix=1'b1;
  // text cell: bit7 = inverse, bits 6:0 = glyph[6:0], bit8 = glyph[7] (Latin-1 / typographic half of the 256-glyph font)
  // cell[11]=1: glyph cache, slot={cell[10:9],cell[8],cell[6:0]} (1024 slots); cell[11]=0: ROM glyph {cell[8],cell[6:0]}
  reg [11:0] text[0:4095];reg [15:0] font[0:8191];
  reg [15:0] gram[0:32767];   // glyph cache RAM: {slot[9:0],row[4:0]}, filled by firmware from the SDRAM font file
  initial begin
    $readmemh("rtl/text_blank.hex",text);
    $readmemh("rtl/font.hex",font);
  end
  always @(posedge cpu_clk)begin
    if(cpu_write)text[cpu_addr]<=cpu_data;
    cpu_read<=text[cpu_addr];
    if(g_write)gram[g_addr]<=g_data;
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
  // Stage 0 (from the counters): text address and timing flags. The whole stream is delayed 4 clocks.
  wire [11:0] address={trow,6'b0}+{trow,4'b0}+hc[10:4];   // row*80 + col (only meaningful while active)
  wire act0=hc<1280&&vc<704;
  wire hb0=!(hc<1280), vb0=!(vc<720);
  wire hs0=hc>=1300&&hc<1330, vs0=vc>=724&&vc<729;
  reg [11:0] character;reg [15:0] glyph_rom,glyph_rom3,glyph_ram;reg sel2,sel3;reg [4:0] row1;reg [3:0] bit1,bit2,bit3;reg inv2,inv3;
  reg [14:0] gaddr;
  reg act1,act2,act3,hb1,hb2,hb3,vb1,vb2,vb3,hs1,hs2,hs3,vs1,vs2,vs3;
  // Glyph-cache read: Quartus only maps the RAM to M10K when its read address comes from a plain register (not straight
  // from another RAM's output register), so gaddr is an extra stage and the ROM/flag path is delayed to match.
  always @(posedge clk) glyph_ram<=gram[gaddr];
  always @(posedge clk)begin
    // stage 1: character code
    character<=text[address];row1<=prow;bit1<=hc[3:0];act1<=act0;hb1<=hb0;vb1<=vb0;hs1<=hs0;vs1<=vs0;
    // stage 2: ROM glyph row bits, cache address register
    glyph_rom<=font[{character[8],character[6:0],row1}];gaddr<={character[10:9],character[8],character[6:0],row1};
    sel2<=character[11];inv2<=character[7];bit2<=bit1;act2<=act1;hb2<=hb1;vb2<=vb1;hs2<=hs1;vs2<=vs1;
    // stage 3: cache glyph row bits arrive (glyph_ram); delay the ROM word and flags to line up
    glyph_rom3<=glyph_rom;sel3<=sel2;inv3<=inv2;bit3<=bit2;act3<=act2;hb3<=hb2;vb3<=vb2;hs3<=hs2;vs3<=vs2;
    // stage 4: pixel
    {r,g,b}<=act3?((((sel3?glyph_ram:glyph_rom3)>>(15-bit3))&1'b1)^inv3?24'h28cc28:24'h000800):24'h000800;
    hblank<=hb3;vblank<=vb3;hsync<=hs3;vsync<=vs3;
  end
endmodule
