`timescale 1ns/1ps
module tb_video;
  reg vclk=0; always #10 vclk=~vclk;        // 50 MHz video clock
  reg cclk=0; always #10 cclk=~cclk;         // 50 MHz CPU clock
  reg [11:0] ca=0; reg [7:0] cd=0; reg cw=0; wire [7:0] cr;
  wire ce,hb,hs,vb,vs; wire [7:0] r,g,b;
  text_video v(.clk(vclk),.cpu_clk(cclk),.cpu_addr(ca),.cpu_data(cd),.cpu_write(cw),.cpu_read(cr),
    .ce_pix(ce),.hblank(hb),.hsync(hs),.vblank(vb),.vsync(vs),.r(r),.g(g),.b(b));
  task put; input integer row; input integer col; input [8*40-1:0] s; input integer n; input inv; integer k; reg [7:0] c; begin
    for(k=0;k<n;k=k+1) begin c=s[(n-1-k)*8+:8]; @(posedge cclk); ca<=row*80+col+k; cd<=inv?(c|8'h80):c; cw<=1; @(posedge cclk); cw<=0; end
  end endtask
  integer x,y,frames,lines,pix,fd,i; reg [7:0] img_r[0:1280*720-1]; reg [7:0] img_g[0:1280*720-1]; reg [7:0] img_b[0:1280*720-1];
  integer line_pix_max=0, frame_lines=0; time t_v0=0, t_v1=0;
  reg hb_d=1, vb_d=1, vs_d=0;
  initial begin
    #1000;
    put(0,0,"story - MiSTer                          ",14,1);
    for(i=14;i<80;i=i+1) begin @(posedge cclk); ca<=i; cd<=8'hA0; cw<=1; @(posedge cclk); cw<=0; end   // rest of status bar inverse
    put(2,0,"Z-machine for MiSTer",20,0);
    put(4,0,"West of House",13,0);
    put(5,0,"You are standing in an open field west of a white house, with a boarded front",78,0);
    put(6,0,"door.",5,0);
    put(31,0,">",1,0);
    put(5,79,"X",1,0);
    put(12,79,"|",1,0);
  end
  // frame capture: x/y counted from DE
  initial begin x=0;y=0;frames=0; end
  always @(posedge vclk) if(ce) begin
    vs_d<=vs; hb_d<=hb; vb_d<=vb;
    if(vs && !vs_d) begin frames=frames+1; if(frames==2) t_v0=$time; if(frames==3) begin t_v1=$time;
        fd=$fopen("sim/frame.ppm","w"); $fwrite(fd,"P6\n1280 720\n255\n");
        for(i=0;i<1280*720;i=i+1) $fwrite(fd,"%c%c%c",img_r[i],img_g[i],img_b[i]); $fclose(fd);
        $display("FRAME period = %0t ns (%0f Hz), lines=%0d, max pixels/line=%0d",t_v1-t_v0,1.0e9/(t_v1-t_v0),frame_lines,line_pix_max); $finish; end
      y=0; frame_lines=0; end
    if(!vb && !hb) begin if(frames==2 && x<1280 && y<720) begin img_r[y*1280+x]=r; img_g[y*1280+x]=g; img_b[y*1280+x]=b; end x=x+1; end
    if(hb && !hb_d) begin if(x>line_pix_max) line_pix_max=x; if(!vb) begin y=y+1; frame_lines=frame_lines+1; end x=0; end
  end
endmodule
