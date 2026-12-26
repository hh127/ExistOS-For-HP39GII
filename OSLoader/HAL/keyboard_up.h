#ifndef __KEYBOARD_UP_H__
#define __KEYBOARD_UP_H__

#include "FreeRTOS.h"
#include "queue.h"
#include "task.h"
#include "semphr.h"
#include "event_groups.h"

#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "KeyCodes.h"


// ┌─────┬───────┬───────┬────────┬──────────┬────────┐
// |     | 0     | 1     | 2      | 3        | 4      |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 0   | f1    | f3    | f4     | f5       | up     |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 1   | symb  | f2    | num    | f6       | right  |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 2   | home  | plot  | views  | x,t,Φ,n  | left   |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 3   | vars  | apps  | a b/c  | ←        | down   |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 4   | sin   | math  | tan    | ln       | log    |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 5   | x^2   | cos   | (      | )        | ÷      |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 6   | ,     | x^y   | 8      | 9        | x      |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 7   | alpha | 7     | 5      | 6        | -      |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 8   | shift | 4     | 2      | 3        | +      |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 9   | 0     | 1     | .      | (-)      | enter  |
// ├─────┼───────┼───────┼────────┼──────────┼────────┤
// | 10  | on/c  |       |        |          |        |
// └─────┴───────┴───────┴────────┴──────────┴────────┘



void portKeyboardGPIOInit(void);
void portKeyScan(void);
bool portIsKeyDown(Keys_t key);
Keys_t portGetChangedKey(void);

/*
Keys_t kb_waitAnyKeyPress();
void kb_waitKeyPress(Keys_t key);
bool kb_isKeyPress(Keys_t key);
*/

void key_task();
void key_svcInit();
void key_register_notify(TaskHandle_t task);

//uint8_t key_getChanged();
//void kb_isAnyKeyPress(Keys_t *key, bool *press);

#endif


