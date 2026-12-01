`timescale 1ns/1ps
// End-to-end glyph-cache test: load the font file (SDRAM 0x30080000), load a V5 story, let it print, dump text+glyph RAM.
module tb2;
  reg clk=0; always #10 clk=~clk;
  reg reset=1;
  wire gfx_en_w,pal_we_w; wire [13:0] gfx_addr_w; wire [31:0] gfx_wdata_w; wire [3:0] gfx_we_w; wire [7:0] pal_addr_w; wire [23:0] pal_data_w;
  wire trap; wire [11:0] ta; wire [11:0] td,tr; wire tw; wire [14:0] tga; wire [15:0] tgd; wire tgw;
  reg load_active=0, load_we=0; reg [21:0] load_addr=0; reg [7:0] load_data=0;
  reg [31:0] pic_length=0; reg [31:0] story_length=0; reg [7:0] load_count=0; reg [31:0] font_length=0;
  wire [12:0] sa; wire [1:0] sba; wire [15:0] sdq; wire sdqml,sdqmh,sncs,sncas,snras,snwe,scke; wire load_wait;
  sdram_model sdm(.clk(clk),.cke(scke),.ncs(sncs),.nras(snras),.ncas(sncas),.nwe(snwe),.a(sa),.ba(sba),.dq(sdq),.dqml(sdqml),.dqmh(sdqmh));
  reg img_mounted=0; reg img_readonly=0; reg [63:0] img_size=0;
  wire sd_rd,sd_wr,sd_ack,sd_buff_wr; wire [31:0] sd_lba; wire [13:0] sd_buff_addr; wire [7:0] sd_buff_dout,sd_buff_din;
  hps_sd_model hps(.clk(clk),.sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_wr(sd_buff_wr),.sd_buff_din(sd_buff_din));
  reg [24:0] ps2m=0; wire [10:0] ptrx,ptry; wire ptren;
  // mouse helper: send one packet (relative move dx,dy as signed 9-bit, buttons)
  task mpkt; input integer dx,dy; input [2:0] b; reg [7:0] st; begin st={2'b00,(dy<0),(dx<0),1'b1,b}; ps2m[7:0]<=st; ps2m[15:8]<=dx[7:0]; ps2m[23:16]<=dy[7:0]; ps2m[24]<=~ps2m[24]; repeat(20) @(posedge clk); end endtask
  wire [15:0] aout; integer afd; reg [10:0] adiv=0; initial afd=$fopen("sim/audio_out.txt","w");
  always @(posedge clk) begin adiv<=(adiv==11'd1041)?11'd0:adiv+1'b1; if(adiv==0) $fwrite(afd,"%0d\n",$signed(aout)); end
  reg key_push=0; reg [7:0] key_data=0;
  zork_soc soc(.clk(clk),.reset(reset),.key_push(key_push),.key_data(key_data),
    .load_active(load_active),.load_we(load_we),.load_addr(load_addr),.load_data(load_data),
    .story_length(story_length),.load_count(load_count),.font_length(font_length),.pic_length(pic_length),.audio_out(aout),.ps2_mouse(ps2m),.ptr_x(ptrx),.ptr_y(ptry),.ptr_en(ptren),.trap(trap),
    .gfx_en(gfx_en_w),.gfx_addr(gfx_addr_w),.gfx_wdata(gfx_wdata_w),.gfx_we(gfx_we_w),.pal_addr(pal_addr_w),.pal_data(pal_data_w),.pal_we(pal_we_w),
    .text_addr(ta),.text_data(td),.text_write(tw),.text_read(tr),.g_addr(tga),.g_data(tgd),.g_write(tgw),
    .SDRAM_A(sa),.SDRAM_BA(sba),.SDRAM_DQ(sdq),.SDRAM_DQML(sdqml),.SDRAM_DQMH(sdqmh),.SDRAM_nCS(sncs),
    .SDRAM_nCAS(sncas),.SDRAM_nRAS(snras),.SDRAM_nWE(snwe),.SDRAM_CKE(scke),.load_wait(load_wait),
    .img_mounted(img_mounted),.img_readonly(img_readonly),.img_size(img_size),
    .sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_din(sd_buff_din),.sd_buff_wr(sd_buff_wr));
  wire ce,hb,hs,vb,vs; wire [7:0] r,g,b;
  text_video v(.ptr_x(ptrx),.ptr_y(ptry),.ptr_en(ptren),.clk(clk),.cpu_clk(clk),.cpu_addr(ta),.cpu_data(td),.cpu_write(tw),.cpu_read(tr),.gfx_en(gfx_en_w),.gfx_addr(gfx_addr_w),.gfx_wdata(gfx_wdata_w),.gfx_we(gfx_we_w),.pal_addr(pal_addr_w),.pal_data(pal_data_w),.pal_we(pal_we_w),.g_addr(tga),.g_data(tgd),.g_write(tgw),
    .ce_pix(ce),.hblank(hb),.hsync(hs),.vblank(vb),.vsync(vs),.r(r),.g(g),.b(b));
  reg [7:0] story[0:1048575]; reg [7:0] fnt[0:524287]; integer len,flen,i; reg [8*64-1:0] keys; integer kn, kk; reg [7:0] kc;
  function [7:0] send_code; input [7:0] ch; begin case(ch) "a": send_code = 8'h1c; "b": send_code = 8'h32; "c": send_code = 8'h21; "d": send_code = 8'h23; "e": send_code = 8'h24; "f": send_code = 8'h2b; "g": send_code = 8'h34; "h": send_code = 8'h33; "i": send_code = 8'h43; "j": send_code = 8'h3b; "k": send_code = 8'h42; "l": send_code = 8'h4b; "m": send_code = 8'h3a; "n": send_code = 8'h31; "o": send_code = 8'h44; "p": send_code = 8'h4d; "q": send_code = 8'h15; "r": send_code = 8'h2d; "s": send_code = 8'h1b; "t": send_code = 8'h2c; "u": send_code = 8'h3c; "v": send_code = 8'h2a; "w": send_code = 8'h1d; "x": send_code = 8'h22; "y": send_code = 8'h35; "z": send_code = 8'h1a; " ": send_code = 8'h29; 8'h0a: send_code = 8'h5a; default: send_code=8'h29; endcase end endfunction
  always @(posedge clk) if(soc.valid&&!soc.ready&&soc.addr==32'h20000014&&|soc.wstrb) $write("%c",soc.wdata[7:0]);
  task kp; input [7:0] code; begin @(posedge clk); key_push<=1; key_data<=code; @(posedge clk); key_push<=0; @(posedge clk); key_push<=1; key_data<=8'hF0; @(posedge clk); key_data<=code; @(posedge clk); key_push<=0; end endtask reg [1023:0] fname,ffname; integer runms; integer settle; integer mx,my,mdx,mdy,sx,sy;
  task kpe; input [7:0] code; begin @(posedge clk); key_push<=1; key_data<=8'hE0; @(posedge clk); key_data<=code; @(posedge clk); key_push<=0; @(posedge clk); key_push<=1; key_data<=8'hE0; @(posedge clk); key_data<=8'hF0; @(posedge clk); key_data<=code; @(posedge clk); key_push<=0; end endtask
  task load_font; begin
    reset<=1; load_active=1;
    for(i=0;i<flen;i=i+1) begin @(posedge clk); while(load_wait) @(posedge clk); load_addr<=22'h300000+i; load_data<=fnt[i]; load_we<=1; @(posedge clk); load_we<=0; end
    @(posedge clk); while(load_wait) @(posedge clk);
    font_length<=flen; @(posedge clk); load_active<=0; repeat(10) @(posedge clk);
  end endtask
  reg [7:0] pic[0:1048575]; integer plen; reg [1023:0] pname; integer perr;
  task load_pic; begin
    reset<=1; load_active=1;
    for(i=0;i<plen;i=i+1) begin @(posedge clk); while(load_wait) @(posedge clk); load_addr<=22'h200000+i; load_data<=pic[i]; load_we<=1; @(posedge clk); load_we<=0; end
    @(posedge clk); while(load_wait) @(posedge clk);
    pic_length<=plen; @(posedge clk); load_active<=0; repeat(10) @(posedge clk);
  end endtask
  task load_story; begin
    reset<=1; load_active=1;
    for(i=0;i<len;i=i+1) begin @(posedge clk); while(load_wait) @(posedge clk); load_addr<=22'h100000+i; load_data<=story[i]; load_we<=1; @(posedge clk); load_we<=0; end
    @(posedge clk); while(load_wait) @(posedge clk);
    story_length<=len;
    @(posedge clk); img_size<=hps.size_blocks*512; img_readonly<=0; img_mounted<=1; @(posedge clk); img_mounted<=0;
    @(posedge clk); load_active<=0; load_count<=load_count+1;
    repeat(10) @(posedge clk); reset<=0;
  end endtask
  // composite frame capture (text + graphics plane), written to sim/frame_tb7.ppm after the run
  reg cap=0,capdone=0; integer cx=0,cy=0,cfr=0,cfd,ci; reg [7:0] ir[0:1280*720-1]; reg [7:0] ig[0:1280*720-1]; reg [7:0] ib[0:1280*720-1]; reg chb_d=1,cvs_d=0;
  always @(posedge clk) if(ce) begin
    cvs_d<=vs; chb_d<=hb;
    if(cap&&!capdone) begin
      if(vs&&!cvs_d) begin cfr=cfr+1; cy=0; if(cfr==3) begin
        cfd=$fopen("sim/frame_tb7.ppm","w"); $fwrite(cfd,"P6\n1280 720\n255\n");
        for(ci=0;ci<1280*720;ci=ci+1) $fwrite(cfd,"%c%c%c",ir[ci],ig[ci],ib[ci]); $fclose(cfd); capdone=1; end end
      if(!vb&&!hb) begin if(cfr==2&&cx<1280&&cy<720) begin ir[cy*1280+cx]=r; ig[cy*1280+cx]=g; ib[cy*1280+cx]=b; end cx=cx+1; end
      if(hb&&!chb_d) begin if(!vb) cy=cy+1; cx=0; end
    end
  end
  initial begin
    if(!$value$plusargs("story=%s",fname)) $finish;
    if(!$value$plusargs("len=%d",len)) $finish;
    if(!$value$plusargs("font=%s",ffname)) $finish;
    if(!$value$plusargs("flen=%d",flen)) $finish;
    if(!$value$plusargs("runms=%d",runms)) runms=60;
    $readmemh(fname,story); $readmemh(ffname,fnt);
    #200000;
    load_font;
    if($value$plusargs("pic=%s",pname) && $value$plusargs("plen=%d",plen)) begin $readmemh(pname,pic); load_pic; end else plen=0;
    load_story;
    #(runms*1000000);
    if($value$plusargs("keys=%s",keys)) begin
      kn=0; for(kk=63;kk>=0;kk=kk-1) if(keys[kk*8 +: 8]!=0 && kn==0) kn=kk+1;
      for(kk=kn-1;kk>=0;kk=kk-1) begin kc=keys[kk*8 +: 8]; if(kc=="_") kc=8'h0a; if(kc=="~") kc=" "; if(kc==".") #(1000*1000000); else if(kc=="^") kp(8'h09); else if(kc=="|") kpe(8'h72); else kp(send_code(kc)); #(60*1000000); end
    end
    if($value$plusargs("mx=%d",mx) && $value$plusargs("my=%d",my)) begin
      mdx=mx-640; mdy=-(my-352);   // PS/2: +dy is up
      while(mdx!=0 || mdy!=0) begin
        sx=(mdx>3)?3:(mdx<-3)?-3:mdx; sy=(mdy>3)?3:(mdy<-3)?-3:mdy;   // <=3 counts per packet stays 1:1 (no acceleration)
        mpkt(sx,sy,3'b000); mdx=mdx-sx; mdy=mdy-sy;
      end
      begin : clk_blk reg [2:0] cbn; integer nclk,ci; cbn=$test$plusargs("rbtn")?3'b010:3'b001; nclk=$test$plusargs("dbl")?2:1;
        if($test$plusargs("accel")) begin $display("ACCEL before x=%0d", ptrx); mpkt(20,0,3'b000); $display("ACCEL after dx=20 x=%0d (expect +45)", ptrx); mpkt(-20,0,3'b000); mpkt(2,0,3'b000); $display("ACCEL dx=2 x=%0d", ptrx); mpkt(-2,0,3'b000); end
        for(ci=0;ci<nclk;ci=ci+1) begin mpkt(0,0,cbn); #(5*1000000); mpkt(0,0,3'b000); #(100*1000000); end end
      #(300*1000000);
    end
    if(!$value$plusargs("settle=%d",settle)) settle=1500;
    #(settle*1000000);
    cap=1; wait(capdone);
    perr=0; for(i=0;i<plen;i=i+1) if(sdm.mem[(22'h200000+i)>>1][((i&1)*8)+:8]!==pic[i]) perr=perr+1;
    $display("PICTURE bytes=%0d mismatches=%0d",plen,perr);
    $display("trap=%b SDRAM errors=%0d",trap,sdm.errors); $fclose(afd);
    $writememh("sim/out_fb0.hex",v.fb0); $writememh("sim/out_fb1.hex",v.fb1); $writememh("sim/out_fb2.hex",v.fb2); $writememh("sim/out_fb3.hex",v.fb3); $writememh("sim/out_pal.hex",v.pal); $writememh("sim/out_text.hex",v.text); $writememh("sim/out_gram.hex",v.gram);
    $finish;
  end
endmodule
