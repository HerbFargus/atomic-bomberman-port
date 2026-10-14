# GNW's assembly for tools/x87asm.py -> hook/gnw_asm.asm (stage 2.2): the MMX blits, the CPUID probe, and
# the colour code that does its sums on the x87

# the rectangle copies: 8 bytes at a time with MMX when it's on (0x45c4c8), else rep movs; the transparent
# one skips colour 0 a byte lane at a time (pcmpeqb/pand/pandn/por)
range 44adb0 44b037
entry 44adb0 gnw_mmx_blit
entry 44aed5 gnw_mmx_blit_trans
range 44b040 44b080
entry 44b040 gnw_mmx_is_supported

# a colour's mix table (x87 sums of 5-bit channels), and the brightness that rebuilds the palette tables
range 42c7d8 42c9e2
entry 42c7d8 gnw_set_mix_table_color
range 42cf84 42d01f
entry 42cf84 gnw_color_set_brightness

# the mouse's read: the deltas scaled by the sensitivity (a double, rounded on the x87), the vcr's stop
# conditions, then gnw_mouse_simulate_input
range 4313c8 4314bd
entry 4313c8 gnw_mouse_info
