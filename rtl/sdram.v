// Minimal SDR SDRAM controller for the MiSTer SDRAM module (16-bit bus, 50 MHz).
// One 32-bit access = ACTIVATE, READ/WRITE with auto-precharge, burst length 2, CAS latency 2.
// Only rows 0..8191 / columns 0..255 / bank 0 are used (<= 4 MiB; 13 row bits exist on every SDRAM module size).
// Read data is captured 4 clocks after the READ command (CL2 + ~1.5 clocks of pin/flight delay); dq_in adds one register stage.
module sdram(
  input  wire        clk,
  input  wire        reset,
  // SDRAM pins
  output reg  [12:0] SDRAM_A,
  output reg  [1:0]  SDRAM_BA,
  inout  wire [15:0] SDRAM_DQ,
  output reg         SDRAM_DQML,
  output reg         SDRAM_DQMH,
  output wire        SDRAM_nCS,
  output reg         SDRAM_nCAS,
  output reg         SDRAM_nRAS,
  output reg         SDRAM_nWE,
  output wire        SDRAM_CKE,
  // user port: hold req until done pulses
  input  wire [4:0]  cap,        // read capture: [3:0] step (default 7), [4] sample on falling edge; firmware calibrates this
  input  wire        req,
  input  wire [19:0] waddr,      // 32-bit word address
  input  wire [3:0]  wstrb,      // all zero = read
  input  wire [31:0] wdata,
  output reg  [31:0] rdata,
  output wire        done,
  output wire        acc,        // pulses in the cycle a request is accepted

  output reg         ready       // initialisation complete
);
  assign SDRAM_nCS=1'b0;
  assign SDRAM_CKE=1'b1;
  reg [15:0] dq_out;reg dq_oe;
  assign SDRAM_DQ=dq_oe?dq_out:16'hzzzz;
  (* useioff = 1, preserve *) reg [15:0] dq_in;
  always @(posedge clk) dq_in<=SDRAM_DQ;

  localparam [2:0] NOP=3'b111,ACT=3'b011,RD=3'b101,WR=3'b100,PRE=3'b010,REF=3'b001,LMR=3'b000;
  task cmd(input [2:0] c);begin {SDRAM_nRAS,SDRAM_nCAS,SDRAM_nWE}<=c;end endtask

  localparam S_INIT=0,S_IDLE=1,S_ACC=2,S_DONE=3,S_REFW=4;
  reg [2:0] st;
  reg [13:0] cnt;
  reg [3:0] step;
  reg [3:0] initstep;
  reg [8:0] refcnt;
  reg [19:0] l_addr;reg [3:0] l_strb;reg [31:0] l_data;reg l_wr;
  reg [15:0] rd0; reg [4:0] cap_r;
  reg [15:0] dq_in_n; always @(negedge clk) dq_in_n<=SDRAM_DQ;   // half-cycle-later sample point for calibration
  wire [15:0] samp=cap_r[4]?dq_in_n:dq_in;
    assign done=(st==S_DONE);
  assign acc=(st==S_IDLE)&&refcnt<9'd370&&req&&!reset;

  always @(posedge clk) begin
    cmd(NOP);
    if(reset)begin
      st<=S_INIT;cnt<=0;initstep<=0;ready<=0;refcnt<=0;dq_oe<=0;
      SDRAM_A<=0;SDRAM_BA<=0;SDRAM_DQML<=1;SDRAM_DQMH<=1;
    end else begin
      if(refcnt!=9'd511)refcnt<=refcnt+1'b1;
      case(st)
      S_INIT: begin
        // power-up: ~100 us of NOPs, then precharge all, 2x refresh, load mode register
        cnt<=cnt+1'b1;
        case(initstep)
          0: if(cnt==14'd6000)begin cmd(PRE);SDRAM_A<=13'h0400;SDRAM_BA<=0;cnt<=0;initstep<=1;end
          1: if(cnt==3)begin cmd(REF);cnt<=0;initstep<=2;end
          2: if(cnt==5)begin cmd(REF);cnt<=0;initstep<=3;end
          3: if(cnt==5)begin cmd(LMR);SDRAM_A<=13'h0021;SDRAM_BA<=0;cnt<=0;initstep<=4;end // BL2, seq, CL2
          4: if(cnt==3)begin SDRAM_DQML<=0;SDRAM_DQMH<=0;ready<=1;refcnt<=0;st<=S_IDLE;end
        endcase
      end
      S_IDLE: begin
        if(refcnt>=9'd370)begin
          cmd(REF);refcnt<=0;cnt<=0;st<=S_REFW;
        end else if(req)begin
          cap_r<=cap;l_addr<=waddr;l_strb<=wstrb;l_data<=wdata;l_wr<=|wstrb;
          cmd(ACT);SDRAM_A<=waddr[19:7];SDRAM_BA<=2'b00;
          step<=1;st<=S_ACC;
        end
      end
      S_REFW: begin cnt<=cnt+1'b1;if(cnt==3)st<=S_IDLE;end
      S_ACC: begin
        step<=step+1'b1;
        if(!l_wr&&step==cap_r[3:0]) rd0<=samp;                          // dq_in is DQ sampled one edge earlier
        if(step==(l_wr?4'd8:cap_r[3:0]+4'd1)) begin if(!l_wr) rdata<={samp,rd0}; st<=S_DONE; end
        case(step)
          2: begin
               SDRAM_A<={2'b00,1'b1,2'b00,l_addr[6:0],1'b0};
               SDRAM_BA<=2'b00;
               if(l_wr)begin
                 cmd(WR);dq_oe<=1;dq_out<=l_data[15:0];SDRAM_DQML<=~l_strb[0];SDRAM_DQMH<=~l_strb[1];
               end else cmd(RD);
             end
          3: if(l_wr)begin dq_out<=l_data[31:16];SDRAM_DQML<=~l_strb[2];SDRAM_DQMH<=~l_strb[3];end
          4: begin dq_oe<=0;SDRAM_DQML<=0;SDRAM_DQMH<=0;end
          default:;
        endcase
      end
      S_DONE: st<=S_IDLE;
      default: st<=S_IDLE;
      endcase
    end
  end
endmodule
