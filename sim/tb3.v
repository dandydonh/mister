`timescale 1ns/1ps
module tb2;
  reg clk=0; always #10 clk=~clk;
  reg reset=1;
  wire trap; wire [11:0] ta; wire [11:0] td,tr; wire [14:0] tga; wire [15:0] tgd; wire tgw; wire tw;
  reg load_active=0, load_we=0; reg [21:0] load_addr=0; reg [7:0] load_data=0;
  reg [31:0] story_length=0; reg [7:0] load_count=0;
  wire [12:0] sa; wire [1:0] sba; wire [15:0] sdq; wire sdqml,sdqmh,sncs,sncas,snras,snwe,scke; wire load_wait;
  sdram_model sdm(.clk(clk),.cke(scke),.ncs(sncs),.nras(snras),.ncas(sncas),.nwe(snwe),.a(sa),.ba(sba),.dq(sdq),.dqml(sdqml),.dqmh(sdqmh));
  wire img_mounted_w; reg img_mounted=0; reg img_readonly=0; reg [63:0] img_size=0;
  wire sd_rd,sd_wr,sd_ack,sd_buff_wr; wire [31:0] sd_lba; wire [13:0] sd_buff_addr; wire [7:0] sd_buff_dout,sd_buff_din;
  hps_sd_model hps(.clk(clk),.sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_wr(sd_buff_wr),.sd_buff_din(sd_buff_din));
  reg key_push=0; reg [7:0] key_data=0;
  zork_soc soc(.clk(clk),.reset(reset),.key_push(key_push),.key_data(key_data),
    .load_active(load_active),.load_we(load_we),.load_addr(load_addr),.load_data(load_data),
    .story_length(story_length),.load_count(load_count),.trap(trap),
    .text_addr(ta),.text_data(td),.text_write(tw),.text_read(tr),.g_addr(tga),.g_data(tgd),.g_write(tgw),.font_length(32'd0),
    .SDRAM_A(sa),.SDRAM_BA(sba),.SDRAM_DQ(sdq),.SDRAM_DQML(sdqml),.SDRAM_DQMH(sdqmh),.SDRAM_nCS(sncs),
    .SDRAM_nCAS(sncas),.SDRAM_nRAS(snras),.SDRAM_nWE(snwe),.SDRAM_CKE(scke),.load_wait(load_wait),
    .img_mounted(img_mounted),.img_readonly(img_readonly),.img_size(img_size),
    .sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_din(sd_buff_din),.sd_buff_wr(sd_buff_wr));
  wire ce,hb,hs,vb,vs; wire [7:0] r,g,b;
  text_video v(.clk(clk),.cpu_clk(clk),.cpu_addr(ta),.cpu_data(td),.cpu_write(tw),.cpu_read(tr),.g_addr(tga),.g_data(tgd),.g_write(tgw),
    .ce_pix(ce),.hblank(hb),.hsync(hs),.vblank(vb),.vsync(vs),.r(r),.g(g),.b(b));
  reg [7:0] story[0:1048575]; integer len, i,row,col; reg [7:0] ch; reg [1023:0] fname;
  task dump; begin
    for(row=0;row<32;row=row+1) begin
      for(col=0;col<80;col=col+1) begin ch=v.text[row*80+col]; $write("%c",(ch&127)<32?8'h20:(ch&127)); end
      $write("\n");
    end
  end endtask
  task send; input [7:0] code; begin
    @(posedge clk); key_push<=1; key_data<=code; @(posedge clk); key_push<=0;
    repeat(40000) @(posedge clk);     // ~0.8 ms: a human types far slower, but the CPU needs time per key
    key_push<=1; key_data<=8'hF0; @(posedge clk); key_push<=1; key_data<=code; @(posedge clk); key_push<=0;
    repeat(40000) @(posedge clk);
  end endtask
  task typestr; input [8*16-1:0] s; input integer n; integer k; reg [7:0] c; begin
    for(k=n-1;k>=0;k=k-1) begin c=s[k*8+:8];
      case(c)
        "a":send(8'h1c);"b":send(8'h32);"c":send(8'h21);"d":send(8'h23);"e":send(8'h24);"f":send(8'h2b);
        "g":send(8'h34);"h":send(8'h33);"i":send(8'h43);"j":send(8'h3b);"k":send(8'h42);"l":send(8'h4b);
        "m":send(8'h3a);"n":send(8'h31);"o":send(8'h44);"p":send(8'h4d);"q":send(8'h15);"r":send(8'h2d);
        "s":send(8'h1b);"t":send(8'h2c);"u":send(8'h3c);"v":send(8'h2a);"w":send(8'h1d);"x":send(8'h22);
        "y":send(8'h35);"z":send(8'h1a);" ":send(8'h29);"\n":send(8'h5a);
        default:;
      endcase end
  end endtask
  integer wait1, wait2;
  task load_story; begin
    reset<=1; load_active=1;
    for(i=0;i<len;i=i+1) begin @(posedge clk); while(load_wait) @(posedge clk); load_addr<=22'h100000+i; load_data<=story[i]; load_we<=1; @(posedge clk); load_we<=0; end
    @(posedge clk); while(load_wait) @(posedge clk);
    story_length<=len;
    // Main mounts the save file before ending the download
    @(posedge clk); img_size<=hps.size_blocks*512; img_readonly<=0; img_mounted<=1; @(posedge clk); img_mounted<=0;
    @(posedge clk); load_active<=0; load_count<=load_count+1;
    repeat(10) @(posedge clk); reset<=0;
  end endtask
  initial begin
    if(!$value$plusargs("story=%s",fname)) $finish;
    if(!$value$plusargs("len=%d",len)) $finish;
    if(!$value$plusargs("wait1=%d",wait1)) wait1=20;
    if(!$value$plusargs("wait2=%d",wait2)) wait2=20;
    $readmemh(fname,story);
    #200000;
    load_story;
    $display("FLUSHCHK len=%0d lastword mem=%h%h%h%h story[len-3..len-1]=%h %h %h", len, sdm.mem[(len-1)/4*2+1][15:8], sdm.mem[(len-1)/4*2+1][7:0], sdm.mem[(len-1)/4*2][15:8], sdm.mem[(len-1)/4*2][7:0], story[len-3], story[len-2], story[len-1]);
    #(wait1*1000000); $display("=== S1 booted, trap=%b",trap);
    typestr("save\n",5);
    #(wait2*1000000); $display("=== S1 after SAVE: hps size=%0d writes=%0d reads=%0d rejected=%0d",hps.size_blocks,hps.writes,hps.reads,hps.rejected); dump;
    typestr("open mailbox\n",13);
    #(wait2*1000000); $display("=== S1 after OPEN MAILBOX"); dump;
    typestr("restore\n",8);
    #(wait2*1000000); $display("=== S1 after RESTORE: writes=%0d reads=%0d",hps.writes,hps.reads); dump;
    typestr("open mailbox\n",13);
    #(wait2*1000000); $display("=== S1 after OPEN MAILBOX again (restore worked if it opens again)"); dump;
    // ---- second session: reload the story, file already exists ----
    $display("=== S2: reloading story, existing save file %0d blocks", hps.size_blocks);
    load_story;
    #(wait1*1000000);
    typestr("restore\n",8);
    #(wait2*1000000); $display("=== S2 after RESTORE (state from session 1)"); dump;
    typestr("open mailbox\n",13);
    #(wait2*1000000); $display("=== S2 after OPEN MAILBOX"); dump;
    $display("SDRAM errors=%0d  HPS rejected=%0d size=%0d",sdm.errors,hps.rejected,hps.size_blocks);
    $finish;
  end
endmodule
