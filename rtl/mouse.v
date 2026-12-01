// Mouse tracker (CPU clock domain). Consumes hps_io ps2_mouse packets (toggle bit 24, status [7:0], dx [15:8], dy [23:16]),
// keeps an absolute position clamped to the 1280x704 text area, and latches a left-button click (with its position) until the CPU clears it.
// I/O (word offsets): 92 POS  {5'b0,y[10:0],5'b0,x[10:0]} live | 96 BTN [2:0] buttons, [8] click pending (any write clears) |
//                     100 CLICK position (same format) | 104 CTRL [0] show pointer (write)
module mouse(input wire clk,reset,input wire [24:0] ps2_mouse,
  input wire we,input wire [2:0] ra,input wire [31:0] wdata,
  output reg [31:0] rdata,output reg [10:0] px,output reg [10:0] py,output reg en);
  reg tgl_d;reg [2:0] btn;reg pend;reg [10:0] cx,cy;
  wire [7:0] s=ps2_mouse[7:0];
  wire signed [11:0] dx={{4{s[4]}},ps2_mouse[15:8]};
  wire signed [11:0] dy={{4{s[5]}},ps2_mouse[23:16]};
  wire signed [12:0] nx=$signed({2'b0,px})+dx;
  wire signed [12:0] ny=$signed({2'b0,py})-dy;     // PS/2 Y grows upward
  wire [10:0] cxn=(nx<0) ? 11'd0 : ((nx>13'sd1279) ? 11'd1279 : nx[10:0]);
  wire [10:0] cyn=(ny<0) ? 11'd0 : ((ny>13'sd703) ? 11'd703 : ny[10:0]);
  initial begin px=11'd640;py=11'd352;en=0;pend=0;btn=0;tgl_d=0;cx=0;cy=0;end
  always @(posedge clk)begin
    tgl_d<=ps2_mouse[24];
    if(reset)begin en<=0;pend<=0;end
    else begin
      if(ps2_mouse[24]!=tgl_d)begin
        px<=cxn;py<=cyn;btn<=s[2:0];
        if(s[0]&&!btn[0])begin pend<=1;cx<=cxn;cy<=cyn;end
      end
      if(we&&ra==3'd1)pend<=0;
      if(we&&ra==3'd3)en<=wdata[0];
    end
  end
  always @*case(ra)
    3'd0:rdata={5'b0,py,5'b0,px};
    3'd1:rdata={23'b0,pend,5'b0,btn};
    3'd2:rdata={5'b0,cy,5'b0,cx};
    default:rdata={31'b0,en};
  endcase
endmodule
