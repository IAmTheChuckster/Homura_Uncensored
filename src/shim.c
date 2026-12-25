/*
 * homura_shim - proxy dsound.dll for HOMURA (Taito Type X, v2.04JPN) on a normal PC.
 *
 * - Replaces the JVS I/O board on COM2 with an emulated one driven by
 *   XInput pads, generic USB (WinMM joystick) pads and the keyboard.
 * - Redirects the hard-coded d:\HMR_RANK.dat, d:\HMR_SYS.dat and d:\income.log files
 *   into <game dir>\save\.
 * - Optional windowed mode (hooks IDirect3D8::CreateDevice / Reset).
 *
 * game.exe imports DSOUND.dll (ordinal 1, DirectSoundCreate) and d3d8.dll, but not dinput8,
 * so this proxy is named dsound.dll and forwards DirectSoundCreate to the system one.
 * It works by patching game.exe's import table at load time; game.exe itself is not modified.
 * Settings: homura_shim.ini next to game.exe (written with defaults on first run).
 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <mmsystem.h>
#include <d3d8.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <math.h>

/* ================================================================== */
/* config / log                                                        */
/* ================================================================== */
static char g_dir[MAX_PATH];      /* game dir, with trailing '\' */
static char g_ini[MAX_PATH];
static char g_savedir[MAX_PATH];  /* with trailing '\' */
static FILE *g_log;
static int  g_logjvs;
static int  g_scan, g_scan_str = 50, g_scan_vert;
static double g_scan_gap = 2.0, g_scan_thick = 1.0;     /* in game pixels, may be fractional (fullscreen draws them smoothly) */   /* [Video] scanline overlay */
static int  g_testen;             /* [Game] TestMenuLanguage=1 (English): load the test menu sheets from data\testmode_en when they exist */
static int  g_forcetest;          /* debug: hold the test switch down */
static int  g_windowed;
static int  g_rot;               /* degrees counter-clockwise: 90 with [Video] TateMode=0, else 0 */
static int  g_exclusive;          /* [Video] Exclusive: with Windowed=0, the game's own exclusive fullscreen instead of a borderless window */
static int  g_winscale;
static int  g_smooth;                     /* [Video] Smoothing: 1 = blend neighbouring pixels when scaling, 0 = sharp pixels */
static UINT g_adapter;            /* D3D8 adapter (monitor) to use, 0 = primary */
static int  g_fps = 60;           /* frame limiter, 0 = off */
static CRITICAL_SECTION g_logcs;

static void logf_(const char *fmt, ...)
{
    if (!g_log) return;
    EnterCriticalSection(&g_logcs);
    va_list ap; va_start(ap, fmt);
    vfprintf(g_log, fmt, ap); va_end(ap);
    fflush(g_log);
    LeaveCriticalSection(&g_logcs);
}

static double ini_float(const char *sec, const char *key, double def)
{
    char buf[64];
    GetPrivateProfileStringA(sec, key, "", buf, sizeof buf, g_ini);
    if (!buf[0]) return def;
    char *end = NULL;
    const double v = strtod(buf, &end);                          // "." is the decimal point in the ini whatever the locale; "," is not accepted
    return end == buf ? def : v;
}

static int ini_int(const char *sec, const char *key, int def)
{
    return (int)GetPrivateProfileIntA(sec, key, def, g_ini);
}

static const char DEFAULT_INI[] =
"; homura_shim settings. Delete this file to restore defaults.\r\n"
"\r\n"
"[Video]\r\n"
"; 1 = window, 0 = fullscreen: a borderless window over the monitor with the picture at its own 4:3 shape\r\n"
"; (black bars at the sides, whatever the monitor's shape)\r\n"
"Windowed=1\r\n"
"\r\n"
"; with Windowed=0: 1 = the game's own exclusive fullscreen (the display is switched to 640x480 and the\r\n"
"; monitor or graphics driver scales it; on a typical setup it keeps its 4:3 shape, but that depends on the\r\n"
"; scaling setting), 0 = the borderless window above\r\n"
"Exclusive=0\r\n"
"\r\n"
"; TateMode: 0 = the picture turned upright, for a normal landscape screen.\r\n"
"; 1 = tate: the picture as the game draws it (on its side), for a monitor turned on its side.\r\n"
"; The window follows the picture. Not used with exclusive fullscreen\r\n"
"TateMode=1\r\n"
"\r\n"
"; 0 = sharp pixels (the default), 1 = smooth the picture as it is scaled up. Not used with exclusive fullscreen\r\n"
"Smoothing=0\r\n"
"\r\n"
"; window size multiplier for windowed mode\r\n"
"WindowScale=1\r\n"
"\r\n"
"; which monitor to use, fullscreen or windowed: 1 = primary, 2 = the next one, ...\r\n"
"; (numbered in Direct3D adapter order; the monitors found are listed in homura_shim.log)\r\n"
"Monitor=1\r\n"
"\r\n"
"; frame limiter, windowed and fullscreen (windowed has no vsync), 0 = off\r\n"
"FrameRate=60\r\n"
"\r\n"
"; Scanlines: 0 = off, 1 = on (dark lines drawn over the picture just before it is shown)\r\n"
"Scanlines=0\r\n"
"\r\n"
"; how dark the lines are, 0-100\r\n"
"ScanlineStrength=50\r\n"
"\r\n"
"; one line every this many pixels of the game's own 640x480 frame; decimals are fine (2.5, 3.25).\r\n"
"; Fullscreen scales it up to the screen (3 = about 9 screen pixels on a 1440p monitor) and draws it\r\n"
"; smoothly; in a window it is rounded to whole pixels. 1 or more\r\n"
"ScanlineSpacing=2\r\n"
"\r\n"
"; how many of those pixels are dark in each line, decimals are fine (1.5, 0.5): more than 0 and less than\r\n"
"; the spacing, so with a spacing of 2 it tops out around 1.9. 0 = no dark lines at all\r\n"
"ScanlineThickness=1\r\n"
"\r\n"
"; 0 = lines run along the rows of what is drawn on, 1 = along its columns\r\n"
"ScanlineDirection=0\r\n"
"\r\n"
"[Pad]\r\n"
"; XInput (Xbox-style) pads, player 1 = first pad, player 2 = second.\r\n"
"; Values: A B X Y LB RB LT RT BACK START LS RS (empty = unused)\r\n"
"Shot=Y\r\n"
"Sword=X\r\n"
"Bomb=A\r\n"
"\r\n"
"Start=START\r\n"
"Coin=LT\r\n"
"\r\n"
"Service=RS\r\n"
"Test=LS\r\n"
"\r\n"
"; left stick dead zone, 0-32767 (d-pad always works)\r\n"
"DeadZone=12000\r\n"
"\r\n"
"; 1 = swap player 1 and 2 (pads and keyboard). The first connected pad is player 1.\r\n"
"SwapPlayers=0\r\n"
"\r\n"
"[Joystick]\r\n"
"; generic USB pads (WinMM). Button numbers start at 1, 0 = unused.\r\n"
"; Set Enabled=0 if an Xbox pad gets double input.\r\n"
"Enabled=1\r\n"
"\r\n"
"Shot=1\r\n"
"Sword=2\r\n"
"Bomb=6\r\n"
"Start=10\r\n"
"Coin=9\r\n"
"Service=0\r\n"
"Test=0\r\n"
"\r\n"
"[Keyboard]\r\n"
"; player 1, virtual-key codes in hex. Default: arrows, Z = Shot, X = Sword, A = Bomb (Shot+Sword), 1 = start,\r\n"
"; 5 = coin, F1 = service, F2 = test menu\r\n"
"Up=26\r\n"
"Down=28\r\n"
"Left=25\r\n"
"Right=27\r\n"
"\r\n"
"Shot=5A\r\n"
"Sword=58\r\n"
"Bomb=41\r\n"
"\r\n"
"; Quit = exit the game at once (default Esc)\r\n"
"Quit=1B\r\n"
"\r\n"
"Start=31\r\n"
"Coin=35\r\n"
"\r\n"
"Service=70\r\n"
"Test=71\r\n"
"\r\n"
"[Game]\r\n"
"; Test menu language: 0 = Japanese, 1 = English (uses the sheets in data\\testmode_en, added by the web patcher).\r\n"
"TestMenuLanguage=1\r\n"
"\r\n"
"[Debug]\r\n"
"; 1 = write homura_shim.log (monitors, pads, failed file opens, errors). Off by default.\r\n"
"Log=0\r\n"
"\r\n"
"; 1 = also log every JVS packet (needs Log=1)\r\n"
"LogJVS=0\r\n"
"\r\n"
"; 1 = hold the test switch down (opens the test menu at start)\r\n"
"ForceTest=0\r\n";


/* ================================================================== */
/* input                                                               */
/* ================================================================== */
enum { IN_UP, IN_DOWN, IN_LEFT, IN_RIGHT, IN_SHOT, IN_SWORD, IN_BOMB,
       IN_START, IN_COIN, IN_SERVICE, IN_TEST, IN_COUNT };
static const char *IN_NAMES[IN_COUNT] = { "Up","Down","Left","Right","Shot","Sword",
    "Bomb","Start","Coin","Service","Test" };

typedef struct { WORD wButtons; BYTE bLT, bRT; SHORT sLX, sLY, sRX, sRY; } XPAD;
typedef struct { DWORD dwPacket; XPAD pad; } XSTATE;
typedef DWORD (WINAPI *XInputGetState_t)(DWORD, XSTATE *);
static XInputGetState_t pXInputGetState;

#define XB_UP    0x0001
#define XB_DOWN  0x0002
#define XB_LEFT  0x0004
#define XB_RIGHT 0x0008
#define XB_START 0x0010
#define XB_BACK  0x0020
#define XB_LS    0x0040
#define XB_RS    0x0080
#define XB_LB    0x0100
#define XB_RB    0x0200
#define XB_A     0x1000
#define XB_B     0x2000
#define XB_X     0x4000
#define XB_Y     0x8000
#define XB_LT    0x10000   /* pseudo bits for triggers */
#define XB_RT    0x20000

static DWORD g_xmap[IN_COUNT];     /* XInput mask per input */
static int   g_jmap[IN_COUNT];     /* WinMM button number (1-based) */
static int   g_kmap[IN_COUNT];     /* virtual key, player 1 only */
static int   g_dead;
static int   g_quitkey;             /* virtual key that exits the game, 0 = none */
static int   g_joyon;
static UINT  g_joyid[2] = { (UINT)-1, (UINT)-1 };
static DWORD g_joyscan;
static int   g_xslot[2] = { 0, 1 }; /* XInput slot used by player 1 / 2: connected pads in order */
static int   g_swap;                /* 1 = swap player 1 and 2 */
static DWORD g_gamepid;

static DWORD xname(const char *s)
{
    static const struct { const char *n; DWORD m; } t[] = {
        {"A",XB_A},{"B",XB_B},{"X",XB_X},{"Y",XB_Y},{"LB",XB_LB},{"RB",XB_RB},
        {"LT",XB_LT},{"RT",XB_RT},{"BACK",XB_BACK},{"START",XB_START},{"LS",XB_LS},{"RS",XB_RS} };
    for (unsigned i = 0; i < sizeof t / sizeof t[0]; i++)
        if (!lstrcmpiA(s, t[i].n)) return t[i].m;
    return 0;
}

