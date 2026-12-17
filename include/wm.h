#ifndef WINFROMRUST_WM_H
#define WINFROMRUST_WM_H

#include <stdint.h>

/* Rust window-manager FFI (implemented in rust/src/lib.rs, no_std). */
void wm_init(void);
void wm_handle_key(int32_t key);
void wm_tick(uint32_t ticks);
int32_t wm_state(void);		/* 0 = running, 1 = shutdown requested */

#endif
