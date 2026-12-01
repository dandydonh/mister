`timescale 1ns/1ps
module tb2;
  integer wait1, wait2, kd, settle;
  // ---- benchmark monitors ----
  reg [63:0] lastch=0; reg prompt_seen=0; time t_enter=0, t_reset=0, t_first=0; integer ncmd=0; reg [8*12-1:0] cname;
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
  reg enter_done=0; integer idle=0;
  // ---- profiler: clocks spent with mem_valid&&!ready, per region; plus completed transaction counts ----
  integer wcy[0:7], ntx[0:7], tot_cy, r_i; reg [2:0] rg;
  initial begin for(r_i=0;r_i<8;r_i=r_i+1) begin wcy[r_i]=0; ntx[r_i]=0; end tot_cy=0; end
  always @(*) begin
    if(soc.addr[31:28]==4'h0) rg=soc.instr?0:1;
    else if(soc.addr[31:28]==4'h1) rg=7;
    else if(soc.addr[31:28]==4'h2) rg=6;
    else if(soc.addr[19:16]<4) rg=2;        // pristine story
    else if(soc.addr[19:16]==4) rg=3;       // dynamic
    else if(soc.addr[19:0]<20'h62000) rg=4; // undo
    else rg=5;                              // vm/scratch/word
  end
  always @(posedge clk) begin
    tot_cy=tot_cy+1;
    if(soc.valid && !(soc.ready|soc.fast)) wcy[rg]=wcy[rg]+1;
    if(soc.valid && (soc.ready|soc.fast)) ntx[rg]=ntx[rg]+1;
  end
  integer hist[0:4095]; integer hi; initial for(hi=0;hi<4096;hi=hi+1) hist[hi]=0;
  always @(posedge clk) if(soc.valid && (soc.ready|soc.fast) && soc.instr && soc.addr[31:16]==0) hist[soc.addr[15:4]]=hist[soc.addr[15:4]]+1;
  task dumphist; begin
    for(hi=0;hi<4096;hi=hi+1) begin if(hist[hi]!=0) $display("HIST %0d %h %0d",ncmd,hi*16,hist[hi]); hist[hi]=0; end
  end endtask
  task zprof; begin for(r_i=0;r_i<8;r_i=r_i+1) begin wcy[r_i]=0; ntx[r_i]=0; end tot_cy=0; for(hi=0;hi<4096;hi=hi+1) hist[hi]=0; end endtask
  task prof; begin
    if(ncmd<=3) dumphist;
    $display("PROF cyc=%0d | wait-cycles fwI=%0d fwD=%0d story=%0d dyn=%0d undo=%0d vmscr=%0d io=%0d txt=%0d | tx fwI=%0d fwD=%0d story=%0d dyn=%0d undo=%0d vmscr=%0d io=%0d",
      tot_cy,wcy[0],wcy[1],wcy[2],wcy[3],wcy[4],wcy[5],wcy[6],wcy[7],ntx[0],ntx[1],ntx[2],ntx[3],ntx[4],ntx[5],ntx[6]);
    for(r_i=0;r_i<8;r_i=r_i+1) begin wcy[r_i]=0; ntx[r_i]=0; end tot_cy=0;
  end endtask
  always @(posedge clk) begin
    if(soc.valid && soc.ready) begin
      if(soc.addr[31:16]==16'h0) ; else if(soc.addr[31:8]==24'h200000 && (soc.addr[7:0]==0||soc.addr[7:0]==16) && !soc.pvalid) idle<=idle+1; else idle<=0;
    end
    if(idle==40 && !prompt_seen && (t_first==0 || enter_done)) begin
      prompt_seen<=1;
      if(t_first==0) begin t_first<=$time; prof; $display("BENCH boot_to_first_prompt_us=%0d",($time-t_reset)/1000); end
      else begin $display("BENCH cmd%0d latency_us=%0d (Enter press to input idle)",ncmd,($time-t_enter)/1000); enter_done<=0; prof; end
    end
  end
  reg [7:0] story[0:1048575]; integer len, i,row,col; reg [7:0] ch; reg [1023:0] fname, dname;
  task dump; begin
    for(row=0;row<32;row=row+1) begin
      for(col=0;col<80;col=col+1) begin ch=v.text[row*80+col]; $write("%c",(ch&127)<32?8'h20:(ch&127)); end
      $write("\n");
    end
  end endtask
  task send; input [7:0] code; begin
    @(posedge clk); key_push<=1; key_data<=code; @(posedge clk); key_push<=0;
    if(code==8'h5a) begin zprof; t_enter=$time; ncmd=ncmd+1; prompt_seen=0; end
    repeat(kd) @(posedge clk);     // ~0.8 ms: a human types far slower, but the CPU needs time per key
    key_push<=1; key_data<=8'hF0; @(posedge clk); key_push<=1; key_data<=code; @(posedge clk); key_push<=0;
    repeat(kd) @(posedge clk); if(code==8'h5a) enter_done=1;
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
  
  task waitp; input integer ms; integer k; begin k=0; while(!prompt_seen && k<ms*10) begin #100000; k=k+1; end #(settle*1000000); end endtask
  task load_story; begin
    reset<=1; load_active=1;
    for(i=0;i<len;i=i+1) begin @(posedge clk); while(load_wait) @(posedge clk); load_addr<=22'h100000+i; load_data<=story[i]; load_we<=1; @(posedge clk); load_we<=0; end
    @(posedge clk); while(load_wait) @(posedge clk);
    story_length<=len;
    // Main mounts the save file before ending the download
    @(posedge clk); img_size<=hps.size_blocks*512; img_readonly<=0; img_mounted<=1; @(posedge clk); img_mounted<=0;
    @(posedge clk); load_active<=0; load_count<=load_count+1;
    repeat(10) @(posedge clk); reset<=0; t_reset=$time; zprof; t_first=0; prompt_seen=0; t_enter=0;
  end endtask
  initial begin
    if(!$value$plusargs("story=%s",fname)) $finish;
    if(!$value$plusargs("len=%d",len)) $finish;
    if(!$value$plusargs("kd=%d",kd)) kd=40000;
    if(!$value$plusargs("settle=%d",settle)) settle=1;
    if(!$value$plusargs("wait1=%d",wait1)) wait1=20;
    if(!$value$plusargs("wait2=%d",wait2)) wait2=20;
    $readmemh(fname,story);
    #200000;
    load_story;
    waitp(wait1); $display("=== S1 booted, trap=%b",trap);
    if($test$plusargs("pre")) begin typestr("\n",1); waitp(wait2); end
    typestr("save\n",5);
    waitp(wait2); $display("=== S1 after SAVE: hps size=%0d writes=%0d reads=%0d rejected=%0d",hps.size_blocks,hps.writes,hps.reads,hps.rejected); dump;
    typestr("open mailbox\n",13);
    waitp(wait2); $display("=== S1 after OPEN MAILBOX"); dump;
    typestr("restore\n",8);
    waitp(wait2); $display("=== S1 after RESTORE: writes=%0d reads=%0d",hps.writes,hps.reads); dump;
    typestr("open mailbox\n",13);
    waitp(wait2); $display("=== S1 after OPEN MAILBOX again (restore worked if it opens again)"); dump;
    // ---- second session: reload the story, file already exists ----
    $display("=== S2: reloading story, existing save file %0d blocks", hps.size_blocks);
    load_story;
    waitp(wait1);
    typestr("restore\n",8);
    waitp(wait2); $display("=== S2 after RESTORE (state from session 1)"); dump;
    typestr("open mailbox\n",13);
    waitp(wait2); $display("=== S2 after OPEN MAILBOX"); dump;
    typestr("n\n",2); waitp(wait2);
    typestr("east\n",5); waitp(wait2);
    typestr("open window\n",12); waitp(wait2);
    typestr("inventory\n",10); waitp(wait2); dump;
    typestr("look\n",5); waitp(wait2); dump;
    if($test$plusargs("undo")) begin typestr("undo\n",5); waitp(wait2); dump; typestr("look\n",5); waitp(wait2); dump; end
    if($value$plusargs("dump=%s",dname)) $writememh(dname,hps.img,0,hps.size_blocks*512-1);
    $display("BENCH end_time_us=%0d",$time/1000);
    $display("SDRAM errors=%0d  HPS rejected=%0d size=%0d",sdm.errors,hps.rejected,hps.size_blocks);
    $finish;
  end
endmodule