static void load_input_config(void)
{
    char buf[32];
    for (int i = IN_SHOT; i < IN_COUNT; i++) {
        GetPrivateProfileStringA("Pad", IN_NAMES[i], "", buf, sizeof buf, g_ini);
        g_xmap[i] = xname(buf);
        g_jmap[i] = ini_int("Joystick", IN_NAMES[i], 0);
    }
    for (int i = 0; i < IN_COUNT; i++) {
        GetPrivateProfileStringA("Keyboard", IN_NAMES[i], "0", buf, sizeof buf, g_ini);
        g_kmap[i] = (int)strtol(buf, NULL, 16);
    }
    g_dead  = ini_int("Pad", "DeadZone", 12000);
    g_joyon = ini_int("Joystick", "Enabled", 1);
    GetPrivateProfileStringA("Keyboard", "Quit", "1B", buf, sizeof buf, g_ini);
    g_quitkey = (int)strtol(buf, NULL, 16);

    HMODULE x = LoadLibraryA("xinput1_4.dll");
    if (!x) x = LoadLibraryA("xinput1_3.dll");
    if (!x) x = LoadLibraryA("xinput9_1_0.dll");
    if (x) pXInputGetState = (XInputGetState_t)GetProcAddress(x, "XInputGetState");
    logf_("xinput: %s\n", pXInputGetState ? "available" : "not available");
}

static void scan_joysticks(void)
{
    UINT n = joyGetNumDevs(), found = 0;
    g_joyid[0] = g_joyid[1] = (UINT)-1;
    if (pXInputGetState) {      /* first connected XInput pad = player 1, whatever slot it is in */
        int found2 = 0;
        g_xslot[0] = g_xslot[1] = -1;
        for (DWORD i = 0; i < 4 && found2 < 2; i++) {
            XSTATE st;
            if (pXInputGetState(i, &st) == 0) g_xslot[found2++] = (int)i;
        }
        logf_("input: XInput slots P1=%d P2=%d\n", g_xslot[0], g_xslot[1]);
    }
    for (UINT id = 0; id < n && found < 2; id++) {
        JOYINFOEX ji; memset(&ji, 0, sizeof ji);
        ji.dwSize = sizeof ji; ji.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(id, &ji) == JOYERR_NOERROR) g_joyid[found++] = id;
    }
    logf_("input: WinMM joysticks P1=%d P2=%d\n", (int)g_joyid[0], (int)g_joyid[1]);
}

static int game_has_focus(void)
{
    DWORD pid = 0;
    HWND fg = GetForegroundWindow();
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == g_gamepid;
}

/* player 0/1 -> bitmask of (1 << IN_*) */
static unsigned read_player(int p)
{
    unsigned m = 0;

    if (pXInputGetState) {
        XSTATE st;
        if (g_xslot[p] >= 0 && pXInputGetState((DWORD)g_xslot[p], &st) == 0) {
            DWORD b = st.pad.wButtons;
            if (st.pad.bLT > 100) b |= XB_LT;
            if (st.pad.bRT > 100) b |= XB_RT;
            if ((b & XB_UP)    || st.pad.sLY >  g_dead) m |= 1u << IN_UP;
            if ((b & XB_DOWN)  || st.pad.sLY < -g_dead) m |= 1u << IN_DOWN;
            if ((b & XB_LEFT)  || st.pad.sLX < -g_dead) m |= 1u << IN_LEFT;
            if ((b & XB_RIGHT) || st.pad.sLX >  g_dead) m |= 1u << IN_RIGHT;
            for (int i = IN_SHOT; i < IN_COUNT; i++)
                if (g_xmap[i] && (b & g_xmap[i])) m |= 1u << i;
        }
    }

    if (g_joyon && g_joyid[p] != (UINT)-1) {
        JOYINFOEX ji; memset(&ji, 0, sizeof ji);
        ji.dwSize = sizeof ji; ji.dwFlags = JOY_RETURNALL;
        if (joyGetPosEx(g_joyid[p], &ji) == JOYERR_NOERROR) {
            /* axes are 0..65535, centre 32767 */
            if (ji.dwYpos < 16384) m |= 1u << IN_UP;
            if (ji.dwYpos > 49151) m |= 1u << IN_DOWN;
            if (ji.dwXpos < 16384) m |= 1u << IN_LEFT;
            if (ji.dwXpos > 49151) m |= 1u << IN_RIGHT;
            if (ji.dwPOV != JOY_POVCENTERED && ji.dwPOV <= 36000) {
                DWORD a = ji.dwPOV;
                if (a >= 31500 || a <= 4500)  m |= 1u << IN_UP;
                if (a >= 4500  && a <= 13500) m |= 1u << IN_RIGHT;
                if (a >= 13500 && a <= 22500) m |= 1u << IN_DOWN;
                if (a >= 22500 && a <= 31500) m |= 1u << IN_LEFT;
            }
            for (int i = IN_SHOT; i < IN_COUNT; i++)
                if (g_jmap[i] > 0 && g_jmap[i] <= 32 && (ji.dwButtons & (1u << (g_jmap[i] - 1))))
                    m |= 1u << i;
        }
    }

    if (p == 0 && game_has_focus()) {
        if (g_quitkey && (GetAsyncKeyState(g_quitkey) & 0x8000)) TerminateProcess(GetCurrentProcess(), 0);
        for (int i = 0; i < IN_COUNT; i++)
            if (g_kmap[i] && (GetAsyncKeyState(g_kmap[i]) & 0x8000)) m |= 1u << i;
    }
    if (m & (1u << IN_BOMB)) m |= (1u << IN_SHOT) | (1u << IN_SWORD);
    m &= ~(1u << IN_BOMB);
    return m;
}

/* ================================================================== */
/* JVS I/O board emulation                                             */
/* ================================================================== */
#define FAKE_COM ((HANDLE)(ULONG_PTR)0x4A565331)   /* "JVS1" */

static CRITICAL_SECTION g_jvscs;
static BYTE  g_addr;              /* 0 = not addressed */
static BYTE  g_rx[1024];          /* bytes waiting for the game to read */
static int   g_rxlen, g_rxpos;
static BYTE  g_last[512];         /* last reply, for 2F retransmit */
static int   g_lastlen;
static int   g_coins[2];
static int   g_coinprev[2];

static const char JVS_ID[] = "SEGA ENTERPRISES,LTD.;I/O BD JVS;837-13551;Ver1.00";

static void dump(const char *tag, const BYTE *b, int n)
{
    if (!g_logjvs) return;
    char line[1600]; int o = 0;
    for (int i = 0; i < n && o < (int)sizeof line - 4; i++) o += sprintf(line + o, "%02X ", b[i]);
    line[o] = 0;
    logf_("%s %s\n", tag, line);
}

/* append one raw byte to the reply, escaping E0/D0 */
static void put_esc(BYTE *out, int *n, BYTE v)
{
    if (v == 0xE0 || v == 0xD0) { out[(*n)++] = 0xD0; out[(*n)++] = (BYTE)(v - 1); }
    else out[(*n)++] = v;
}

static void send_reply(const BYTE *payload, int plen)   /* payload = status + reports */
{
    BYTE out[600]; int n = 0;
    BYTE sum = 0;
    out[n++] = 0xE0;
    put_esc(out, &n, 0x00);                 sum += 0x00;
    put_esc(out, &n, (BYTE)(plen + 1));     sum += (BYTE)(plen + 1);
    for (int i = 0; i < plen; i++) { put_esc(out, &n, payload[i]); sum += payload[i]; }
    put_esc(out, &n, sum);

    memcpy(g_last, out, n); g_lastlen = n;
    if (g_rxlen + n <= (int)sizeof g_rx) { memcpy(g_rx + g_rxlen, out, n); g_rxlen += n; }
    dump("<<", out, n);
}

static void poll_coins(unsigned p0, unsigned p1)
{
    unsigned c[2] = { p0 & (1u << IN_COIN), p1 & (1u << IN_COIN) };
    for (int i = 0; i < 2; i++) {
        if (c[i] && !g_coinprev[i] && g_coins[i] < 0x3FFF) g_coins[i]++;
        g_coinprev[i] = c[i] != 0;
    }
}

/* JVS player byte layout (standard):
 *  byte0: 7 start, 6 service, 5 up, 4 down, 3 left, 2 right, 1 push1, 0 push2
 *  byte1: 7 push3, 6 push4, 5 push5, 4 push6, ...
 * system byte: 7 test */
static void player_bytes(unsigned m, BYTE *b0, BYTE *b1)
{
    BYTE a = 0, b = 0;
    if (m & (1u << IN_START))   a |= 0x80;
    if (m & (1u << IN_SERVICE)) a |= 0x40;
    if (m & (1u << IN_UP))      a |= 0x20;
    if (m & (1u << IN_DOWN))    a |= 0x10;
    if (m & (1u << IN_LEFT))    a |= 0x08;
    if (m & (1u << IN_RIGHT))   a |= 0x04;
    if (m & (1u << IN_SHOT))    a |= 0x02;
    if (m & (1u << IN_SWORD))    a |= 0x01;
    *b0 = a; *b1 = b;
}

