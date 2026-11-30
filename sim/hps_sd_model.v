`timescale 1ns/1ps
// Models MiSTer Main's handling of an auto-mounted save image (type 2, created on write):
//  - file is created only when LBA 0 is written; later writes must satisfy lba <= current size (blocks)
//  - reads of missing/unwritten blocks return 0xFF
module hps_sd_model(input clk, input sd_rd, input sd_wr, input [31:0] sd_lba, output reg sd_ack,
  output reg [13:0] sd_buff_addr, output reg [7:0] sd_buff_dout, output reg sd_buff_wr, input [7:0] sd_buff_din);
  reg [7:0] img[0:1048575]; integer size_blocks; integer errors; integer writes, reads, rejected;
  reg [7:0] tmp[0:511]; integer i; reg [31:0] lba;
  initial begin sd_ack=0; sd_buff_wr=0; sd_buff_addr=0; sd_buff_dout=0; size_blocks=0; errors=0; writes=0; reads=0; rejected=0; end
  always @(posedge clk) begin
    if(sd_rd && !sd_ack) begin
      lba=sd_lba; repeat(15) @(posedge clk); sd_ack<=1; repeat(2) @(posedge clk);
      for(i=0;i<512;i=i+1) begin
        sd_buff_addr<=i; sd_buff_dout<=(lba<size_blocks)?img[lba*512+i]:8'hff; @(posedge clk);
        sd_buff_wr<=1; @(posedge clk); sd_buff_wr<=0;
      end
      repeat(2) @(posedge clk); sd_ack<=0; reads=reads+1; repeat(4) @(posedge clk);
    end else if(sd_wr && !sd_ack) begin
      lba=sd_lba; repeat(15) @(posedge clk); sd_ack<=1; repeat(2) @(posedge clk);
      for(i=0;i<512;i=i+1) begin sd_buff_addr<=i; @(posedge clk); @(posedge clk); tmp[i]=sd_buff_din; end
      repeat(2) @(posedge clk); sd_ack<=0;
      if(lba==0 && size_blocks==0) begin size_blocks=1; for(i=0;i<512;i=i+1) img[i]=tmp[i]; writes=writes+1; end
      else if(lba<=size_blocks && size_blocks>0) begin
        for(i=0;i<512;i=i+1) img[lba*512+i]=tmp[i];
        if(lba==size_blocks) size_blocks=size_blocks+1; writes=writes+1;
      end else begin rejected=rejected+1; $display("HPS-SD: write lba %0d REJECTED (size %0d blocks)",lba,size_blocks); end
      repeat(4) @(posedge clk);
    end
  end
endmodule
