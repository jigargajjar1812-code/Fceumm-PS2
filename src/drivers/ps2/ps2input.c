#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <stdio.h>

#include "libpad.h"
#include "libmtap.h"

#include "../../driver.h"
#include "../../fceu.h"

#include "ps2fceu.h"

extern vars Settings;

static char padBuf[4][256] __attribute__((aligned(64)));
u32 old_pad[4];
static int mtapGetConnectionCached;
static int rapid_a[4] = { 0 };
static int rapid_b[4] = { 0 };

/* Keep actAlign (motor slot mapping) separate from actDirect (motor speeds). */
static char actAlign[4][6];
static char actDirect[4][6];
static int actuators[4] = { 0 };
static u8 last_small[4] = { 0 };
static u8 last_large[4] = { 0 };
static u8 act_keepalive[4] = { 0 };
static u8 pad_was_disconn[4] = { 0 };

/* Pure A/B press & long-press tactile rumble state (per player)
   Mode 0: Off
   Mode 1: Tap Only (light small-motor click on A/B press edge)
   Mode 2: Tap + Hold (light click on press + stronger bump after holding >= 15 frames / ~0.25s) */
#define LONG_PRESS_FRAMES 15

static int btn_tap_timer[4] = { 0 };
static int btn_tap_cooldown[4] = { 0 };
static int btn_hold_timer[4] = { 0 };
static int btn_hold_hold[4] = { 0 };
static int btn_hold_power[4] = { 0 };
static int btn_a_held_frames[4] = { 0 };
static int btn_b_held_frames[4] = { 0 };
static u8  btn_a_long_fired[4] = { 0 };
static u8  btn_b_long_fired[4] = { 0 };

u8 exitgame = 0;
u8 fdsswap = 0;

static int NESButtons;

static struct padButtonStatus buttons[4];

extern void Ingame_Menu();

static void getPadPortSlot(int mport, u16 *port, u16 *slot)
{
    if (mtapGetConnectionCached == 1) {
        *port = 0;
        *slot = (u16)mport;
    } else {
        *port = (u16)mport;
        *slot = 0;
    }
}

static int getTapFrames(void)
{
    switch (Settings.vibration_strength) {
        case 0: return 2; /* Low: crisp light tap (~33ms) */
        case 2: return 4; /* High: firm tap (~67ms) */
        case 1:
        default: return 3; /* Medium: clear light tap (~50ms) */
    }
}

static int getTapCooldownFrames(void)
{
    return (Settings.vibration_strength == 2) ? 5 : 4;
}

static u8 getLongPressLargePower(void)
{
    switch (Settings.vibration_strength) {
        case 0: return 110; /* Low: gentle boost */
        case 2: return 185; /* High: stronger clear boost */
        case 1:
        default: return 145; /* Medium: distinctly stronger than tap */
    }
}

static void applyPadRumble(int mport, u8 small_on, u8 large_val)
{
    u16 port, slot;
    int state;

    if (mport < 0 || mport >= 4 || actuators[mport] == 0)
        return;

    getPadPortSlot(mport, &port, &slot);
    state = padGetState(port, slot);
    if (state != PAD_STATE_STABLE && state != PAD_STATE_FINDCTP1)
        return;

    small_on = small_on ? 1 : 0;

    /* Only send SIF/SIO2 command when motor values change, or periodically
       while active as a keepalive on real DualShock 2 hardware. */
    if (small_on == last_small[mport] && large_val == last_large[mport]) {
        if (small_on == 0 && large_val == 0)
            return;
        if (act_keepalive[mport] < 10) {
            act_keepalive[mport]++;
            return;
        }
    }

    actDirect[mport][0] = small_on;
    actDirect[mport][1] = large_val;
    actDirect[mport][2] = 0;
    actDirect[mport][3] = 0;
    actDirect[mport][4] = 0;
    actDirect[mport][5] = 0;
    padSetActDirect(port, slot, actDirect[mport]);

    last_small[mport] = small_on;
    last_large[mport] = large_val;
    act_keepalive[mport] = 0;
}