/* handle one complete, unescaped request: node, len, data[len-1] (checksum already verified) */
static void jvs_request(BYTE node, const BYTE *d, int n)
{
    BYTE rep[512]; int r = 0;
    int i = 0;

    /* Node 0: Type X-specific commands to the board itself (not standard JVS). The game's
     * XIO library expects a bare report 01 for 04 and 05 (05 takes 2 bytes, e.g. 05 03 E8).
     * Without a reply the game shows "I/O ERROR". */
    if (node == 0x00) {
        rep[r++] = 0x01;
        while (i < n) {
            BYTE cmd = d[i++];
            if (cmd == 0x05) i += 2;
            else if (cmd != 0x04) logf_("jvs: node 0 command %02X (unhandled args)\n", cmd);
            rep[r++] = 0x01;
            if (cmd != 0x04 && cmd != 0x05) break;
        }
        send_reply(rep, r);
        return;
    }

    if (node != 0xFF && (g_addr == 0 || node != g_addr)) return;   /* not for us */

    rep[r++] = 0x01;     /* status: normal */

    if (GetTickCount() - g_joyscan > 3000) { scan_joysticks(); g_joyscan = GetTickCount(); }
    unsigned p0 = read_player(g_swap), p1 = read_player(!g_swap);
    poll_coins(p0, p1);

    while (i < n) {
        BYTE cmd = d[i++];
        switch (cmd) {
        case 0xF0:                               /* reset (arg D9) */
            i++;
            g_addr = 0;
            logf_("jvs: reset\n");
            return;                              /* no reply */
        case 0xF1:                               /* set address */
            g_addr = d[i++];
            logf_("jvs: address %d\n", g_addr);
            rep[r++] = 0x01;
            break;
        case 0xF2:                               /* comm method change */
            i++; rep[r++] = 0x01; break;
        case 0x10: {                             /* ID */
            rep[r++] = 0x01;
            memcpy(rep + r, JVS_ID, sizeof JVS_ID); r += sizeof JVS_ID;
            break; }
        case 0x11: rep[r++] = 0x01; rep[r++] = 0x13; break;   /* command rev 1.3 */
        case 0x12: rep[r++] = 0x01; rep[r++] = 0x30; break;   /* JVS rev 3.0 */
        case 0x13: rep[r++] = 0x01; rep[r++] = 0x10; break;   /* comm ver 1.0 */
        case 0x14: {                                          /* features */
            static const BYTE f[] = {
                0x01, 2, 13, 0,    /* switches: 2 players, 13 buttons */
                0x02, 2, 0, 0,     /* coins: 2 slots */
                0x03, 8, 10, 0,    /* analog: 8 ch, 10 bit */
                0x12, 6, 0, 0,     /* general-purpose outputs */
                0x00 };
            rep[r++] = 0x01;
            memcpy(rep + r, f, sizeof f); r += sizeof f;
            break; }
        case 0x15:                               /* main board ID string */
            while (i < n && d[i]) i++;
            i++;
            rep[r++] = 0x01;
            break;
        case 0x20: {                             /* switch inputs */
            int players = d[i++], bytes = d[i++];
            BYTE b0, b1;
            rep[r++] = 0x01;
            rep[r++] = (g_forcetest || ((p0 | p1) & (1u << IN_TEST))) ? 0x80 : 0x00;
            for (int p = 0; p < players; p++) {
                player_bytes(p == 0 ? p0 : (p == 1 ? p1 : 0), &b0, &b1);
                for (int k = 0; k < bytes; k++) rep[r++] = k == 0 ? b0 : (k == 1 ? b1 : 0);
            }
            break; }
        case 0x21: {                             /* coins */
            int slots = d[i++];
            rep[r++] = 0x01;
            for (int s = 0; s < slots; s++) {
                int c = s < 2 ? g_coins[s] : 0;
                rep[r++] = (BYTE)((c >> 8) & 0x3F);
                rep[r++] = (BYTE)(c & 0xFF);
            }
            break; }
        case 0x22: {                             /* analog */
            int ch = d[i++];
            rep[r++] = 0x01;
            for (int k = 0; k < ch; k++) { rep[r++] = 0x80; rep[r++] = 0x00; }
            break; }
        case 0x2F:                               /* retransmit last reply */
            if (g_lastlen && g_rxlen + g_lastlen <= (int)sizeof g_rx) {
                memcpy(g_rx + g_rxlen, g_last, g_lastlen); g_rxlen += g_lastlen;
            }
            return;
        case 0x30: {                             /* decrease coins */
            int s = d[i] - 1, amt = (d[i + 1] << 8) | d[i + 2];
            i += 3;
            if (s >= 0 && s < 2) { g_coins[s] -= amt; if (g_coins[s] < 0) g_coins[s] = 0; }
            rep[r++] = 0x01;
            break; }
        case 0x31: {                             /* increase coins */
            int s = d[i] - 1, amt = (d[i + 1] << 8) | d[i + 2];
            i += 3;
            if (s >= 0 && s < 2) g_coins[s] += amt;
            rep[r++] = 0x01;
            break; }
        case 0x32: {                             /* general-purpose output */
            int cnt = d[i++]; i += cnt;
            rep[r++] = 0x01;
            break; }
        case 0x37: i += 1; rep[r++] = 0x01; break;      /* GPO bit */
        case 0x38: i += 2; rep[r++] = 0x01; break;      /* GPO byte */
        default:
            logf_("jvs: unknown command %02X (node %02X) - stopping parse\n", cmd, node);
            rep[r++] = 0x02;                     /* report: parameter error */
            i = n;
            break;
        }
    }
    send_reply(rep, r);
}

/* game -> board: raw bytes as written to COM2 */
static void jvs_write(const BYTE *b, DWORD len)
{
    static BYTE pkt[600]; static int plen = 0, inpkt = 0, esc = 0;
    dump(">>", b, (int)len);
    for (DWORD k = 0; k < len; k++) {
        BYTE v = b[k];
        if (v == 0xE0) { inpkt = 1; plen = 0; esc = 0; continue; }
        if (!inpkt) continue;
        if (v == 0xD0) { esc = 1; continue; }
        if (esc) { v++; esc = 0; }
        if (plen < (int)sizeof pkt) pkt[plen++] = v;
        /* pkt: node, len, data..., sum   (len counts data + sum) */
        if (plen >= 2 && plen == pkt[1] + 2) {
            BYTE sum = 0;
            for (int i = 0; i < plen - 1; i++) sum += pkt[i];
            if (sum == pkt[plen - 1]) jvs_request(pkt[0], pkt + 2, pkt[1] - 1);
            else logf_("jvs: bad checksum\n");
            inpkt = 0;
        }
    }
}

