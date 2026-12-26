#ifndef __KEY_CODES_H__
#define __KEY_CODES_H__

/* OP-043: single definition of the 51-key HP 39gII keypad codes. Included
 * by System/drivers/keyboard.h (guest), its compatibility alias
 * System/drivers/keyboard_gii39.h, and OSLoader/HAL/keyboard_up.h, so the
 * three previously independent copies can no longer drift apart. */

typedef enum Keys_t {
    KEY_F1 = (0 << 3) + 0,
    KEY_F2 = (1 << 3) + 1,
    KEY_F3 = (0 << 3) + 1,
    KEY_F4 = (0 << 3) + 2,
    KEY_F5 = (0 << 3) + 3,
    KEY_F6 = (1 << 3) + 3,
    KEY_UP = (0 << 3) + 4,
    KEY_RIGHT = (1 << 3) + 4,
    KEY_LEFT = (2 << 3) + 4,
    KEY_DOWN = (3 << 3) + 4,
    KEY_SYMB = (1 << 3) + 0,
    KEY_NUM = (1 << 3) + 2,
    KEY_HOME = (2 << 3) + 0,
    KEY_PLOT = (2 << 3) + 1,
    KEY_VIEWS = (2 << 3) + 2,
    KEY_XTPHIN = (2 << 3) + 3,
    KEY_VARS = (3 << 3) + 0,
    KEY_APPS = (3 << 3) + 1,
    KEY_ABC = (3 << 3) + 2,
    KEY_BACKSPACE = (3 << 3) + 3,
    KEY_SIN = (4 << 3) + 0,
    KEY_MATH = (4 << 3) + 1,
    KEY_TAN = (4 << 3) + 2,
    KEY_LN = (4 << 3) + 3,
    KEY_LOG = (4 << 3) + 4,
    KEY_X2 = (5 << 3) + 0,
    KEY_COS = (5 << 3) + 1,
    KEY_LEFTBRACKET = (5 << 3) + 2,
    KEY_RIGHTBRACKET = (5 << 3) + 3,
    KEY_DIVISION = (5 << 3) + 4,
    KEY_COMMA = (6 << 3) + 0,
    KEY_XY = (6 << 3) + 1,
    KEY_8 = (6 << 3) + 2,
    KEY_9 = (6 << 3) + 3,
    KEY_MULTIPLICATION = (6 << 3) + 4,
    KEY_ALPHA = (7 << 3) + 0,
    KEY_7 = (7 << 3) + 1,
    KEY_5 = (7 << 3) + 2,
    KEY_6 = (7 << 3) + 3,
    KEY_SUBTRACTION = (7 << 3) + 4,
    KEY_SHIFT = (8 << 3) + 0,
    KEY_4 = (8 << 3) + 1,
    KEY_2 = (8 << 3) + 2,
    KEY_3 = (8 << 3) + 3,
    KEY_PLUS = (8 << 3) + 4,
    KEY_0 = (9 << 3) + 0,
    KEY_1 = (9 << 3) + 1,
    KEY_DOT = (9 << 3) + 2,
    KEY_NEGATIVE = (9 << 3) + 3,
    KEY_ENTER = (9 << 3) + 4,
    KEY_ON = (10 << 3)
} Keys_t;


typedef enum Key_state_t {
    KEY_PRESS = 0,
    KEY_RELEASE = 1
} Key_state_t;

typedef enum key_string_mode_t {
    KEY_STRING_PYTHON = 0,
    KEY_STRING_CAS = 1
} key_string_mode_t;

typedef enum sym_table_t {
    SYM_XTPHIN = 0,
    SYM_SIN,
    SYM_COS,
    SYM_TAN,
    SYM_LN,
    SYM_LOG,
    SYM_X2,
    SYM_XY,
    SYM_LEFTBRACKET,
    SYM_RIGHTBRACKET,
    SYM_DIVISION,
    SYM_COMMA,
    SYM_MULTIPLICATION,
    SYM_SUBTRACTION,
    SYM_PLUS,
    SYM_NEGATIVE,
    SYM_DOT,

    SYM_NUM
} sym_table_t;

#endif
