#ifndef DELTA_NANO_SYS_VT_H
#define DELTA_NANO_SYS_VT_H
struct vt_stat {
    unsigned short v_active;
    unsigned short v_signal;
    unsigned short v_newstate;
};
#define VT_GETSTATE 0x5603
#define VT_OPENQRY 0x5600
#define VT_GETMODE 0x5601
#define VT_WAITACTIVE 0x5607
#endif
