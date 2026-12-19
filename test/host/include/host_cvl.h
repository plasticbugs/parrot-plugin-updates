// host_cvl.h -- where CVL_BLOCK (cvlaunch.h) is on this computer.
//
// On the cart the launch block is 1K of SRAM at CVL_ADDR (0x2007EC00), an
// address this computer doesn't have. test/host/build.sh and the simulator
// give every file this header first (-include), so a plugin that reads the
// block itself, as cvl_light_off(CVL_BLOCK) does, reads the models' copy of
// it instead: host.c fills it in as the menu would (PC_OPEN, PC_NEED0...,
// and PC_LIGHT_OFF=1 for the Light setting turned off).
#pragma once
#ifdef __cplusplus
extern "C" {
#endif
extern unsigned char host_cvl_block[];
#ifdef __cplusplus
}
#endif
#define CVL_BLOCK ((cvl_t *)(void *)host_cvl_block)
