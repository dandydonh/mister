// Audio block: square-wave beeper + PCM player streaming 8/16-bit signed mono samples from SDRAM.
// Registers (CPU I/O, word offsets from 0x20000000): 72 CTRL/STATUS, 76 INC, 80 ADDR, 84 LEN, 88 REPS.
//  CTRL write: [0] start, [1] stop, [3:2] mode (0 square, 1 pcm8, 2 pcm16), [11:8] volume 0..8.
//  STATUS read: [0] busy, [15:8] finished counter (increments on natural end only).
//  INC: phase increment per 50 MHz clock (rate*2^32/50e6). Square: half-period = 2^31/INC clocks. PCM: one sample per carry.
//  ADDR: SDRAM byte address of the first sample. LEN: PCM samples / square duration in ms. REPS: plays (0 = forever).
module audio(input wire clk, reset,
  input wire we, input wire [2:0] ra, input wire [31:0] wdata, output reg [31:0] rdata,
  output reg req, output reg [19:0] waddr, input wire dack, input wire [31:0] ddata,   // SDRAM word read port (dack = done for our request)
  output reg [15:0] out);
  reg [31:0] inc,len,reps,rep_left,idx;reg [21:0] base,sa;reg [1:0] mode;reg [3:0] vol;
  reg busy;reg [7:0] fin;reg [31:0] phase;reg [15:0] msdiv;reg [31:0] ms_left;
  localparam IDLE=0,GET_HI=1,GET_LO=2,WAIT_HI=3,WAIT_LO=4,RUN=5;
  reg [2:0] st;reg [7:0] hib,lob;reg [19:0] tag;reg tag_ok;reg [31:0] cw;
  reg sq;
  wire is16=mode==2'd2;
  wire [31:0] nphase=phase+inc;wire carry=nphase<phase;
  reg signed [15:0] smp;
  wire signed [20:0] scaled=smp*$signed({1'b0,vol});
  always @(posedge clk)begin
    rdata<={16'b0,fin,7'b0,busy};
    if(reset)begin busy<=0;st<=IDLE;req<=0;out<=0;fin<=0;tag_ok<=0;end
    else begin
      // output stage
      out<=busy?scaled[18:3]:16'd0;
      if(we&&ra==0)begin
        if(wdata[1])begin busy<=0;st<=IDLE;req<=0;end
        if(wdata[0])begin
          mode<=wdata[3:2];vol<=(wdata[11:8]>4'd8) ? 4'd8 : wdata[11:8];busy<=1;phase<=0;idx<=0;sa<=base;rep_left<=reps;tag_ok<=0;req<=0;
          ms_left<=len;msdiv<=0;sq<=0;
          st<=(wdata[3:2]==2'd0)?RUN:GET_HI;
          if(wdata[3:2]==2'd0)smp<=16'sh2000;
        end
      end
      if(we&&ra==1)inc<=wdata;if(we&&ra==2)base<=wdata[21:0];if(we&&ra==3)len<=wdata;if(we&&ra==4)reps<=wdata;
      if(busy&&!(we&&ra==0&&wdata[0]))begin
        case(st)
        GET_HI,GET_LO:begin
          // byte address: hi byte at sa, lo byte at sa+1 (16-bit only)
          if(tag_ok&&tag==((st==GET_HI)?sa[21:2]:(sa+22'd1)>>2))begin
            if(st==GET_HI)begin hib<=cw>>({sa[1:0],3'b0});
              if(is16)st<=GET_LO;else begin smp<={cw>>({sa[1:0],3'b0}),8'h00};st<=RUN;end end
            else begin smp<={hib,cw>>({(sa[1:0]+2'd1),3'b0})};st<=RUN;end
          end else begin req<=1;waddr<=(st==GET_HI)?sa[21:2]:((sa+22'd1)>>2);st<=(st==GET_HI)?WAIT_HI:WAIT_LO;end
        end
        WAIT_HI,WAIT_LO:if(dack)begin req<=0;cw<=ddata;tag<=waddr;tag_ok<=1;st<=(st==WAIT_HI)?GET_HI:GET_LO;end
        RUN:begin
          phase<=nphase;
          if(mode==2'd0)begin
            if(msdiv==16'd49999)begin msdiv<=0;if(ms_left<=1)begin busy<=0;fin<=fin+1'b1;end else ms_left<=ms_left-1'b1;end else msdiv<=msdiv+1'b1;
            smp<=nphase[31]?-16'sh2000:16'sh2000;
          end else if(carry)begin
            // advance one sample
            if(idx+1>=len)begin
              if(reps==0||rep_left>1)begin idx<=0;sa<=base;if(reps!=0)rep_left<=rep_left-1'b1;st<=is16?GET_HI:GET_HI;end
              else begin busy<=0;fin<=fin+1'b1;end
            end else begin idx<=idx+1'b1;sa<=sa+(is16?22'd2:22'd1);st<=GET_HI;end
          end
        end
        default:;
        endcase
      end
    end
  end
endmodule
