// PicoRV32 SoC for MiSTer. Memory map (matches firmware):
//  0x00000000 64K   firmware/stack block RAM
//  0x10000000 4K    text RAM (80x32 cells, bit7 = inverse, bit8 = glyph high bit)
//  0x20000000       I/O: +16 keyboard FIFO (PS/2 set-2 bytes), +28 story length, +32 load count
//  0x30000000 256K  story pristine (SDRAM, read-only after load)
//  0x30040000 136K  dynamic memory 64K | undo buffer (block RAM; PERF: was SDRAM). VM state/scratch now in firmware RAM.
module zork_soc #(parameter FAST_MUL=1) (input wire clk, reset,
 input wire key_push, input wire [7:0] key_data,
 // story loader (HPS) writes RAM while CPU is in reset
 input wire load_active, load_we, input wire [19:0] load_addr, input wire [7:0] load_data,   // load_addr[19]=1: font file (SDRAM 0x30080000..)
 input wire [31:0] story_length, input wire [7:0] load_count, input wire [31:0] font_length,
 output wire trap,
 output wire [11:0] text_addr, output wire [11:0] text_data, output wire text_write,
 input wire [11:0] text_read,
 output wire [14:0] g_addr, output wire [15:0] g_data, output wire g_write,
 // SDRAM module pins
 output wire [12:0] SDRAM_A, output wire [1:0] SDRAM_BA, inout wire [15:0] SDRAM_DQ,
 output wire SDRAM_DQML, SDRAM_DQMH, SDRAM_nCS, SDRAM_nCAS, SDRAM_nRAS, SDRAM_nWE, SDRAM_CKE,
 output wire load_wait,
 // hps_io virtual SD (save file)
 input wire img_mounted, input wire img_readonly, input wire [63:0] img_size,
 output wire sd_rd, output wire sd_wr, output wire [31:0] sd_lba, input wire sd_ack,
 input wire [13:0] sd_buff_addr, input wire [7:0] sd_buff_dout, output wire [7:0] sd_buff_din, input wire sd_buff_wr);
  wire valid,instr;reg ready;wire [31:0] addr,wdata;reg [31:0] rdata;wire [3:0] wstrb;
  // PERF: look-ahead block-RAM access. PicoRV32 presents mem_la_* one clock before mem_valid; the RAM is addressed
  // from it so read data is already registered when mem_valid rises and ready is asserted combinationally
  // (zero wait states for firmware RAM; was one wait state => saves 1 clock per firmware access).
  wire la_read,la_write;wire [31:0] la_addr,la_wdata;wire [3:0] la_wstrb;
  wire fast=valid&&addr[31:16]==16'h0000;
  // dynamic memory + undo buffer: block RAM at 0x30040000..0x30061fff (136 KB), same zero-wait look-ahead scheme
  wire in_dyn=addr[31:20]==12'h300&&addr[19:18]==2'b01&&addr[17:0]<18'h22000;
  wire fast_d=valid&&in_dyn;
  wire [31:0] dyn_data;
  wire [31:0] rdata_c=(addr[31:16]==16'h0000)?ram_data:in_dyn?dyn_data:rdata;
  picorv32 #(.ENABLE_COUNTERS(0),.ENABLE_MUL(FAST_MUL?0:1),.ENABLE_FAST_MUL(FAST_MUL),.ENABLE_DIV(1),.BARREL_SHIFTER(1),
    .PROGADDR_RESET(0),.STACKADDR(65536)) cpu (
    .clk(clk),.resetn(!reset),.trap(trap),.mem_valid(valid),.mem_instr(instr),
    .mem_ready(ready|fast|fast_d),.mem_addr(addr),.mem_wdata(wdata),.mem_wstrb(wstrb),.mem_rdata(rdata_c),
    .mem_la_read(la_read),.mem_la_write(la_write),.mem_la_addr(la_addr),.mem_la_wdata(la_wdata),.mem_la_wstrb(la_wstrb),
    .irq(32'b0),.pcpi_wr(1'b0),.pcpi_rd(32'b0),.pcpi_wait(1'b0),.pcpi_ready(1'b0));

  // ---- firmware RAM: four byte lanes (infers M10K with byte enables) ----
  (* ramstyle = "M10K" *) reg [7:0] fw0[0:16383];
  (* ramstyle = "M10K" *) reg [7:0] fw1[0:16383];
  (* ramstyle = "M10K" *) reg [7:0] fw2[0:16383];
  (* ramstyle = "M10K" *) reg [7:0] fw3[0:16383];
  initial begin
    $readmemh("rtl/fw0.hex",fw0);$readmemh("rtl/fw1.hex",fw1);
    $readmemh("rtl/fw2.hex",fw2);$readmemh("rtl/fw3.hex",fw3);
  end
  wire la_ram=la_addr[31:16]==16'h0000;
  wire la_wr=la_write&&la_ram;
  wire [13:0] fa=la_addr[15:2];
  reg [31:0] ram_data;
  always @(posedge clk)begin
    if(la_wr&&la_wstrb[0])fw0[fa]<=la_wdata[7:0];
    if(la_wr&&la_wstrb[1])fw1[fa]<=la_wdata[15:8];
    if(la_wr&&la_wstrb[2])fw2[fa]<=la_wdata[23:16];
    if(la_wr&&la_wstrb[3])fw3[fa]<=la_wdata[31:24];
    ram_data<={fw3[fa],fw2[fa],fw1[fa],fw0[fa]};
  end

  // ---- dynamic memory / undo block RAM (0x30040000, 0x22000 bytes = 34816 words, 4 byte lanes) ----
  (* ramstyle = "M10K" *) reg [7:0] dm0[0:34815];
  (* ramstyle = "M10K" *) reg [7:0] dm1[0:34815];
  (* ramstyle = "M10K" *) reg [7:0] dm2[0:34815];
  (* ramstyle = "M10K" *) reg [7:0] dm3[0:34815];
  wire la_dm=la_addr[31:20]==12'h300&&la_addr[19:18]==2'b01&&la_addr[17:0]<18'h22000;
  wire la_dw=la_write&&la_dm;
  wire [15:0] da=la_addr[17:2];
  reg [31:0] dm_q;assign dyn_data=dm_q;
  always @(posedge clk)begin
    if(la_dw&&la_wstrb[0])dm0[da]<=la_wdata[7:0];
    if(la_dw&&la_wstrb[1])dm1[da]<=la_wdata[15:8];
    if(la_dw&&la_wstrb[2])dm2[da]<=la_wdata[23:16];
    if(la_dw&&la_wstrb[3])dm3[da]<=la_wdata[31:24];
    dm_q<={dm3[da],dm2[da],dm1[da],dm0[da]};
  end

  // ---- text RAM ----
  wire text_access=valid&&!ready&&addr[31:16]==16'h1000;
  assign text_addr=addr[13:2];assign text_data=wdata[11:0];
  assign text_write=text_access&&wstrb[0];
  // glyph-cache RAM: 0x10020000..0x1003ffff, one 16-bit glyph row per word (word index = {slot[9:0],row[4:0]})
  wire gram_access=valid&&!ready&&addr[31:17]==15'h0801;
  assign g_addr=addr[16:2];assign g_data=wdata[15:0];assign g_write=gram_access&&wstrb[0];

  // ---- story memory in SDRAM (0x30000000 .. 0x30067fff), shared with the HPS loader ----
  wire story_access=valid&&!ready&&addr[31:20]==12'h300&&(addr[19:18]==2'b00||addr[19:16]==4'hF||(addr[19]&&addr[19:16]!=4'hF)); // 0..0x3ffff story, 0x80000..0xeffff font file, 0xf0000.. SDRAM test area
  reg [4:0] sd_cap=5'd7;
  // The loader packs four bytes into one 32-bit SDRAM write (all lanes enabled). Byte-masked writes
  // (DQM) are deliberately avoided: they did not mask on real hardware.
  reg ld_pend;reg [19:0] ld_addr;reg [31:0] ld_word;
  reg [23:0] asm;reg ld_act_d,have_part;reg [19:0] last_addr;
  wire ld_fall=ld_act_d&&!load_active;
  assign load_wait=ld_pend|(load_active&&load_we&&load_addr[1:0]==2'd3)|(ld_fall&&have_part);
  wire sd_done,sd_ready;wire [31:0] story_data;
  wire sd_req=ld_pend|story_access;
  wire [17:0] sd_waddr=ld_pend?ld_addr[19:2]:addr[19:2];
  wire [3:0]  sd_wstrb=ld_pend?4'b1111:wstrb;
  wire [31:0] sd_wdata=ld_pend?ld_word:wdata;
  sdram sdram0(.clk(clk),.reset(sdram_reset),.SDRAM_A(SDRAM_A),.SDRAM_BA(SDRAM_BA),.SDRAM_DQ(SDRAM_DQ),
    .SDRAM_DQML(SDRAM_DQML),.SDRAM_DQMH(SDRAM_DQMH),.SDRAM_nCS(SDRAM_nCS),.SDRAM_nCAS(SDRAM_nCAS),
    .SDRAM_nRAS(SDRAM_nRAS),.SDRAM_nWE(SDRAM_nWE),.SDRAM_CKE(SDRAM_CKE),
    .cap(sd_cap),.req(sd_req),.waddr(sd_waddr),.wstrb(sd_wstrb),.wdata(sd_wdata),.rdata(story_data),
    .done(sd_done),.ready(sd_ready));
  // The SDRAM is initialised once at power-up, independent of the CPU reset (story data must survive it).
  reg [3:0] por=4'hf;always @(posedge clk)if(por)por<=por-1'b1;
  wire sdram_reset=(por!=0);
  always @(posedge clk)begin
    ld_act_d<=load_active;
    if(load_active&&!ld_act_d)begin have_part<=0;asm<=0;end
    if(load_active&&load_we)begin
      last_addr<=load_addr;have_part<=(load_addr[1:0]!=2'd3);
      case(load_addr[1:0])2'd0:asm[7:0]<=load_data;2'd1:asm[15:8]<=load_data;2'd2:asm[23:16]<=load_data;default:;endcase
      if(load_addr[1:0]==2'd3&&!ld_pend)begin ld_pend<=1;ld_addr<=load_addr;ld_word<={load_data,asm};end
    end
    if(ld_fall&&have_part&&!ld_pend)begin ld_pend<=1;ld_addr<=last_addr;ld_word<={8'h00,asm};have_part<=0;end
    if(ld_pend&&sd_done)ld_pend<=0;
  end
  initial begin ld_pend=0;have_part=0;ld_act_d=0;asm=0;end

  // ---- I/O ----
  wire io_access=valid&&!ready&&addr[31:16]==16'h2000;
  wire [7:0] pfront;wire pvalid,pover;
  input_fifo ps2_fifo(.clk(clk),.reset(reset),.push(key_push),.data(key_data),.head(pfront),.valid(pvalid),
    .pop(io_access&&!wstrb&&addr[7:0]==16),.overflow(pover));

  // save-file block device: registers 36..48, buffer 0x200..0x3ff
  wire io_buf=io_access&&addr[15:9]==7'b0000001;
  wire io_reg=io_access&&!io_buf;
  wire [31:0] save_rdata,buf_rdata;
  save_blk save0(.clk(clk),.img_mounted(img_mounted),.img_readonly(img_readonly),.img_size(img_size),
    .sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_din(sd_buff_din),.sd_buff_wr(sd_buff_wr),
    .reg_we(io_reg&&|wstrb),.reg_addr(addr[7:0]),.reg_wdata(wdata),.reg_rdata(save_rdata),
    .buf_addr(addr[8:2]),.buf_we(io_buf?wstrb:4'b0),.buf_wdata(wdata),.buf_rdata(buf_rdata));
  reg [2:0] read_kind;reg [31:0] io_data;
  always @*begin
    case(read_kind)0:rdata=ram_data;1:rdata={20'b0,text_read};3:rdata=story_data;4:rdata=buf_rdata;default:rdata=io_data;endcase
  end
  always @(posedge clk)begin
    ready<=0;
    if(reset)begin read_kind<=0;io_data<=0;end
    else if(valid&&!ready)begin
      if(fast)begin end
      else if(text_access)begin ready<=1;read_kind<=1;end
      else if(gram_access)begin ready<=1;read_kind<=2;end
      else if(story_access)begin read_kind<=3;if(sd_done&&!ld_pend)ready<=1;end
      else if(io_buf)begin ready<=1;read_kind<=4;end
      else begin
        ready<=1;read_kind<=2;io_data<=0;
        if(io_access)case(addr[7:0])
            36,40,44,48:io_data<=save_rdata;
            52:begin io_data<={27'b0,sd_cap};if(|wstrb)sd_cap<=wdata[4:0];end
          16:io_data<={22'b0,pover,pvalid,pfront};
          28:io_data<=story_length;
          56:io_data<=font_length;
          32:io_data<={24'b0,load_count};
          default:;
        endcase
      end
    end
  end
endmodule