static void resetPadRumble(int mport)
{
    if (mport < 0 || mport >= 4)
        return;

    btn_tap_timer[mport] = 0;
    btn_tap_cooldown[mport] = 0;
    btn_hold_timer[mport] = 0;
    btn_hold_hold[mport] = 0;
    btn_hold_power[mport] = 0;
    btn_a_held_frames[mport] = 0;
    btn_b_held_frames[mport] = 0;
    btn_a_long_fired[mport] = 0;
    btn_b_long_fired[mport] = 0;
}

void Stop_PS2Rumble()
{
    int i;
    for (i = 0; i < 4; i++) {
        resetPadRumble(i);
        if (actuators[i] != 0) {
            applyPadRumble(i, 0, 0);
        }
    }
}

void Pulse_PS2RumbleTest()
{
    int i;
    int tap_frames;
    u8 large_val;

    if (Settings.vibration == 0 || actuators[0] == 0)
        return;

    /* Force immediate send for the test pulse */
    last_small[0] = 0xFF;
    last_large[0] = 0xFF;

    tap_frames = getTapFrames();

    if (Settings.vibration == 1) {
        /* Tap Only: crisp small-motor-only click */
        applyPadRumble(0, 1, 0);
        for (i = 0; i < tap_frames; i++) {
            gsKit_vsync_wait();
        }
    } else {
        /* Tap + Hold: light tap -> brief pause -> stronger long-press bump */
        large_val = getLongPressLargePower();
        applyPadRumble(0, 1, 0);
        for (i = 0; i < tap_frames; i++) {
            gsKit_vsync_wait();
        }
        applyPadRumble(0, 0, 0);
        for (i = 0; i < 6; i++) {
            gsKit_vsync_wait();
        }
        applyPadRumble(0, 1, large_val);
        for (i = 0; i < 5; i++) {
            gsKit_vsync_wait();
        }
        applyPadRumble(0, 0, large_val);
        for (i = 0; i < 5; i++) {
            gsKit_vsync_wait();
        }
    }

    applyPadRumble(0, 0, 0);
}

static void waitPadReady(int port, int slot)
{
    int state;
    int lastState;
    int retries = 0;
    char stateString[16];

    state = padGetState(port, slot);
    lastState = -1;
    while ((state != PAD_STATE_DISCONN) && (state != PAD_STATE_STABLE) && (state != PAD_STATE_FINDCTP1)) {
        if (state != lastState) {
            padStateInt2String(state, stateString);
            printf("Please wait, pad(%d, %d) is in state %s\n", port, slot, stateString);
        }
        lastState = state;
        state = padGetState(port, slot);
        if (port == 1 || ++retries > 500000)
            break;
    }
    // Were the pad ever 'out of sync'?
    if (lastState != -1) {
        printf("Pad OK!\n");
    }
}

