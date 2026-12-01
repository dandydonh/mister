// Cell = 12 bits (see below). 80x32 text in 16x22 cells (16-bit-wide glyph rows) = 1280x704, at the top of a 1280x720 (16:9) frame.
// clk = 50 MHz video clock, one pixel per clock (ce_pix always 1): 1350 x 740 total = 50.05 Hz.
// cpu_clk = CPU clock (50 MHz): the CPU side of the text RAM is in that domain (dual-clock RAM).
module text_video(input wire clk, input wire cpu_clk,
 input wire [11:0] cpu_addr,input wire [11:0] cpu_data,input wire cpu_write,
 output reg [11:0] cpu_read,
 input wire [14:0] g_addr,input wire [15:0] g_data,input wire g_write,   // glyph-cache RAM write port (CPU clock)
 input wire gfx_en,input wire [13:0] gfx_addr,input wire [31:0] gfx_wdata,input wire [3:0] gfx_we,   // graphics plane (CPU clock): 320x200 x 8bpp, 4 pixels per word
 input wire [7:0] pal_addr,input wire [23:0] pal_data,input wire pal_we,                                  // graphics palette write port (CPU clock), index 0 = transparent
 input wire [10:0] ptr_x,input wire [10:0] ptr_y,input wire ptr_en,                                       // mouse pointer (CPU clock domain, quasi-static)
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
  // ---- graphics plane: 320x200, 8 bpp, 16000 words in four byte lanes, scaled 4x horizontally and 3.52x vertically (25/88 native rows per line) ----
  (* ramstyle = "M10K" *) reg [7:0] fb0[0:15999];
  (* ramstyle = "M10K" *) reg [7:0] fb1[0:15999];
  (* ramstyle = "M10K" *) reg [7:0] fb2[0:15999];
  (* ramstyle = "M10K" *) reg [7:0] fb3[0:15999];
  (* ramstyle = "M10K" *) reg [23:0] pal[0:255];
  always @(posedge cpu_clk)begin
    if(gfx_we[0])fb0[gfx_addr]<=gfx_wdata[7:0];
    if(gfx_we[1])fb1[gfx_addr]<=gfx_wdata[15:8];
    if(gfx_we[2])fb2[gfx_addr]<=gfx_wdata[23:16];
    if(gfx_we[3])fb3[gfx_addr]<=gfx_wdata[31:24];
    if(pal_we)pal[pal_addr]<=pal_data;
  end
  reg [1:0] gen_s=0;always @(posedge clk)gen_s<={gen_s[0],gfx_en};   // quasi-static control bit
  // ---- mouse pointer: 12x16 arrow (black outline X, white fill), drawn over everything ----
  function [11:0] arrowX(input [3:0] r);case(r)
    4'd0:arrowX=12'b100000000000;
    4'd1:arrowX=12'b110000000000;
    4'd2:arrowX=12'b101000000000;
    4'd3:arrowX=12'b100100000000;
    4'd4:arrowX=12'b100010000000;
    4'd5:arrowX=12'b100001000000;
    4'd6:arrowX=12'b100000100000;
    4'd7:arrowX=12'b100000010000;
    4'd8:arrowX=12'b100000001000;
    4'd9:arrowX=12'b100001111100;
    4'd10:arrowX=12'b100101000000;
    4'd11:arrowX=12'b101010100000;
    4'd12:arrowX=12'b110010100000;
    4'd13:arrowX=12'b100001010000;
    4'd14:arrowX=12'b000001010000;
    4'd15:arrowX=12'b000000110000;
    default:arrowX=12'b0;endcase endfunction
  function [11:0] arrowO(input [3:0] r);case(r)
    4'd0:arrowO=12'b000000000000;
    4'd1:arrowO=12'b000000000000;
    4'd2:arrowO=12'b010000000000;
    4'd3:arrowO=12'b011000000000;
    4'd4:arrowO=12'b011100000000;
    4'd5:arrowO=12'b011110000000;
    4'd6:arrowO=12'b011111000000;
    4'd7:arrowO=12'b011111100000;
    4'd8:arrowO=12'b011111110000;
    4'd9:arrowO=12'b011110000000;
    4'd10:arrowO=12'b011010000000;
    4'd11:arrowO=12'b010001000000;
    4'd12:arrowO=12'b000001000000;
    4'd13:arrowO=12'b000000100000;
    4'd14:arrowO=12'b000000100000;
    4'd15:arrowO=12'b000000000000;
    default:arrowO=12'b0;endcase endfunction
  reg [10:0] px_s1=640,px_s2=640,py_s1=352,py_s2=352;reg pen_s1=0,pen_s2=0;
  always @(posedge clk)begin px_s1<=ptr_x;px_s2<=px_s1;py_s1<=ptr_y;py_s2<=py_s1;pen_s1<=ptr_en;pen_s2<=pen_s1;end
  reg [10:0] hc=0;reg [9:0] vc=0;
  always @(posedge clk)begin
    if(hc==1349)begin hc<=0;vc<=(vc==739)?10'd0:vc+1'b1;end
    else hc<=hc+1'b1;
  end
  // Text row / pixel-row counters (22 is not a power of two): advance at the end of every line while in the text area.
  reg [4:0] trow=0,prow=0;
  reg [7:0] gy=0;reg [6:0] ya=0;reg [13:0] gbase=0;   // native row, Bresenham remainder (0..87), word address of the row
  always @(posedge clk) if(hc==1349)begin
    if(vc==739)begin gy<=0;ya<=0;gbase<=0;end
    else if(vc<703)begin
      if(ya+7'd25>=7'd88)begin ya<=ya+7'd25-7'd88;gy<=gy+1'b1;gbase<=gbase+14'd80;end else ya<=ya+7'd25;
    end
  end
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
  reg [10:0] pdx;reg [10:0] pdy;reg [11:0] prx,pro;reg pin2;reg [3:0] pdx2;reg px3,po3,px4,po4;
  reg [14:0] gaddr;
  reg act1,act2,act3,hb1,hb2,hb3,vb1,vb2,vb3,hs1,hs2,hs3,vs1,vs2,vs3;
  // graphics pipeline: faddr (stage 1 reg) -> RAM word (stage 2) -> pixel index register (stage 3) -> palette RAM output (stage 4)
  reg [13:0] faddr;reg [31:0] fword;reg [7:0] gidx;reg [23:0] pal_q;reg gnz4;
  reg [15:0] glyph_ram4,glyph_rom4;reg sel4,inv4;reg [3:0] bit4;reg act4,hb4,vb4,hs4,vs4;
  always @(posedge clk) fword<={fb3[faddr],fb2[faddr],fb1[faddr],fb0[faddr]};
  always @(posedge clk) pal_q<=pal[gidx];
  wire gl4=(((sel4?glyph_ram4:glyph_rom4)>>(15-bit4))&1'b1);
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
    faddr<=gbase+hc[10:4];
    // pointer pipeline, aligned with the text stages: stage 1 offsets, stage 2 sprite rows, stage 3 pixel, stage 4 delay
    pdx<=hc-px_s2;pdy<=vc[9:0]-py_s2;
    pin2<=pen_s2&&pdx<11'd12&&pdy<11'd16;pdx2<=pdx[3:0];prx<=arrowX(pdy[3:0]);pro<=arrowO(pdy[3:0]);
    px3<=pin2&&prx[11-pdx2];po3<=pin2&&pro[11-pdx2];px4<=px3;po4<=po3;
    // stage 3 -> 4: graphics pixel index select, palette read (pal_q), text path delayed one stage
    case(bit2[3:2])2'd0:gidx<=fword[7:0];2'd1:gidx<=fword[15:8];2'd2:gidx<=fword[23:16];default:gidx<=fword[31:24];endcase
    glyph_rom4<=glyph_rom3;glyph_ram4<=glyph_ram;sel4<=sel3;inv4<=inv3;bit4<=bit3;act4<=act3;hb4<=hb3;vb4<=vb3;hs4<=hs3;vs4<=vs3;
    // stage 5: pixel. glyph pixel = text colour; inverse cell is opaque; otherwise a non-zero graphics index shows its palette colour
    gnz4<=(gidx!=8'd0)&&gen_s[1];
    // inverse cell: glyph pixels dark; the rest is the picture where there is one (status text over the banner), else the solid green block
    {r,g,b}<=px4?24'h000000:po4?24'hffffff:!act4?24'h000800:
      inv4?(gl4?24'h000800:(gnz4?pal_q:24'h28cc28)):
           (gl4?24'h28cc28:(gnz4?pal_q:24'h000800));
    hblank<=hb4;vblank<=vb4;hsync<=hs4;vsync<=vs4;
  end
endmodule
