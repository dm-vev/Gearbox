/*
 * Gearbox6 OS — Bare-metal ESP32-S3
 * File:   XtensaExtendedFrame.inc
 */

/* Offsets 96..203, then four padding bytes and the 48-byte ABI gap. */
    .macro GBX_SAVE_EXTENDED
    rsr.scompare1 a3
    s32i a3, a1, 96
    rur.threadptr a3
    s32i a3, a1, 100
    rsr.acclo a3
    s32i a3, a1, 104
    rsr.acchi a3
    s32i a3, a1, 108
    rsr.m0 a3
    s32i a3, a1, 112
    rsr.m1 a3
    s32i a3, a1, 116
    rsr.m2 a3
    s32i a3, a1, 120
    rsr.m3 a3
    s32i a3, a1, 124
    rsr.cpenable a3
    s32i a3, a1, 128
    bbci a3, 0, 9f
    rfr a3, f0
    s32i a3, a1, 132
    rfr a3, f1
    s32i a3, a1, 136
    rfr a3, f2
    s32i a3, a1, 140
    rfr a3, f3
    s32i a3, a1, 144
    rfr a3, f4
    s32i a3, a1, 148
    rfr a3, f5
    s32i a3, a1, 152
    rfr a3, f6
    s32i a3, a1, 156
    rfr a3, f7
    s32i a3, a1, 160
    rfr a3, f8
    s32i a3, a1, 164
    rfr a3, f9
    s32i a3, a1, 168
    rfr a3, f10
    s32i a3, a1, 172
    rfr a3, f11
    s32i a3, a1, 176
    rfr a3, f12
    s32i a3, a1, 180
    rfr a3, f13
    s32i a3, a1, 184
    rfr a3, f14
    s32i a3, a1, 188
    rfr a3, f15
    s32i a3, a1, 192
    rur.fcr a3
    s32i a3, a1, 196
    rur.fsr a3
    s32i a3, a1, 200
9:
    .endm
    .macro GBX_RESTORE_EXTENDED
    l32i a3, a1, 96
    wsr.scompare1 a3
    l32i a3, a1, 100
    wur.threadptr a3
    l32i a3, a1, 104
    wsr.acclo a3
    l32i a3, a1, 108
    wsr.acchi a3
    l32i a3, a1, 112
    wsr.m0 a3
    l32i a3, a1, 116
    wsr.m1 a3
    l32i a3, a1, 120
    wsr.m2 a3
    l32i a3, a1, 124
    wsr.m3 a3
    l32i a3, a1, 128
    wsr.cpenable a3
    rsync
    bbci a3, 0, 9f
    l32i a3, a1, 132
    wfr f0, a3
    l32i a3, a1, 136
    wfr f1, a3
    l32i a3, a1, 140
    wfr f2, a3
    l32i a3, a1, 144
    wfr f3, a3
    l32i a3, a1, 148
    wfr f4, a3
    l32i a3, a1, 152
    wfr f5, a3
    l32i a3, a1, 156
    wfr f6, a3
    l32i a3, a1, 160
    wfr f7, a3
    l32i a3, a1, 164
    wfr f8, a3
    l32i a3, a1, 168
    wfr f9, a3
    l32i a3, a1, 172
    wfr f10, a3
    l32i a3, a1, 176
    wfr f11, a3
    l32i a3, a1, 180
    wfr f12, a3
    l32i a3, a1, 184
    wfr f13, a3
    l32i a3, a1, 188
    wfr f14, a3
    l32i a3, a1, 192
    wfr f15, a3
    l32i a3, a1, 196
    wur.fcr a3
    l32i a3, a1, 200
    wur.fsr a3
9:
    .endm
