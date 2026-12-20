/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright © 2026 The TokTok team.
 */

/*
 * Terminal emulator for the Android app. It maintains a grid of cells and handles the sequences
 * that ncurses sends for the toxic-android terminfo entry (../../../../toxic.terminfo).
 */
#ifndef TOXIC_ANDROID_VTERM_H
#define TOXIC_ANDROID_VTERM_H

#include <stddef.h>
#include <stdint.h>

/* Colour index for default terminal foreground or background. */
#define VTERM_DEFAULT_COLOR 256

/* The cell after a double-width character holds this instead of a character. */
#define VTERM_WIDE_TAIL 0xffffffffu

/*
 * Base character plus up to 4 combining characters per cell (matching ncurses).
 */
#define VTERM_CELL_CHARS 5

/* Cell attributes: foreground and background colours (0-256) and flags. */
#define VTERM_FG(attr) ((attr) & 0x1ffu)
#define VTERM_BG(attr) (((attr) >> 9) & 0x1ffu)
#define VTERM_BOLD (1u << 18)
#define VTERM_DIM (1u << 19)
#define VTERM_ITALIC (1u << 20)
#define VTERM_UNDERLINE (1u << 21)
#define VTERM_REVERSE (1u << 22)

/* Default colours in 0xAARRGGBB format. */
#define VTERM_DEFAULT_FG_RGB 0xffd0d0d0u
#define VTERM_DEFAULT_BG_RGB 0xff000000u

/*
 * Resolved cell appearance: 0xAARRGGBB colours plus VTERM_BOLD, VTERM_ITALIC, and VTERM_UNDERLINE
 * flags. Reverse video and the cursor swap foreground and background. Dim text uses half alpha.
 */
typedef struct Vterm_Look {
    uint32_t fg;
    uint32_t bg;
    uint32_t style;
} Vterm_Look;

typedef struct Vterm Vterm;

/* Returns NULL if out of memory or rows or cols is less than 1. */
Vterm *vterm_new(int rows, int cols);
void vterm_free(Vterm *term);

/*
 * Preserve the top-left region of the screen. Returns -1 on allocation failure and leaves
 * the size unchanged.
 */
int vterm_resize(Vterm *term, int rows, int cols);

void vterm_write(Vterm *term, const uint8_t *data, size_t length);

int vterm_rows(const Vterm *term);
int vterm_cols(const Vterm *term);

/*
 * Return the VTERM_CELL_CHARS array at 0-based (row, col): base character or
 * VTERM_WIDE_TAIL, combining marks, and zero padding.
 */
const uint32_t *vterm_chars(const Vterm *term, int row, int col);
uint32_t vterm_attr(const Vterm *term, int row, int col);
Vterm_Look vterm_look(const Vterm *term, int row, int col);

int vterm_cursor_row(const Vterm *term);
int vterm_cursor_col(const Vterm *term);

#endif /* TOXIC_ANDROID_VTERM_H */
