.text
    j    main

# PROGRAM SWAP
main:
    addi sp, sp, -24
    mv   s0, sp
    li   t0, 10
    sw   t0, 16(s0)
    li   t0, 20
    sw   t0, 20(s0)
    lw   t0, 20(s0)
    lw   t1, 16(s0)
    sw   t1, 20(s0)
    sw   t0, 16(s0)
    lw   t0, 16(s0)
    mv   a0, t0
    li   a7, 1
    ecall
    li   a0, 10
    li   a7, 11
    ecall
    lw   t0, 20(s0)
    mv   a0, t0
    li   a7, 1
    ecall
    li   a7, 10
    ecall
