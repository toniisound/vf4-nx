/* vf4-nx: the Joy-Con / Pro Controller to the cabinet's controls.
 * By position, as upstream's default (the PS2 version's layout):
 *   Y guard, X punch, B punch, A kick, L P+G, R P+K, ZL P+K+G, ZR K+G,
 *   + start, - coin, D-pad and left stick move.
 *   + and - held together 1 s: test switch; L3+R3: service;
 *   - held alone 3 s: the frames a second shown or hidden (nx_menu_fps);
 *   player 1's R3: the quick menu (nx_menu.h). */
#ifndef VF4NX_INPUT_H
#define VF4NX_INPUT_H

#include "game_machine.h"

void nx_input_init(void);
void nx_input_poll(game_input *in);   /* the machine's thread, once a frame */
int  nx_input_quit_asked(void);       /* the + / - / L / R combination: back to hbmenu */

#endif
