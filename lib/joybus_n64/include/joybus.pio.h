#pragma once

// Derived from joybus-pio (LGPL-3.0) style program, adapted for OPEN-DRAIN output:
// - Logical 1 = release line (pindirs input, external pull-up pulls high)
// - Logical 0 = drive low (pindirs output, pin value 0)
// This avoids actively driving the N64 data line high.

#if !PICO_NO_HARDWARE
#include "hardware/pio.h"
#include <hardware/clocks.h>
#endif

#define joybus_wrap_target 0
#define joybus_wrap 22

#define joybus_T1 10
#define joybus_T2 20
#define joybus_T3 10

#define joybus_offset_read 0u
#define joybus_offset_write 5u

static const uint16_t joybus_program_instructions[] = {
            //     .wrap_target
    0xe080, //  0: set    pindirs, 0                 ; release line (input)
    0x3320, //  1: wait   0 pin, 0               [19]
    0x4001, //  2: in     pins, 1                    
    0x20a0, //  3: wait   1 pin, 0                   
    0x0001, //  4: jmp    1                          
    0xe080, //  5: set    pindirs, 0                 ; release line (idle high via pull-up)
    0xe080, //  6: set    pindirs, 0                 ; T3: release line between bits
    0x80e0, //  7: pull   ifempty block              
    0x6021, //  8: out    x, 1                       
    0x00ee, //  9: jmp    !osre, 14                  
    0x00b3, // 10: jmp    x != y, 19                 
    0x80e0, // 11: pull   ifempty block              
    0x6021, // 12: out    x, 1                       
    0x000f, // 13: jmp    15                         
    0xa342, // 14: nop                           [3] 
    0xa142, // 15: nop                           [1] 
    0xe981, // 16: set    pindirs, 1             [9] ; drive low for 1us
    0xb269, // 17: mov    pindirs, !x            [18]; bit1->release, bit0->drive low
    0x0006, // 18: jmp    6                          
    0xa442, // 19: nop                           [4] 
    0xe981, // 20: set    pindirs, 1             [9] ; stop bit: drive low
    0xf280, // 21: set    pindirs, 0             [18]; release
    0x0000, // 22: jmp    0                          
            //     .wrap
};


#if !PICO_NO_HARDWARE
static const struct pio_program joybus_program = {
    .instructions = joybus_program_instructions,
    .length = 23,
    .origin = -1,
#if PICO_PIO_VERSION > 0
    .pio_version = 0,
    .used_gpio_ranges = 0,
#endif
};

static inline pio_sm_config joybus_program_get_default_config(uint offset) {
    pio_sm_config c = pio_get_default_sm_config();
    sm_config_set_wrap(&c, offset + joybus_wrap_target, offset + joybus_wrap);
    sm_config_set_sideset(&c, 0, false, false);
    return c;
}

static inline pio_sm_config joybus_program_get_config(PIO pio, uint sm, uint offset, uint pin) {
    pio_gpio_init(pio, pin);
    gpio_set_pulls(pin, false, false); // external pull-up on N64 line; no RP2040 pulls fighting it
    // Ensure output data register is LOW so pindirs=1 pulls low (open-drain).
    // Never set pin high; logical 1 is released by pindirs=0.
    pio_sm_set_pins_with_mask(pio, sm, 0u, 1u << pin);
    pio_sm_set_consecutive_pindirs(pio, sm, pin, 1, false);

    pio_sm_config c = joybus_program_get_default_config(offset);
    sm_config_set_out_pins(&c, pin, 1);
    sm_config_set_set_pins(&c, pin, 1);
    sm_config_set_in_pins(&c, pin);
    sm_config_set_sideset_pins(&c, pin);
    sm_config_set_out_shift(&c, false, false, 9);  // MSB first, no autopull, 9-bit threshold
    sm_config_set_in_shift(&c, false, true, 8);    // MSB first, autopush, 8 bits

    int cycles_per_bit = joybus_T1 + joybus_T2 + joybus_T3;
    int bitrate = 250000;
    float div = (float)clock_get_hz(clk_sys) / (float)(cycles_per_bit * bitrate);
    sm_config_set_clkdiv(&c, div);
    return c;
}

static inline void joybus_program_send_init(PIO pio, uint sm, uint offset, uint pin, pio_sm_config *c) {
    (void)pin;
    pio_sm_init(pio, sm, offset + joybus_offset_write, c);
    pio_sm_set_enabled(pio, sm, true);
}

static inline void joybus_program_receive_init(PIO pio, uint sm, uint offset, uint pin, pio_sm_config *c) {
    (void)pin;
    pio_sm_init(pio, sm, offset + joybus_offset_read, c);
    pio_sm_set_enabled(pio, sm, true);
}
#endif
