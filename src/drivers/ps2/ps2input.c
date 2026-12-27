#include <tamtypes.h>
#include <kernel.h>
#include <sifrpc.h>
#include <loadfile.h>
#include <stdio.h>

#include "libpad.h"
#include "libmtap.h"

#include "../../driver.h"
#include "../../fceu.h"
#include "../../sound.h"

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
static int pad_active_frames[4] = { 0 };

/* Per-player button tactile rumble timers */
static int btn_rumble_timer[4] = { 0 };

/* Shared NES APU game-SFX rumble state */
static int game_small_timer = 0;
static int game_small_cooldown = 0;
static int game_large_timer = 0;
static int game_large_power = 0;
static int game_large_cooldown = 0;
static int game_large_active_streak = 0;
static unsigned int noise_baseline = 0;
static unsigned int rumble_frame = 0;

/* Ring buffers tracking recent Noise & DMC signatures so steady music beats
   (which repeat the same period/length or sample address) are suppressed. */
#define RUMBLE_HIST_SIZE 6
typedef struct {
    unsigned int sig;
    unsigned int frame;
} RumbleHist;

static RumbleHist noise_hist[RUMBLE_HIST_SIZE];
static int noise_hist_idx = 0;
static RumbleHist dmc_hist[RUMBLE_HIST_SIZE];
static int dmc_hist_idx = 0;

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

