/*
 * Kindle mxc_epdc_fb ioctl ABI (internal header).
 *
 * Source: koreader-base ffi/mxcfb_kindle_h.lua (generated with ffi-cdecl
 * from Amazon's Kindle kernel headers) and ffi/framebuffer_mxcfb.lua
 * (refresh_k51 / kindle_carta_mxc_wait_for_update_complete), fetched
 * 2026-11-29 from https://github.com/koreader/koreader-base (master).
 *
 * KOReader treats the PaperWhite 2 as a "REAGL" Kindle (isREAGL inherited
 * from the Kindle base class in frontend/device/kindle/device.lua), i.e.
 * it uses the 8-byte mxcfb_update_marker_data wait ioctl (0xc008462f).
 * The older 4-byte "PEARL" variant (0x4004462f, Touch/PW1) is kept as a
 * fallback.
 *
 * All members are 32-bit, so layout and ioctl numbers are identical on
 * 32-bit ARM (the Kindle) and 64-bit hosts.
 */
#ifndef KINDLE_MXCFB_H
#define KINDLE_MXCFB_H

#include <stdint.h>
#include <linux/ioctl.h>

#define UPDATE_MODE_PARTIAL 0x0
#define UPDATE_MODE_FULL 0x1

#define WAVEFORM_MODE_INIT 0
#define WAVEFORM_MODE_DU 1
#define WAVEFORM_MODE_GC16 2
#define WAVEFORM_MODE_GC16_FAST 3
#define WAVEFORM_MODE_A2 4
#define WAVEFORM_MODE_GL16 5
#define WAVEFORM_MODE_GL16_FAST 6
#define WAVEFORM_MODE_DU4 7
#define WAVEFORM_MODE_REAGL 8
#define WAVEFORM_MODE_REAGLD 9
#define WAVEFORM_MODE_GL4 10
#define WAVEFORM_MODE_GL16_INV 11
#define WAVEFORM_MODE_AUTO 257

/* "TEMP_USE_PAPYRUS on Touch/PW1, TEMP_USE_AUTO on PW2 (same value)" */
#define TEMP_USE_AMBIENT 0x1000
#define TEMP_USE_AUTO 0x1001

#define EPDC_FLAG_ENABLE_INVERSION 0x01
#define EPDC_FLAG_FORCE_MONOCHROME 0x02
#define EPDC_FLAG_USE_CMAP 0x04
#define EPDC_FLAG_USE_ALT_BUFFER 0x100
#define EPDC_FLAG_TEST_COLLISION 0x200
#define EPDC_FLAG_GROUP_UPDATE 0x400

/* vinfo.grayscale values understood by mxc_epdc_fb */
#define GRAYSCALE_8BIT 0x1
#define GRAYSCALE_8BIT_INVERTED 0x2

struct mxcfb_rect {
    uint32_t top;
    uint32_t left;
    uint32_t width;
    uint32_t height;
};

struct mxcfb_alt_buffer_data {
    uint32_t phys_addr;
    uint32_t width;
    uint32_t height;
    struct mxcfb_rect alt_update_region;
};

struct mxcfb_update_data {
    struct mxcfb_rect update_region;
    uint32_t waveform_mode;
    uint32_t update_mode;
    uint32_t update_marker;
    uint32_t hist_bw_waveform_mode;
    uint32_t hist_gray_waveform_mode;
    int temp;
    unsigned int flags;
    struct mxcfb_alt_buffer_data alt_buffer_data;
};

struct mxcfb_update_marker_data {
    uint32_t update_marker;
    uint32_t collision_test;
};

/* 0x4048462e */
#define MXCFB_SEND_UPDATE _IOW('F', 0x2E, struct mxcfb_update_data)
/* 0xc008462f — PW2 (REAGL/"carta" Kindles) */
#define MXCFB_WAIT_FOR_UPDATE_COMPLETE _IOWR('F', 0x2F, struct mxcfb_update_marker_data)
/* 0x4004462f — Kindle Touch / PW1 ("pearl") */
#define MXCFB_WAIT_FOR_UPDATE_COMPLETE_PEARL _IOW('F', 0x2F, uint32_t)

_Static_assert(sizeof(struct mxcfb_update_data) == 72, "mxcfb_update_data ABI");
_Static_assert(sizeof(struct mxcfb_update_marker_data) == 8, "marker ABI");
_Static_assert(MXCFB_SEND_UPDATE == 0x4048462eu, "MXCFB_SEND_UPDATE");
_Static_assert(MXCFB_WAIT_FOR_UPDATE_COMPLETE == 0xc008462fu, "WAIT_FOR_UPDATE_COMPLETE");
_Static_assert(MXCFB_WAIT_FOR_UPDATE_COMPLETE_PEARL == 0x4004462fu, "WAIT_PEARL");

#endif /* KINDLE_MXCFB_H */
