//============================================================================
//  Z-machine (Zork) core for MiSTer: PicoRV32 + C interpreter, V3/V5 stories.
//  GPL-2.0-or-later, matching the MiSTer template.
//============================================================================

module emu
(
	`include "sys/emu_ports.vh"
);

assign ADC_BUS  = 'Z;
assign USER_OUT = '1;
assign {UART_RTS, UART_TXD, UART_DTR} = 0;
assign {SD_SCK, SD_MOSI, SD_CS} = 'Z;
assign {DDRAM_CLK, DDRAM_BURSTCNT, DDRAM_ADDR, DDRAM_DIN, DDRAM_BE, DDRAM_RD, DDRAM_WE} = '0;

assign VGA_SL = 0;
assign VGA_F1 = 0;
assign VGA_SCALER  = 0;
assign VGA_DISABLE = 0;
assign HDMI_FREEZE = 0;
assign HDMI_BLACKOUT = 0;
assign HDMI_BOB_DEINT = 0;

assign AUDIO_S = 1;
wire [15:0] audio_pcm;
assign AUDIO_L = audio_pcm;
assign AUDIO_R = audio_pcm;
assign AUDIO_MIX = 0;

assign LED_DISK = 0;
assign LED_POWER = 0;
assign BUTTONS = 0;

// 640x512 active: 5:4 shows square pixels; option gives full screen.
wire [1:0] ar = status[122:121];
// 1280x720 frame = 16:9; the 1280x512 text sits at its top-left (scaler cannot align, so the frame itself is 16:9)
assign VIDEO_ARX = (!ar) ? 12'd16 : (ar - 1'd1);
assign VIDEO_ARY = (!ar) ? 12'd9 : 12'd0;

`include "build_id.v"
localparam CONF_STR = {
	"Zork;;",
	"-;",
	"FS0,Z3 Z4 Z5 ROMZ6 ZLBDAT,Load Story;",   // extensions are consecutive 3-character groups (space-padded), NOT separated
	"F2,BLB,Load Pictures;",                          // V6 picture Blorb (resource-only .blb): loaded by a .mgl launcher BEFORE the story
	"FS1,FNT,Load Font;",
	"-,Stories: /zork;",
	"-,Saves: saves/Zork;",
	"O[122:121],Aspect ratio,Original,Full Screen,[ARC1],[ARC2];",
	"-;",
	"R[0],Reset;",
	"v,0;",
	"V,v",`BUILD_DATE
};

wire        forced_scandoubler;
wire  [1:0] buttons;
wire [127:0] status;
wire [10:0] ps2_key;
wire [24:0] ps2_mouse;
wire [10:0] ptr_x, ptr_y;
wire        ptr_en;
wire        ioctl_download, ioctl_wr;
wire [15:0] ioctl_index;
wire [26:0] ioctl_addr;
wire  [7:0] ioctl_dout;
wire        img_mounted, img_readonly;
wire [63:0] img_size;
wire [31:0] sd_lba;
wire        sd_rd, sd_wr, sd_ack, sd_buff_wr;
wire [13:0] sd_buff_addr;
wire  [7:0] sd_buff_dout, sd_buff_din;

hps_io #(.CONF_STR(CONF_STR)) hps_io
(
	.clk_sys(clk_sys),
	.HPS_BUS(HPS_BUS),
	.EXT_BUS(),
	.gamma_bus(),

	.forced_scandoubler(forced_scandoubler),

	.buttons(buttons),
	.status(status),

	.ps2_key(ps2_key),
	.ps2_mouse(ps2_mouse),

	.ioctl_download(ioctl_download),
	.ioctl_index(ioctl_index),
	.ioctl_wr(ioctl_wr),
	.ioctl_addr(ioctl_addr),
	.ioctl_dout(ioctl_dout),
	.ioctl_wait(load_wait),

	.img_mounted(img_mounted),
	.img_readonly(img_readonly),
	.img_size(img_size),
	.sd_lba('{sd_lba}),
	.sd_blk_cnt('{6'd0}),
	.sd_rd(sd_rd),
	.sd_wr(sd_wr),
	.sd_ack(sd_ack),
	.sd_buff_addr(sd_buff_addr),
	.sd_buff_dout(sd_buff_dout),
	.sd_buff_din('{sd_buff_din}),
	.sd_buff_wr(sd_buff_wr)
);

///////////////////////   CLOCKS   ///////////////////////////////

wire clk_sys, clk_sdram, clk_vid, pll_locked;
pll pll
(
	.refclk(CLK_50M),
	.rst(0),
	.outclk_0(clk_sys),
	.outclk_1(clk_sdram),
	.outclk_2(clk_vid),
	.locked(pll_locked)
);

wire reset = RESET | status[0] | buttons[1] | ~pll_locked;

///////////////////////   STORY LOAD   /////////////////////////////

reg [31:0] story_length = 0;
reg  [7:0] load_count   = 0;
reg        dl_d = 0;
// Stories: index[5:0]==0 with the file-extension number in [15:6] (position in the FS0 list: Z3=0,Z4=1,Z5=2,ROM=3,Z6=4,ZLB=5,DAT=6).
// Extension number 3 (ROM, a placeholder) MUST NOT be a story extension: Main sends boot3.rom as index 3<<6 = 0xC0, which is the font
// (also loadable from the OSD as FS1, index 1). Extensions are matched on exactly three letters, so Z-code Blorbs use .zlb.
wire       font_dl  = ioctl_download && (ioctl_index == 16'h00C0 || ioctl_index[5:0] == 1);
wire       story_dl = ioctl_download && (ioctl_index[5:0] == 0) && (ioctl_index[15:6] != 10'd3);
wire       pic_dl   = ioctl_download && (ioctl_index[5:0] == 2);           // picture Blorb (F2), SDRAM 0x200000
wire       pic_we   = pic_dl   && ioctl_wr && (ioctl_addr < 27'h100000);   // up to 1 MB
wire       story_we = story_dl && ioctl_wr && (ioctl_addr < 27'h100000);   // story file / Z-code Blorb up to 1 MB
wire       font_we  = font_dl  && ioctl_wr && (ioctl_addr < 27'h80000);
reg [31:0] font_length = 0;
reg        fdl_d = 0;
reg [31:0] pic_length = 0;
reg        pdl_d = 0;

always @(posedge clk_sys) begin
	dl_d <= story_dl;
	if (story_dl && !dl_d) story_length <= 0;
	if (story_we) story_length <= ioctl_addr + 1'd1;
	if (dl_d && !story_dl) load_count <= load_count + 1'd1;
	fdl_d <= font_dl;
	if (font_dl && !fdl_d) font_length <= 0;
	if (font_we) font_length <= ioctl_addr + 1'd1;
	pdl_d <= pic_dl;
	if (pic_dl && !pdl_d) pic_length <= 0;
	if (pic_we) pic_length <= ioctl_addr + 1'd1;
end

///////////////////////   KEYBOARD   ///////////////////////////////
// Convert hps_io ps2_key events into a PS/2 set-2 byte stream: [E0] [F0] code.

reg        key_toggle = 0;
reg  [2:0] kstate = 0;
reg  [9:0] kev;
reg        key_push = 0;
reg  [7:0] key_data = 0;

always @(posedge clk_sys) begin
	key_push <= 0;
	case (kstate)
		0: if (ps2_key[10] != key_toggle) begin
				key_toggle <= ps2_key[10];
				kev    <= ps2_key[9:0];
				kstate <= 1;
			end
		1: begin
				kstate <= 2;
				if (kev[8]) begin key_push <= 1; key_data <= 8'hE0; end
			end
		2: begin
				kstate <= 3;
				if (!kev[9]) begin key_push <= 1; key_data <= 8'hF0; end
			end
		3: begin
				key_push <= 1; key_data <= kev[7:0];
				kstate <= 0;
			end
		default: kstate <= 0;
	endcase
end

///////////////////////   CORE   ///////////////////////////////////

wire        trap;
wire        load_wait;
wire [11:0] text_addr;
wire [11:0] text_data, text_read;
wire        text_write;
wire [14:0] g_addr;
wire [15:0] g_data;
wire        g_write;
wire        gfx_en, pal_we;
wire [13:0] gfx_addr;
wire [31:0] gfx_wdata;
wire [3:0]  gfx_we;
wire [7:0]  pal_addr;
wire [23:0] pal_data;

zork_soc soc
(
	.clk(clk_sys),
	.reset(reset | story_dl | font_dl | pic_dl | load_wait),
	.key_push(key_push),
	.key_data(key_data),
	.load_active(story_dl | font_dl | pic_dl),
	.load_we(story_we | font_we | pic_we),
	.load_addr(font_dl ? (22'h300000 + {3'b0, ioctl_addr[18:0]}) : pic_dl ? (22'h200000 + {2'b0, ioctl_addr[19:0]}) : (22'h100000 + {2'b0, ioctl_addr[19:0]})),
	.load_data(ioctl_dout),
	.story_length(story_length),
	.font_length(font_length),
	.pic_length(pic_length),
	.load_count(load_count),
	.trap(trap),
	.text_addr(text_addr),
	.text_data(text_data),
	.text_write(text_write),
	.text_read(text_read),
	.gfx_en(gfx_en), .gfx_addr(gfx_addr), .gfx_wdata(gfx_wdata), .gfx_we(gfx_we),
	.pal_addr(pal_addr), .pal_data(pal_data), .pal_we(pal_we),
	.g_addr(g_addr), .g_data(g_data), .g_write(g_write),
	.SDRAM_A(SDRAM_A), .SDRAM_BA(SDRAM_BA), .SDRAM_DQ(SDRAM_DQ),
	.SDRAM_DQML(SDRAM_DQML), .SDRAM_DQMH(SDRAM_DQMH), .SDRAM_nCS(SDRAM_nCS),
	.SDRAM_nCAS(SDRAM_nCAS), .SDRAM_nRAS(SDRAM_nRAS), .SDRAM_nWE(SDRAM_nWE), .SDRAM_CKE(SDRAM_CKE),
	.load_wait(load_wait),
	.audio_out(audio_pcm),
	.ps2_mouse(ps2_mouse), .ptr_x(ptr_x), .ptr_y(ptr_y), .ptr_en(ptr_en),
	.img_mounted(img_mounted), .img_readonly(img_readonly), .img_size(img_size),
	.sd_rd(sd_rd), .sd_wr(sd_wr), .sd_lba(sd_lba), .sd_ack(sd_ack),
	.sd_buff_addr(sd_buff_addr), .sd_buff_dout(sd_buff_dout), .sd_buff_din(sd_buff_din), .sd_buff_wr(sd_buff_wr)
);

// SDRAM clock: PLL output (-3 ns) through a DDR output register for matched pin timing
altddio_out
#(
	.extend_oe_disable("OFF"), .intended_device_family("Cyclone V"), .invert_output("OFF"),
	.lpm_hint("UNUSED"), .lpm_type("altddio_out"), .oe_reg("UNREGISTERED"),
	.power_up_high("OFF"), .width(1)
)
sdramclk_ddr
(
	.datain_h(1'b1), .datain_l(1'b0), .outclock(clk_sdram), .dataout(SDRAM_CLK),
	.aclr(1'b0), .aset(1'b0), .oe(1'b1), .outclocken(1'b1), .sclr(1'b0), .sset(1'b0)
);

wire hblank, hsync, vblank, vsync, ce_pix;
wire [7:0] vr, vg, vb;

text_video video
(
	.clk(clk_vid),
	.cpu_clk(clk_sys),
	.cpu_addr(text_addr),
	.cpu_data(text_data),
	.cpu_write(text_write),
	.cpu_read(text_read),
	.g_addr(g_addr), .g_data(g_data), .g_write(g_write),
	.gfx_en(gfx_en), .gfx_addr(gfx_addr), .gfx_wdata(gfx_wdata), .gfx_we(gfx_we),
	.pal_addr(pal_addr), .pal_data(pal_data), .pal_we(pal_we),
	.ptr_x(ptr_x), .ptr_y(ptr_y), .ptr_en(ptr_en),
	.ce_pix(ce_pix),
	.hblank(hblank), .hsync(hsync), .vblank(vblank), .vsync(vsync),
	.r(vr), .g(vg), .b(vb)
);

assign CLK_VIDEO = clk_vid;
assign CE_PIXEL  = ce_pix;
assign VGA_DE = ~(hblank | vblank);
assign VGA_HS = hsync;
assign VGA_VS = vsync;
assign VGA_R  = vr;
assign VGA_G  = vg;
assign VGA_B  = vb;

reg [26:0] act_cnt;
always @(posedge clk_sys) act_cnt <= act_cnt + 1'd1;
assign LED_USER = trap | (act_cnt[26] ? act_cnt[25:18] > act_cnt[7:0] : act_cnt[25:18] <= act_cnt[7:0]);

endmodule
