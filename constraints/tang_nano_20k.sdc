# Tang Nano 20K timing constraints
# sys_clk: 27 MHz onboard oscillator (pin 4, LPLL1_T_in, Bank 7)
create_clock -name sys_clk -period 37.037 [get_ports {sys_clk}]

# clk_5x: Phase A 720-line freq-lock — 286.875 MHz from rpll_287m (cascaded off clk_108m). HDMI 5x.
create_clock -name clk_5x -period 3.4859 [get_nets {clk_5x}]

# clk_pix: Phase A 720-line freq-lock — 57.375 MHz CLKDIV output (286.875 ÷ 5 = 2*clk_core).
# Custom 1216x786 (active 1056x720, integer 3x) locked to the Atari frame.
create_clock -name clk_pix -period 17.429 -waveform {0 8.715} [get_pins {clkdiv_hdmi/CLKOUT}]
# Require 1 ns of setup margin on clk_pix (P&R only optimizes until constraints barely
# pass; without this, unrelated source changes can land the TMDS path at ~0 ns slack).
set_clock_uncertainty -setup -from [get_clocks {clk_pix}] -to [get_clocks {clk_pix}] 1.0

# clk_usb: 12 MHz from rPLL
create_clock -name clk_usb -period 83.333 [get_nets {clk_usb}]

# clk_core: 54 MHz CLKDIV output (216 MHz ÷ 4) — Atari core + SDRAM arbiter + iosys CDC.
# Previously UNCONSTRAINED, so P&R never closed timing on this domain (achievable Fmax
# was only ~43 MHz vs the 54 MHz it is actually clocked at). Constrain it so the tool
# optimizes these paths and reports the true critical path.
# clk_108m: 114.75 MHz PLL output, common source of clk_core and clk_mem. Defining
# clk_core/clk_mem as generated clocks from it lets STA analyse the 2:1 synchronous
# clk_core<->clk_mem crossing (otherwise TA1117: relationship cannot be calculated and
# the whole SDRAM datapath crossing is unanalysed).
create_clock -name clk_108m -period 8.7146 [get_pins {pll_core_inst/rpll_inst/CLKOUT}]
create_generated_clock -name clk_core -source [get_pins {pll_core_inst/rpll_inst/CLKOUT}] -divide_by 4 [get_pins {clkdiv_core/CLKOUT}]

# clk_mem: 57.375 MHz (114.75 ÷ 2) — SDRAM controller. 2:1 synchronous with clk_core (same
# clk_108m source) — kept in the SAME clock group so the tool analyses the crossing.
create_generated_clock -name clk_mem -source [get_pins {pll_core_inst/rpll_inst/CLKOUT}] -divide_by 2 [get_pins {clkdiv_mem/CLKOUT}]

# Treat system clock, USB clock, core+mem clocks, and HDMI clocks as asynchronous clock groups
set_clock_groups -asynchronous -group [get_clocks {sys_clk}] -group [get_clocks {clk_pix clk_5x}] -group [get_clocks {clk_usb}] -group [get_clocks {clk_108m clk_core clk_mem}]

# Atari core -> SDRAM controller: two clk_mem cycles (34.9 ns) for address, write data and mask.
# The core puts them out at a clk_core edge (t = 0) and holds them until the access completes
# (address_decoder.vhdl: addr_next = addr_reg while waiting). tang_top registers the request
# (atari_req_pending, t = 34.9 ns), gw2ar_sdram registers it again (r_rd / r_wr, t = 52.3 ns at the
# earliest), and only the clk_mem edge after that latches them in u_sdram (t = 69.7 ns). What the
# core's state machine changes at t = 34.9 ns (same values, now from its registers) has 34.9 ns.
# ONLY from the core: the arbiter's own registers (sadap_st, sdram_owner, ...) can change one
# clk_mem cycle before the latch edge, and r_rd / r_wr sample the request in one cycle.
# If atari_req_pending or r_rd / r_wr ever stop being registers, remove this.
# core_rst_s2 (the core's reset) is the same case: a request can only start after it is released.
# Each * matches one level of the hierarchy. A pattern that matches nothing stops the build (TA2003).
set_multicycle_path -setup -end -from [get_regs {core/*/*/* core/*/*/*/* core_rst_s2_s0}] -to [get_regs {sdram_ip/u_sdram/*}] 2
set_multicycle_path -hold -end -from [get_regs {core/*/*/* core/*/*/*/* core_rst_s2_s0}] -to [get_regs {sdram_ip/u_sdram/*}] 1

# Extra visibility in the P&R timing report: the TMDS/pixel domain (history of landing at
# ~0 ns slack) and the clk_core<->clk_mem SDRAM crossing (history of being unanalysed).
# Check these after every build — NEVER flash a bitstream whose report shows negative slack.
report_timing -setup -from_clock [get_clocks {clk_pix}] -to_clock [get_clocks {clk_pix}] -max_paths 50
report_timing -setup -from_clock [get_clocks {clk_core}] -to_clock [get_clocks {clk_mem}] -max_paths 30
report_timing -setup -from_clock [get_clocks {clk_mem}] -to_clock [get_clocks {clk_core}] -max_paths 30
