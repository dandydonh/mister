// PicoRV32 SoC for MiSTer. Memory map (matches firmware):
//  0x00000000 128K  firmware/stack block RAM
//  0x10000000 4K    text RAM (80x32 cells, bit7 = inverse, bit8 = glyph high bit); 0x10020000 glyph cache RAM
//  0x10040000 62.5K picture layer, 320x200 x 8 bpp, 4 pixels per word (byte-writable, write-only); 0x10050000 picture palette (256 x 24 bit, index 0 = transparent)
//  0x20000000       I/O: +16 keyboard FIFO (PS/2 set-2 bytes), +28 story length, +32 load count, +56 font length, +60 ms counter,
//                   +64 picture file length, +68 picture layer enable (bit 0)
//  0x30000000 4 MB SDRAM window (SDRAM byte address = low 22 bits):
//     +0x000000 512K  story working copy (firmware copies the story / Blorb ZCOD chunk here after load)
//     +0x100000 1 MB  container: the HPS loader writes the picked story file here (plain story or Z-code Blorb)
//     +0x200000 1 MB  picture Blorb (OSD "Load Pictures", F2; a .mgl launcher loads it before the story)
//     +0x300000 512K  font file (boot3.rom)
//     +0x380000 ...   SDRAM self-test scratch
//  0x31000000 136K  dynamic memory 64K | undo buffer (block RAM; PERF: was SDRAM). VM state/scratch now in firmware RAM.
module zork_soc #(parameter FAST_MUL=1) (input wire clk, reset,
 input wire key_push, input wire [7:0] key_data,
 // story loader (HPS) writes RAM while CPU is in reset
 input wire load_active, load_we, input wire [21:0] load_addr, input wire [7:0] load_data,   // load_addr = SDRAM byte address (story container 0x100000.., font 0x300000..)
 input wire [31:0] story_length, input wire [7:0] load_count, input wire [31:0] font_length, input wire [31:0] pic_length,
 output wire trap,
 output wire [11:0] text_addr, output wire [11:0] text_data, output wire text_write,
 input wire [11:0] text_read,
 output wire [14:0] g_addr, output wire [15:0] g_data, output wire g_write,
 output wire gfx_en, output wire [13:0] gfx_addr, output wire [31:0] gfx_wdata, output wire [3:0] gfx_we,   // graphics plane (0x10040000, 320x200x8bpp, byte-writable, write-only)
 output wire [7:0] pal_addr, output wire [23:0] pal_data, output wire pal_we,                             // graphics palette (0x10050000, 256 x 24-bit, write-only)
 // SDRAM module pins
 output wire [12:0] SDRAM_A, output wire [1:0] SDRAM_BA, inout wire [15:0] SDRAM_DQ,
 output wire SDRAM_DQML, SDRAM_DQMH, SDRAM_nCS, SDRAM_nCAS, SDRAM_nRAS, SDRAM_nWE, SDRAM_CKE,
 output wire load_wait,
 output wire [15:0] audio_out,
 input wire [24:0] ps2_mouse, output wire [10:0] ptr_x, output wire [10:0] ptr_y, output wire ptr_en,
 // hps_io virtual SD (save file)
 input wire img_mounted, input wire img_readonly, input wire [63:0] img_size,
 output wire sd_rd, output wire sd_wr, output wire [31:0] sd_lba, input wire sd_ack,
 input wire [13:0] sd_buff_addr, input wire [7:0] sd_buff_dout, output wire [7:0] sd_buff_din, input wire sd_buff_wr);
  wire valid,instr;reg ready;wire [31:0] addr,wdata;reg [31:0] rdata;wire [3:0] wstrb;
  // PERF: look-ahead block-RAM access. PicoRV32 presents mem_la_* one clock before mem_valid; the RAM is addressed
  // from it so read data is already registered when mem_valid rises and ready is asserted combinationally
  // (zero wait states for firmware RAM; was one wait state => saves 1 clock per firmware access).
  wire la_read,la_write;wire [31:0] la_addr,la_wdata;wire [3:0] la_wstrb;
  wire fast=valid&&addr[31:17]==15'h0000;
  // dynamic memory + undo buffer: block RAM at 0x31000000..0x31021fff (136 KB), same zero-wait look-ahead scheme
  wire in_dyn=addr[31:24]==8'h31&&addr[23:18]==6'b0&&addr[17:0]<18'h22000;
  wire fast_d=valid&&in_dyn;
  wire [31:0] dyn_data;
  wire [31:0] rdata_c=(addr[31:17]==15'h0000)?ram_data:in_dyn?dyn_data:rdata;
  picorv32 #(.ENABLE_COUNTERS(0),.ENABLE_MUL(FAST_MUL?0:1),.ENABLE_FAST_MUL(FAST_MUL),.ENABLE_DIV(1),.BARREL_SHIFTER(1),
    .PROGADDR_RESET(0),.STACKADDR(131072)) cpu (
    .clk(clk),.resetn(!reset),.trap(trap),.mem_valid(valid),.mem_instr(instr),
    .mem_ready(ready|fast|fast_d),.mem_addr(addr),.mem_wdata(wdata),.mem_wstrb(wstrb),.mem_rdata(rdata_c),
    .mem_la_read(la_read),.mem_la_write(la_write),.mem_la_addr(la_addr),.mem_la_wdata(la_wdata),.mem_la_wstrb(la_wstrb),
    .irq(32'b0),.pcpi_wr(1'b0),.pcpi_rd(32'b0),.pcpi_wait(1'b0),.pcpi_ready(1'b0));

  // ---- firmware RAM: four byte lanes (infers M10K with byte enables) ----
  (* ramstyle = "M10K" *) reg [7:0] fw0[0:32767];
  (* ramstyle = "M10K" *) reg [7:0] fw1[0:32767];
  (* ramstyle = "M10K" *) reg [7:0] fw2[0:32767];
  (* ramstyle = "M10K" *) reg [7:0] fw3[0:32767];
  initial begin
    $readmemh("rtl/fw0.hex",fw0);$readmemh("rtl/fw1.hex",fw1);
    $readmemh("rtl/fw2.hex",fw2);$readmemh("rtl/fw3.hex",fw3);
  end
  wire la_ram=la_addr[31:17]==15'h0000;
  wire la_wr=la_write&&la_ram;
  wire [14:0] fa=la_addr[16:2];
  reg [31:0] ram_data;
  always @(posedge clk)begin
    if(la_wr&&la_wstrb[0])fw0[fa]<=la_wdata[7:0];
    if(la_wr&&la_wstrb[1])fw1[fa]<=la_wdata[15:8];
    if(la_wr&&la_wstrb[2])fw2[fa]<=la_wdata[23:16];
    if(la_wr&&la_wstrb[3])fw3[fa]<=la_wdata[31:24];
    ram_data<={fw3[fa],fw2[fa],fw1[fa],fw0[fa]};
  end

  // ---- dynamic memory / undo block RAM (0x31000000, 0x22000 bytes = 34816 words, 4 byte lanes) ----
  (* ramstyle = "M10K" *) reg [7:0] dm0[0:34815];
  (* ramstyle = "M10K" *) reg [7:0] dm1[0:34815];
  (* ramstyle = "M10K" *) reg [7:0] dm2[0:34815];
  (* ramstyle = "M10K" *) reg [7:0] dm3[0:34815];
  wire la_dm=la_addr[31:24]==8'h31&&la_addr[23:18]==6'b0&&la_addr[17:0]<18'h22000;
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

  // graphics plane 0x10040000..0x1004f9ff (word w = pixels 4w..4w+3, little-endian) and palette 0x10050000. Writes are registered (one cycle) to keep this off the CPU's critical path.
  wire gfx_access=valid&&!ready&&addr[31:16]==16'h1004;
  wire pal_access=valid&&!ready&&addr[31:16]==16'h1005;
  reg [13:0] gfx_addr_r;reg [31:0] gfx_wdata_r;reg [3:0] gfx_we_r;reg [7:0] pal_addr_r;reg [23:0] pal_data_r;reg pal_we_r;reg gfx_en_r;
  always @(posedge clk)begin
    gfx_addr_r<=addr[15:2];gfx_wdata_r<=wdata;gfx_we_r<=(gfx_access&&addr[15:2]<14'd16000)?wstrb:4'b0;
    pal_addr_r<=addr[9:2];pal_data_r<=wdata[23:0];pal_we_r<=pal_access&&|wstrb;
  end
  assign gfx_addr=gfx_addr_r;assign gfx_wdata=gfx_wdata_r;assign gfx_we=gfx_we_r;assign pal_addr=pal_addr_r;assign pal_data=pal_data_r;assign pal_we=pal_we_r;assign gfx_en=gfx_en_r;

  // ---- SDRAM window 0x30000000 .. 0x303fffff (4 MB), shared with the HPS loader ----
  wire story_access=valid&&!ready&&addr[31:22]==10'h0C0;
  reg [4:0] sd_cap=5'd7;
  // The loader packs four bytes into one 32-bit SDRAM write (all lanes enabled). Byte-masked writes
  // (DQM) are deliberately avoided: they did not mask on real hardware.
  reg ld_pend;reg [21:0] ld_addr;reg [31:0] ld_word;
  reg [23:0] asm;reg ld_act_d,have_part;reg [21:0] last_addr;
  wire ld_fall=ld_act_d&&!load_active;
  assign load_wait=ld_pend|(load_active&&load_we&&load_addr[1:0]==2'd3)|(ld_fall&&have_part);
  wire sd_done,sd_ready;wire [31:0] story_data;
  // requester priority: loader > audio > CPU; owner is latched when the controller accepts, so done goes only to its owner
  wire a_req;wire [19:0] a_waddr;wire sd_acc;reg [1:0] own;wire sel_a=!ld_pend&&a_req;
  always @(posedge clk)if(sd_acc)own<=ld_pend?2'd0:a_req?2'd1:2'd2;
  wire sd_req=ld_pend|a_req|story_access;
  wire [19:0] sd_waddr=ld_pend?ld_addr[21:2]:sel_a?a_waddr:addr[21:2];
  wire [3:0]  sd_wstrb=ld_pend?4'b1111:sel_a?4'b0:wstrb;
  wire [31:0] sd_wdata=ld_pend?ld_word:wdata;
  sdram sdram0(.clk(clk),.reset(sdram_reset),.SDRAM_A(SDRAM_A),.SDRAM_BA(SDRAM_BA),.SDRAM_DQ(SDRAM_DQ),
    .SDRAM_DQML(SDRAM_DQML),.SDRAM_DQMH(SDRAM_DQMH),.SDRAM_nCS(SDRAM_nCS),.SDRAM_nCAS(SDRAM_nCAS),
    .SDRAM_nRAS(SDRAM_nRAS),.SDRAM_nWE(SDRAM_nWE),.SDRAM_CKE(SDRAM_CKE),
    .cap(sd_cap),.req(sd_req),.waddr(sd_waddr),.wstrb(sd_wstrb),.wdata(sd_wdata),.rdata(story_data),
    .done(sd_done),.acc(sd_acc),.ready(sd_ready));
  wire a_dack=sd_done&&own==2'd1;wire c_done=sd_done&&own==2'd2;wire l_done=sd_done&&own==2'd0;
  wire [31:0] au_rdata;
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
    if(ld_pend&&l_done)ld_pend<=0;
  end
  initial begin ld_pend=0;have_part=0;ld_act_d=0;asm=0;end

  // ---- I/O ----
  wire io_access=valid&&!ready&&addr[31:16]==16'h2000;
  wire [7:0] pfront;wire pvalid,pover;
  input_fifo ps2_fifo(.clk(clk),.reset(reset),.push(key_push),.data(key_data),.head(pfront),.valid(pvalid),
    .pop(io_access&&!wstrb&&addr[7:0]==16),.overflow(pover));

  // save-file block device: registers 36..48, buffer 0x200..0x3ff
  wire au_we=io_access&&|wstrb&&addr[7:0]>=72&&addr[7:0]<=88;
  audio aud(.clk(clk),.reset(reset),.we(au_we),.ra(addr[4:2]-3'd2),.wdata(wdata),.rdata(au_rdata),.req(a_req),.waddr(a_waddr),.dack(a_dack),.ddata(story_data),.out(audio_out));
  wire [31:0] ms_rdata;wire ms_we=io_access&&|wstrb&&addr[7:0]>=92&&addr[7:0]<=104;
  mouse ms(.clk(clk),.reset(reset),.ps2_mouse(ps2_mouse),.we(ms_we),.ra(addr[4:2]+3'd1),.wdata(wdata),.rdata(ms_rdata),.px(ptr_x),.py(ptr_y),.en(ptr_en));
  wire io_buf=io_access&&addr[15:9]==7'b0000001;
  wire io_reg=io_access&&!io_buf;
  wire [31:0] save_rdata,buf_rdata;
  save_blk save0(.clk(clk),.img_mounted(img_mounted),.img_readonly(img_readonly),.img_size(img_size),
    .sd_rd(sd_rd),.sd_wr(sd_wr),.sd_lba(sd_lba),.sd_ack(sd_ack),.sd_buff_addr(sd_buff_addr),
    .sd_buff_dout(sd_buff_dout),.sd_buff_din(sd_buff_din),.sd_buff_wr(sd_buff_wr),
    .reg_we(io_reg&&|wstrb),.reg_addr(addr[7:0]),.reg_wdata(wdata),.reg_rdata(save_rdata),
    .buf_addr(addr[8:2]),.buf_we(io_buf?wstrb:4'b0),.buf_wdata(wdata),.buf_rdata(buf_rdata));
  // free-running millisecond counter (50 MHz clk) for timed input, read at reg 60
  reg [15:0] ms_div=16'd0;reg [31:0] ms_count=32'd0;
  always @(posedge clk)if(ms_div==16'd49999)begin ms_div<=16'd0;ms_count<=ms_count+1'b1;end else ms_div<=ms_div+1'b1;
  reg [2:0] read_kind;reg [31:0] io_data;
  always @*begin
    case(read_kind)0:rdata=ram_data;1:rdata={20'b0,text_read};3:rdata=story_data;4:rdata=buf_rdata;default:rdata=io_data;endcase
  end
  always @(posedge clk)begin
    ready<=0;
    if(reset)begin read_kind<=0;io_data<=0;gfx_en_r<=0;end
    else if(valid&&!ready)begin
      if(fast)begin end
      else if(text_access)begin ready<=1;read_kind<=1;end
      else if(gram_access)begin ready<=1;read_kind<=2;end
      else if(gfx_access||pal_access)begin ready<=1;read_kind<=2;io_data<=0;end
      else if(story_access)begin read_kind<=3;if(c_done&&!ld_pend)ready<=1;end
      else if(io_buf)begin ready<=1;read_kind<=4;end
      else begin
        ready<=1;read_kind<=2;io_data<=0;
        if(io_access)case(addr[7:0])
            36,40,44,48:io_data<=save_rdata;
            52:begin io_data<={27'b0,sd_cap};if(|wstrb)sd_cap<=wdata[4:0];end
          16:io_data<={22'b0,pover,pvalid,pfront};
          28:io_data<=story_length;
          56:io_data<=font_length;
          64:io_data<=pic_length;
          68:begin io_data<={31'b0,gfx_en_r};if(|wstrb)gfx_en_r<=wdata[0];end
          60:io_data<=ms_count;
          72:io_data<=au_rdata;
          92,96,100,104:io_data<=ms_rdata;
          32:io_data<={24'b0,load_count};
          default:;
        endcase
      end
    end
  end
endmodule
