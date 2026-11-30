// Save-file block device: bridges the CPU to the hps_io virtual SD interface (one 512-byte block at a time).
// MiSTer's Main mounts saves/<Core>/<story>.sav in slot 0 when a story is loaded with an "FS" file entry.
// CPU registers (offsets from 0x20000000): 36 status/command, 40 image size (sectors), 44 LBA, 48 command.
// Status bits: 0 mounted, 1 busy, 2 error. Command: 1 = read block into buffer, 2 = write buffer to block.
// 512-byte data buffer at 0x20000200..0x200003ff.
module save_blk(input wire clk,
  input wire img_mounted, input wire img_readonly, input wire [63:0] img_size,
  output reg sd_rd, output reg sd_wr, output reg [31:0] sd_lba, input wire sd_ack,
  input wire [13:0] sd_buff_addr, input wire [7:0] sd_buff_dout, output wire [7:0] sd_buff_din, input wire sd_buff_wr,
  input wire reg_we, input wire [7:0] reg_addr, input wire [31:0] reg_wdata, output reg [31:0] reg_rdata,
  input wire [6:0] buf_addr, input wire [3:0] buf_we, input wire [31:0] buf_wdata, output wire [31:0] buf_rdata);

  reg mounted=0, busy=0, err=0; reg [31:0] size_sectors=0, lba=0; reg [1:0] st=0; reg [24:0] tmo; reg is_wr;
  initial begin sd_rd=0; sd_wr=0; sd_lba=0; end
  always @* case(reg_addr)
    8'd36,8'd48: reg_rdata={29'b0,err,busy,mounted};
    8'd40: reg_rdata=size_sectors;
    8'd44: reg_rdata=lba;
    default: reg_rdata=0;
  endcase

  always @(posedge clk) begin
    if(img_mounted) begin
      mounted<=(|img_size)|~img_readonly; size_sectors<=img_size[40:9]; err<=0; busy<=0; st<=0; sd_rd<=0; sd_wr<=0;
    end else begin
      if(reg_we&&reg_addr==8'd44) lba<=reg_wdata;
      case(st)
        0: if(reg_we&&reg_addr==8'd48&&mounted&&!busy) begin
             busy<=1; err<=0; is_wr<=(reg_wdata[1:0]==2'd2); sd_lba<=lba;
             sd_rd<=(reg_wdata[1:0]==2'd1); sd_wr<=(reg_wdata[1:0]==2'd2); tmo<=0; st<=1;
           end else if(reg_we&&reg_addr==8'd48&&!mounted) err<=1;
        1: begin tmo<=tmo+1'b1;
             if(sd_ack) begin sd_rd<=0; sd_wr<=0; st<=2; tmo<=0; end
             else if(&tmo) begin sd_rd<=0; sd_wr<=0; err<=1; busy<=0; st<=0; end end
        2: begin tmo<=tmo+1'b1;
             if(!sd_ack) begin busy<=0; st<=0; if(is_wr&&lba>=size_sectors) size_sectors<=lba+1'b1; end
             else if(&tmo) begin err<=1; busy<=0; st<=0; end end
        default: st<=0;
      endcase
    end
  end

  // ---- 512-byte buffer: four byte lanes, CPU side 32-bit, HPS side 8-bit ----
  reg [7:0] b0[0:127]; reg [7:0] b1[0:127]; reg [7:0] b2[0:127]; reg [7:0] b3[0:127];
  reg [7:0] c0,c1,c2,c3, h0,h1,h2,h3; reg [1:0] lane_r;
  wire [6:0] ha=sd_buff_addr[8:2]; wire [1:0] hl=sd_buff_addr[1:0]; wire hw=sd_buff_wr&&st==2;
  always @(posedge clk) begin
    if(buf_we[0]) b0[buf_addr]<=buf_wdata[7:0];   c0<=b0[buf_addr];
    if(buf_we[1]) b1[buf_addr]<=buf_wdata[15:8];  c1<=b1[buf_addr];
    if(buf_we[2]) b2[buf_addr]<=buf_wdata[23:16]; c2<=b2[buf_addr];
    if(buf_we[3]) b3[buf_addr]<=buf_wdata[31:24]; c3<=b3[buf_addr];
  end
  always @(posedge clk) begin
    if(hw&&hl==0) b0[ha]<=sd_buff_dout; h0<=b0[ha];
    if(hw&&hl==1) b1[ha]<=sd_buff_dout; h1<=b1[ha];
    if(hw&&hl==2) b2[ha]<=sd_buff_dout; h2<=b2[ha];
    if(hw&&hl==3) b3[ha]<=sd_buff_dout; h3<=b3[ha];
    lane_r<=hl;
  end
  assign buf_rdata={c3,c2,c1,c0};
  assign sd_buff_din=lane_r==0?h0:lane_r==1?h1:lane_r==2?h2:h3;
endmodule