/* ================================================================== */
/* kernel32 hooks                                                      */
/* ================================================================== */
static HANDLE (WINAPI *oCreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static BOOL   (WINAPI *oWriteFile)(HANDLE, LPCVOID, DWORD, LPDWORD, LPOVERLAPPED);
static BOOL   (WINAPI *oReadFile)(HANDLE, LPVOID, DWORD, LPDWORD, LPOVERLAPPED);
static BOOL   (WINAPI *oCloseHandle)(HANDLE);
static BOOL   (WINAPI *oDeleteFileA)(LPCSTR);
static IDirect3D8 *(WINAPI *oDirect3DCreate8)(UINT);

/* a file directly in the root of D: (the arcade's save drive), e.g. d:\HMR_RANK.dat.
 * Deeper paths are left alone: the game folder itself may live on a D: drive. */
static int is_dpath(const char *p)
{
    return p && (p[0] == 'd' || p[0] == 'D') && p[1] == ':' && (p[2] == '\\' || p[2] == '/')
        && p[3] && !strpbrk(p + 3, "\\/");
}

static const char *redirect(const char *p, char *buf)
{
    if (!is_dpath(p)) return p;
    snprintf(buf, MAX_PATH, "%s%s", g_savedir, p + 3);
    return buf;
}

static int is_com2(const char *p)
{
    if (!p) return 0;
    const char *s = p;
    if (!strncmp(s, "\\\\.\\", 4)) s += 4;
    return !lstrcmpiA(s, "COM2");
}

static HANDLE WINAPI hCreateFileA(LPCSTR name, DWORD acc, DWORD share, LPSECURITY_ATTRIBUTES sa,
                                  DWORD disp, DWORD flags, HANDLE tmpl)
{
    if (is_com2(name)) {
        logf_("CreateFileA(%s) -> emulated JVS board\n", name);
        EnterCriticalSection(&g_jvscs);
        g_addr = 0; g_rxlen = g_rxpos = 0;
        LeaveCriticalSection(&g_jvscs);
        return FAKE_COM;
    }
    char buf[MAX_PATH];
    const char *p = redirect(name, buf);
    if (g_testen && p == name) {                  /* test menu sheet: data\\testmode\X.tga -> <game dir>\data\testmode_en\X.tga */
        const char *t = strstr(name, "testmode\\");
        size_t n = strlen(name);
        if (t && n > 4 && !lstrcmpiA(name + n - 4, ".tga") && !strchr(t + 9, '\\') && !strchr(t + 9, '/')) {
            snprintf(buf, MAX_PATH, "%sdata\\testmode_en\\%s", g_dir, t + 9);
            if (GetFileAttributesA(buf) != INVALID_FILE_ATTRIBUTES) p = buf;
        }
    }
    HANDLE h = oCreateFileA(p, acc, share, sa, disp, flags, tmpl);
    if (p != name || h == INVALID_HANDLE_VALUE)
        logf_("CreateFileA(%s%s%s) -> %s\n", name, p != name ? " => " : "", p != name ? p : "",
              h == INVALID_HANDLE_VALUE ? "FAILED" : "ok");
    return h;
}

static BOOL WINAPI hDeleteFileA(LPCSTR name)
{
    char buf[MAX_PATH];
    return oDeleteFileA(redirect(name, buf));
}

static BOOL WINAPI hWriteFile(HANDLE h, LPCVOID b, DWORD n, LPDWORD w, LPOVERLAPPED ov)
{
    if (h != FAKE_COM) return oWriteFile(h, b, n, w, ov);
    EnterCriticalSection(&g_jvscs);
    jvs_write((const BYTE *)b, n);
    LeaveCriticalSection(&g_jvscs);
    if (w) *w = n;
    return TRUE;
}

static BOOL WINAPI hReadFile(HANDLE h, LPVOID b, DWORD n, LPDWORD rd, LPOVERLAPPED ov)
{
    if (h != FAKE_COM) return oReadFile(h, b, n, rd, ov);
    EnterCriticalSection(&g_jvscs);
    int avail = g_rxlen - g_rxpos;
    int take = avail < (int)n ? avail : (int)n;
    if (take > 0) memcpy(b, g_rx + g_rxpos, take);
    g_rxpos += take;
    if (g_rxpos >= g_rxlen) g_rxpos = g_rxlen = 0;
    LeaveCriticalSection(&g_jvscs);
    if (take == 0) Sleep(1);     /* behave like a serial timeout (a reply is queued at once, so no delay when there is data) */
    if (rd) *rd = (DWORD)take;
    return TRUE;
}

static BOOL WINAPI hCloseHandle(HANDLE h)
{
    if (h == FAKE_COM) { logf_("JVS port closed\n"); return TRUE; }
    return oCloseHandle(h);
}

/* The game centres/hides the cursor and switches the desktop mode as if it owned the screen.
 * In windowed mode none of that may happen, or the mouse is trapped and the desktop is lost. */
static BOOL WINAPI hSetCursorPos(int x, int y) { (void)x; (void)y; return g_windowed ? TRUE : SetCursorPos(x, y); }
static int  WINAPI hShowCursor(BOOL show) { return ShowCursor(g_windowed ? TRUE : show); }
static LONG WINAPI hChangeDisplaySettingsA(DEVMODEA *dm, DWORD fl)
{
    if (!g_exclusive) { logf_("ChangeDisplaySettingsA blocked\n"); return DISP_CHANGE_SUCCESSFUL; }      // a window or borderless fullscreen keeps the desktop mode
    return ChangeDisplaySettingsA(dm, fl);
}

static BOOL WINAPI hSetupComm(HANDLE h, DWORD a, DWORD b) { (void)h; (void)a; (void)b; return TRUE; }
static BOOL WINAPI hGetCommState(HANDLE h, LPDCB d)
{
    (void)h; memset(d, 0, sizeof *d); d->DCBlength = sizeof *d;
    d->BaudRate = 115200; d->ByteSize = 8; return TRUE;
}
static BOOL WINAPI hSetCommState(HANDLE h, LPDCB d) { (void)h; (void)d; return TRUE; }
static BOOL WINAPI hSetCommMask(HANDLE h, DWORD m) { (void)h; (void)m; return TRUE; }
static BOOL WINAPI hGetCommTimeouts(HANDLE h, LPCOMMTIMEOUTS t) { (void)h; memset(t, 0, sizeof *t); return TRUE; }
static BOOL WINAPI hSetCommTimeouts(HANDLE h, LPCOMMTIMEOUTS t) { (void)h; (void)t; return TRUE; }
static BOOL WINAPI hEscapeCommFunction(HANDLE h, DWORD f) { (void)h; (void)f; return TRUE; }
static BOOL WINAPI hGetCommModemStatus(HANDLE h, LPDWORD st)
{
    (void)h;
    /* CTS = JVS sense line: high once our board has an address */
    EnterCriticalSection(&g_jvscs);
    *st = g_addr ? MS_CTS_ON : 0;
    LeaveCriticalSection(&g_jvscs);
    return TRUE;
}
static BOOL WINAPI hClearCommError(HANDLE h, LPDWORD err, LPCOMSTAT cs)
{
    (void)h;
    if (err) *err = 0;
    if (cs) {
        memset(cs, 0, sizeof *cs);
        EnterCriticalSection(&g_jvscs);
        cs->cbInQue = (DWORD)(g_rxlen - g_rxpos);
        LeaveCriticalSection(&g_jvscs);
    }
    return TRUE;
}

/* ================================================================== */
/* Direct3D 8 windowed mode                                            */
/* ================================================================== */
typedef HRESULT (STDMETHODCALLTYPE *CreateDevice_t)(IDirect3D8 *, UINT, D3DDEVTYPE, HWND, DWORD,
                                                    D3DPRESENT_PARAMETERS *, IDirect3DDevice8 **);
typedef HRESULT (STDMETHODCALLTYPE *Reset_t)(IDirect3DDevice8 *, D3DPRESENT_PARAMETERS *);
#define AD(a) ((a) == D3DADAPTER_DEFAULT ? g_adapter : (a))   /* the game asks for the default adapter; use the chosen monitor */
static CreateDevice_t oCreateDevice;
static Reset_t oReset;
static IDirect3D8 *g_d3d;

static void patch_ptr(void **slot, void *val)
{
    DWORD old;
    VirtualProtect(slot, sizeof(void *), PAGE_READWRITE, &old);
    *slot = val;
    VirtualProtect(slot, sizeof(void *), old, &old);
}

/* Type X games pick a 16-bit (R5G6B5) mode. Windows 10+ hides 16-bit modes unless the
 * DWM8And16BitMitigation compat layer is set, and then the game's mode search finds
 * nothing. So: list every real mode in both 32-bit and 16-bit form, and always create the
 * device with the 32-bit desktop format. */
typedef UINT    (STDMETHODCALLTYPE *GetAdapterModeCount_t)(IDirect3D8 *, UINT);
typedef HRESULT (STDMETHODCALLTYPE *EnumAdapterModes_t)(IDirect3D8 *, UINT, UINT, D3DDISPLAYMODE *);
static GetAdapterModeCount_t oGetAdapterModeCount;
static EnumAdapterModes_t oEnumAdapterModes;

static UINT STDMETHODCALLTYPE hGetAdapterModeCount(IDirect3D8 *d, UINT ad)
{
    return oGetAdapterModeCount(d, AD(ad)) * 2;
}

static HRESULT STDMETHODCALLTYPE hEnumAdapterModes(IDirect3D8 *d, UINT ad, UINT mode, D3DDISPLAYMODE *dm)
{
    UINT real = oGetAdapterModeCount(d, AD(ad));
    if (!real) return D3DERR_INVALIDCALL;
    HRESULT hr = oEnumAdapterModes(d, AD(ad), mode % real, dm);
    if (SUCCEEDED(hr) && mode >= real) dm->Format = D3DFMT_R5G6B5;
    return hr;
}

/* Monitor selection: the game always asks for the default adapter; send every adapter-taking call to the chosen one. */
typedef HRESULT (STDMETHODCALLTYPE *GetAdapterIdentifier_t)(IDirect3D8 *, UINT, DWORD, D3DADAPTER_IDENTIFIER8 *);
typedef HRESULT (STDMETHODCALLTYPE *GetAdapterDisplayMode_t)(IDirect3D8 *, UINT, D3DDISPLAYMODE *);
typedef HRESULT (STDMETHODCALLTYPE *CheckDeviceType_t)(IDirect3D8 *, UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, BOOL);
typedef HRESULT (STDMETHODCALLTYPE *CheckDeviceFormat_t)(IDirect3D8 *, UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE, D3DFORMAT);
typedef HRESULT (STDMETHODCALLTYPE *CheckDeviceMultiSampleType_t)(IDirect3D8 *, UINT, D3DDEVTYPE, D3DFORMAT, BOOL, D3DMULTISAMPLE_TYPE);
typedef HRESULT (STDMETHODCALLTYPE *CheckDepthStencilMatch_t)(IDirect3D8 *, UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, D3DFORMAT);
typedef HRESULT (STDMETHODCALLTYPE *GetDeviceCaps_t)(IDirect3D8 *, UINT, D3DDEVTYPE, D3DCAPS8 *);
static GetAdapterIdentifier_t oGetAdapterIdentifier;
static GetAdapterDisplayMode_t oGetAdapterDisplayMode;
static CheckDeviceType_t oCheckDeviceType;
static CheckDeviceFormat_t oCheckDeviceFormat;
static CheckDeviceMultiSampleType_t oCheckDeviceMultiSampleType;
static CheckDepthStencilMatch_t oCheckDepthStencilMatch;
static GetDeviceCaps_t oGetDeviceCaps;
static HRESULT STDMETHODCALLTYPE hGetAdapterIdentifier(IDirect3D8 *d, UINT ad, DWORD f, D3DADAPTER_IDENTIFIER8 *i) { return oGetAdapterIdentifier(d, AD(ad), f, i); }
static HRESULT STDMETHODCALLTYPE hGetAdapterDisplayMode(IDirect3D8 *d, UINT ad, D3DDISPLAYMODE *m) { return oGetAdapterDisplayMode(d, AD(ad), m); }
static HRESULT STDMETHODCALLTYPE hCheckDeviceType(IDirect3D8 *d, UINT ad, D3DDEVTYPE t, D3DFORMAT a, D3DFORMAT b, BOOL w) { return oCheckDeviceType(d, AD(ad), t, a, b, w); }
static HRESULT STDMETHODCALLTYPE hCheckDeviceFormat(IDirect3D8 *d, UINT ad, D3DDEVTYPE t, D3DFORMAT a, DWORD u, D3DRESOURCETYPE r, D3DFORMAT c) { return oCheckDeviceFormat(d, AD(ad), t, a, u, r, c); }
static HRESULT STDMETHODCALLTYPE hCheckDeviceMultiSampleType(IDirect3D8 *d, UINT ad, D3DDEVTYPE t, D3DFORMAT f, BOOL w, D3DMULTISAMPLE_TYPE m) { return oCheckDeviceMultiSampleType(d, AD(ad), t, f, w, m); }
static HRESULT STDMETHODCALLTYPE hCheckDepthStencilMatch(IDirect3D8 *d, UINT ad, D3DDEVTYPE t, D3DFORMAT a, D3DFORMAT r, D3DFORMAT s) { return oCheckDepthStencilMatch(d, AD(ad), t, a, r, s); }
static HRESULT STDMETHODCALLTYPE hGetDeviceCaps(IDirect3D8 *d, UINT ad, D3DDEVTYPE t, D3DCAPS8 *c) { return oGetDeviceCaps(d, AD(ad), t, c); }

/* Pick the adapter from [Video] Monitor and list what is available. */
static void choose_monitor(IDirect3D8 *d)
{
    UINT n = IDirect3D8_GetAdapterCount(d);
    for (UINT i = 0; i < n; i++) {
        D3DADAPTER_IDENTIFIER8 id; MONITORINFO mi = { sizeof mi };
        HMONITOR hm = IDirect3D8_GetAdapterMonitor(d, i);
        if (SUCCEEDED(IDirect3D8_GetAdapterIdentifier(d, i, 0, &id)) && hm && GetMonitorInfoA(hm, &mi))
            logf_("d3d: monitor %u = %s, %ldx%ld at (%ld,%ld)%s\n", i + 1, id.Description,
                  mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                  mi.rcMonitor.left, mi.rcMonitor.top, (mi.dwFlags & MONITORINFOF_PRIMARY) ? " (primary)" : "");
    }
    int want = ini_int("Video", "Monitor", 1);
    if (want < 1 || (UINT)want > n) {
        logf_("d3d: Monitor=%d is not available (%u found), using monitor 1\n", want, n);
        want = 1;
    }
    g_adapter = (UINT)(want - 1);
    logf_("d3d: using monitor %u\n", g_adapter + 1);
}

static void fix_format(D3DPRESENT_PARAMETERS *pp)
{
    D3DDISPLAYMODE dm;
    if (g_d3d && SUCCEEDED(IDirect3D8_GetAdapterDisplayMode(g_d3d, g_adapter, &dm)))
        pp->BackBufferFormat = dm.Format;
    else
        pp->BackBufferFormat = D3DFMT_X8R8G8B8;
}

/* A plain black window over the whole monitor, behind the game's window (which it owns), for the bars beside the picture. */
static HWND g_backdrop;
static void backdrop_show(const RECT *mon)
{
    if (!g_backdrop) {
        WNDCLASSA wc; memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(NULL);
        wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH); wc.lpszClassName = "HomuraBackdrop";
        RegisterClassA(&wc);
        g_backdrop = CreateWindowExA(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, "HomuraBackdrop", "", WS_POPUP, mon->left, mon->top,
                                     mon->right - mon->left, mon->bottom - mon->top, NULL, NULL, wc.hInstance, NULL);
    }
    if (g_backdrop) SetWindowPos(g_backdrop, HWND_TOP, mon->left, mon->top, mon->right - mon->left, mon->bottom - mon->top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

/* Fullscreen scanlines: the game's 640x480 frame is stretched by the monitor, usually by a fractional factor, which would make lines drawn
   on it uneven. So they are drawn here at the screen's own resolution instead: a click-through layered window over the picture, with a
   whole number of screen pixels between the lines (the game's spacing and thickness scaled up and rounded). */
static HWND g_scanwnd;
static void scan_overlay(HWND owner, int x, int y, int cw, int ch, int gw, int gh)
{
    if (!g_scan || g_scan_str <= 0) { if (g_scanwnd) ShowWindow(g_scanwnd, SW_HIDE); return; }
    if (!g_scanwnd) {
        WNDCLASSA wc; memset(&wc, 0, sizeof wc);
        wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "HomuraScanlines";
        RegisterClassA(&wc);
        g_scanwnd = CreateWindowExA(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW, "HomuraScanlines", "", WS_POPUP,
                                    x, y, cw, ch, owner, NULL, wc.hInstance, NULL);          // owned by the game window: always just above it
        if (!g_scanwnd) return;
    }
    const double sc = g_scan_vert ? (double)cw / gw : (double)ch / gh;
    const double P = g_scan_gap * sc, D = g_scan_thick * sc;       // one line's period and its dark part, in screen pixels (fractional)
    BITMAPINFO bi; memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = cw; bi.bmiHeader.biHeight = -ch;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    DWORD *px = NULL;
    HDC screen = GetDC(NULL), mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&px, NULL, 0);
    if (bmp && px) {
        HGDIOBJ old = SelectObject(mem, bmp);
        // Each period is bright first, then D dark pixels. A pixel gets the dark part that falls inside it, so fractional values are smooth.
        const int len = g_scan_vert ? cw : ch;
        DWORD *lut = (DWORD *)calloc((size_t)len, sizeof *lut);
        if (lut) {
            #define SL_DARK_UPTO(v) (floor((v) / P) * D + fmax(0.0, fmod((v), P) - (P - D)))
            for (int p = 0; p < len; p++) {
                const double cover = SL_DARK_UPTO(p + 1.0) - SL_DARK_UPTO((double)p);
                const DWORD a = (DWORD)(cover * (g_scan_str * 255 / 100.0) + 0.5);
                lut[p] = (a > 255 ? 255 : a) << 24;
            }
            #undef SL_DARK_UPTO
            for (int yy = 0; yy < ch; yy++)
                for (int xx = 0; xx < cw; xx++) px[(size_t)yy * cw + xx] = lut[g_scan_vert ? xx : yy];
            free(lut);
        }
        POINT at = { x, y }, from = { 0, 0 };
        SIZE sz = { cw, ch };
        BLENDFUNCTION bf = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(g_scanwnd, screen, &at, &sz, mem, &from, 0, &bf, ULW_ALPHA);
        SetWindowPos(g_scanwnd, HWND_TOP, x, y, cw, ch, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SelectObject(mem, old);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(mem); ReleaseDC(NULL, screen);
    logf_("scanlines: screen overlay %dx%d, every %.2f px, %.2f dark\n", cw, ch, P, D);
}

/* Rotation. The game is left alone: it draws its 640x480 frame into its own back buffer as always, and instead of presenting that, the
   finished frame is copied to system memory, turned and scaled in software into a bitmap the size of the window, and drawn onto the window.
   (An earlier version redirected the game's render target to a texture and drew that turned; the game's 3D scene came out wrong.) */
static HWND g_rotwnd;                    /* the game's window while rotation is on, else NULL */
static int  g_rcw, g_rch;                /* the window's client size, which is the turned picture's size */
static IDirect3DSurface8 *g_rsys;        /* system-memory copy of the game's back buffer */
static UINT g_rsw, g_rsh;
static DWORD *g_rdib;                    /* the turned picture */
static size_t g_rdibn;
static int  g_rbad;                      /* the copy failed once: stop trying, present normally */

static DWORD rot_lerp(DWORD a, DWORD b, DWORD t)                  /* t = 0..256 */
{
    const DWORD rb = (((a & 0xFF00FFu) * (256 - t) + (b & 0xFF00FFu) * t) >> 8) & 0xFF00FFu;
    const DWORD g  = (((a & 0x00FF00u) * (256 - t) + (b & 0x00FF00u) * t) >> 8) & 0x00FF00u;
    return rb | g;
}

static int rot_blit(IDirect3DDevice8 *dev)
{
    IDirect3DSurface8 *bb = NULL;
    D3DSURFACE_DESC sd;
    D3DLOCKED_RECT lr;
    const int cw = g_rcw, ch = g_rch;
    if (!g_rotwnd || cw < 8 || ch < 8 || g_rbad) return 0;
    if (FAILED(IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return 0;
    if (FAILED(IDirect3DSurface8_GetDesc(bb, &sd)) || (sd.Format != D3DFMT_X8R8G8B8 && sd.Format != D3DFMT_A8R8G8B8)) {
        logf_("rotation: back buffer format %d is not 32-bit, rotation is off\n", (int)sd.Format);
        IDirect3DSurface8_Release(bb); g_rbad = 1; return 0;
    }
    if (!g_rsys || g_rsw != sd.Width || g_rsh != sd.Height) {
        if (g_rsys) { IDirect3DSurface8_Release(g_rsys); g_rsys = NULL; }
        if (FAILED(IDirect3DDevice8_CreateImageSurface(dev, sd.Width, sd.Height, sd.Format, &g_rsys))) {
            logf_("rotation: CreateImageSurface failed, rotation is off\n"); IDirect3DSurface8_Release(bb); g_rbad = 1; return 0;
        }
        g_rsw = sd.Width; g_rsh = sd.Height;
    }
    const HRESULT cr = IDirect3DDevice8_CopyRects(dev, bb, NULL, 0, g_rsys, NULL);
    IDirect3DSurface8_Release(bb);
    if (FAILED(cr)) { logf_("rotation: CopyRects from the back buffer failed (%08lX), rotation is off\n", (unsigned long)cr); g_rbad = 1; return 0; }
    if (FAILED(IDirect3DSurface8_LockRect(g_rsys, &lr, NULL, D3DLOCK_READONLY))) return 0;

    const int W = (int)g_rsw, H = (int)g_rsh, pitch = lr.Pitch / 4;
    const DWORD *src = (const DWORD *)lr.pBits;
    if (g_rdibn < (size_t)cw * ch) {
        free(g_rdib); g_rdibn = (size_t)cw * ch; g_rdib = (DWORD *)malloc(g_rdibn * sizeof(DWORD));
    }
    if (!g_rdib) { IDirect3DSurface8_UnlockRect(g_rsys); return 0; }

    // Where each output column / row samples the game's frame (bilinear, 8-bit weights). For 90 and 270 the game's x follows the output
    // row and its y the output column; for 180 each follows its own.
    const int swap = g_rot != 180;
    static int *ci, *cf, *ri, *rf, tabw, tabh;
    if (tabw < cw) { free(ci); free(cf); ci = (int *)malloc(cw * sizeof(int)); cf = (int *)malloc(cw * sizeof(int)); tabw = cw; }
    if (tabh < ch) { free(ri); free(rf); ri = (int *)malloc(ch * sizeof(int)); rf = (int *)malloc(ch * sizeof(int)); tabh = ch; }
    for (int ox = 0; ox < cw; ox++) {
        const double X = (ox + 0.5) / cw;
        const double u = swap ? (g_rot == 90 ? X : 1.0 - X) : 1.0 - X;     // 90: game y = X; 270: game y = 1 - X; 180: game x = 1 - X
        double pos = u * (swap ? H : W) - 0.5, lim = (swap ? H : W) - 1;
        if (pos < 0) pos = 0; if (pos > lim) pos = lim;
        ci[ox] = (int)pos; cf[ox] = (int)((pos - ci[ox]) * 256.0 + 0.5);
        if (!g_smooth) cf[ox] = cf[ox] < 128 ? 0 : 256;
    }
    for (int oy = 0; oy < ch; oy++) {
        const double Y = (oy + 0.5) / ch;
        const double v = swap ? (g_rot == 90 ? 1.0 - Y : Y) : 1.0 - Y;     // 90: game x = 1 - Y; 270: game x = Y; 180: game y = 1 - Y
        double pos = v * (swap ? W : H) - 0.5, lim = (swap ? W : H) - 1;
        if (pos < 0) pos = 0; if (pos > lim) pos = lim;
        ri[oy] = (int)pos; rf[oy] = (int)((pos - ri[oy]) * 256.0 + 0.5);
        if (!g_smooth) rf[oy] = rf[oy] < 128 ? 0 : 256;
    }

    // scanlines at the output's own resolution, smooth for fractional sizes (see scan_overlay)
    static BYTE *sl; static int slw;
    const int slen = g_scan_vert ? cw : ch;
    int scans = g_scan && g_scan_str > 0;
    if (scans) {
        if (slw < slen) { free(sl); sl = (BYTE *)malloc(slen); slw = slen; }
        const double sc = (double)cw / (swap ? H : W), P = g_scan_gap * sc, D = g_scan_thick * sc;
        #define SL_UPTO(v) (floor((v) / P) * D + fmax(0.0, fmod((v), P) - (P - D)))
        for (int p = 0; p < slen; p++) {
            const double a = (SL_UPTO(p + 1.0) - SL_UPTO((double)p)) * (g_scan_str * 255 / 100.0) + 0.5;
            sl[p] = (BYTE)(a > 255 ? 255 : a);
        }
        #undef SL_UPTO
    }

    for (int oy = 0; oy < ch; oy++) {
        DWORD *dst = g_rdib + (size_t)oy * cw;
        for (int ox = 0; ox < cw; ox++) {
            int x0, y0, fx, fy;
            if (swap) { x0 = ri[oy]; fx = rf[oy]; y0 = ci[ox]; fy = cf[ox]; }
            else      { x0 = ci[ox]; fx = cf[ox]; y0 = ri[oy]; fy = rf[oy]; }
            const int x1 = x0 + 1 < W ? x0 + 1 : x0, y1 = y0 + 1 < H ? y0 + 1 : y0;
            const DWORD *r0 = src + (size_t)y0 * pitch, *r1 = src + (size_t)y1 * pitch;
            DWORD c = rot_lerp(rot_lerp(r0[x0], r0[x1], (DWORD)fx), rot_lerp(r1[x0], r1[x1], (DWORD)fx), (DWORD)fy);
            if (scans) {
                const DWORD a = sl[g_scan_vert ? ox : oy];
                if (a) { const DWORD k = 256 - (a + (a >> 7)); c = rot_lerp(0, c, k); }
            }
            dst[ox] = c;
        }
    }
    IDirect3DSurface8_UnlockRect(g_rsys);

    BITMAPINFO bi; memset(&bi, 0, sizeof bi);
    bi.bmiHeader.biSize = sizeof bi.bmiHeader; bi.bmiHeader.biWidth = cw; bi.bmiHeader.biHeight = -ch;
    bi.bmiHeader.biPlanes = 1; bi.bmiHeader.biBitCount = 32; bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(g_rotwnd);
    if (dc) { SetDIBitsToDevice(dc, 0, 0, (DWORD)cw, (DWORD)ch, 0, 0, 0, (UINT)ch, g_rdib, &bi, DIB_RGB_COLORS); ReleaseDC(g_rotwnd, dc); }
    return 1;
}

static HWND g_smoothwnd;                  /* the game's window when the as-drawn picture is smoothed (Smoothing=1), else NULL */
static int  g_smoothw, g_smoothh;          /* its client size */

static void make_windowed(D3DPRESENT_PARAMETERS *pp, HWND wnd)
{
    fix_format(pp);
    if (!g_windowed && g_exclusive) return;                      // exclusive fullscreen: the game's own mode, untouched
    const int borderless = !g_windowed;                          // fullscreen: a borderless window over the monitor
    int w = pp->BackBufferWidth ? (int)pp->BackBufferWidth : 640;
    int h = pp->BackBufferHeight ? (int)pp->BackBufferHeight : 480;
    const int s = g_winscale > 0 ? g_winscale : 1;
    const int rot = (g_rot && !(!g_windowed && g_exclusive)) ? g_rot : 0;     // the angle; rotation does not apply to exclusive fullscreen
    const int lw = (rot == 90 || rot == 270) ? h : w, lh = (rot == 90 || rot == 270) ? w : h;     // the picture's size once turned
    int cw = lw * s, ch = lh * s;                                // the window's client size
    RECT mon = { 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN) };
    MONITORINFO mi = { sizeof mi };
    HMONITOR hm = g_d3d ? IDirect3D8_GetAdapterMonitor(g_d3d, g_adapter) : NULL;
    if (hm && GetMonitorInfoA(hm, &mi)) mon = mi.rcMonitor;
    if (borderless) {
        // the biggest picture of the game's own shape that fits the monitor, centred on a black backdrop
        const int mw = mon.right - mon.left, mh = mon.bottom - mon.top;
        if ((long long)mw * lh <= (long long)mh * lw) { cw = mw; ch = (int)((long long)mw * lh / lw); }
        else { ch = mh; cw = (int)((long long)mh * lw / lh); }
    }
    pp->Windowed = TRUE;
    pp->FullScreen_RefreshRateInHz = 0;
    pp->FullScreen_PresentationInterval = 0;
    if (pp->SwapEffect == D3DSWAPEFFECT_FLIP) pp->SwapEffect = D3DSWAPEFFECT_DISCARD;

    if (wnd && borderless) {
        backdrop_show(&mon);
        SetWindowLongA(wnd, GWL_HWNDPARENT, (LONG)(LONG_PTR)g_backdrop);   // owned by the backdrop, so it always stays above it (even after a click on a bar)
        SetWindowLongA(wnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowLongA(wnd, GWL_EXSTYLE, 0);
        SetWindowPos(wnd, HWND_TOP, mon.left + ((mon.right - mon.left) - cw) / 2, mon.top + ((mon.bottom - mon.top) - ch) / 2,
                     cw, ch, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SetWindowTextA(wnd, "HOMURA");
        if (!rot) scan_overlay(wnd, mon.left + ((mon.right - mon.left) - cw) / 2, mon.top + ((mon.bottom - mon.top) - ch) / 2, cw, ch, w, h);
    } else if (wnd) {
        RECT rc = { 0, 0, cw, ch };
        LONG style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
        SetWindowLongA(wnd, GWL_STYLE, style);
        SetWindowLongA(wnd, GWL_EXSTYLE, 0);
        AdjustWindowRect(&rc, (DWORD)style, FALSE);
        int ww = rc.right - rc.left, wh = rc.bottom - rc.top;
        int x = mon.left + ((mon.right - mon.left) - ww) / 2, y = mon.top + ((mon.bottom - mon.top) - wh) / 2;
        if (x < mon.left) x = mon.left;
        if (y < mon.top) y = mon.top;
        SetWindowPos(wnd, HWND_NOTOPMOST, x, y, ww, wh, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
        SetWindowTextA(wnd, "HOMURA");
    }
    g_rotwnd = rot ? wnd : NULL; g_rcw = cw; g_rch = ch; g_rbad = 0;
    g_smoothwnd = (!rot && g_smooth) ? wnd : NULL; g_smoothw = cw; g_smoothh = ch;
    logf_("d3d: %s %dx%d client, game %dx%d (x%d, rotation %d)\n", borderless ? "borderless" : "windowed", cw, ch, w, h, g_winscale, rot);
}

/* ---- scanlines -------------------------------------------------------------------------------------------------- */
/* Thin dark alpha-blended strips drawn over a finished frame with the fixed-function pipeline. */
typedef HRESULT (STDMETHODCALLTYPE *Present_t)(IDirect3DDevice8 *, const RECT *, const RECT *, HWND, const RGNDATA *);
static Present_t oPresent;

typedef struct { float x, y, z, rhw; DWORD color; } SLVERT;
#define SL_FVF       (D3DFVF_XYZRHW | D3DFVF_DIFFUSE)
#define SL_MAX_LINES 2048

/* Draws the strips over a W x H target (current render target and viewport), inside the caller's scene and state block. */
static void scan_draw(IDirect3DDevice8 *dev, UINT W, UINT H)
{
    static SLVERT v[SL_MAX_LINES * 6];
    const float fw = (float)W, fh = (float)H;
    const DWORD col = D3DCOLOR_ARGB((DWORD)((g_scan_str * 255 + 50) / 100), 0, 0, 0);
    int len = g_scan_vert ? (int)W : (int)H, n = 0;
    if (len > 4096) len = 4096;
    int gap = (int)(g_scan_gap + 0.5), thick = (int)(g_scan_thick + 0.5);      // in a window whole pixels of the game frame
    if (gap < 2) gap = 2;
    if (thick < 1) thick = 1;
    if (thick > gap - 1) thick = gap - 1;
    const float th = (float)thick;
    for (int p = gap - thick; p < len; p += gap) {   // each period is bright rows first, then thick dark ones
        float x0 = -0.5f, x1 = fw - 0.5f, y0 = (float)p - 0.5f, y1 = (float)p + th - 0.5f;     // pixel centres sit on whole numbers
        if (g_scan_vert) { x0 = (float)p - 0.5f; x1 = (float)p + th - 0.5f; y0 = -0.5f; y1 = fh - 0.5f; }
        const SLVERT q[6] = { { x0, y0, 0, 1, col }, { x1, y0, 0, 1, col }, { x0, y1, 0, 1, col },
                              { x1, y0, 0, 1, col }, { x1, y1, 0, 1, col }, { x0, y1, 0, 1, col } };
        memcpy(&v[n], q, sizeof q);
        n += 6;
    }
    if (!n) return;
    IDirect3DDevice8_SetVertexShader(dev, SL_FVF);
    IDirect3DDevice8_SetPixelShader(dev, 0);
    IDirect3DDevice8_SetTexture(dev, 0, NULL);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    IDirect3DDevice8_SetTextureStageState(dev, 0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
    IDirect3DDevice8_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    IDirect3DDevice8_SetTextureStageState(dev, 1, D3DTSS_ALPHAOP, D3DTOP_DISABLE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHABLENDENABLE, TRUE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ALPHATESTENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_ZWRITEENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_CULLMODE, D3DCULL_NONE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_LIGHTING, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_FOGENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_SPECULARENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_STENCILENABLE, FALSE);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_FILLMODE, D3DFILL_SOLID);
    IDirect3DDevice8_SetRenderState(dev, D3DRS_COLORWRITEENABLE, 0xF);
    IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLELIST, (UINT)(n / 3), v, sizeof(SLVERT));
}

/* Scanlines on the game's own frame: capture all state, draw, put every bit of it back. */
static void draw_scanlines(IDirect3DDevice8 *dev)
{
    static int said;
    IDirect3DSurface8 *rt = NULL;
    D3DSURFACE_DESC sd;
    D3DVIEWPORT8 oldvp, vp;
    DWORD block = 0;
    if (!g_scan || g_scan_str <= 0 || (!g_windowed && !g_exclusive) || g_rotwnd) return;   // borderless fullscreen uses the screen-resolution overlay (scan_overlay)
    if (FAILED(IDirect3DDevice8_GetRenderTarget(dev, &rt)) || !rt) return;
    const HRESULT got = IDirect3DSurface8_GetDesc(rt, &sd);
    IDirect3DSurface8_Release(rt);
    if (FAILED(got) || !sd.Width || !sd.Height) return;
    if (FAILED(IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &block))) {
        if (!said) { said = 1; logf_("scanlines: CreateStateBlock failed, overlay skipped\n"); }
        return;
    }
    const int haveVp = SUCCEEDED(IDirect3DDevice8_GetViewport(dev, &oldvp));
    vp.X = 0; vp.Y = 0; vp.Width = sd.Width; vp.Height = sd.Height; vp.MinZ = 0.0f; vp.MaxZ = 1.0f;
    IDirect3DDevice8_SetViewport(dev, &vp);
    if (SUCCEEDED(IDirect3DDevice8_BeginScene(dev))) {
        scan_draw(dev, sd.Width, sd.Height);
        IDirect3DDevice8_EndScene(dev);
    }
    IDirect3DDevice8_ApplyStateBlock(dev, block);
    IDirect3DDevice8_DeleteStateBlock(dev, block);
    if (haveVp) IDirect3DDevice8_SetViewport(dev, &oldvp);
}

/* Smoothing=1 with the picture as drawn: Present stretches it with sharp pixels, so the finished frame is copied into a texture and drawn
   with linear filtering into a swap chain the size of the window. */
typedef struct { float x, y, z, rhw, u, v; } PICVERT;
static IDirect3DSwapChain8 *g_sc;
static IDirect3DTexture8 *g_tex;
static int g_gpubad;

static void gpu_release(void)
{
    if (g_tex) { IDirect3DTexture8_Release(g_tex); g_tex = NULL; }
    if (g_sc) { IDirect3DSwapChain8_Release(g_sc); g_sc = NULL; }
    g_gpubad = 0;
}

static void gpu_fail(const char *what, HRESULT hr)
{
    logf_("video: %s failed (%08lX), the picture stays sharp\n", what, (unsigned long)hr);
    gpu_release();
    g_gpubad = 1;
}

static int gpu_blit(IDirect3DDevice8 *dev)
{
    IDirect3DSurface8 *bb = NULL, *ts = NULL, *out = NULL, *oldrt = NULL, *oldz = NULL;
    D3DSURFACE_DESC sd;
    D3DVIEWPORT8 oldvp;
    DWORD block = 0;
    HRESULT hr;
    int done = 0;
    if (!g_smoothwnd || g_gpubad) return 0;
    if (FAILED(IDirect3DDevice8_GetBackBuffer(dev, 0, D3DBACKBUFFER_TYPE_MONO, &bb)) || !bb) return 0;
    IDirect3DSurface8_GetDesc(bb, &sd);
    if (!g_tex) {
        hr = IDirect3DDevice8_CreateTexture(dev, sd.Width, sd.Height, 1, D3DUSAGE_RENDERTARGET, sd.Format, D3DPOOL_DEFAULT, &g_tex);
        if (FAILED(hr)) { gpu_fail("CreateTexture", hr); goto end; }
    }
    if (!g_sc) {
        D3DPRESENT_PARAMETERS pp;
        memset(&pp, 0, sizeof pp);
        pp.BackBufferWidth = g_smoothw; pp.BackBufferHeight = g_smoothh; pp.BackBufferFormat = sd.Format; pp.BackBufferCount = 1;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD; pp.hDeviceWindow = g_smoothwnd; pp.Windowed = TRUE;
        hr = IDirect3DDevice8_CreateAdditionalSwapChain(dev, &pp, &g_sc);
        if (FAILED(hr)) { gpu_fail("CreateAdditionalSwapChain", hr); goto end; }
    }
    if (FAILED(hr = IDirect3DTexture8_GetSurfaceLevel(g_tex, 0, &ts)) ||
        FAILED(hr = IDirect3DDevice8_CopyRects(dev, bb, NULL, 0, ts, NULL))) { gpu_fail("CopyRects", hr); goto end; }
    if (FAILED(hr = IDirect3DSwapChain8_GetBackBuffer(g_sc, 0, D3DBACKBUFFER_TYPE_MONO, &out))) { gpu_fail("GetBackBuffer", hr); goto end; }
    if (FAILED(hr = IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &block))) { gpu_fail("CreateStateBlock", hr); goto end; }
    IDirect3DDevice8_GetRenderTarget(dev, &oldrt);
    IDirect3DDevice8_GetDepthStencilSurface(dev, &oldz);
    IDirect3DDevice8_GetViewport(dev, &oldvp);
    if (FAILED(hr = IDirect3DDevice8_SetRenderTarget(dev, out, NULL))) { gpu_fail("SetRenderTarget", hr); goto restore; }
    IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, D3DCOLOR_XRGB(0, 0, 0), 1.0f, 0);
    if (SUCCEEDED(IDirect3DDevice8_BeginScene(dev))) {
        const float x1 = (float)g_smoothw - 0.5f, y1 = (float)g_smoothh - 0.5f;
        const PICVERT q[4] = { { -0.5f, -0.5f, 0, 1, 0, 0 }, { x1, -0.5f, 0, 1, 1, 0 }, { -0.5f, y1, 0, 1, 0, 1 }, { x1, y1, 0, 1, 1, 1 } };
        static const DWORD RS[][2] = { { D3DRS_ZENABLE, FALSE }, { D3DRS_ZWRITEENABLE, FALSE }, { D3DRS_ALPHABLENDENABLE, FALSE },
            { D3DRS_ALPHATESTENABLE, FALSE }, { D3DRS_CULLMODE, D3DCULL_NONE }, { D3DRS_LIGHTING, FALSE }, { D3DRS_FOGENABLE, FALSE },
            { D3DRS_SPECULARENABLE, FALSE }, { D3DRS_STENCILENABLE, FALSE }, { D3DRS_FILLMODE, D3DFILL_SOLID }, { D3DRS_COLORWRITEENABLE, 0xF } };
        for (unsigned i = 0; i < sizeof RS / sizeof RS[0]; i++) IDirect3DDevice8_SetRenderState(dev, (D3DRENDERSTATETYPE)RS[i][0], RS[i][1]);
        const DWORD filter = D3DTEXF_LINEAR;
        const DWORD TS[][2] = { { D3DTSS_COLOROP, D3DTOP_SELECTARG1 }, { D3DTSS_COLORARG1, D3DTA_TEXTURE }, { D3DTSS_ALPHAOP, D3DTOP_DISABLE },
            { D3DTSS_MINFILTER, filter }, { D3DTSS_MAGFILTER, filter }, { D3DTSS_MIPFILTER, D3DTEXF_NONE }, { D3DTSS_ADDRESSU, D3DTADDRESS_CLAMP },
            { D3DTSS_ADDRESSV, D3DTADDRESS_CLAMP }, { D3DTSS_TEXCOORDINDEX, 0 }, { D3DTSS_TEXTURETRANSFORMFLAGS, D3DTTFF_DISABLE } };
        for (unsigned i = 0; i < sizeof TS / sizeof TS[0]; i++) IDirect3DDevice8_SetTextureStageState(dev, 0, (D3DTEXTURESTAGESTATETYPE)TS[i][0], TS[i][1]);
        IDirect3DDevice8_SetTextureStageState(dev, 1, D3DTSS_COLOROP, D3DTOP_DISABLE);
        IDirect3DDevice8_SetPixelShader(dev, 0);
        IDirect3DDevice8_SetVertexShader(dev, D3DFVF_XYZRHW | D3DFVF_TEX1);
        IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8 *)g_tex);
        IDirect3DDevice8_DrawPrimitiveUP(dev, D3DPT_TRIANGLESTRIP, 2, q, sizeof(PICVERT));
        IDirect3DDevice8_EndScene(dev);
        done = 1;
    }
restore:
    IDirect3DDevice8_SetRenderTarget(dev, oldrt, oldz);
    IDirect3DDevice8_SetViewport(dev, &oldvp);
    IDirect3DDevice8_ApplyStateBlock(dev, block);
    IDirect3DDevice8_DeleteStateBlock(dev, block);
    if (done && FAILED(hr = IDirect3DSwapChain8_Present(g_sc, NULL, NULL, NULL, NULL))) done = 0;
end:
    if (oldz) IDirect3DSurface8_Release(oldz);
    if (oldrt) IDirect3DSurface8_Release(oldrt);
    if (out) IDirect3DSurface8_Release(out);
    if (ts) IDirect3DSurface8_Release(ts);
    if (bb) IDirect3DSurface8_Release(bb);
    return done;
}

/* Frame limiter. Windowed Direct3D 8 has no vsync, so the game would run flat out (too fast, one core
 * at 100%). Limit Present() to g_fps: sleep for most of the wait, then yield for the last bit. */
static void frame_limit(void)
{
    static LARGE_INTEGER freq, next;
    if (g_fps <= 0) return;
    LARGE_INTEGER now;
    if (!freq.QuadPart) { QueryPerformanceFrequency(&freq); QueryPerformanceCounter(&next); }
    LONGLONG step = freq.QuadPart / g_fps;
    next.QuadPart += step;
    QueryPerformanceCounter(&now);
    if (next.QuadPart < now.QuadPart - step * 4) next = now;      /* fell behind: resync */
    for (;;) {
        QueryPerformanceCounter(&now);
        LONGLONG left = next.QuadPart - now.QuadPart;
        if (left <= 0) break;
        if (left > freq.QuadPart / 500) Sleep(1); else SwitchToThread();
    }
}

/* Countdown bar under the multiplier readout: how much is left of the 300 frames after which the game
 * takes 1 off. Plain Clear() rectangles on the finished frame. The arguments are upright (480x640)
 * coordinates; the game draws on its side, so upright (x, y) is back buffer (640 - y, x). */
static int g_bar;                        /* frames left to show it: set by the score HUD hook */

static void bar_rect(IDirect3DDevice8 *dev, int x0, int y0, int x1, int y1, D3DCOLOR c)
{
    D3DRECT r = { 640 - y1, x0, 640 - y0, x1 };
    IDirect3DDevice8_Clear(dev, 1, &r, D3DCLEAR_TARGET, c, 1.0f, 0);
}

static void bar_draw(IDirect3DDevice8 *dev)
{
    int left;
    if (g_bar <= 0) return;
    g_bar--;                                             /* gone when the HUD is no longer drawn */
    left = 300 - *(volatile int *)0x63EFB4;              /* the multiplier's frame counter */
    if (left < 0) left = 0;
    if (left > 300) left = 300;
    bar_rect(dev, 10, 145, 134, 155, D3DCOLOR_XRGB(0, 0, 0));
    bar_rect(dev, 11, 146, 133, 154, D3DCOLOR_XRGB(70, 20, 10));
    if (left) bar_rect(dev, 12, 147, 12 + (120 * left + 299) / 300, 153, D3DCOLOR_XRGB(255, 190, 30));
}

static HRESULT STDMETHODCALLTYPE hPresent(IDirect3DDevice8 *dev, const RECT *src, const RECT *dst, HWND wnd, const RGNDATA *rgn)
{
    bar_draw(dev);
    if (g_rotwnd && rot_blit(dev)) { frame_limit(); return D3D_OK; }       // turned and drawn on the window instead of presenting
    draw_scanlines(dev);
    if (gpu_blit(dev)) { frame_limit(); return D3D_OK; }
    const HRESULT hr = oPresent(dev, src, dst, wnd, rgn);
    frame_limit();
    return hr;
}

static HRESULT STDMETHODCALLTYPE hReset(IDirect3DDevice8 *dev, D3DPRESENT_PARAMETERS *pp)
{
    gpu_release();                      // default-pool objects must be gone before a Reset
    make_windowed(pp, pp->hDeviceWindow);
    return oReset(dev, pp);
}

static HRESULT STDMETHODCALLTYPE hCreateDevice(IDirect3D8 *d3d, UINT ad, D3DDEVTYPE type, HWND focus,
                                               DWORD flags, D3DPRESENT_PARAMETERS *pp, IDirect3DDevice8 **out)
{
    logf_("d3d: CreateDevice %ux%u fmt %d windowed %d\n", pp->BackBufferWidth, pp->BackBufferHeight,
          pp->BackBufferFormat, pp->Windowed);
    make_windowed(pp, pp->hDeviceWindow ? pp->hDeviceWindow : focus);
    HRESULT hr = oCreateDevice(d3d, AD(ad), type, focus, flags, pp, out);
    logf_("d3d: CreateDevice -> %08lX\n", (unsigned long)hr);
    if (SUCCEEDED(hr)) { HWND w = pp->hDeviceWindow ? pp->hDeviceWindow : focus; if (w) SetForegroundWindow(w); }   /* a game restarted by EXIT(RESET) must get the keyboard */
    if (SUCCEEDED(hr) && *out && !oReset) {
        oReset = (Reset_t)(*out)->lpVtbl->Reset;
        patch_ptr((void **)&(*out)->lpVtbl->Reset, (void *)hReset);
    }
    if (SUCCEEDED(hr) && *out && !oPresent) {
        oPresent = (Present_t)(*out)->lpVtbl->Present;
        patch_ptr((void **)&(*out)->lpVtbl->Present, (void *)hPresent);
        if (g_scan) logf_("scanlines: on, strength %d, every %g px, %s\n", g_scan_str, g_scan_gap, g_scan_vert ? "vertical" : "horizontal");
    }
    return hr;
}

static IDirect3D8 *WINAPI hDirect3DCreate8(UINT sdk)
{
    IDirect3D8 *d = oDirect3DCreate8(sdk);
    if (d && !oCreateDevice) {
        g_d3d = d;
        oCreateDevice = (CreateDevice_t)d->lpVtbl->CreateDevice;
        oGetAdapterModeCount = (GetAdapterModeCount_t)d->lpVtbl->GetAdapterModeCount;
        oEnumAdapterModes = (EnumAdapterModes_t)d->lpVtbl->EnumAdapterModes;
        choose_monitor(d);
        oGetAdapterIdentifier = (GetAdapterIdentifier_t)d->lpVtbl->GetAdapterIdentifier;
        oGetAdapterDisplayMode = (GetAdapterDisplayMode_t)d->lpVtbl->GetAdapterDisplayMode;
        oCheckDeviceType = (CheckDeviceType_t)d->lpVtbl->CheckDeviceType;
        oCheckDeviceFormat = (CheckDeviceFormat_t)d->lpVtbl->CheckDeviceFormat;
        oCheckDeviceMultiSampleType = (CheckDeviceMultiSampleType_t)d->lpVtbl->CheckDeviceMultiSampleType;
        oCheckDepthStencilMatch = (CheckDepthStencilMatch_t)d->lpVtbl->CheckDepthStencilMatch;
        oGetDeviceCaps = (GetDeviceCaps_t)d->lpVtbl->GetDeviceCaps;
        patch_ptr((void **)&d->lpVtbl->GetAdapterIdentifier, (void *)hGetAdapterIdentifier);
        patch_ptr((void **)&d->lpVtbl->GetAdapterDisplayMode, (void *)hGetAdapterDisplayMode);
        patch_ptr((void **)&d->lpVtbl->CheckDeviceType, (void *)hCheckDeviceType);
        patch_ptr((void **)&d->lpVtbl->CheckDeviceFormat, (void *)hCheckDeviceFormat);
        patch_ptr((void **)&d->lpVtbl->CheckDeviceMultiSampleType, (void *)hCheckDeviceMultiSampleType);
        patch_ptr((void **)&d->lpVtbl->CheckDepthStencilMatch, (void *)hCheckDepthStencilMatch);
        patch_ptr((void **)&d->lpVtbl->GetDeviceCaps, (void *)hGetDeviceCaps);
        patch_ptr((void **)&d->lpVtbl->CreateDevice, (void *)hCreateDevice);
        patch_ptr((void **)&d->lpVtbl->GetAdapterModeCount, (void *)hGetAdapterModeCount);
        patch_ptr((void **)&d->lpVtbl->EnumAdapterModes, (void *)hEnumAdapterModes);
    }
    return d;
}

/* ================================================================== */
/* IAT patching                                                        */
/* ================================================================== */
static int hook_iat(HMODULE mod, const char *dll, const char *fn, void *hook, void **orig)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return 0;
    for (IMAGE_IMPORT_DESCRIPTOR *imp = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); imp->Name; imp++) {
        if (lstrcmpiA((char *)(base + imp->Name), dll)) continue;
        IMAGE_THUNK_DATA *names = (IMAGE_THUNK_DATA *)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        IMAGE_THUNK_DATA *addrs = (IMAGE_THUNK_DATA *)(base + imp->FirstThunk);
        for (; names->u1.AddressOfData; names++, addrs++) {
            if (IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal)) continue;
            IMAGE_IMPORT_BY_NAME *ibn = (IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData);
            if (strcmp((char *)ibn->Name, fn)) continue;
            if (orig) *orig = (void *)addrs->u1.Function;
            patch_ptr((void **)&addrs->u1.Function, hook);
            return 1;
        }
    }
    return 0;
}

