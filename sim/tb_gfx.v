`timescale 1ns/1ps
// Graphics-plane render test: palette + framebuffer written through the CPU-side ports, text on top, one frame dumped to sim/frame_gfx.ppm.
module tb_gfx;
  reg vclk=0; always #10 vclk=~vclk;
  reg cclk=0; always #10 cclk=~cclk;
  reg [11:0] ca=0; reg [11:0] cd=0; reg cw=0; wire [11:0] cr; reg [14:0] ga=0; reg [15:0] gd=0; reg gw=0;
  reg gen=0; reg [13:0] gaddr=0; reg [31:0] gdata=0; reg [3:0] gwe=0; reg [7:0] paddr=0; reg [23:0] pdata=0; reg pwe=0;
  wire ce,hb,hs,vb,vs; wire [7:0] r,g,b;
  text_video v(.clk(vclk),.cpu_clk(cclk),.cpu_addr(ca),.cpu_data(cd),.cpu_write(cw),.cpu_read(cr),.g_addr(ga),.g_data(gd),.g_write(gw),
    .gfx_en(gen),.gfx_addr(gaddr),.gfx_wdata(gdata),.gfx_we(gwe),.pal_addr(paddr),.pal_data(pdata),.pal_we(pwe),
    .ce_pix(ce),.hblank(hb),.hsync(hs),.vblank(vb),.vsync(vs),.r(r),.g(g),.b(b));
  task pal; input [7:0] i; input [23:0] c; begin @(posedge cclk); paddr<=i; pdata<=c; pwe<=1; @(posedge cclk); pwe<=0; end endtask
  task put; input integer row; input integer col; input [8*40-1:0] s; input integer n; input inv; integer k; reg [7:0] c; begin
    for(k=0;k<n;k=k+1) begin c=s[(n-1-k)*8+:8]; @(posedge cclk); ca<=row*80+col+k; cd<=inv?(c|9'h80):c; cw<=1; @(posedge cclk); cw<=0; end
  end endtask
  integer px,py,x,y,frames,fd,i; reg [7:0] pix; reg [7:0] img_r[0:1280*720-1]; reg [7:0] img_g[0:1280*720-1]; reg [7:0] img_b[0:1280*720-1];
  reg hb_d=1,vb_d=1,vs_d=0;
  initial begin
    #1000;
    pal(1,24'hff0000); pal(2,24'h0000ff); pal(3,24'hffff00); pal(4,24'hffffff); pal(5,24'h808080);
    // native frame: white border, diagonal, coloured blocks, column markers every 40 px, row markers every 25 rows
    for(i=0;i<16000;i=i+1) begin
      @(posedge cclk); gaddr<=i; gwe<=4'hf;
      py=i/80; px=(i%80)*4;
      pix=0;
      gdata[7:0]  <= (py==0||py==199||px==0) ? 4 : ((py%25==0)?5:(((px+0)%40==0)?3:((px/40+py/25)%2? 1:0)));
      gdata[15:8] <= (py==0||py==199) ? 4 : ((py%25==0)?5:(((px+1)%40==0)?3:((px/40+py/25)%2? 1:0)));
      gdata[23:16]<= (py==0||py==199) ? 4 : ((py%25==0)?5:(((px+2)%40==0)?3:((px/40+py/25)%2? 1:0)));
      gdata[31:24]<= (py==0||py==199||px+3==319) ? 4 : ((py%25==0)?5:(((px+3)%40==0)?3:((px/40+py/25)%2? 1:0)));
    end
    @(posedge cclk); gwe<=0;
    put(2,10,"Text over picture",17,0);
    put(4,10,"Inverse over picture",20,1);
    put(30,0,">",1,0);
    gen<=1;
  end
  initial begin x=0;y=0;frames=0; end
  always @(posedge vclk) if(ce) begin
    vs_d<=vs; hb_d<=hb; vb_d<=vb;
    if(vs && !vs_d) begin frames=frames+1; if(frames==3) begin
        fd=$fopen("sim/frame_gfx.ppm","w"); $fwrite(fd,"P6\n1280 720\n255\n");
        for(i=0;i<1280*720;i=i+1) $fwrite(fd,"%c%c%c",img_r[i],img_g[i],img_b[i]); $fclose(fd); $finish; end
      y=0; end
    if(!vb && !hb) begin if(frames==2 && x<1280 && y<720) begin img_r[y*1280+x]=r; img_g[y*1280+x]=g; img_b[y*1280+x]=b; end x=x+1; end
    if(hb && !hb_d) begin if(!vb) y=y+1; x=0; end
  end
endmodule