static int initializePad(int port, int slot)
{
    int ret;
    int modes;
    int i;
    int idx;

    idx = (mtapGetConnectionCached == 1) ? slot : port;
    actuators[idx] = 0;
    last_small[idx] = 0;
    last_large[idx] = 0;
    act_keepalive[idx] = 0;
    resetPadRumble(idx);

    waitPadReady(port, slot);

    // How many different modes can this device operate in?
    // i.e. get # entrys in the modetable
    modes = padInfoMode(port, slot, PAD_MODETABLE, -1);
    printf("The device has %d modes\n", modes);

    if (modes > 0) {
        printf("( ");
        for (i = 0; i < modes; i++) {
            printf("%d ", padInfoMode(port, slot, PAD_MODETABLE, i));
        }
        printf(")");
    }

    printf("It is currently using mode %d\n", padInfoMode(port, slot, PAD_MODECURID, 0));

    // If modes == 0, this is not a Dual shock controller
    // (it has no actuator engines)
    if (modes == 0) {
        printf("This is a digital controller?\n");
        return 1;
    }

    // Verify that the controller has a DUAL SHOCK mode
    i = 0;
    do {
        if (padInfoMode(port, slot, PAD_MODETABLE, i) == PAD_TYPE_DUALSHOCK)
            break;
        i++;
    } while (i < modes);

    if (i >= modes) {
        printf("This is no Dual Shock controller\n");
        return 1;
    }

    // If ExId != 0x0 => This controller has actuator engines
    // This check should always pass if the Dual Shock test above passed
    ret = padInfoMode(port, slot, PAD_MODECUREXID, 0);
    if (ret == 0) {
        printf("This is no Dual Shock controller??\n");
        return 1;
    }

    waitPadReady(port, slot);
    padSetMainMode(port, slot, PAD_MMODE_DUALSHOCK, PAD_MMODE_UNLOCK);

    waitPadReady(port, slot);
    actuators[idx] = padInfoAct(port, slot, -1, 0);
    printf("# of actuators: %d\n", actuators[idx]);
    if (actuators[idx] != 0) {
        actAlign[idx][0] = 0; // small motor (0 or 1)
        actAlign[idx][1] = 1; // large motor (0 - 255)
        for (i = 2; i < 6; i++)
            actAlign[idx][i] = 0xff;
        for (i = 0; i < 6; i++)
            actDirect[idx][i] = 0;
        waitPadReady(port, slot);
        padSetActAlign(port, slot, actAlign[idx]);
    }

    return 1;
}

// FCEUltra related functions
void setupPS2Pad()
{
    int port = 0;
    int slot = 0;
    int ret;

    mtapGetConnectionCached = mtapGetConnection(0);
    if (mtapGetConnectionCached != 1) {
        for (port = 0; port < 2; port++) {
            if ((ret = padPortOpen(port, slot, padBuf[port])) == 0) {
                printf("padOpenPort failed: %d\n", ret);
            } else
                printf("padOpenPort success: %d\n", port);

            if (!initializePad(port, slot)) {
                printf("pad initalization failed!\n");
            } else
                printf("pad initialization success!\n");
        }
    } else {
        printf("Multitap 1 connected\n");
        for (slot = 0; slot < 4; slot++) {
            if ((ret = padPortOpen(port, slot, padBuf[slot])) == 0) {
                printf("padOpenPort failed: %d\n", ret);
            } else
                printf("padOpenPort success: %d\n", slot);

            if (!initializePad(port, slot)) {
                printf("pad initalization failed!\n");
            } else
                printf("pad initialization success!\n");
        }
    }
}

