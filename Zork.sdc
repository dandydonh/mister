derive_pll_clocks
derive_clock_uncertainty

# core specific constraints

# CPU clock (general[0]) and video clock (general[2]) only meet at the dual-clock text RAM.
set_clock_groups -asynchronous \
  -group [get_clocks {emu|pll|pll_inst|altera_pll_i|general[0].gpll~PLL_OUTPUT_COUNTER|divclk}] \
  -group [get_clocks {emu|pll|pll_inst|altera_pll_i|general[2].gpll~PLL_OUTPUT_COUNTER|divclk}]
