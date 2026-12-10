/* vf4-nx: the Joy-Con / Pro Controller to the cabinet's controls (nx_input.h).
 *
 * Player 1: controller 1 or the handheld Joy-Con; player 2: controller 2.
 * By position, upstream's default (settings.c, the PS2 version's layout):
 *   Y guard, X punch, B punch, A kick, L P+G, R P+K, ZL P+K+G, ZR K+G,
 *   + start, - coin, D-pad and left stick move.
 * Any pad: + and - held together 1 s, the test switch (while held);
 * L3 + R3, the service switch; + - L R together, back to the hbmenu;
 * - alone held 3 s, the frames a second on or off (once a hold);
 * player 1's R3 (L3 not held), the quick menu (nx_menu.h): while it is open
 * player 1's controls do not reach the game.
 *
 * nx_input_poll runs on the machine's thread and nx_input_quit_asked on the
 * main one: both read the pads under one lock. */
#include "nx_input.h"

#include <switch.h>

#include "nx_menu.h"

#define STICK_ON 16000                   /* of 32767: about half way */

static PadState pads[2];
static Mutex lock;
static u64 test_since[2];                /* tick + and - went down together, 0: not */
static u64 minus_since[2];               /* tick - went down alone, 0: not */
static int minus_done[2];                /* this hold has toggled already */
static u64 prev_keys[2];                 /* the buttons at the last read (either thread): the presses */
static int quit;

void nx_input_init(void)
{
    mutexInit(&lock);
    padConfigureInput(2, HidNpadStyleSet_NpadStandard);
    padInitialize(&pads[0], HidNpadIdType_No1, HidNpadIdType_Handheld);
    padInitialize(&pads[1], HidNpadIdType_No2);
    hidSetNpadJoyHoldType(HidNpadJoyHoldType_Horizontal);
}

/* one pad to the player's bits (GAME_BTN_*) */
static unsigned player_bits(u64 k, HidAnalogStickState s)
{
    unsigned b = 0;
    if ((k & HidNpadButton_Up) || s.y > STICK_ON)
        b |= GAME_BTN_UP;
    if ((k & HidNpadButton_Down) || s.y < -STICK_ON)
        b |= GAME_BTN_DOWN;
    if ((k & HidNpadButton_Left) || s.x < -STICK_ON)
        b |= GAME_BTN_LEFT;
    if ((k & HidNpadButton_Right) || s.x > STICK_ON)
        b |= GAME_BTN_RIGHT;
    if (k & HidNpadButton_Y)
        b |= GAME_BTN_G;
    if (k & (HidNpadButton_X | HidNpadButton_B))
        b |= GAME_BTN_P;
    if (k & HidNpadButton_A)
        b |= GAME_BTN_K;
    if (k & HidNpadButton_L)
        b |= GAME_BTN_P | GAME_BTN_G;
    if (k & HidNpadButton_R)
        b |= GAME_BTN_P | GAME_BTN_K;
    if (k & HidNpadButton_ZL)
        b |= GAME_BTN_P | GAME_BTN_K | GAME_BTN_G;
    if (k & HidNpadButton_ZR)
        b |= GAME_BTN_K | GAME_BTN_G;
    if ((k & HidNpadButton_Plus) && !(k & HidNpadButton_Minus))
        b |= GAME_BTN_START;
    /* the up/down/left/right of the opposite directions both on: neither */
    if ((b & (GAME_BTN_UP | GAME_BTN_DOWN)) == (GAME_BTN_UP | GAME_BTN_DOWN))
        b &= ~(GAME_BTN_UP | GAME_BTN_DOWN);
    if ((b & (GAME_BTN_LEFT | GAME_BTN_RIGHT)) == (GAME_BTN_LEFT | GAME_BTN_RIGHT))
        b &= ~(GAME_BTN_LEFT | GAME_BTN_RIGHT);
    return b;
}

/* under the lock: the pads as they are now into in (NULL: only the quit check) */
static void read_pads(game_input *in)
{
    const u64 quit_keys = HidNpadButton_Plus | HidNpadButton_Minus | HidNpadButton_L | HidNpadButton_R;
    const u64 test_keys = HidNpadButton_Plus | HidNpadButton_Minus;
    const u64 service_keys = HidNpadButton_StickL | HidNpadButton_StickR;
    u64 now = armGetSystemTick();
    u64 second = armGetSystemTickFreq();

    if (in) {
        in->player[0] = in->player[1] = 0;
        in->sys = 0;
        in->coin[0] = in->coin[1] = 0;
    }
    for (int i = 0; i < 2; i++) {
        padUpdate(&pads[i]);
        u64 k = padGetButtons(&pads[i]);
        u64 down = k & ~prev_keys[i];
        prev_keys[i] = k;
        int menu = i == 0 && nx_menu_pad(k, down);
        if ((k & quit_keys) == quit_keys)
            quit = 1;
        if ((k & test_keys) == test_keys) {
            if (!test_since[i])
                test_since[i] = now;
        } else {
            test_since[i] = 0;
        }
        if ((k & HidNpadButton_Minus) && !(k & (HidNpadButton_Plus | HidNpadButton_L | HidNpadButton_R))) {
            if (!minus_since[i])
                minus_since[i] = now;
            if (!minus_done[i] && now - minus_since[i] >= 3 * second) {
                minus_done[i] = 1;
                nx_menu_set_fps(!nx_menu_fps());
            }
        } else {
            minus_since[i] = 0;
            minus_done[i] = 0;
        }
        if (!in || menu)
            continue;
        in->player[i] = player_bits(k, padGetStickPos(&pads[i], 0));
        if ((k & HidNpadButton_Minus) && !(k & HidNpadButton_Plus))
            in->coin[i] = 1;
        if (test_since[i] && now - test_since[i] >= second && (k & quit_keys) != quit_keys)
            in->sys |= GAME_SYS_TEST;
        if ((k & service_keys) == service_keys)
            in->sys |= GAME_SYS_SERVICE;
    }
}

void nx_input_poll(game_input *in)
{
    mutexLock(&lock);
    read_pads(in);
    mutexUnlock(&lock);
}

int nx_input_quit_asked(void)
{
    mutexLock(&lock);
    read_pads(NULL);
    int q = quit;
    mutexUnlock(&lock);
    return q;
}