static unsigned char Get_PS2Input(int mport)
{
    int ret[4];
    u32 paddata[4];
    u32 new_pad[4];
    unsigned char P = 0;
    u16 port = 0;
    u16 slot = 0;
    int a_pressed = 0;
    int b_pressed = 0;
    int a_held = 0;
    int b_held = 0;
    int pad_state;
    int retries = 0;

    getPadPortSlot(mport, &port, &slot);

    // Check to see if pads are disconnected or reconnecting
    pad_state = padGetState(port, slot);
    if (pad_state == PAD_STATE_DISCONN) {
        pad_was_disconn[mport] = 1;
        actuators[mport] = 0;
        resetPadRumble(mport);
        return 0;
    }

    while ((pad_state != PAD_STATE_STABLE) && (pad_state != PAD_STATE_FINDCTP1)) {
        if (pad_state == PAD_STATE_DISCONN) {
            pad_was_disconn[mport] = 1;
            actuators[mport] = 0;
            resetPadRumble(mport);
            return 0;
        }
        pad_state = padGetState(port, slot);
        if (port == 1 || ++retries > 2000)
            return 0;
    }

    if (pad_was_disconn[mport]) {
        pad_was_disconn[mport] = 0;
        initializePad(port, slot);
    }

    ret[mport] = padRead(port, slot, &buttons[mport]); // port, slot, buttons
    if (ret[mport] != 0) {
        paddata[mport] = 0xffff ^ buttons[mport].btns;
        new_pad[mport] = paddata[mport] & ~old_pad[mport]; // For each press
        old_pad[mport] = paddata[mport];

        // JOY_Button is NES
        // P |= JOY_Button
        if (new_pad[mport] == Settings.PlayerInput[mport][0]) {
            Stop_PS2Rumble();
            Ingame_Menu();
            Stop_PS2Rumble();
        }
        if (new_pad[mport] == Settings.PlayerInput[mport][1]) {
            FCEUI_SaveState(NULL);
        }
        if (new_pad[mport] == Settings.PlayerInput[mport][2]) {
            FCEUI_LoadState(NULL);
        }
        if (new_pad[mport] == Settings.PlayerInput[mport][3]) { // FDS_Disk_Swap
            if (GameInfo->type == GIT_FDS) {
                fdsswap ^= 1;
                if (fdsswap) {
                    FCEUI_FDSEject();
                } else {
                    FCEUI_FDSInsert(0);
                }
            } else if (GameInfo->type == GIT_VSUNI) {
                FCEUI_VSUniCoin();
            }
        }
        if (new_pad[mport] == Settings.PlayerInput[mport][4]) { // FDS_Side_Swap
            if (GameInfo->type == GIT_FDS) {
                FCEUI_FDSSelect();
            }
        }
        if (paddata[mport] & Settings.PlayerInput[mport][5]) {
            P |= JOY_A;
            a_held = 1;
            if (new_pad[mport] & Settings.PlayerInput[mport][5])
                a_pressed = 1;
        }
        if (paddata[mport] & Settings.PlayerInput[mport][6]) {
            P |= JOY_B;
            b_held = 1;
            if (new_pad[mport] & Settings.PlayerInput[mport][6])
                b_pressed = 1;
        }
        if (paddata[mport] & Settings.PlayerInput[mport][7]) {
            P |= JOY_SELECT;
        }
        if (paddata[mport] & Settings.PlayerInput[mport][8]) {
            P |= JOY_START;
        }

        // Analog
        if ((buttons[mport].mode >> 4) == 0x07) {
            if (buttons[mport].ljoy_h < 64)
                P |= JOY_LEFT;
            else if (buttons[mport].ljoy_h > 192)
                P |= JOY_RIGHT;
            if (buttons[mport].ljoy_v < 64)
                P |= JOY_UP;
            else if (buttons[mport].ljoy_v > 192)
                P |= JOY_DOWN;
        }

        // Digital
        if (paddata[mport] & Settings.PlayerInput[mport][9]) {
            P |= JOY_UP;
        }
        if (paddata[mport] & Settings.PlayerInput[mport][10]) {
            P |= JOY_DOWN;
        }
        if (paddata[mport] & Settings.PlayerInput[mport][11]) {
            P |= JOY_LEFT;
        }
        if (paddata[mport] & Settings.PlayerInput[mport][12]) {
            P |= JOY_RIGHT;
        }

        // Turbo A (treated as A press/long-press for vibration; never buzzes per rapid cycle)
        if (paddata[mport] & Settings.PlayerInput[mport][13]) {
            if (!rapid_a[mport]) {
                P |= JOY_A;
            }
            a_held = 1;
            if (new_pad[mport] & Settings.PlayerInput[mport][13]) {
                a_pressed = 1;
            }
            rapid_a[mport] = (rapid_a[mport] + 1) % (Settings.autofire_pattern + 2);
        }
        if (!(paddata[mport] & Settings.PlayerInput[mport][13]) && rapid_a[mport]) {
            rapid_a[mport] = 0;
        }

        // Turbo B (treated as B press/long-press for vibration; never buzzes per rapid cycle)
        if (paddata[mport] & Settings.PlayerInput[mport][14]) {
            if (!rapid_b[mport]) {
                P |= JOY_B;
            }
            b_held = 1;
            if (new_pad[mport] & Settings.PlayerInput[mport][14]) {
                b_pressed = 1;
            }
            rapid_b[mport] = (rapid_b[mport] + 1) % (Settings.autofire_pattern + 2);
        }
        if (!(paddata[mport] & Settings.PlayerInput[mport][14]) && rapid_b[mport]) {
            rapid_b[mport] = 0;
        }

        // Pure A/B press + long-press DualShock 2 vibration
        if (actuators[mport] != 0) {
            u8 small_out = 0;
            u8 large_out = 0;

            if (Settings.vibration == 0) {
                resetPadRumble(mport);
            } else {
                int long_triggered = 0;

                /* Initial press -> light crisp small-motor-only click */
                if ((a_pressed || b_pressed) &&
                    btn_tap_timer[mport] == 0 &&
                    btn_tap_cooldown[mport] == 0) {
                    btn_tap_timer[mport] = getTapFrames();
                } else if (btn_tap_cooldown[mport] > 0) {
                    btn_tap_cooldown[mport]--;
                }

                /* Track independent A / B hold durations for long press */
                if (a_held) {
                    if (btn_a_held_frames[mport] < 1000)
                        btn_a_held_frames[mport]++;
                    if (Settings.vibration >= 2 &&
                        !btn_a_long_fired[mport] &&
                        btn_a_held_frames[mport] >= LONG_PRESS_FRAMES) {
                        btn_a_long_fired[mport] = 1;
                        long_triggered = 1;
                    }
                } else {
                    btn_a_held_frames[mport] = 0;
                    btn_a_long_fired[mport] = 0;
                }

                if (b_held) {
                    if (btn_b_held_frames[mport] < 1000)
                        btn_b_held_frames[mport]++;
                    if (Settings.vibration >= 2 &&
                        !btn_b_long_fired[mport] &&
                        btn_b_held_frames[mport] >= LONG_PRESS_FRAMES) {
                        btn_b_long_fired[mport] = 1;
                        long_triggered = 1;
                    }
                } else {
                    btn_b_held_frames[mport] = 0;
                    btn_b_long_fired[mport] = 0;
                }

                /* Long press -> slightly stronger small + large motor bump with smooth taper */
                if (long_triggered) {
                    btn_hold_power[mport] = (int)getLongPressLargePower();
                    btn_hold_timer[mport] = 10; /* ~167ms clear boost */
                    btn_hold_hold[mport] = 5;   /* hold peak 5 frames, then taper */
                    if (btn_tap_timer[mport] < 5)
                        btn_tap_timer[mport] = 5;
                }

                if (btn_tap_timer[mport] > 0) {
                    small_out = 1;
                    btn_tap_timer[mport]--;
                    if (btn_tap_timer[mport] == 0) {
                        btn_tap_cooldown[mport] = getTapCooldownFrames();
                    }
                }

                if (btn_hold_timer[mport] > 0) {
                    large_out = (u8)btn_hold_power[mport];
                    btn_hold_timer[mport]--;
                    if (btn_hold_timer[mport] == 0) {
                        btn_hold_hold[mport] = 0;
                        btn_hold_power[mport] = 0;
                    } else if (btn_hold_hold[mport] > 0) {
                        btn_hold_hold[mport]--;
                    } else {
                        btn_hold_power[mport] = (btn_hold_power[mport] * 3) >> 2;
                    }
                }
            }

            applyPadRumble(mport, small_out, large_out);
        }
    }
    return P;
}

void Set_NESInput()
{
    int attrib = 0;
    mtapGetConnectionCached = mtapGetConnection(0);
    if (mtapGetConnectionCached != 1) {
        FCEUI_DisableFourScore(1);
    } else {
        FCEUI_DisableFourScore(0);
    }
    FCEUI_SetInput(0, SI_GAMEPAD, &NESButtons, attrib);
    FCEUI_SetInput(1, SI_GAMEPAD, &NESButtons, attrib);
    Stop_PS2Rumble();
}

int Get_NESInput()
{
    if (exitgame) {
        Stop_PS2Rumble();
        exitgame = 0;
        return 1;
    }

    NESButtons  = (Get_PS2Input(0) << 0); // First player
    NESButtons |= (Get_PS2Input(1) << 8); // Second player

    if (mtapGetConnectionCached == 1) {
        NESButtons |= (Get_PS2Input(2) << 16); // Third player
        NESButtons |= (Get_PS2Input(3) << 24); // 4th player
    }
    return 0;
}
