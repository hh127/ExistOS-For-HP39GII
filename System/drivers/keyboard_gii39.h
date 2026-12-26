#ifndef __KEYBOARD_GII39_H__
#define __KEYBOARD_GII39_H__

/* OP-043: the gii39 keypad is the same 51-key matrix as keyboard.h. Keep
 * this filename as a compatibility include, but do not carry a second copy
 * of Keys_t/sym_table_t: the old guards were not mutually exclusive, so a
 * TU including both headers used to hit duplicate definitions. */
#include "keyboard.h"

#endif
