// SPDX-License-Identifier: GPL-3.0-or-later
// Enlarges a page line by line. Tests: tests/test_enlarge.c.
#ifndef BRJ_ENLARGE_H
#define BRJ_ENLARGE_H

#include <stdbool.h>
#include <stdint.h>

typedef struct brj_enlarge_s brj_enlarge_t;

// Called once per output line, out_w * channels bytes; false stops.
typedef bool (*brj_enlarge_emit_fn)(void *ctx, const uint8_t *line);

// Fills out_w x out_h pixels with the page of in_w x in_h, keeping its
// proportions: what is too much in one direction is cut off evenly on both
// sides. channels is 1 or 3, 8 bits each. NULL when the output is smaller than
// the input either way, on bad arguments or out of memory.
brj_enlarge_t *brj_enlarge_new(unsigned in_w, unsigned in_h, unsigned out_w,
                               unsigned out_h, unsigned channels);
// Takes the next input line, top to bottom, and emits every output line that
// needs no later one. After the last input line all out_h are out.
bool brj_enlarge_line(brj_enlarge_t *e, const uint8_t *line,
                      brj_enlarge_emit_fn emit, void *ctx);
void brj_enlarge_free(brj_enlarge_t *e);

#endif