static u8 scaleRumbleLarge(unsigned int raw)
{
    unsigned int scale;
    unsigned int min_kick;
    unsigned int out;

    if (raw == 0)
        return 0;

    switch (Settings.vibration_strength) {
        case 0: /* Low */
            scale = 150;
            min_kick = 64;
            break;
        case 2: /* High */
            scale = 256;
            min_kick = 100;
            break;
        case 1: /* Medium */
        default:
            scale = 215;
            min_kick = 80;
            break;
    }

    out = (raw * scale) >> 8;
    if (out < min_kick)
        out = min_kick;
    if (out > 255)
        out = 255;
    return (u8)out;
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

static void resetRumbleState(void)
{
    int i;
    game_small_timer = 0;
    game_small_cooldown = 0;
    game_large_timer = 0;
    game_large_power = 0;
    game_large_cooldown = 0;
    game_large_active_streak = 0;
    noise_baseline = 0;
    rumble_frame = 0;
    noise_hist_idx = 0;
    dmc_hist_idx = 0;
    for (i = 0; i < RUMBLE_HIST_SIZE; i++) {
        noise_hist[i].sig = 0;
        noise_hist[i].frame = 0;
        dmc_hist[i].sig = 0;
        dmc_hist[i].frame = 0;
    }
    for (i = 0; i < 4; i++) {
        btn_rumble_timer[i] = 0;
    }
}

static int checkAndRecordSig(RumbleHist *hist, int *idx, unsigned int sig, unsigned int now,
                             unsigned int min_gap, unsigned int max_gap)
{
    int i;
    int is_repeat = 0;

    if (sig == 0)
        return 0;

    for (i = 0; i < RUMBLE_HIST_SIZE; i++) {
        if (hist[i].sig == sig) {
            unsigned int delta = now - hist[i].frame;
            if (delta >= min_gap && delta <= max_gap) {
                is_repeat = 1;
                break;
            }
        }
    }

    hist[*idx].sig = sig;
    hist[*idx].frame = now;
    *idx = (*idx + 1) % RUMBLE_HIST_SIZE;
    return is_repeat;
}

void Stop_PS2Rumble()
{
    int i;
    resetRumbleState();
    for (i = 0; i < 4; i++) {
        if (actuators[i] != 0) {
            applyPadRumble(i, 0, 0);
        }
    }
}

void Pulse_PS2RumbleTest()
{
    int i;
    u8 large_val;

    if (Settings.vibration == 0 || actuators[0] == 0)
        return;

    large_val = scaleRumbleLarge(220);
    /* Force immediate send for the test pulse */
    last_small[0] = 0xFF;
    last_large[0] = 0xFF;
    applyPadRumble(0, 1, large_val);

    for (i = 0; i < 8; i++) {
        gsKit_vsync_wait();
    }

    applyPadRumble(0, 0, 0);
}

static void updateGameRumble(void)
{
    unsigned int noise_heavy = 0;
    unsigned int noise_light = 0;
    unsigned int noise_sig = 0;
    unsigned int noise_swept = 0;
    unsigned int dmc_hit = 0;
    unsigned int dmc_sig = 0;
    unsigned int threshold;
    int noise_repeat = 0;
    int dmc_repeat = 0;

    FCEUSND_ConsumeRumbleEvents(&noise_heavy, &noise_light, &noise_sig,
                                &noise_swept, &dmc_hit, &dmc_sig);

    /* If game SFX vibration is disabled, just keep state drained and reset. */
    if (Settings.vibration != 1 && Settings.vibration != 3) {
        game_small_timer = 0;
        game_small_cooldown = 0;
        game_large_timer = 0;
        game_large_power = 0;
        game_large_cooldown = 0;
        game_large_active_streak = 0;
        noise_baseline = 0;
        return;
    }

    rumble_frame++;

    if (game_small_cooldown > 0)
        game_small_cooldown--;
    if (game_large_cooldown > 0)
        game_large_cooldown--;

    /* Check repeating percussion / music sample patterns */
    if (noise_heavy > 0 || noise_light > 0) {
        noise_repeat = checkAndRecordSig(noise_hist, &noise_hist_idx, noise_sig,
                                         rumble_frame, 4, 45);
    }
    if (dmc_hit > 0) {
        dmc_repeat = checkAndRecordSig(dmc_hist, &dmc_hist_idx, dmc_sig,
                                       rumble_frame, 4, 55);
    }

    /* Adaptive noise baseline rejects steady loud tracks; no bypass! */
    threshold = noise_baseline + 48;
    if (noise_heavy > 0 || noise_light > 0) {
        unsigned int peak_noise = (noise_heavy > noise_light) ? noise_heavy : noise_light;
        noise_baseline = (noise_baseline * 7 + peak_noise) >> 3;
    } else {
        noise_baseline = (noise_baseline * 7) >> 3;
    }

    /* Heavy low-frequency noise: explosions, crashes, thunder.
       Swept noise bypasses repetition filter (classic explosion SFX),
       otherwise must not be a repeating drum beat and must spike over baseline. */
    if (game_large_cooldown == 0 && noise_heavy >= 150 &&
        (noise_swept || (!noise_repeat && noise_heavy >= threshold))) {
        int power = (int)noise_heavy;
        int dur = noise_swept ? 7 : 5;
        if (power >= game_large_power) {
            game_large_power = power;
            if (dur > game_large_timer)
                game_large_timer = dur;
        }
        if (game_small_cooldown == 0 && power >= 195 && game_small_timer < 2)
            game_small_timer = 2;
    }

    /* Crisp mid-frequency noise: loud gunfire, brick breaks, strong hits */
    if (game_small_cooldown == 0 && noise_light >= 175 &&
        !noise_repeat && noise_light >= threshold) {
        int dur = (noise_light >= 220) ? 3 : 2;
        if (dur > game_small_timer)
            game_small_timer = dur;
    }

    /* Non-repeating large DMC samples: punches, thunder, boss booms */
    if (game_large_cooldown == 0 && dmc_hit >= 150 && !dmc_repeat) {
        int power = (int)dmc_hit;
        int dur = (power >= 210) ? 6 : 4;
        if (power >= game_large_power) {
            game_large_power = power;
            if (dur > game_large_timer)
                game_large_timer = dur;
        }
    }

    /* Advance small motor timer with clean cooldown after stop */
    if (game_small_timer > 0) {
        game_small_timer--;
        if (game_small_timer == 0)
            game_small_cooldown = 7;
    }

    /* Advance large motor timer with sharp taper, cooldown, and hard cap */
    if (game_large_timer > 0) {
        game_large_active_streak++;
        game_large_timer--;
        if (game_large_active_streak >= 16) {
            /* Safety cap: force a clean pause so looping SFX cannot buzz forever */
            game_large_timer = 0;
            game_large_power = 0;
            game_large_cooldown = 16;
            game_large_active_streak = 0;
        } else if (game_large_timer == 0) {
            game_large_power = 0;
            game_large_cooldown = 12;
            game_large_active_streak = 0;
        } else {
            /* Crisp exponential taper */
            game_large_power = (game_large_power * 3) >> 2;
        }
    } else {
        game_large_active_streak = 0;
    }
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
    int btn_fired = 0;
    int pad_state;
    int retries = 0;

    getPadPortSlot(mport, &port, &slot);

    // Check to see if pads are disconnected or reconnecting
    pad_state = padGetState(port, slot);
    if (pad_state == PAD_STATE_DISCONN) {
        pad_was_disconn[mport] = 1;
        actuators[mport] = 0;
        btn_rumble_timer[mport] = 0;
        return 0;
    }

    while ((pad_state != PAD_STATE_STABLE) && (pad_state != PAD_STATE_FINDCTP1)) {
        if (pad_state == PAD_STATE_DISCONN) {
            pad_was_disconn[mport] = 1;
            actuators[mport] = 0;
            btn_rumble_timer[mport] = 0;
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

        if (paddata[mport] != 0) {
            pad_active_frames[mport] = 60 * 30; /* mark controller active for 30s */
        } else if (pad_active_frames[mport] > 0) {
            pad_active_frames[mport]--;
        }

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
            if (new_pad[mport] & Settings.PlayerInput[mport][5])
                btn_fired = 1;
        }
        if (paddata[mport] & Settings.PlayerInput[mport][6]) {
            P |= JOY_B;
            if (new_pad[mport] & Settings.PlayerInput[mport][6])
                btn_fired = 1;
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

        // Turbo A
        if (paddata[mport] & Settings.PlayerInput[mport][13]) {
            if (!rapid_a[mport]) {
                P |= JOY_A;
                btn_fired = 1;
            }
            rapid_a[mport] = (rapid_a[mport] + 1) % (Settings.autofire_pattern + 2);
        }
        if (!(paddata[mport] & Settings.PlayerInput[mport][13]) && rapid_a[mport]) {
            rapid_a[mport] = 0;
        }

        // Turbo B
        if (paddata[mport] & Settings.PlayerInput[mport][14]) {
            if (!rapid_b[mport]) {
                P |= JOY_B;
                btn_fired = 1;
            }
            rapid_b[mport] = (rapid_b[mport] + 1) % (Settings.autofire_pattern + 2);
        }
        if (!(paddata[mport] & Settings.PlayerInput[mport][14]) && rapid_b[mport]) {
            rapid_b[mport] = 0;
        }

        // Update DualShock 2 actuators according to Vibration mode
        if (actuators[mport] != 0) {
            u8 small_out = 0;
            u8 large_out = 0;

            if (Settings.vibration == 2 || Settings.vibration == 3) {
                if (btn_fired) {
                    btn_rumble_timer[mport] = 2; // crisp 2-frame tap
                }
                if (btn_rumble_timer[mport] > 0) {
                    small_out = 1;
                    btn_rumble_timer[mport]--;
                }
            } else {
                btn_rumble_timer[mport] = 0;
            }

            if ((Settings.vibration == 1 || Settings.vibration == 3) &&
                (mport == 0 || pad_active_frames[mport] > 0)) {
                if (game_small_timer > 0)
                    small_out = 1;
                if (game_large_timer > 0) {
                    u8 g_large = scaleRumbleLarge((unsigned int)game_large_power);
                    if (g_large > large_out)
                        large_out = g_large;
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

    updateGameRumble();

    NESButtons  = (Get_PS2Input(0) << 0); // First player
    NESButtons |= (Get_PS2Input(1) << 8); // Second player

    if (mtapGetConnectionCached == 1) {
        NESButtons |= (Get_PS2Input(2) << 16); // Third player
        NESButtons |= (Get_PS2Input(3) << 24); // 4th player
    }
    return 0;
}
