`timescale 1ns/1ps
// End-to-end glyph-cache test: load the font file (SDRAM 0x30080000), load a V5 story, let it print, dump text+glyph RAM.
module tb2;
  reg clk=0; always #10 clk=~clk;
  reg reset=1;
  wire trap; wire [11:0] ta; wire [11:0] td,tr; wire tw; wire [14:0] tga; wire [15:0] tgd; wire tgw;
  reg load_active=0, load_we=0; reg [21:0] load_addr=0; reg [7:0] load_data=0;
  reg [31:0] story_length=0; reg [7:0] load_count=0; reg [31:0] font_length=0;
  wire [12:0] sa; wire [1:0] sba; wire [15:0] sdq; wire sdqml,sdqmh,sncs,sncas,snras,snwe,scke; wire load_wait;
  sdram_model sdm(.clk(clk),.cke(scke),.ncs(sncs),.nras(snras),.ncas(sncas),.nwe(snwe),.a(sa),.ba(sba),.dq(sdq),.dqml(sdqml),.dqmh(sdqmh));
  reg img_mounted=0; reg img_readonly=0; reg [63:0] img_size=0;
  wire sd_rd,sd_wr,sd_ack,sd_buff_wr; wire [31:0] sd_lba; wire [13:0] sd_buff_addr; wire [7:0] sd_buff_dout,sd_buff_din;
  hps_sd_model hps(.clk(clk),.sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_wr(sd_buff_wr),.sd_buff_din(sd_buff_din));
  reg key_push=0; reg [7:0] key_data=0;
  zork_soc soc(.clk(clk),.reset(reset),.key_push(key_push),.key_data(key_data),
    .load_active(load_active),.load_we(load_we),.load_addr(load_addr),.load_data(load_data),
    .story_length(story_length),.load_count(load_count),.font_length(font_length),.trap(trap),
    .text_addr(ta),.text_data(td),.text_write(tw),.text_read(tr),.g_addr(tga),.g_data(tgd),.g_write(tgw),
    .SDRAM_A(sa),.SDRAM_BA(sba),.SDRAM_DQ(sdq),.SDRAM_DQML(sdqml),.SDRAM_DQMH(sdqmh),.SDRAM_nCS(sncs),
    .SDRAM_nCAS(sncas),.SDRAM_nRAS(snras),.SDRAM_nWE(snwe),.SDRAM_CKE(scke),.load_wait(load_wait),
    .img_mounted(img_mounted),.img_readonly(img_readonly),.img_size(img_size),
    .sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_din(sd_buff_din),.sd_buff_wr(sd_buff_wr));
  wire ce,hb,hs,vb,vs; wire [7:0] r,g,b;
  text_video v(.clk(clk),.cpu_clk(clk),.cpu_addr(ta),.cpu_data(td),.cpu_write(tw),.cpu_read(tr),.g_addr(tga),.g_data(tgd),.g_write(tgw),
    .ce_pix(ce),.hblank(hb),.hsync(hs),.vblank(vb),.vsync(vs),.r(r),.g(g),.b(b));
  reg [7:0] story[0:1048575]; reg [7:0] fnt[0:524287]; integer len,flen,i;
  integer n60=0,npop=0; always @(posedge clk) if(soc.valid&&!soc.ready&&soc.addr==32'h2000003c) n60<=n60+1; always @(posedge clk) if(soc.valid&&!soc.ready&&soc.addr==32'h20000010&&soc.pvalid) begin npop<=npop+1; $display("POP %h t=%0t",soc.pfront,$time); end
  always @(posedge clk) if(soc.valid&&!soc.ready&&soc.addr==32'h20000014&&|soc.wstrb) $write("%c",soc.wdata[7:0]);
  task kp; input [7:0] code; begin @(posedge clk); key_push<=1; key_data<=code; @(posedge clk); key_push<=0; @(posedge clk); key_push<=1; key_data<=8'hF0; @(posedge clk); key_data<=code; @(posedge clk); key_push<=0; end endtask reg [1023:0] fname,ffname; integer runms;
  task load_font; begin
    reset<=1; load_active=1;
    for(i=0;i<flen;i=i+1) begin @(posedge clk); while(load_wait) @(posedge clk); load_addr<=22'h300000+i; load_data<=fnt[i]; load_we<=1; @(posedge clk); load_we<=0; end
    @(posedge clk); while(load_wait) @(posedge clk);
    font_length<=flen; @(posedge clk); load_active<=0; repeat(10) @(posedge clk);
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
  initial begin
    if(!$value$plusargs("story=%s",fname)) $finish;
    if(!$value$plusargs("len=%d",len)) $finish;
    if(!$value$plusargs("font=%s",ffname)) $finish;
    if(!$value$plusargs("flen=%d",flen)) $finish;
    if(!$value$plusargs("runms=%d",runms)) runms=60;
    $readmemh(fname,story); $readmemh(ffname,fnt);
    #200000;
    load_font;
    load_story;
    #(runms*1000000);
    kp(8'h29); #(300*1000000); kp(8'h29); #(300*1000000);
    kp(8'h4D); #(600*1000000); kp(8'h5A); #(400*1000000); kp(8'h5A); #(1200*1000000);
    repeat(40) begin #7919; if(soc.valid&&soc.instr) $display("PC %h",soc.addr); end
    $display("n60=%0d npop=%0d",n60,npop); $display("trap=%b SDRAM errors=%0d",trap,sdm.errors);
    $writememh("sim/out_text.hex",v.text); $writememh("sim/out_gram.hex",v.gram);
    $finish;
  end
endmodule
