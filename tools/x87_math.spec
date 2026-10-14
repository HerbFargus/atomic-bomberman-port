# x87 maths for tools/x87asm.py -> hook/x87_math.asm (stage 2.1h)

# sin, cos, tan, round: the FPU's own instructions, arguments reduced with FPREM when out of range
range 433ac0 433b56
data 433b55 433b56
entry 433ac0 x87_fcos_reduce
entry 433aca x87_fsin_reduce
entry 433ad4 x87_wait_c2
entry 433aff x87_cos
entry 433b0b x87_sin
entry 433b17 x87_tan_st0
entry 433b2c x87_tan
entry 433b38 x87_round

# log, log10, log2 (FYL2X) and pow (an integer power by squaring when the exponent is a whole number
# that fits, else exp(y ln x)); the error paths go through matherr
range 443f64 443fd3
data 443fd3 443fd4
range 443fd4 44413a
entry 443f64 x87_log_st0
entry 443f66 x87_log_chk
entry 443fa7 x87_log2_st0
entry 443fab x87_log10_st0
entry 443faf x87_log
entry 443fbb x87_log10
entry 443fc7 x87_log2
entry 443fd4 x87_pow_st0
entry 444107 x87_pow_int
entry 44412a x87_pow

# exp: 2^(x log2 e) with F2XM1 and FSCALE, range-checked
range 444362 4443d8
entry 444362 x87_exp_nochk
entry 44436a x87_exp_st0
entry 44436c x87_exp_chk
entry 4443cc x87_exp

# tan with the Pentium's FPTAN worked round (unreferenced by the game)
range 445934 4459e5
entry 445934 x87_fptan_chk

# matherr's way: the error classification, the report
range 44be4a 44bf10
data 44bf0f 44bf10
entry 44be4a x87_log_err
entry 44be86 x87_pow_err

# the Pentium FDIV fix: operand check, and a stub per stack-register pairing reached through a table
range 44bf10 44c4c3
entry 44bf10 x87_fdiv_chk_operands
entry 44c027 x87_fdiv_dispatch
table 45ceac 64
range 44c4c3 44c62c
entry 44c4c3 x87_fdivp_sti_st
entry 44c4d6 x87_fdivrp_sti_st
entry 44c4fc x87_adj_fdiv_m32
entry 44c548 x87_adj_fdiv_m64
entry 44c594 x87_adj_fdivr_m32
entry 44c5e0 x87_adj_fdivr_m64

range 44c8f6 44c971
entry 44c8f6 x87_exp_err

range 44f3dc 44f4c1
entry 44f3dc x87_math1err
entry 44f3e6 x87_math2err

range 450e9c 450f13
entry 450e9c x87_rterrmsg
entry 450ee4 x87_matherr

# a double to a float's bits (scanf's %f)
range 450d38 450d84
entry 450d38 x87_fdfs

# ---- the floating-point formatting and parsing: printf's %e/%f/%g (_FtoS, __CvtDbl), scanf's and
# strtod's numbers; the integer helpers here are Watcom's hand-written ones (carry chains, AAM)
range 4541df 4541ed
entry 4541df x87_cnvs2d
range 455758 455b85
entry 455758 x87_ftos
entry 455992 x87_strtod
range 456359 4567fc
entry 456359 x87_fp_floor_log10
entry 456395 x87_fp_scale_round
entry 4563d6 x87_fp_scale10
entry 4564f3 x87_cvtdbl
entry 4566d0 x87_modf
entry 456760 x87_digits_to_double
entry 4567ab x87_normalize_mantissa
range 45683c 456a8b
entry 45683c x87_fp_round_store
data 456855 456856
entry 456856 x87_pow10_index
entry 456890 x87_double_to_u64
entry 4568fb x87_u64_to_digits
# the powers of ten (uint64s), found the position-independent way: call a `pop edi; ret`, so EDI holds the
# address after the call. Here it's the table's address outright, and the table stays where it is.
entry 456965 x87_pow10_table
replace 456965 mov edi, 0x45696a|ret
data 45696a 456a1a
entry 456a1a x87_pop_edi
entry 456a1c x87_fp_binexp
