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

# the sound library's volume conversions (stage 2.4a): 0..0x7fff to DirectSound's hundredths of a decibel,
# -1000*ln(32767/v)/ln 2 clamped to -10000..0; and back, 32767/2^(-v/1000) against the master volume, with a
# debug line when it differs from the stored volume by more than 20
range 41a454 41a50d
entry 41a454 sound_volume_to_directsound
range 41a614 41a729
entry 41a614 sound_get_volume

# a bomb's per-frame update (stage 2.5b): timers in nominal frames scaled by the frame's milliseconds, the
# kick / punch flight and the blast, with x87 sums along the way -- whole; its switch on the bomb's motion
# (+0x2e, 0..3) is a jump table inline in the code
range 42331c 42459a
entry 42331c bomb_update
data 423491 4234a1
table 423491 4

# the roulette wheel's slot positions (stage 2.5e): an ellipse, x = round(cx + rx * cos(a)), y = round(cy - ry *
# sin(a)) for the slot's angle, on the x87 -- whole
range 403382 4034bc
entry 403382 roulette_slot_x
entry 40341f roulette_slot_y

# the info window (stage 2.6a): frames, time and memory figures, one of them a ratio worked out on the x87 and
# handed to sprintf as a double -- whole
range 413d45 413fb9
entry 413d45 misc_show_info

# the network's shutdown (stage 2.7c): closes the driver and logs the session's figures to critlog, one of them a
# ratio worked out on the x87 -- whole
range 40c4db 40c678
entry 40c4db net1_shutdown