/* EXIT(RESET) in the test menu: the game posts WM_CLOSE to its own window, then quits. On the real
 * machine that reboots the PC back into the boot menu; here we start the game again instead. */
typedef BOOL (WINAPI *PostMessageA_t)(HWND, UINT, WPARAM, LPARAM);
typedef VOID (WINAPI *ExitProcess_t)(UINT);
static PostMessageA_t oPostMessageA;
static ExitProcess_t oExitProcess;
static volatile LONG g_restart;
static BOOL WINAPI hPostMessageA(HWND h, UINT m, WPARAM w, LPARAM l)
{
    if (m == WM_CLOSE) { g_restart = 1; logf_("game requested close: will restart\n"); }
    return oPostMessageA(h, m, w, l);
}
static VOID WINAPI hExitProcess(UINT code)
{
    if (g_restart) {
        STARTUPINFOA si; PROCESS_INFORMATION pi;
        char exe[MAX_PATH];
        memset(&si, 0, sizeof si); si.cb = sizeof si;
        GetModuleFileNameA(NULL, exe, sizeof exe);
        timeEndPeriod(1);
        AllowSetForegroundWindow((DWORD)-1);
        if (CreateProcessA(exe, GetCommandLineA(), NULL, NULL, FALSE, 0, NULL, g_dir, &si, &pi)) {
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
    }
    oExitProcess(code);
}

#define HOOK(dll, name) do { \
        if (!hook_iat(exe, dll, #name, (void *)h##name, (void **)&o##name)) logf_("hook %s!%s: not found\n", dll, #name); \
    } while (0)
#define HOOKN(dll, name) do { \
        if (!hook_iat(exe, dll, #name, (void *)h##name, NULL)) logf_("hook %s!%s: not found\n", dll, #name); \
    } while (0)

/* ================================================================== */
/* Multiplier readout                                                   */
/* ================================================================== */
/* While a multiplier is up, the shim prints it under the life icons. The game's score HUD (0x4A38B0, called once a frame from 0x4A4E5B) is called first, then the
 * number is printed; it is drawn right after the HUD's own font. game.exe on disk is untouched. */
typedef void (__attribute__((thiscall)) *Hud_t)(void *hud);
typedef void (__attribute__((thiscall)) *FontPos_t)(void *self, float x, float y, float z);
typedef void (__attribute__((thiscall)) *FontColor_t)(void *self, float r, float g, float b, float a);
typedef void (__attribute__((cdecl)) *FontPrint_t)(void *self, const char *fmt, ...);
#define HMR_MULT     (*(volatile int *)0x63EFC4)

typedef void (__attribute__((thiscall)) *FontInit_t)(void *self);
typedef void (__attribute__((thiscall)) *FontSheet_t)(void *self, const void *sheet, int arg);

/* "xN" in the graphics of the pop-ups shown over killed enemies (their draw is 0x48BB70): a font object of
 * the same class, the same three glyph sizes (up to 4, up to 9, above) and tint; ':' is the "x" glyph */
static DWORD g_mfont[0x200 / 4];
static int g_mshow;                      /* the "xN" is up: draw it */

/* The print calls only fill a font's buffer; the game draws it later with the font's vtable +0x18. The HUD
 * font gets a copy of its vtable with that one entry wrapped, so the "xN" is drawn right after it. */
static void *g_orig_draw, *g_hudvt[32];
static void __attribute__((thiscall)) hudfont_draw(void *self)
{
    ((FontInit_t)g_orig_draw)(self);
    if (g_mshow) ((FontInit_t)(*(void ***)g_mfont)[0x18 / 4])(g_mfont);
}
static void hudfont_wrap(void *font)
{
    void **vt = *(void ***)font;
    if (vt == g_hudvt) return;
    memcpy(g_hudvt, vt, 24 * sizeof *vt);
    g_orig_draw = vt[0x18 / 4];
    g_hudvt[0x18 / 4] = (void *)hudfont_draw;
    *(void ***)font = g_hudvt;
}

static void mult_print(int mult, float x, float y)
{
    void *font = g_mfont;
    static int made;
    const void *sheet = (const void *)(ULONG_PTR)(0x56A518 + 16 * (mult <= 4 ? 0 : mult <= 9 ? 1 : 2));
    void **vt;

    if (!made) { ((FontInit_t)0x485770)(font); made = 1; }
    vt = *(void ***)font;
    ((FontSheet_t)vt[0x1C / 4])(font, sheet, 0x10);
    ((FontColor_t)vt[0x40 / 4])(font, 1.0f, 0.85f, 0.0f, 1.0f);
    ((FontPos_t)vt[0x2C / 4])(font, x, y, 0.0f);
    ((FontPrint_t)vt[0x44 / 4])(font, ":%d", mult);
}

static void __attribute__((thiscall)) hud_hook(void *hud)
{
    int mult = HMR_MULT;
    void *font = (char *)hud + 0x1BC;

    ((Hud_t)0x4A38B0)(hud);
    g_mshow = mult > 0;
    g_bar = g_mshow ? 2 : 0;
    if (!g_mshow) return;
    hudfont_wrap(font);
    mult_print(mult, -230.0f, -222.0f);
}

static void hud_init(void)
{
    BYTE *site = (BYTE *)0x4A4E5B;
    DWORD old, rel;
    if (site[0] != 0xE8 || *(DWORD *)(site + 1) != (DWORD)(0x4A38B0 - 0x4A4E60)) {
        logf_("hud: the score HUD call is not as expected, no multiplier readout\n");
        return;
    }
    rel = (DWORD)((ULONG_PTR)hud_hook - 0x4A4E60);
    if (!VirtualProtect(site + 1, 4, PAGE_EXECUTE_READWRITE, &old)) return;
    memcpy(site + 1, &rel, 4);
    VirtualProtect(site + 1, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, 5);
}

static void install(void)
{
    HMODULE exe = GetModuleHandleA(NULL);
    char *slash;

    GetModuleFileNameA(exe, g_dir, sizeof g_dir);
    if ((slash = strrchr(g_dir, '\\'))) slash[1] = 0;
    snprintf(g_ini, sizeof g_ini, "%shomura_shim.ini", g_dir);
    snprintf(g_savedir, sizeof g_savedir, "%ssave\\", g_dir);
    CreateDirectoryA(g_savedir, NULL);

    if (GetFileAttributesA(g_ini) == INVALID_FILE_ATTRIBUTES) {
        FILE *f = fopen(g_ini, "wb");
        if (f) { fwrite(DEFAULT_INI, 1, sizeof DEFAULT_INI - 1, f); fclose(f); }
    }
    if (ini_int("Debug", "Log", 0)) {            /* logging is off unless asked for: no log file is created */
        char logpath[MAX_PATH];
        snprintf(logpath, sizeof logpath, "%shomura_shim.log", g_dir);
        g_log = fopen(logpath, "w");
    }
    g_windowed = ini_int("Video", "Windowed", 1);
    g_exclusive = !g_windowed && ini_int("Video", "Exclusive", 0) != 0;
    g_rot = ini_int("Video", "TateMode", 1) ? 0 : 90;     /* 0 = turned upright, 1 = as drawn, for a turned monitor */
    g_winscale = ini_int("Video", "WindowScale", 1);
    g_smooth   = ini_int("Video", "Smoothing", 0) != 0;
    g_logjvs   = ini_int("Debug", "LogJVS", 0);
    g_forcetest = ini_int("Debug", "ForceTest", 0);
    g_testen   = ini_int("Game", "TestMenuLanguage", 1) != 0;
    g_swap     = ini_int("Pad", "SwapPlayers", 0) ? 1 : 0;
    g_fps      = ini_int("Video", "FrameRate", 60);
    g_scan     = ini_int("Video", "Scanlines", 0);
    g_scan_str = ini_int("Video", "ScanlineStrength", 50);
    g_scan_gap = ini_float("Video", "ScanlineSpacing", 2.0);
    g_scan_thick = ini_float("Video", "ScanlineThickness", 1.0);
    g_scan_vert = ini_int("Video", "ScanlineDirection", 0) != 0;
    if (g_scan_gap < 1.0 || g_scan_gap > 64.0) {
        const double fix = g_scan_gap < 1.0 ? 1.0 : 64.0;
        logf_("scanlines: ScanlineSpacing %g is outside 1-64, using %g\n", g_scan_gap, fix);
        g_scan_gap = fix;
    }
    if (g_scan_thick <= 0.0) g_scan = 0;                         // ScanlineThickness=0: no dark lines at all
    if (g_scan_thick > g_scan_gap - 0.1) {
        logf_("scanlines: ScanlineThickness %g is too big for ScanlineSpacing %g, using %g (raise the spacing for thicker lines)\n", g_scan_thick, g_scan_gap, g_scan_gap - 0.1);
        g_scan_thick = g_scan_gap - 0.1;
    }
    if (g_scan_str > 100) g_scan_str = 100;
    timeBeginPeriod(1);          /* 1 ms timer: Sleep(1) really sleeps 1 ms, not up to 15, for input polling and the frame limiter */
    g_gamepid  = GetCurrentProcessId();
    load_input_config();
    hud_init();
    /* joystick scan is deferred to the first input poll: WinMM joy* calls are not safe under the loader lock in DllMain */
    g_joyid[0] = g_joyid[1] = (UINT)-1; g_joyscan = GetTickCount() - 10000;
    logf_("homura_shim: dir %s, save %s, windowed %d, exclusive %d\n", g_dir, g_savedir, g_windowed, g_exclusive);

    HOOK("KERNEL32.dll", CreateFileA);
    HOOK("KERNEL32.dll", WriteFile);
    HOOK("KERNEL32.dll", ReadFile);
    HOOK("KERNEL32.dll", CloseHandle);
    HOOK("KERNEL32.dll", DeleteFileA);
    HOOKN("USER32.dll", SetCursorPos);
    HOOKN("USER32.dll", ShowCursor);
    HOOKN("USER32.dll", ChangeDisplaySettingsA);
    HOOKN("KERNEL32.dll", SetupComm);
    HOOKN("KERNEL32.dll", GetCommState);
    HOOKN("KERNEL32.dll", SetCommState);
    HOOKN("KERNEL32.dll", SetCommMask);
    HOOKN("KERNEL32.dll", GetCommTimeouts);
    HOOKN("KERNEL32.dll", SetCommTimeouts);
    HOOKN("KERNEL32.dll", EscapeCommFunction);
    HOOKN("KERNEL32.dll", GetCommModemStatus);
    HOOKN("KERNEL32.dll", ClearCommError);
    HOOK("USER32.dll", PostMessageA);
    HOOK("KERNEL32.dll", ExitProcess);
    HOOK("d3d8.dll", Direct3DCreate8);
}

/* ================================================================== */
/* dsound proxy                                                        */
/* ================================================================== */
typedef HRESULT (WINAPI *DSCreate_t)(const GUID *, void **, IUnknown *);
static DSCreate_t pRealDSCreate;

__declspec(dllexport) HRESULT WINAPI DirectSoundCreate(const GUID *guid, void **out, IUnknown *outer)
{
    if (!pRealDSCreate) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, sizeof path);   /* SysWOW64 for this 32-bit process */
        strcat(path, "\\dsound.dll");
        HMODULE real = LoadLibraryA(path);
        if (real) pRealDSCreate = (DSCreate_t)GetProcAddress(real, "DirectSoundCreate");
        if (!pRealDSCreate) return E_FAIL;
    }
    return pRealDSCreate(guid, out, outer);
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID res)
{
    (void)res;
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        InitializeCriticalSection(&g_logcs);
        InitializeCriticalSection(&g_jvscs);
        install();
    }
    return TRUE;
}
