// Simple firmware for Tang Atari 800
// Adapted from SNESTang firmware for Atari 800 core
// Nand2mario & Google DeepMind team, 2026

#include <stdbool.h>
#include "picorv32.h"
#include "fatfs/ff.h"
#include "firmware.h"
#include "pbi_disk.h"     // the ROM of the PBI disk (fast sector reads, see pbi_poll)
#include "xex_loader.h"   // 6502 binary-load boot loader image (virtual D1: disk)

// Altirra 850 R: handler + relocator (as served by FujiNet). Too big to embed in
// BSRAM, so — like FujiNet — they live on the SD card and are streamed on demand
// during the coldstart bootstrap. Fixed sizes (the exact Altirra binaries).
#define R850_RELOCATOR_SIZE 341
#define R850_HANDLER_SIZE   1281
#define R850_RELOCATOR_PATH "/PC/850REL.BIN"
#define R850_HANDLER_PATH   "/PC/850HAND.BIN"

uint32_t CORE_ID;

void uart_keyboard_poll(void);
static void bridge_poll(void);   // serial bridge servicing (defined below)
static void bridge_putc(uint8_t c);  // raw serial TX (defined below)
extern int bridge_quiet;         // transfers own the serial TX channel (defined below)


#define OPTION_FILE "/atari.ini"
#define OPTION_INVALID 2

int option_arrow_joystick = 0;              // 1 = arrow keys drive Joystick 1 (Left-Alt = fire)
int option_scanline_level = 0;              // 0=off,1=25%,2=50%,3=75% scanline brightness
int option_h_offset = 0;                    // horizontal pan: capture-skip pixels (0..48)
int option_stereo = 0;                      // 1 = dual-POKEY stereo (POKEY2 @ $D210 -> right); default mono
int option_kbd_layout = 0;                  // 0 = Atari-positional keys (default), 1 = US-PC symbolic
int option_modem  = 0;                      // 1 = answer the coldstart R: handler poll (BobTerm/850
                                            // modem over USB-C). DEFAULT OFF: when off the firmware
                                            // stays SILENT to the OS poll, so a normal gaming boot is
                                            // byte-for-byte unchanged (no handler install, no boot
                                            // delay, no MEMLO/RAM loss, no SD dependency).

// Atari RAM size choices offered in OSD Options. code = core RAM_SELECT (RAMBO
// variants); kb = label/persisted value. Index 0 (128 KB) is the default.
static const struct { unsigned char code; int kb; } ram_opts[] = {
    {1, 128}, {3, 320}, {5, 576}, {6, 1088}
};
#define N_RAM_OPTS 4
int option_ram_idx = 0;                      // index into ram_opts; 0 = 128 KB (default)

int option_boot_ash = 0;                     // OSD Options "Boot: BASIC/ASH" = atari.ini boot=ash.
                                             // 1 = /ASH.CAR is the DEFAULT CARTRIDGE: loaded at
                                             // power-on and whenever a cold boot finds the cart
                                             // slot empty (see load_default_cart). Default OFF =
                                             // power-on READY, byte-for-byte as before.
#define ASH_CART_FILE "/ASH.CAR"
char mounted_cart_name[16] = "None";         // OSD "Cart:" line
int mount_silent = 0;                        // boot-time/bridge automount: no interactive popups
uint8_t  sd_rw = 0;                          // ASH phase 2b: per-session SD write gate (XIO 48);
                                             // cleared on every cold boot (load_system_roms)
uint32_t cart_sclust = 0;                    // FAT start cluster of the attached cart image (guard)

// Push the input-related options into the hardware config register (0xA4):
// bit 8 = USB-host-keyboard enable (permanently 0: keyboard is UART/CH9350 only),
// bit 9 = arrow-keys-as-joystick mode.
static inline void apply_input_options(void) {
    reg_virt_kbd_1 = (option_arrow_joystick ? 0x200 : 0x000);
}

// The PBI disk (OSD Options "Fast disk", atari.ini fastdisk=, default on): the OS's sector
// reads without the serial transfer (pbi_poll). pbi_on follows the option only while the
// core is held in reset (load_system_roms): the OS finds the device at its start and would
// call into the math pack if the device went away under it.
int option_fastdisk = 1;
static uint8_t pbi_on, pbi_done;
uint16_t pbi_count;

// Push video options into the hardware config registers.
static inline void apply_video_options(void) {
    reg_video_opts = (option_scanline_level & 0x3)  // 0x B4 [1:0] scanline level
                   | ((option_stereo & 1) << 2)     //      [2]   dual-POKEY stereo enable
                   | ((option_kbd_layout & 1) << 3) //      [3]   keyboard: PC symbolic layout
                   | (pbi_on << 4);                 //      [4]   the PBI disk present
    reg_h_offset   = option_h_offset & 0xFF;        // 0x B8 [7:0] horizontal position
}

// RAM size only takes effect when the core boots, so this is written before the
// core is released at boot and again inside cold_boot_atari() (RAM changes in the
// OSD cold-boot the machine). 0x BC [2:0] = core RAM_SELECT.
static inline void apply_machine_options(void) {
    reg_ram_select = ram_opts[option_ram_idx].code;
}

char load_fname[512];

FATFS fs;

#define PAGESIZE 24
#define TOPLINE 2
#define PWD_SIZE 256

char pwd[PWD_SIZE];		// total path length 255
// one page of file names to display
#define FNAME_W 28   // displayable name width (OSD row minus margins), incl. NUL
char file_names[PAGESIZE][FNAME_W];  // display name (long name, truncated to fit)
char file_alt[PAGESIZE][13];         // 8.3 short name — ALWAYS use this to open/navigate
                                     // (the display name may be truncated → not openable)
char file_dir[PAGESIZE];
int file_sizes[PAGESIZE];
int file_len;		// number of files on this page

// ATR Disk Emulator state
#define ATR_DRIVES 4            // D1:-D4: (0x31-0x34); D3/D4 have no menu UI —
                                // they are config/bridge-managed (hdd= auto-mount)
FIL atr_file[ATR_DRIVES];
bool atr_mounted[ATR_DRIVES] = {false, false, false, false};
bool atr_readonly[ATR_DRIVES] = {false, false, false, false};  // write-open failed even after AM_RDO strip
uint16_t atr_sector_size[ATR_DRIVES] = {128, 128, 128, 128};
// Byte offset of sector 1 in the image: 16 for .atr (header), 0 for raw .xfd.
uint16_t atr_hdr_off[ATR_DRIVES] = {16, 16, 16, 16};
// DD images come in two layouts: standard packs boot sectors 1-3 as 128 B
// (data area at +384); "full-boot" stores them as 256-B slots (MyDOS images in
// the wild use this). Detected at mount; wrong guess = sectors 4+ off by 384.
bool atr_dd_fullboot[ATR_DRIVES] = {false, false, false, false};

// XEX (Atari binary executable) state — served as a virtual bootable disk on D1:
// only. When xex_active, D1: STATUS/READ are answered from the baked-in 6502 boot
// loader (sectors 1..XEX_BLDCNT) + the raw .xex file bytes (XEX_FIRSTSEC..).
bool     xex_active = false;
FIL      xex_file;
uint32_t xex_len = 0;

static uint8_t sio_sector_buf[256];
static uint8_t sio_cmd_buf[5];
static int     sio_cmd_idx = 0;
static uint32_t sio_cmd_timeout = 0;   // millis timestamp of first byte in current frame

// SIO Diagnostics variables
uint8_t dbg_last_sio_cmd = 0;
uint16_t dbg_last_sio_sector = 0;
int dbg_last_sio_status = 0;
uint32_t dbg_sio_err_count = 0;
// (2026-10-13: the never-displayed SIO counters / command history / rx capture
// buffers were removed for image size — only the four shown on the OSD triage
// line and in bridge STATUS remain.)
// TX-line diagnostics, latched while the core is running (sampled in main loop):
uint8_t  dbg_tx_pe_prev   = 0;   // last pokey tick-counter value seen
uint8_t  dbg_tx_pe_moved  = 0;   // POKEY_ENABLE counter ever advanced (TX clock alive)
uint8_t  dbg_tx_line_hi   = 0;   // transmit line (p2s) ever observed HIGH (idle)
uint8_t  dbg_tx_fifo_empty= 0;   // TX FIFO ever observed empty
uint8_t  dbg_tx_state_or  = 0;   // OR of all p2s_state values seen

void sio_txdiag_sample(void) {
    uint32_t d = reg_sio_txdiag;
    uint8_t pe = (d >> 8) & 0xFF;
    if (pe != dbg_tx_pe_prev) { dbg_tx_pe_moved = 1; dbg_tx_pe_prev = pe; }
    if ((d >> 1) & 1) dbg_tx_line_hi = 1;     // p2s transmit line high (idle)
    if ((d >> 2) & 1) dbg_tx_fifo_empty = 1;  // fifo_tx_empty
    dbg_tx_state_or |= (d >> 4) & 0xF;        // p2s_state
}

// --- Frame-rate / lines-per-frame measurement (reads hardware reg_video_diag,
//     NOT SDRAM -> reliable, no arbiter starvation, no hang) ---
uint32_t dbg_frame_rate = 0;          // measured Atari frames/sec (~60 = correct NTSC)
uint32_t dbg_lines_per_frame = 0;     // scanlines per frame (~262 = correct NTSC)
static uint32_t fr_last_cycle = 0;
static uint16_t fr_last_vs = 0;

void frame_rate_sample(void) {
    uint32_t now = reg_cycle;
    if ((uint32_t)(now - fr_last_cycle) >= 27000000u) { // ~1 second at 27 MHz
        uint32_t vd = reg_video_diag;
        uint16_t vs = (uint16_t)(vd & 0xFFFF);          // free-running frame counter
        dbg_lines_per_frame = (vd >> 16) & 0xFFFF;      // latched lines/frame
        if (fr_last_cycle != 0) {
            uint32_t dc  = now - fr_last_cycle;
            uint16_t dvs = vs - fr_last_vs;             // frames elapsed
            dbg_frame_rate = (dvs * 2700000u) / (dc / 10u);
        }
        fr_last_cycle = now;
        fr_last_vs    = vs;
    }
}

// Install a self-contained 6502 stub into Atari RAM page 6 ($0600) that fills in
// the Device Control Block for a D1: STATUS command and calls SIOV. Lets the SIO
// response test be just  X=USR(1536)  in BASIC instead of ~15 POKE lines.
// Atari RAM is memory-mapped to the firmware at 0x00200000 (same base the menu
// uses for COLDST $0244), so $0600 -> 0x00200600. Page 6 is free RAM that the OS
// and BASIC do not clear after boot, so the stub persists once written.
void install_sio_test_stub(void) {
    static const uint8_t stub[] = {
        0x68,                        // PLA            ; discard USR arg-count byte
        0xA9,0x31, 0x8D,0x00,0x03,   // LDA #$31 : STA $0300  DDEVIC = D1:
        0xA9,0x01, 0x8D,0x01,0x03,   // LDA #$01 : STA $0301  DUNIT  = 1
        0xA9,0x53, 0x8D,0x02,0x03,   // LDA #$53 : STA $0302  DCOMND = Status
        0xA9,0x40, 0x8D,0x03,0x03,   // LDA #$40 : STA $0303  DSTATS = read
        0xA9,0x00, 0x8D,0x04,0x03,   // LDA #$00 : STA $0304  DBUFLO = 0
        0xA9,0x07, 0x8D,0x05,0x03,   // LDA #$07 : STA $0305  DBUFHI = 7  -> $0700
        0xA9,0x0F, 0x8D,0x06,0x03,   // LDA #$0F : STA $0306  DTIMLO = 15
        0xA9,0x04, 0x8D,0x08,0x03,   // LDA #$04 : STA $0308  DBYTLO = 4
        0xA9,0x00, 0x8D,0x09,0x03,   // LDA #$00 : STA $0309  DBYTHI = 0
        0xA9,0x00, 0x8D,0x0A,0x03,   // LDA #$00 : STA $030A  DAUX1  = 0
        0x8D,0x0B,0x03,              //            STA $030B  DAUX2  = 0 (A still 0)
        0x20,0x59,0xE4,              // JSR $E459  SIOV
        0x60                         // RTS
    };
    volatile uint8_t *ram = (volatile uint8_t *)(0x00200000u + 0x0600u);
    for (unsigned i = 0; i < sizeof(stub); i++) ram[i] = stub[i];
}

// Full-width inverse bar (title at row 1, footer at row 26): left text at col 1,
// right text right-aligned at col 30. Uses the textdisp inverse attribute (char bit 7).
void bar_row(int row, const char *left, const char *right) {
    print_inv = 1;
    cursor(0, row);
    for (int i = 0; i < 32; i++) putchar(' ');
    if (left)  { cursor(1, row); print((char *)left); }
    if (right) { int n = strlen(right); cursor(31 - n, row); print((char *)right); }
    print_inv = 0;
}

void status(char *msg) {
    cursor(0, 27);
    for (int i = 0; i < 32; i++)
        putchar(' ');
    cursor(2, 27);
    print(msg);
}

// show a pop-up message, press any key to discard (caller needs to redraw screen)
// msg: could be multi-line (separate with \n), max 10 lines
// center: whether to center the text
void message(char *msg, int center) {
    // count number of lines and max width
    int w[10], lines=10, maxw = 0;
    int len = strlen(msg);
    char *end = msg + len;
    char *sol = msg;
    for (int i = 0; i < 10; i++) {
        char *eol = strchr(sol, '\n');
        if (eol) { // found \n
            w[i] = min(eol - sol, 26);
            maxw = max(w[i], maxw);
            sol = eol+1;
        } else {
            w[i] = min(end - sol, 26);
            maxw = max(w[i], maxw);
            lines = i+1;
            break;
        }		
    }
    // draw a solid inverse panel (bar colour) with the text on it
    print_inv = 1;
    int y0 = 14 - ((lines + 2) >> 1);
    int y1 = y0 + lines + 2;
    int x0 = 16 - ((maxw + 2) >> 1);
    int x1 = x0 + maxw + 2;
    for (int y = y0; y < y1; y++)
        for (int x = x0; x < x1; x++) {
            cursor(x, y);
            putchar(' ');
        }
    // print text
    char *s = msg;
    for (int i = 0; i < lines; i++) {
        if (center)
            cursor(16-(w[i]>>1), y0+i+1);
        else
            cursor(x0+1, y0+i+1);
        while (*s != '\n' && *s != '\0') {
            putchar(*s);
            s++;
        }
        s++;
    }
    print_inv = 0;
    // wait for a keypress
    delay(300);
    for (;;) {
        int joy1, joy2;
        joy_get(&joy1, &joy2);
        if ((joy1 & 0x1) || (joy1 & 0x100) || (joy2 & 0x1) || (joy2 & 0x100))
            break;
        bridge_poll();
    }
    delay(300);
}

// return 0: success, 1: no option file found, 2: option file corrupt,
// -1: transient SD/FS error (card not ready / disk error) -> caller should retry.
// The distinction matters at boot: load_option() is the FIRST real SD access (f_mount
// is lazy), so a mid-state card (common after a warm S1 reset) makes f_open fail. A
// genuinely-absent file (FR_NO_FILE, first run) must NOT trigger a retry storm.
int load_option()  {
    FIL f;
    int r = 0;
    char buf[1024];
    char *line, *key, *value;
    FRESULT fr = f_open(&f, OPTION_FILE, FA_READ);
    if (fr != FR_OK)
        return (fr == FR_NO_FILE || fr == FR_NO_PATH) ? 1 : -1;
    while (f_gets(buf, 1024, &f)) {
        line = trimwhitespace(buf);
        if (line[0] == '\0' || line[0] == '[' || line[0] == ';' || line[0] == '#')
            continue;
        // find '='
        char *s = strchr(line, '=');
        if (!s) {
            r = OPTION_INVALID;
            goto load_option_close;
        }
        *s='\0';
        key = trimwhitespace(line);
        value = trimwhitespace(s+1);
        uart_printf("key=%s, value=%s\n", key, value);

        if (strcmp(key, "joystick") == 0) {
            option_arrow_joystick = (atoi(value) != 0);
        }
        if (strcmp(key, "scanlines") == 0) {
            option_scanline_level = atoi(value) & 0x3;
        }
        if (strcmp(key, "hpos") == 0) {
            int v = atoi(value);
            if (v < 0) v = 0;
            if (v > 48) v = 48;
            option_h_offset = v;
        }
        if (strcmp(key, "stereo") == 0) {
            option_stereo = (atoi(value) != 0);
        }
        if (strcmp(key, "modem") == 0) {
            option_modem = (atoi(value) != 0);
        }
        if (strcmp(key, "fastdisk") == 0) {
            option_fastdisk = (atoi(value) != 0);
        }
        if (strcmp(key, "kbdlayout") == 0) {
            option_kbd_layout = (atoi(value) != 0);
        }
        if (strcmp(key, "boot") == 0) {
            option_boot_ash = (strcmp(value, "ash") == 0);   // anything else = basic
        }
        if (strcmp(key, "ram") == 0) {
            int kb = atoi(value);
            option_ram_idx = 0;   // default 128 KB if no match
            for (int i = 0; i < N_RAM_OPTS; i++)
                if (ram_opts[i].kb == kb) { option_ram_idx = i; break; }
        }
    }

load_option_close:
    f_close(&f);
    return r;
}

// return 0: success, 1: cannot save. EVERY f_puts is checked (a half-written file is
// worse than none — it loads back as defaults for the missing keys), and so is f_close:
// FatFs buffers the last sector, so a card write error often surfaces only on close. The
// caller reports the failure to the user; we only mark the file hidden once it is whole.
int save_option() {
    FIL f;
    int err = 0;
    if (f_open(&f, OPTION_FILE, FA_READ | FA_WRITE | FA_CREATE_ALWAYS))
        return 1;

    err |= (f_puts("joystick=", &f) < 0);
    err |= (f_puts(option_arrow_joystick ? "1\n" : "0\n", &f) < 0);

    err |= (f_puts("scanlines=", &f) < 0);
    { char s[2] = { (char)('0' + (option_scanline_level & 0x3)), 0 }; err |= (f_puts(s, &f) < 0); }
    err |= (f_puts("\n", &f) < 0);

    err |= (f_puts("hpos=", &f) < 0);
    { char s[4]; int n = option_h_offset, k = 0;
      if (n >= 10) s[k++] = '0' + (n / 10);
      s[k++] = '0' + (n % 10); s[k] = 0; err |= (f_puts(s, &f) < 0); }
    err |= (f_puts("\n", &f) < 0);

    err |= (f_puts("stereo=", &f) < 0);
    err |= (f_puts(option_stereo ? "1\n" : "0\n", &f) < 0);

    err |= (f_puts("modem=", &f) < 0);
    err |= (f_puts(option_modem ? "1\n" : "0\n", &f) < 0);

    err |= (f_puts("fastdisk=", &f) < 0);
    err |= (f_puts(option_fastdisk ? "1\n" : "0\n", &f) < 0);

    err |= (f_puts("kbdlayout=", &f) < 0);
    err |= (f_puts(option_kbd_layout ? "1\n" : "0\n", &f) < 0);

    err |= (f_puts("boot=", &f) < 0);
    err |= (f_puts(option_boot_ash ? "ash\n" : "basic\n", &f) < 0);

    err |= (f_puts("ram=", &f) < 0);
    { char s[6]; int n = ram_opts[option_ram_idx].kb, k = 0, d = 1000;
      while (d > n && d > 1) d /= 10;
      while (d >= 1) { s[k++] = '0' + (n / d) % 10; d /= 10; }
      s[k] = 0; err |= (f_puts(s, &f) < 0); }
    err |= (f_puts("\n", &f) < 0);

    if (f_close(&f) != FR_OK)        // flushes the final sector — write errors land here
        err = 1;
    if (err)
        return 1;

    f_chmod(OPTION_FILE, AM_HID, AM_HID);
    return 0;
}

// starting from `start`, load `len` file names into file_names, file_dir. 
// *count is set to number of all valid entries and `file_len` is
// set to valid entries on this page.
// return: 0 if successful
int load_dir(char *dir, int start, int len, int *count, int carts) {
    DEBUG("load_dir: %s, start=%d, len=%d\n", dir, start, len);
    int cnt = 0;
    DIR d;
    file_len = 0;
    if (f_opendir(&d, dir) != 0) {
        extern int sd_initialized;
        sd_initialized = 0;
        if (f_opendir(&d, dir) != 0) {
            return -1;
        }
    }
    // an entry to return to parent dir or main menu 
    int is_root = dir[1] == '\0';
    if (start == 0 && len > 0) {
        if (is_root) {
            strncpy(file_names[0], "<< Back", FNAME_W);
            file_dir[0] = 0;
        } else {
            strncpy(file_names[0], "..", FNAME_W);
            file_dir[0] = 1;
        }
        file_alt[0][0] = '\0';
        file_len++;
    }
    cnt++;

    // generate all file entries
    FILINFO fno;
    while (f_readdir(&d, &fno) == FR_OK) {
        if (fno.fname[0] == 0)
            break;
        if ((fno.fattrib & AM_HID) || (fno.fattrib & AM_SYS))
             // skip hidden and system files
            continue;
        
        int is_dir = (fno.fattrib & AM_DIR) != 0;
        int is_atr = 0;   // "selectable file" for the current browser context
        if (!is_dir) {
            char *ext = strrchr(fno.fname, '.');
            if (ext) {
                if (carts)
                    is_atr = (strcasecmp(ext, ".car") == 0 || strcasecmp(ext, ".rom") == 0);
                else
                    // disk browser lists .atr, raw .xfd, and .xex (binary executables)
                    is_atr = (strcasecmp(ext, ".atr") == 0 || strcasecmp(ext, ".xfd") == 0 ||
                              strcasecmp(ext, ".xex") == 0);
            }
        }

        // Print debug information to UART
        DEBUG("Found: '%s' (is_dir=%d, is_atr=%d, size=%d)\n", fno.fname, is_dir, is_atr, (int)fno.fsize);

        if (is_dir || is_atr) {
            if (cnt >= start && file_len < len) {
                strncpy(file_names[file_len], fno.fname, FNAME_W);
                file_names[file_len][FNAME_W-1] = '\0';
                // altname is empty when the name already fits 8.3 (fname IS the SFN)
                strncpy(file_alt[file_len], fno.altname[0] ? fno.altname : fno.fname, 13);
                file_alt[file_len][12] = '\0';
                file_dir[file_len] = is_dir;
                file_sizes[file_len] = fno.fsize;
                file_len++;
            }
            cnt++;
        }
    }
    f_closedir(&d);
    *count = cnt;
    DEBUG("load_dir: count=%d\n", cnt);
    return 0;
}

// ── Cartridge loading ────────────────────────────────────────────────────────
// The Atari core's CartLogic reads cart data from SDRAM; tang_top remaps those
// accesses into the 4 MB window at physical 0x400000-0x7FFFFF (= same address in
// the firmware's view, banks 2-3 pass through the iosys swap unchanged), so we just
// f_read the image straight into SDRAM there, set the mapper code in reg_cart_mode,
// and cold-boot. BASIC/OS were relocated out of this window (to 0x1F0000/0x1F4000).
#define CART_SDRAM_BASE 0x00400000u
#define CART_MAX_SIZE   0x00400000u

// CAR header type -> core CartLogic mode (see rtl/common/a8core/cart_logic.vhd).
// Pairs of {CAR type, mode}; unknown types are rejected with an error message.
static const uint8_t car_type_map[][2] = {
    {1,0x01},  {2,0x21},  {8,0x0D},  {9,0x0B},  {10,0x0A}, {11,0x08},
    {12,0x30}, {13,0x31}, {14,0x32}, {15,0x04}, {17,0x0C}, {21,0x14},
    {22,0x0E}, {23,0x33}, {24,0x34}, {25,0x35}, {26,0x28}, {27,0x29},
    {28,0x2A}, {29,0x2B}, {30,0x2C}, {31,0x2D}, {32,0x2E},
    {33,0x38}, {34,0x39}, {35,0x3A}, {36,0x3B}, {37,0x3C}, {38,0x3D}, // switchable XEGS
    {39,0x40},                                                        // Phoenix 8K
    {40,0x23}, {41,0x02}, {42,0x03}, {43,0x09}, {44,0x05}, {45,0x06},
    {46,0x12}, {50,0x45}, {51,0x46}, {52,0x47},                       // Turbosoft, Ultracart
    {54,0x24}, {55,0x25}, {56,0x26}, {57,0x16}, {58,0x17}, {59,0x15},
    {60,0x13}, {63,0x20}, {64,0x2F},                                  // MegaCart 4MB / 2MB
    {69,0x48}, {70,0x49},                                             // aDawliah 32/64K
    {75,0x10},
};

// returns 0 on success (reg_cart_mode set, data in SDRAM), nonzero on error
int load_cartridge(char *filepath) {
    FIL f;
    unsigned int br;
    int r = f_open(&f, filepath, FA_READ);
    if (r != FR_OK) {
        uart_printf("cart: open '%s' failed %d\n", filepath, r);
        if (!mount_silent) message("Cannot open cartridge", 1);
        return -1;
    }
    uint32_t fsize = f_size(&f);
    uint32_t sclust = f.obj.sclust;         // recorded for the write guard only on success
    uint32_t data_size = fsize;
    uint8_t mode = 0;
    uint32_t car_type = 0;                  // 0 = raw .rom (no header)

    char *ext = strrchr(filepath, '.');
    if (ext && strcasecmp(ext, ".car") == 0) {
        uint8_t hdr[16];
        if (f_read(&f, hdr, 16, &br) != FR_OK || br != 16 ||
            hdr[0] != 'C' || hdr[1] != 'A' || hdr[2] != 'R' || hdr[3] != 'T') {
            f_close(&f);
            if (!mount_silent) message("Not a valid .CAR file", 1);
            return -2;
        }
        car_type = ((uint32_t)hdr[4] << 24) | ((uint32_t)hdr[5] << 16) |
                   ((uint32_t)hdr[6] << 8)  |  (uint32_t)hdr[7];
        for (unsigned i = 0; i < sizeof(car_type_map)/2; i++)
            if (car_type_map[i][0] == car_type) { mode = car_type_map[i][1]; break; }
        if (mode == 0) {
            f_close(&f);
            uart_printf("cart: unsupported CAR type %d\n", (int)car_type);
            char m[40];
            strcpy(m, "Unsupported CAR type ");
            char *e = m + strlen(m);
            if (car_type >= 100) *e++ = '0' + (car_type / 100) % 10;
            if (car_type >= 10)  *e++ = '0' + (car_type / 10) % 10;
            *e++ = '0' + car_type % 10;
            *e = '\0';
            if (!mount_silent) message(m, 1);
            return -3;
        }
        data_size = fsize - 16;
    } else {
        // raw .rom dump: pick the mapper from the size
        switch (fsize) {
            case 2048:  mode = 0x16; break;
            case 4096:  mode = 0x17; break;
            case 8192:  mode = 0x01; break;
            case 16384: mode = 0x21; break;
            default:
                f_close(&f);
                if (!mount_silent) message("Raw .ROM must be 2/4/8/16K\nuse a .CAR instead", 1);
                return -4;
        }
    }
    if (data_size > CART_MAX_SIZE) {
        f_close(&f);
        if (!mount_silent) message("Cartridge too large (>4MB)\ndoes not fit 8MB SDRAM", 1);
        return -5;
    }

    status("Loading cartridge...");
    r = f_read(&f, (void *)CART_SDRAM_BASE, data_size, &br);
    f_close(&f);
    if (r != FR_OK || br != data_size) {
        uart_printf("cart: read failed %d (br=%d/%d)\n", r, (int)br, (int)data_size);
        if (!mount_silent) message("Cartridge read error", 1);
        return -6;
    }
    reg_cart_mode = mode;
    cart_sclust = sclust;                   // phase 2b guard: never write the attached image
    uart_printf("cart: '%s' loaded, %d bytes, CAR type %d, mode 0x%b\n", filepath, (int)data_size, car_type, mode);   // printf has no %u/%02x: %d + %b
    return 0;
}

int mount_atr(char *filepath, int slot) {
    if (atr_mounted[slot]) {
        f_close(&atr_file[slot]);
        atr_mounted[slot] = false;
    }
    if (slot == 0 && xex_active) {   // an ATR takes D1: back from a mounted XEX
        f_close(&xex_file);
        xex_active = false;
    }

    atr_readonly[slot] = false;
    int r = f_open(&atr_file[slot], filepath, FA_READ | FA_WRITE);
    if (r != FR_OK) {
        // Most common cause: FAT read-only attribute inherited from a PC copy.
        // Strip it and retry before giving up on write access.
        f_chmod(filepath, 0, AM_RDO);
        r = f_open(&atr_file[slot], filepath, FA_READ | FA_WRITE);
    }
    if (r != FR_OK) {
        // Fall back to read-only, but LOUDLY: the slot is flagged, the menu shows
        // "(RO)", STATUS reports write-protect, and writes return 'E' (error 144) —
        // never a silent mount whose writes then fail as a bare error 139.
        r = f_open(&atr_file[slot], filepath, FA_READ);
        if (r != FR_OK) {
            uart_printf("atr open %s %d\n", filepath, r);
            return r;
        }
        atr_readonly[slot] = true;
        uart_printf("atr RO\n");
    }

    // VOLUME-CORRUPTION GUARD: the same file open for WRITE on both slots is
    // illegal in FatFs with FF_FS_LOCK=0 (two FILs with divergent cluster/size
    // state write inconsistent FAT/dir updates -> can destroy the whole volume,
    // HW-confirmed 2026-07: SD card FAT wiped after same-ATR-on-D1+D2 testing).
    // Detect by start cluster and demote THIS mount to read-only.
    if (!atr_readonly[slot]) {
        for (int o = 0; o < ATR_DRIVES; o++) {
            if (o == slot || !atr_mounted[o]) continue;
            if (atr_file[slot].obj.sclust == atr_file[o].obj.sclust) {
                f_close(&atr_file[slot]);
                r = f_open(&atr_file[slot], filepath, FA_READ);
                if (r != FR_OK) return r;
                atr_readonly[slot] = true;
                break;
            }
        }
    }

    char *ext = strrchr(filepath, '.');
    if (ext && strcasecmp(ext, ".xfd") == 0) {
        // .xfd = raw sector dump, no header. Geometry inferred from file size.
        // SD = 92160 (720x128), ED = 133120 (1040x128), DD = 183936 (sectors 1-3 are
        // 128 B, 4+ are 256 B — same boot-sector quirk as ATR). Any other 128-multiple
        // is treated as a 128-B-sector image (offset math is size-independent there).
        uint32_t fsz = f_size(&atr_file[slot]);
        if (fsz == 183936) {
            atr_sector_size[slot] = 256;
        } else if (fsz >= 128 && (fsz % 128) == 0) {
            atr_sector_size[slot] = 128;
        } else {
            uart_printf("bad xfd %d\n", (int)fsz);
            message("Unsupported .xfd size", 1);
            f_close(&atr_file[slot]);
            return -3;
        }
        atr_hdr_off[slot] = 0;
        // 183936 = 384 + 717*256 = the packed layout; a full-boot DD dump would
        // be 184320 and lands in the 128-B branch above (harmless: unmountable
        // geometry either way — keep .xfd behavior unchanged).
        atr_dd_fullboot[slot] = false;
        uart_printf("XFD D%d %s ss %d\n", slot+1, filepath, atr_sector_size[slot]);
        atr_mounted[slot] = true;
        if (atr_readonly[slot] && !mount_silent)
            message("Disk is read-only\nWrites will fail (144)", 1);
        return 0;
    }

    // Read ATR 16-byte header
    uint8_t header[16];
    unsigned int br;
    r = f_read(&atr_file[slot], header, 16, &br);
    if (r != FR_OK || br != 16) {
        uart_printf("atr hdr err %d\n", r);
        f_close(&atr_file[slot]);
        return -1;
    }

    // Verify magic
    uint16_t magic = header[0] | (header[1] << 8);
    if (magic != 0x0296) {
        uart_printf("atr magic %w\n", magic);
        f_close(&atr_file[slot]);
        return -2;
    }

    atr_sector_size[slot] = header[4] | (header[5] << 8);
    if (atr_sector_size[slot] != 128 && atr_sector_size[slot] != 256) {
        uart_printf("bad ss %d\n", atr_sector_size[slot]);
        f_close(&atr_file[slot]);
        return -3;
    }
    atr_hdr_off[slot] = 16;
    // DD layout detection (Altirra's heuristic): data bytes % 256 == 0 means the
    // boot sectors occupy full 256-B slots; the packed layout leaves rem 128.
    atr_dd_fullboot[slot] = (atr_sector_size[slot] == 256) &&
                            ((f_size(&atr_file[slot]) - 16) % 256 == 0);

    uart_printf("ATR D%d %s ss %d%s\n", slot+1, filepath, atr_sector_size[slot],
                atr_dd_fullboot[slot] ? " fullboot" : "");
    atr_mounted[slot] = true;
    if (atr_readonly[slot] && !mount_silent)
        message("Disk is read-only\nWrites will fail (144)", 1);
    return 0;
}

// Sector -> file offset + wire length for the mounted image. DD boot sectors
// 1-3 are 128 B on the wire AND stored packed in the first 384 file bytes in
// BOTH layouts (HW-proven on a real MyDOS 4.5 image: slot-start boot reads
// froze its loader; packed reads run it). atr_dd_fullboot only moves the
// data-area origin: a 768-B boot area (384 used + 384 pad) vs packed 384.
static uint32_t atr_sector_offset(int slot, uint32_t sector_num, int *len) {
    uint32_t base = atr_hdr_off[slot];   // 16 for .atr, 0 for .xfd
    if (atr_sector_size[slot] == 128 || sector_num <= 3) {
        *len = 128;
        return base + (sector_num - 1) * 128;
    }
    *len = 256;
    return base + (atr_dd_fullboot[slot] ? (sector_num - 1) * 256
                                         : 384 + (sector_num - 4) * 256);
}

int atr_read_sector(int slot, uint32_t sector_num, uint8_t *buf, int *sector_len) {
    if (!atr_mounted[slot]) return -1;

    int len;
    uint32_t offset = atr_sector_offset(slot, sector_num, &len);
    *sector_len = len;

    // Out-of-range = error like a real drive. CRITICAL: never f_lseek past
    // EOF — on a writable FIL FatFs ALLOCATES the gap (one stray sector
    // number grew an ATR 92 KB -> 8.4 MB and dirtied the volume; host-proven).
    if (sector_num == 0 || offset + len > f_size(&atr_file[slot])) return -5;

    int r = f_lseek(&atr_file[slot], offset);
    if (r != FR_OK) {
        return r;
    }
    
    unsigned int br;
    r = f_read(&atr_file[slot], buf, len, &br);
    if (r != FR_OK || br != len) {
        uart_printf("rd fail %d got %d\n", sector_num, br);
        return -2;
    }

    return 0;
}

// Mount a .xex as the virtual boot disk on D1:.  Validates the $FFFF header and
// patches the 24-bit byte length into the baked-in loader image so it knows how
// many bytes to pull over SIO.
int mount_xex(char *filepath) {
    if (xex_active) {
        f_close(&xex_file);
        xex_active = false;
    }
    int r = f_open(&xex_file, filepath, FA_READ);
    if (r != FR_OK) {
        uart_printf("xex open %s %d\n", filepath, r);
        // mount_silent: a blocking popup on a BRIDGE-initiated mount parks
        // main() in message()'s key-wait — remote control wedges until a
        // physical Enter (HW-hit 2026-07-20). Remote callers report over
        // serial instead; OSD attach keeps the popup.
        if (!mount_silent) message("Cannot open XEX file", 1);
        return r;
    }
    xex_len = f_size(&xex_file);
    // Sanity: a binary-load file must begin with the $FFFF header word.
    uint8_t h[2];
    unsigned int br;
    if (f_read(&xex_file, h, 2, &br) != FR_OK || br != 2 ||
        h[0] != 0xFF || h[1] != 0xFF) {
        f_close(&xex_file);
        if (!mount_silent) message("Not a valid .XEX\n(missing $FFFF header)", 1);
        return -1;
    }
    // Patch the 24-bit remaining-byte length into the loader's init code.
    xex_loader_img[XEX_REMLO_OFF]  =  xex_len        & 0xFF;
    xex_loader_img[XEX_REMMID_OFF] = (xex_len >> 8)  & 0xFF;
    xex_loader_img[XEX_REMHI_OFF]  = (xex_len >> 16) & 0xFF;
    // Take over D1: from any mounted ATR.
    if (atr_mounted[0]) {
        f_close(&atr_file[0]);
        atr_mounted[0] = false;
    }
    atr_sector_size[0] = 128;   // virtual disk is single density
    xex_active = true;
    uart_printf("xex %s %d\n", filepath, (int)xex_len);
    return 0;
}

// Serve one 128-byte sector of the virtual XEX disk into buf.
int xex_read_sector(uint32_t sector_num, uint8_t *buf, int *sector_len) {
    *sector_len = 128;
    if (sector_num >= 1 && sector_num <= XEX_BLDCNT) {
        // Boot loader image.
        uint32_t base = (sector_num - 1) * 128;
        for (int i = 0; i < 128; i++) buf[i] = xex_loader_img[base + i];
        return 0;
    }
    if (sector_num >= XEX_FIRSTSEC) {
        // Raw .xex bytes, 128 per sector; zero-pad the final partial sector.
        uint32_t off = (sector_num - XEX_FIRSTSEC) * 128;
        for (int i = 0; i < 128; i++) buf[i] = 0;
        if (off < xex_len) {
            unsigned int br;
            uint32_t n = xex_len - off;
            if (n > 128) n = 128;
            if (f_lseek(&xex_file, off) != FR_OK) return -1;
            if (f_read(&xex_file, buf, n, &br) != FR_OK) return -2;
        }
        return 0;
    }
    return -1;   // sector 0 is invalid
}

int atr_write_sector(int slot, uint32_t sector_num, const uint8_t *buf, int len) {
    if (!atr_mounted[slot]) return -1;

    int expect_len;
    uint32_t offset = atr_sector_offset(slot, sector_num, &expect_len);
    if (len != expect_len) return -6;    // caller/geometry disagree — never corrupt

    // same out-of-range guard as atr_read_sector (see comment there)
    if (sector_num == 0 || offset + len > f_size(&atr_file[slot])) return -5;

    int r = f_lseek(&atr_file[slot], offset);
    if (r != FR_OK) {
        return r;
    }
    
    unsigned int bw;
    r = f_write(&atr_file[slot], buf, len, &bw);
    if (r != FR_OK || bw != len) {
        uart_printf("wr fail %d bw %d\n", sector_num, bw);
        return -2;
    }

    f_sync(&atr_file[slot]);
    return 0;
}

// SIO FORMAT: zero-fill the mounted image's whole data area (a freshly formatted
// disk from the drive's point of view; DOS then writes its own FS structures).
// Sequential f_write with a single f_sync — per-sector sync would take ~700x longer.
int atr_format(int slot) {
    if (!atr_mounted[slot] || atr_readonly[slot]) return -1;
    uint32_t base = atr_hdr_off[slot];
    uint32_t total = f_size(&atr_file[slot]);
    if (total < base) return -1;
    uint32_t remaining = total - base;
    if (f_lseek(&atr_file[slot], base) != FR_OK) return -2;
    uint8_t zeros[128];
    memset(zeros, 0, sizeof(zeros));
    while (remaining > 0) {
        unsigned int chunk = remaining > 128 ? 128 : remaining;
        unsigned int bw;
        if (f_write(&atr_file[slot], zeros, chunk, &bw) != FR_OK || bw != chunk) {
            return -3;
        }
        remaining -= chunk;
    }
    if (f_sync(&atr_file[slot]) != FR_OK) return -4;
    return 0;
}

// Create a fresh 90K single-density ATR in the root dir under the first free
// BLANK01.ATR..BLANK99.ATR name, zero-filled (= unformatted; DOS's format works —
// SIO FORMAT is implemented), and mount it on `slot`. Returns 0 with the bare
// filename in out_name (>= 16 bytes), -1 = no free name, -2 = failed (stage and
// FatFs code left in cba_stage/cba_err for the status line).
// Uses atr_file[slot] as the scratch FIL and sio_sector_buf as the zero buffer —
// NO large stack objects: FF_USE_LFN=2 already stacks ~530 B per path op and the
// stack region is down to ~4.1 KB. (SIO is not serviced inside this call, so
// borrowing sio_sector_buf is safe.) A disk mounted on the slot is detached first.
int cba_stage, cba_err;
int create_blank_atr(int slot, char *out_name) {
    char path[16];
    strcpy(path, "/BLANK00.ATR");
    if (atr_mounted[slot]) {          // free the slot's FIL for use as scratch
        f_close(&atr_file[slot]);
        atr_mounted[slot] = false;
    }
    FIL *f = &atr_file[slot];
    int r = FR_EXIST;
    for (int i = 1; i < 100 && r == FR_EXIST; i++) {
        path[6] = '0' + i / 10;
        path[7] = '0' + i % 10;
        r = f_open(f, path, FA_CREATE_NEW | FA_WRITE);
    }
    cba_stage = 1; cba_err = r;
    if (r == FR_EXIST) return -1;
    if (r != FR_OK) return -2;
    uint8_t *buf = sio_sector_buf;
    memset(buf, 0, 128);
    buf[0] = 0x96; buf[1] = 0x02;   // ATR magic
    buf[2] = 0x80; buf[3] = 0x16;   // 5760 paragraphs = 92160 bytes (720 x 128)
    buf[4] = 128;                   // sector size
    unsigned int bw;
    cba_stage = 2;
    r = f_write(f, buf, 16, &bw);
    if (r != FR_OK || bw != 16) { cba_err = r; f_close(f); return -2; }
    memset(buf, 0, 16);             // header bytes done — body is all zeros
    cba_stage = 3;
    for (int s = 0; s < 720; s++) {
        r = f_write(f, buf, 128, &bw);
        if (r != FR_OK || bw != 128) { cba_err = r; f_close(f); return -2; }
    }
    f_close(f);
    cba_stage = 4;
    cba_err = mount_atr(path, slot);
    if (cba_err != 0) return -2;
    strcpy(out_name, path + 1);     // bare name for the menu line
    return 0;
}

// ── H: hard-drive device — file API over /HDD (SIO device 0x72) ─────────────
// Pure-FS half (host-suite tested). Two concurrent handles. Names are 8.3,
// uppercased, sanitized; everything lives in /HDD on the SD card, so files
// are PC-native (atari.py send/get shares the folder).
#define HDD_HANDLES 2
#define HDD_DIRBUF  1024
static FIL hdd_fil[HDD_HANDLES];
static uint8_t hdd_open_f[HDD_HANDLES];       // 0=free 1=file 2=dir-listing
static char hdd_dirbuf[HDD_DIRBUF];
static uint16_t hdd_dirlen, hdd_dirpos;

// "NAME.EXT" -> "/HDD/NAME.EXT", uppercased, unsafe chars stripped. 0 = ok.
int hdd_path(const char *name, char *out /*>=80*/) {
    int k = 0;
    const char *pfx = "/HDD/";
    while (*pfx) out[k++] = *pfx++;
    int n = 0, dots = 0;
    for (const char *p = name; *p && n < 40; p++) {
        char c = *p;
        if (c >= 'a' && c <= 'z') c -= 32;
        if (c == '.') {                 // 8.3 discipline: one dot, never leading
            if (n == 0 || dots) continue;
            dots = 1;
            out[k++] = c; n++;
        } else if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                   c == '_' || c == '-') {
            out[k++] = c; n++;
        } else if (c == ':') {          // tolerate a leading H:/H1: spec
            k = 5; n = 0; dots = 0;
        }
        // anything else (incl. '/', spaces) is dropped: no traversal, no subdirs
    }
    out[k] = 0;
    return n == 0 ? -1 : 0;
}

int hdd_open(const char *name, int mode, int h) {
    if (h < 0 || h >= HDD_HANDLES) return -1;
    if (hdd_open_f[h]) { f_close(&hdd_fil[h]); hdd_open_f[h] = 0; }
    if (mode == 6) {                              // directory listing
        DIR d; FILINFO fi;
        f_mkdir("/HDD");
        if (f_opendir(&d, "/HDD")) return -2;
        hdd_dirlen = 0;
        while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
            if (fi.fattrib & (AM_DIR | AM_HID | AM_SYS)) continue;
            char line[48];
            int L = 0;
            const char *nm = fi.altname[0] ? fi.altname : fi.fname;
            while (*nm && L < 14) {
                char c = *nm++;
                if (c >= 'a' && c <= 'z') c -= 32;
                line[L++] = c;
            }
            while (L < 14) line[L++] = ' ';
            unsigned sz = (unsigned)fi.fsize;
            char num[12]; int ni = 0;
            do { num[ni++] = '0' + sz % 10; sz /= 10; } while (sz);
            while (ni) line[L++] = num[--ni];
            line[L++] = 0x9B;                     // ATASCII EOL
            if (hdd_dirlen + L + 20 > HDD_DIRBUF) break;
            for (int i = 0; i < L; i++) hdd_dirbuf[hdd_dirlen++] = line[i];
        }
        f_closedir(&d);
        const char *tail = "END OF DIRECTORY";
        while (*tail) hdd_dirbuf[hdd_dirlen++] = *tail++;
        hdd_dirbuf[hdd_dirlen++] = 0x9B;
        hdd_dirpos = 0;
        hdd_open_f[h] = 2;
        return 0;
    }
    char path[80];
    if (hdd_path(name, path)) return -3;
    BYTE fm = (mode == 8) ? (FA_CREATE_ALWAYS | FA_WRITE)
            : (mode == 9) ? (FA_OPEN_ALWAYS | FA_WRITE)
            : FA_READ;
    if (mode == 8 || mode == 9) f_mkdir("/HDD");
    if (f_open(&hdd_fil[h], path, fm)) return -4;
    if (mode == 9) f_lseek(&hdd_fil[h], f_size(&hdd_fil[h]));
    hdd_open_f[h] = 1;
    return 0;
}

int hdd_read(int h, uint8_t *buf, int len) {     // returns bytes read, <0 err
    if (h < 0 || h >= HDD_HANDLES || !hdd_open_f[h]) return -1;
    if (hdd_open_f[h] == 2) {
        int got = 0;
        while (got < len && hdd_dirpos < hdd_dirlen)
            buf[got++] = hdd_dirbuf[hdd_dirpos++];
        return got;
    }
    UINT br;
    if (f_read(&hdd_fil[h], buf, len, &br)) return -2;
    return (int)br;
}

int hdd_write(int h, const uint8_t *buf, int len) {
    if (h < 0 || h >= HDD_HANDLES || hdd_open_f[h] != 1) return -1;
    UINT bw;
    if (f_write(&hdd_fil[h], buf, len, &bw) || (int)bw != len) return -2;
    return 0;
}

int hdd_close(int h) {
    if (h < 0 || h >= HDD_HANDLES) return -1;
    int r = 0;
    if (hdd_open_f[h] == 1 && f_close(&hdd_fil[h])) r = -2;
    hdd_open_f[h] = 0;
    return r;
}

// status: fills {err, flags(bit0 open, bit1 eof), avail_lo, avail_hi}
void hdd_status(int h, uint8_t st[4]) {
    st[0] = 1; st[1] = 0; st[2] = 0; st[3] = 0;   // err=1 (OK) by convention
    if (h < 0 || h >= HDD_HANDLES || !hdd_open_f[h]) { st[0] = 133; return; }
    uint32_t avail;
    if (hdd_open_f[h] == 2) {
        avail = hdd_dirlen - hdd_dirpos;
    } else {
        uint32_t sz = f_size(&hdd_fil[h]), pos = (uint32_t)f_tell(&hdd_fil[h]);
        avail = sz > pos ? sz - pos : 0;
    }
    st[1] = 1 | (avail == 0 ? 2 : 0);
    if (avail > 65535) avail = 65535;
    st[2] = avail & 0xFF;
    st[3] = avail >> 8;
}

int hdd_delete(const char *name) {
    char path[80];
    if (hdd_path(name, path)) return -1;
    return f_unlink(path) == FR_OK ? 0 : -2;
}

int hdd_rename(const char *oldname, const char *newname) {
    char po[80], pn[80];
    if (hdd_path(oldname, po) || hdd_path(newname, pn)) return -1;
    return f_rename(po, pn) == FR_OK ? 0 : -2;
}

// ── sd: control XIOs for ASH (the Atari Shell), phase 2 of the ASH-TN spec ──
// XIO 40 LIST and 47 OPENR give the 6502 READ-ONLY reach over the whole card
// (absolute SD paths; user decision 2026-10-14 — the OSD already exposes it).
// Writes stay confined to /HDD through hdd_path. Listings reuse the single 1 KB
// H: text buffer: one listing open at a time, exactly like H: mode 6.
#define HDD_LFN_W 27                              // the OSD's displayable-name rule
#define SD_PATH_MAX 160                           // parent path + a resolved LFN (FF_LFN_BUF 128)

// The shell sees sd: names cut at HDD_LFN_W (ASH before its `longnames` change
// also held at most 27 chars), so a long name can be listed but not typed back. When the exact path fails,
// a final component that is a unique case-insensitive PREFIX of a real entry
// resolves to that entry. Ambiguous (two entries share the prefix) = refused,
// not guessed. READ-side only (OPENR, LIST, MOUNT, CART); writes stay exact.
// Returns the resolved path (static buffer) or NULL.
static char sd_res[SD_PATH_MAX];
static const char *sd_resolve(const char *path) {
    const char *slash = strrchr(path, '/');
    const char *comp = slash ? slash + 1 : path;
    int dl = slash ? (int)(slash - path) : 0;     // parent length, 0 = root
    int cl = strlen(comp);
    if (!cl || dl >= SD_PATH_MAX - 2) return 0;
    memcpy(sd_res, path, dl); sd_res[dl] = 0;
    DIR d; FILINFO fi; int n = 0;
    if (f_opendir(&d, dl ? sd_res : "/")) return 0;
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        if (fi.fattrib & (AM_HID | AM_SYS)) continue;
        int k = 0;
        while (k < cl && fi.fname[k]) {
            char a = fi.fname[k], b = comp[k];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            k++;
        }
        if (k < cl) continue;                     // not a prefix
        if (n++ || dl + 1 + (int)strlen(fi.fname) >= SD_PATH_MAX) { n = 2; break; }
        sd_res[dl] = '/'; strcpy(sd_res + dl + 1, fi.fname);
    }
    f_closedir(&d);
    return n == 1 ? sd_res : 0;
}

// Append s to the H: text buffer; -1 if it would not leave room for the tail.
static int hdd_text_put(const char *s) {
    int L = strlen(s);
    if (hdd_dirlen + L + 6 > HDD_DIRBUF) return -1;
    while (*s) hdd_dirbuf[hdd_dirlen++] = *s++;
    return 0;
}

// XIO 40: entries of `path` from index `start` as "<d|f> <size8> <name>"EOL lines
// (size right-aligned in 8 columns, dirs = spaces; name = long name cut to 27),
// then "END"EOL — or "MORE"EOL when the buffer filled first (the shell re-lists
// with start = entries received so far). Hidden/system entries skipped like the
// OSD. 0 ok; -2 = cannot open (missing, or not a directory).
static int hdd_list(const char *path, int start, int h) {
    DIR d; FILINFO fi;
    if (h < 0 || h >= HDD_HANDLES) return -1;
    if (hdd_open_f[h]) { f_close(&hdd_fil[h]); hdd_open_f[h] = 0; }
    if (f_opendir(&d, path[0] ? path : "/")) {
        const char *r = sd_resolve(path);          // a folder name cut at HDD_LFN_W
        if (!r || f_opendir(&d, r)) return -2;
    }
    hdd_dirlen = 0; hdd_dirpos = 0;
    int idx = 0;
    const char *tail = "END\x9b";
    while (f_readdir(&d, &fi) == FR_OK && fi.fname[0]) {
        if (fi.fattrib & (AM_HID | AM_SYS)) continue;
        if (idx++ < start) continue;
        char line[2 + 8 + 1 + HDD_LFN_W + 2];
        int L = 0, is_dir = (fi.fattrib & AM_DIR) != 0;
        line[L++] = is_dir ? 'd' : 'f';
        line[L++] = ' ';
        char num[12]; int ni = 0;
        if (!is_dir) {
            unsigned sz = (unsigned)fi.fsize;
            do { num[ni++] = '0' + sz % 10; sz /= 10; } while (sz);
        }
        for (int k = ni; k < 8; k++) line[L++] = ' ';
        while (ni) line[L++] = num[--ni];
        line[L++] = ' ';
        const char *nm = fi.fname;
        for (int k = 0; *nm && k < HDD_LFN_W; k++) line[L++] = *nm++;
        line[L++] = 0x9b; line[L] = 0;
        if (hdd_text_put(line)) { tail = "MORE\x9b"; break; }
    }
    f_closedir(&d);
    hdd_text_put(tail);
    hdd_open_f[h] = 2;
    return 0;
}

// XIO 47: open any SD file read-only on handle h (then READ/STATUS/CLOSE exactly
// as an H: mode-4 file). -4 = not found, or a directory (f_open refuses those).
static int hdd_openr(const char *path, int h) {
    if (h < 0 || h >= HDD_HANDLES || !path[0]) return -1;
    if (hdd_open_f[h]) { f_close(&hdd_fil[h]); hdd_open_f[h] = 0; }
    if (f_open(&hdd_fil[h], path, FA_READ)) {
        const char *r = sd_resolve(path);          // a name cut at HDD_LFN_W
        if (!r || f_open(&hdd_fil[h], r, FA_READ)) return -4;
    }
    hdd_open_f[h] = 1;
    return 0;
}

// ── Phase 2b: writing to the card from the shell (XIO 48–52) ────────────────
// Behind sd_rw (per-session gate, XIO 48, closed at every cold boot) AND guards
// that stay on with the gate open: the two ROMs, atari.ini and the default
// cartridge by name; and anything the firmware holds open — mounted D1–D4 ATRs,
// the virtual .xex, a file on the other H: handle, the attached cart image — by
// FAT START CLUSTER (the dup-mount guard's technique): every spelling of a path
// (case, 8.3 alias) resolves to one directory entry, so none can slip past. The
// probe uses handle h's own FIL, so the handle is consumed (closed) by these calls.
// Cluster half of the guard with an explicit probe FIL (the bridge PUT uses
// bridge_file); h = the H: handle to leave out of the check, -1 = none.
static int sd_guarded_p(const char *path, FIL *p, int h) {
    if (f_open(p, path, FA_READ)) return 0;    // missing, or a directory: nothing open on it
    uint32_t c = p->obj.sclust;
    f_close(p);
    for (int s = 0; s < ATR_DRIVES; s++)
        if (atr_mounted[s] && atr_file[s].obj.sclust == c) return 1;
    if (xex_active && xex_file.obj.sclust == c) return 1;
    for (int o = 0; o < HDD_HANDLES; o++)       // c == 0 (empty file): only a WRITE-open twin counts
        if (o != h && hdd_open_f[o] == 1 && hdd_fil[o].obj.sclust == c &&
            (c != 0 || (hdd_fil[o].flag & FA_WRITE))) return 1;
    // Only while a cart is actually mapped: Detach and drop_default_cart clear
    // reg_cart_mode, and the file must then be replaceable (e.g. a new ASH.CAR).
    if ((reg_cart_mode & 0xff) && cart_sclust == c) return 1;
    return 0;
}

static int sd_guarded(const char *path, int h) {
    if (!strcasecmp(path, "/ATARIXL.ROM") || !strcasecmp(path, "/BASIC.ROM") ||
        !strcasecmp(path, OPTION_FILE) || !strcasecmp(path, ASH_CART_FILE)) return 1;
    return sd_guarded_p(path, &hdd_fil[h], h);
}

static void hdd_drop(int h) {                  // free handle h (whatever it holds)
    if (hdd_open_f[h]) { f_close(&hdd_fil[h]); hdd_open_f[h] = 0; }
}

// XIO 49 OPENW: create/truncate `path` for writing on handle h (then WRITE/CLOSE as H: mode 8).
static int sd_openw(const char *path, int h) {
    if (!sd_rw || h < 0 || h >= HDD_HANDLES || !path[0]) return -1;
    hdd_drop(h);
    if (sd_guarded(path, h)) return -3;
    if (f_open(&hdd_fil[h], path, FA_CREATE_ALWAYS | FA_WRITE)) return -4;
    hdd_open_f[h] = 1;
    return 0;
}

// XIO 50 DELETE: files and EMPTY directories (f_unlink refuses non-empty ones).
static int sd_delete(const char *path, int h) {
    if (!sd_rw || h < 0 || h >= HDD_HANDLES || !path[0]) return -1;
    hdd_drop(h);
    if (sd_guarded(path, h)) return -3;
    return f_unlink(path) == FR_OK ? 0 : -2;
}

// XIO 51 RENAME: rename or move within the card (frame = old, 0, new, 0).
static int sd_rename(const char *oldp, const char *newp, int h) {
    if (!sd_rw || h < 0 || h >= HDD_HANDLES || !oldp[0] || !newp[0]) return -1;
    hdd_drop(h);
    if (sd_guarded(oldp, h) || sd_guarded(newp, h)) return -3;
    return f_rename(oldp, newp) == FR_OK ? 0 : -2;
}

// XIO 52 MKDIR.
static int sd_mkdir(const char *path) {
    if (!sd_rw || !path[0]) return -1;
    return f_mkdir(path) == FR_OK ? 0 : -2;
}

// return 0: user chose a ROM (*choice), 1: no choice made, -1: error
int menu_loadrom(int *choice, int carts, int slot) {
    int page = 0, pages, total;
    int active = 0;
    pwd[0] = '/';
    pwd[1] = '\0';
    while (1) {
        clear();
        int r = load_dir(pwd, page*PAGESIZE, PAGESIZE, &total, carts);
        if (r == 0) {
            pages = (total+PAGESIZE-1) / PAGESIZE;
            bar_row(0, carts ? "ATTACH CARTRIDGE" : "ATTACH DISK", 0);
            print_inv = 1;                       // page counter, right end of the title bar
            cursor(25, 0);
            printf("%d/%d", page+1, pages);
            print_inv = 0;
            if (active > file_len-1)
                active = file_len-1;
            for (int i = 0; i < PAGESIZE; i++) {
                int idx = page*PAGESIZE + i;
                cursor(2, i+TOPLINE);
                if (idx < total) {
                    print(file_names[i]);
                    if (idx != 0 && file_dir[i])
                        print("/");
                }
            }
            delay(300);
            while (1) {
                uart_keyboard_poll();
                sio_poll();   // Atari runs live behind the menu — keep disk I/O alive
                bridge_poll();
                int r = joy_choice(TOPLINE, file_len, &active);
                int j1, j2;
                joy_get(&j1, &j2);
                if ((j1 & 0x200) || (j1 & 0x8) || (j1 & 0x2)) {  // S2 button, F12 or Esc
                    delay(300);
                    return 1; // Return to main menu
                }
                if (r == 1) {
                    if (strcmp(pwd, "/") == 0 && page == 0 && active == 0) {
                        // return to main menu
                        return 1;
                    } else if (file_dir[active]) {
                        if (file_names[active][0] == '.' && file_names[active][1] == '.') {
                            // return to parent dir
                            char *slash = strrchr(pwd, '/');
                            if (slash)
                                *slash = '\0';
                            if (pwd[0] == '\0') {
                                pwd[0] = '/';
                                pwd[1] = '\0';
                            }
                        } else {								// enter sub dir
                            if (strcmp(pwd, "/") != 0)
                                strncat(pwd, "/", PWD_SIZE);
                            strncat(pwd, file_alt[active], PWD_SIZE);
                        }
                        active = 0;
                        page = 0;
                        // Wait for the confirm key to be released before redrawing.
                        // Otherwise a still-held Enter immediately re-confirms on the
                        // ".." entry (active 0) and climbs up level after level.
                        while (1) {
                            int jj1, jj2;
                            joy_get(&jj1, &jj2);
                            if (!((jj1 & 0x1) || (jj1 & 0x100) ||
                                  (jj2 & 0x1) || (jj2 & 0x100)))
                                break;
                        }
                        break;
                    } else {
                        *choice = active;
                        strncpy(load_fname, pwd, sizeof(load_fname));
                        if (strcmp(pwd, "/") != 0) {
                            strncat(load_fname, "/", sizeof(load_fname));
                        }
                        strncat(load_fname, file_alt[active], sizeof(load_fname));

                        if (carts) {
                            if (load_cartridge(load_fname) == 0)
                                return 2;   // cart in SDRAM + reg_cart_mode set
                            break;          // error shown; stay in the browser
                        }

                        // Disk context. A .xex on D1: becomes the virtual boot disk.
                        char *fext = strrchr(load_fname, '.');
                        if (slot == 0 && fext && strcasecmp(fext, ".xex") == 0) {
                            if (mount_xex(load_fname) == 0)
                                return 3;   // xex on D1: — caller cold-boots it
                            break;          // error shown; stay in the browser
                        }

                        // Otherwise mount as an .atr / .xfd disk image into the drive
                        int res = mount_atr(load_fname, slot);
                        if (res != 0) {
                            uart_printf("mount %s err %d\n", load_fname, res);
                            cursor(2, 24);   // row 27 hides behind the logo
                            printf("Mount failed e%d  ", res);
                            delay(1500);
                            break;
                        }
                        return 0; // Success
                    }
                }
                if ((r == 2 || r == 4) && page < pages-1) {
                    // RIGHT arrow, or DOWN past the last item → next page
                    page++;
                    active = 0;
                    break;
                } else if (r == 3 && page > 0) {
                    // LEFT arrow → previous page (top)
                    page--;
                    active = 0;
                    break;
                } else if (r == 5 && page > 0) {
                    // UP past the first item → previous page (bottom)
                    page--;
                    active = PAGESIZE - 1;  // clamped to last entry on redraw
                    break;
                }
            }
        } else {
            status("Error opening directory");
            printf(" %d", r);
            return -1;
        }
    }
}

// ── Boot watchdog (INVESTIGATE #21: the "6502 never returns" cold-boot lottery) ──────
// load_system_roms() writes a sentinel into RTCLOK ($12-$14) while the core is still held in
// reset, then arms this check on release. A cold-starting OS overwrites RTCLOK within
// milliseconds (RAM clear, then the VBI counts), so if the sentinel is still there 1.5 s AND
// 2.5 s later the 6502 never ran its cold start. (COLDST/RTCLOK-frozen would misfire: a disk
// game that takes over early leaves COLDST=1 and may own the VBI.) On a stall the same long
// reset is re-issued with the same OPTION state the caller used (bounded), logged and counted.
static uint32_t bootwd_t0 = 0, bootwd_kbd = 0;
#define BOOTWD_SENTINEL 0xA5C3A5u
static uint8_t  bootwd_state = 0, bootwd_warm = 0;
uint8_t         boot_retries = 0;
uint32_t        virt_key_release_at = 0;     // deferred release for bridge KEY (see joy_get)
static inline uint32_t atari_rtclok(void) {
    volatile uint8_t *z = (volatile uint8_t *)0x00200000;
    return ((uint32_t)z[0x12] << 16) | ((uint32_t)z[0x13] << 8) | z[0x14];
}
static void bootwd_arm(void) { bootwd_t0 = time_millis(); bootwd_kbd = reg_virt_kbd_0; bootwd_state = 1; bootwd_warm = 0; }
static void bootwd_sentinel(void) {           // call while the core is held in reset
    volatile uint8_t *z = (volatile uint8_t *)0x00200000;
    z[0x12] = 0xA5; z[0x13] = 0xC3; z[0x14] = 0xA5;
}
// Warm start (F9 / OSD Soft Reset / bridge WARM): COLDST=0 + the 20 ms reset pulse, with the
// watchdog armed the same way as a cold boot (a warm-started OS advances RTCLOK within a
// frame, so the sentinel test holds). A stalled warm reset is retried with the same pulse.
void warm_reset(void) {
    *(volatile uint8_t *)(0x00200000 + 0x0244) = 0;   // COLDST = 0
    reg_romload_ctrl = 1;
    delay(20);
    bootwd_sentinel();
    reg_romload_ctrl = 0;
    bootwd_arm();
    bootwd_warm = 1;
}

int load_system_roms(void) {
    FIL f;
    unsigned int br;
    int r;
    
    // Hold Atari core in reset
    reg_romload_ctrl = 1;
    delay(10);

    // Power-cycle the emulated cartridge. The core's CartLogic bank latch is NOT
    // reset by the system reset (faithful: the XL cart port has no reset line,
    // so a real cart keeps its bank/enable across RESET - Altirra F5 matches).
    // Its only reset is a cart_mode CHANGE, so without this a cold boot with a
    // multicart that had disabled itself (e.g. Atarimax "Turbo Oro", .car type
    // 75) came up with no cart -> BASIC / Self Test instead of the cart menu.
    // A real power cycle (and Altirra Shift+F5) restores bank 0 + enabled; do
    // the same here while the core is held in reset.
    {
        uint32_t cart_mode = reg_cart_mode & 0xff;
        if (cart_mode != 0) {
            reg_cart_mode = 0;
            delay(1);
            reg_cart_mode = cart_mode;
            delay(1);
        }
    }

    sd_rw = 0;                               // ASH write gate closes on every cold boot
    // Force cold boot on next boot
    *(volatile uint8_t *)(0x00200000 + 0x0244) = 1; // COLDST = 1

    // The PBI disk's ROM (physical 0x1F2000, between BASIC and the OS) and its presence
    {
        volatile uint8_t *rom = (volatile uint8_t *)0x003F2000;
        for (int i = 0; i < 0x800; i++)
            rom[i] = i < (int)sizeof pbi_disk_img ? pbi_disk_img[i] : i >= PBI_P_DONE ? 0 : 0xFF;
        pbi_done = 0;
        pbi_on = option_fastdisk ? 1 : 0;
        apply_video_options();
    }

    // Load OS.ROM
    r = f_open(&f, "/ATARIXL.ROM", FA_READ);
    if (r != FR_OK) {
        r = f_open(&f, "/atarixl.rom", FA_READ);
    }
    if (r != FR_OK) {
        uart_printf("Failed to open OS.ROM\n");
        status("Failed to open OS.ROM");
        reg_romload_ctrl = 0;
        return (1 << 8) | r;
    }
    
    // Load OS.ROM into SDRAM at the address the Atari core's address_decoder expects:
    // SDRAM_OS_ROM_ADDR (XL/XE mode, low_memory=0) = physical 0x1F4000, at the top of
    // physical bank 0 so the RAM region below can grow to 1088 KB. Firmware addr
    // 0x003F4000 -> physical 0x1F4000 via the iosys bank-0/1 swap. Keep in sync with
    // address_decoder.vhdl.
    volatile uint8_t *os_rom_ptr = (volatile uint8_t *)0x003F4000;
    r = f_read(&f, (void *)os_rom_ptr, 16384, &br);
    f_close(&f);
    if (r != FR_OK || br != 16384) {
        uart_printf("Failed to read OS.ROM\n");
        status("Failed to read OS.ROM");
        reg_romload_ctrl = 0;
        return (2 << 8) | r;
    }
    uart_printf("os rom ok %d\n", br);
    
    // Load BASIC.ROM
    r = f_open(&f, "/BASIC.ROM", FA_READ);
    if (r != FR_OK) {
        r = f_open(&f, "/basic.rom", FA_READ);
    }
    if (r != FR_OK) {
        uart_printf("Failed to open BASIC.ROM\n");
        status("Failed to open BASIC.ROM");
        reg_romload_ctrl = 0;
        return (3 << 8) | r;
    }
    
    // Load BASIC.ROM into SDRAM at the address the Atari core's address_decoder expects:
    // SDRAM_BASIC_ROM_ADDR (low_memory=0) = physical 0x1F0000, at the top of physical
    // bank 0 (above the 1088 KB RAM region). Firmware addr 0x003F0000 -> physical
    // 0x1F0000 via the iosys bank-0/1 swap. Keep in sync with address_decoder.vhdl.
    volatile uint8_t *basic_rom_ptr = (volatile uint8_t *)0x003F0000;
    r = f_read(&f, (void *)basic_rom_ptr, 8192, &br);
    f_close(&f);
    if (r != FR_OK || br != 8192) {
        uart_printf("Failed to read BASIC.ROM\n");
        status("Failed to read BASIC.ROM");
        reg_romload_ctrl = 0;
        return (4 << 8) | r;
    }
    uart_printf("basic rom ok %d\n", br);
    
    // Release reset (sentinel first, while the 6502 is still held)
    bootwd_sentinel();
    reg_romload_ctrl = 0;
    bootwd_arm();
    status("ROMs loaded successfully");
    // Give the SD card SPI bus a moment to settle before ATR file operations resume.
    sio_delay(50);
    return 0;
}

bool sio_rx_empty(void) {
    return (reg_sio_rx_stat & 0x100) != 0;
}

void sio_init(void) {
    reg_sio_divisor = 0x5D; // divisor 93 — matches the Atari's measured bit period
                            // (the WIP regressed this to 94 / 0x5E; measured rate is 93)
    
    // Flush RX FIFO (up to 1024 bytes maximum to prevent hangs if status is stuck)
    for (int i = 0; i < 1024 && !sio_rx_empty(); i++) {
        (void)reg_sio_rx;
    }
    
    sio_cmd_idx = 0;
    sio_cmd_timeout = 0;

    dbg_last_sio_cmd = 0;
    dbg_last_sio_sector = 0;
    dbg_last_sio_status = 0;
    dbg_sio_err_count = 0;
}

void delay_us(uint32_t us) {
    uint32_t start = reg_cycle;
    uint32_t cycles = us * 27; // 27 MHz clock
    while (reg_cycle - start < cycles) {
        // busy wait
    }
}

void delay_ms(uint32_t ms) {
    delay_us(ms * 1000);
}

void sio_delay(int ms) {
    uint32_t start = time_millis();
    while (time_millis() - start < ms) {
        sio_poll();
        uart_keyboard_poll();
    }
}

static void bootwd_poll(void) {
    uint32_t now = time_millis();
    if (bootwd_state == 1) {
        if (now - bootwd_t0 < 1500) return;
        if (atari_rtclok() != BOOTWD_SENTINEL) { bootwd_state = 0; return; }   // OS ran: done
        bootwd_t0 = now; bootwd_state = 2;
    } else if (bootwd_state == 2) {
        if (now - bootwd_t0 < 1000) return;
        bootwd_state = 0;
        if (atari_rtclok() == BOOTWD_SENTINEL && boot_retries < 6) {
            boot_retries++;
            uart_printf("boot: watchdog retry %d\n", boot_retries);
            if (bootwd_warm) { warm_reset(); return; }
            uint32_t kbd = bootwd_kbd;
            reg_virt_kbd_0 = kbd;             // same OPTION state as the boot that stalled
            load_system_roms();               // long clean reset + release; re-arms the check
            if (kbd) { sio_delay(400); reg_virt_kbd_0 = 0; }
        }
    }
}

void sio_tx_byte(uint8_t b) {
    while (reg_sio_tx_stat & 0x200) {
        // Wait until TX FIFO is not full
    }
    reg_sio_tx = b;
}

void sio_wait_tx_empty(void) {
    // Bounded: if the p2s ever stops draining (e.g. POKEY_ENABLE stalls), this must
    // NOT hang the firmware forever, or the main loop can't service the menu key.
    uint32_t start = reg_cycle;
    while (!(reg_sio_tx_stat & 0x100)) {
        if ((uint32_t)(reg_cycle - start) > 27u * 20000u) break; // 20 ms safety cap
    }
    // Wait for the last byte to finish serializing on wire (520us @ 19200)
    delay_us(600);
}

// Wait until the Atari deasserts the SIO command line (reg_sio_diag bit13 = 1),
// i.e. the command frame is over and the computer is turning around to receive.
// Lets us send the ACK as early as possible without sending it too early (while
// the Atari is still transmitting / not yet listening). Bounded so we never hang.
void sio_wait_cmd_high(void) {
    uint32_t start = reg_cycle;
    while (((reg_sio_diag >> 13) & 1) == 0) {
        if ((uint32_t)(reg_cycle - start) > 27u * 4000u) break; // 4 ms safety cap
    }
}

// Atari SIO checksum: 8-bit sum with END-AROUND CARRY (NOT plain mod-256).
// Every overflow out of bit 7 is added back into bit 0. A plain (sum & 0xFF)
// is wrong whenever the running sum carries, which makes the Atari reject our
// STATUS/READ data frames (their sums almost always carry) -> "no disk".
static uint8_t sio_checksum(const uint8_t *buf, int len) {
    uint8_t sum = 0;
    for (int i = 0; i < len; i++) {
        uint16_t t = (uint16_t)sum + buf[i];
        sum = (uint8_t)((t & 0xFF) + (t >> 8)); // fold the carry back in
    }
    return sum;
}

int sio_rx_data_frame(uint8_t *buf, int len) {
    int idx = 0;
    uint8_t checksum = 0;
    uint32_t start_time = time_millis();
    
    while (idx < len + 1) {
        if ((time_millis() - start_time) > 1000) { // 1 second timeout
            uart_printf("rx timeout idx %d\n", idx);
            return -1;
        }
        if (!sio_rx_empty()) {
            uint16_t rx_val = reg_sio_rx;
            uint8_t byte = rx_val & 0xFF;
            uint8_t cmd_count = (rx_val >> 8) & 0x7F;
            
            if (cmd_count != 0) {
                uart_printf("cmd during rx idx %d\n", cmd_count);
                return -2;
            }
            
            if (idx < len) {
                buf[idx] = byte;
                uint16_t t = (uint16_t)checksum + byte;
                checksum = (uint8_t)((t & 0xFF) + (t >> 8)); // end-around carry
            } else {
                if (checksum == byte) {
                    return 0; // Success
                } else {
                    uart_printf("data cksum %b != %b\n", checksum, byte);
                    return -3;
                }
            }
            idx++;
        }
    }
    return -4;
}

// ── N: network device (0x71) — SIO relay; the PC is the network processor ───
// Atari side: OPEN(devicespec)/CLOSE/WRITE are forwarded to the PC as framed
// events (0xA6 ev len16 payload sum8) on the serial link; READ serves from a
// ring buffer the PC fills via bridge cmd 0x0B; STATUS = {conn,0,avail16}.
// FujiNet-style optimistic OPEN: 'C' immediately, truth via STATUS.
// No PC tool connected -> OPEN still 'C's but STATUS shows disconnected.
#define NET_RING 256     // N: prototype buffer (was 512; image size)
static uint8_t net_ring[NET_RING];
static uint16_t net_head, net_tail;               // head=write(PC), tail=read(Atari)
static uint8_t net_state_pc;                      // 0 closed, 1 open, 2 error (PC-set)

static uint16_t net_avail(void) {
    return (uint16_t)((net_head - net_tail) & (NET_RING - 1));
}
static uint16_t net_free(void) {
    return NET_RING - 1 - net_avail();
}

// framed event to the PC: 0xA6 ev len16 payload sum8 (atomic on the main loop)
static void net_event(uint8_t ev, const uint8_t *payload, uint16_t len) {
    bridge_putc(0xA6);
    bridge_putc(ev);
    bridge_putc(len & 0xFF);
    bridge_putc(len >> 8);
    uint8_t sum = ev + (len & 0xFF) + (len >> 8);
    for (uint16_t i = 0; i < len; i++) {
        bridge_putc(payload[i]);
        sum += payload[i];
    }
    bridge_putc(sum);
}

static void sio_net(uint8_t cmd, uint8_t aux1, uint8_t aux2) {
    uint8_t *buf = sio_sector_buf;
    (void)aux2;
    switch (cmd) {
    case 0x4F: {                                   // OPEN: devicespec -> PC
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        if (sio_rx_data_frame(buf, 64)) { delay_us(250); sio_tx_byte(0x4E); break; }
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();  // data ACK first (see H: OPEN)
        net_head = net_tail = 0;
        net_state_pc = 0;
        net_event(1, buf, 64);
        delay_us(250); sio_tx_byte(0x43);          // optimistic complete
        break;
    }
    case 0x43: {                                   // CLOSE
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        net_event(2, 0, 0);
        net_state_pc = 0;
        delay_us(250); sio_tx_byte(0x43);
        break;
    }
    case 0x57: {                                   // WRITE: payload -> PC
        int len = aux1 ? aux1 : 128;
        if (len > 128) len = 128;
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        if (sio_rx_data_frame(buf, len)) { delay_us(250); sio_tx_byte(0x4E); break; }
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();  // data ACK first (see H: OPEN)
        net_event(3, buf, len);
        delay_us(250); sio_tx_byte(0x43);
        break;
    }
    case 0x52: {                                   // READ from the ring
        int len = aux1 ? aux1 : 128;
        if (len > 128) len = 128;
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        delay_us(250);
        if (net_avail() < (uint16_t)len) { sio_tx_byte(0x45); break; }
        sio_tx_byte(0x43); sio_wait_tx_empty();
        uint8_t sum = 0;
        delay_us(250);
        for (int i = 0; i < len; i++) {
            uint8_t b = net_ring[net_tail];
            net_tail = (net_tail + 1) & (NET_RING - 1);
            sio_tx_byte(b);
            uint16_t t = (uint16_t)sum + b;          // Atari end-around carry,
            sum = (uint8_t)((t & 0xFF) + (t >> 8));  // computed while streaming
        }
        sio_tx_byte(sum); sio_wait_tx_empty();
        break;
    }
    case 0x53: {                                   // STATUS
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        uint8_t st[4];
        uint16_t av = net_avail();
        st[0] = net_state_pc;
        st[1] = 0;
        st[2] = av & 0xFF;
        st[3] = av >> 8;
        uint8_t sum = sio_checksum(st, 4);
        delay_us(250); sio_tx_byte(0x43); sio_wait_tx_empty();
        delay_us(250);
        for (int i = 0; i < 4; i++) sio_tx_byte(st[i]);
        sio_tx_byte(sum); sio_wait_tx_empty();
        break;
    }
    default:
        break;                                     // SILENT on unknowns
    }
}

// ── R:/Modem device (0x50 = R1:) — 850-style modem for BobTerm et al. ────────
// BobTerm's built-in 850 driver speaks these command frames directly (no CIO
// handler needed).  CONFIGURE/CONTROL/STATUS are tiny; STREAM ('X') returns the
// 9-byte POKEY table and drops us into CONCURRENT MODE — a raw full-duplex byte
// relay between the Atari's POKEY serial port and the PC (atari_net.py --modem),
// which runs the Hayes-AT personality + telnet socket.  Concurrent mode OWNS the
// SIO bus (ANY command frame exits it), so pumping bridge_poll() here is safe —
// the INVESTIGATE #16 combined-load hazard is structurally absent (no ACK window
// to miss while the stream runs).  Baud: the Atari's POKEY RX is auto-bauded by
// the HW SIO handler; our TX uses reg_sio_divisor (8-bit => only 9600/19200 fit;
// lower rates would need a wider divisor = netlist change).  Reuses the N: ring +
// 0xA6 event framing; modem events use codes 0x0F-0x13 (distinct from N:'s 1-3).
//
// 9-byte POKEY block ($D200-$D208) per FujiNet modem.cpp sio_stream():
//   {AUDF_lo,0xA0, AUDF_hi,0xA0, AUDF_lo,0xA0, AUDF_hi,0xA0, 0x78}
// AUDF16 = POKEY 16-bit divisor for the baud; AUDC=0xA0 (vol0 pure tone),
// AUDCTL=0x78 (ch3+4 joined 16-bit @ 1.79 MHz).  sio_div 0 = TX rate can't be
// synthesised with the 8-bit divisor (unsupported in v1; the POKEY table is
// still correct, so a HW divisor widening is all that's needed later).
struct modem_baud_ent { uint16_t audf; uint8_t sio_div; };
static const struct modem_baud_ent modem_baud_tbl[8] = {
    /* 0x8   300 */ { 0x0BA0,   0 },
    /* 0x9   600 */ { 0x05CC,   0 },
    /* 0xA  1200 */ { 0x02E3,   0 },
    /* 0xB  1800 */ { 0x01EA,   0 },
    /* 0xC  2400 */ { 0x016E,   0 },
    /* 0xD  4800 */ { 0x00B3,   0 },
    /* 0xE  9600 */ { 0x0056, 186 },
    /* 0xF 19200 */ { 0x0028,  93 },
};
static uint8_t modem_baud_code = 0xF;              // default 19200 (= default divisor)
static uint8_t modem_dtr       = 1;

static void rs232_stream_loop(void);

static void sio_rs232(uint8_t cmd, uint8_t aux1, uint8_t aux2) {
    (void)aux2;
    switch (cmd) {
    case 0x42: {                                   // CONFIGURE (B): AUX1[3:0]=baud
        modem_baud_code = aux1 & 0x0F;
        if (modem_baud_code < 0x8) modem_baud_code = 0xF;
        net_head = net_tail = 0;                    // fresh link buffer
        net_state_pc = 0;
        net_event(0x0F, &modem_baud_code, 1);       // MODEM_CONFIG -> PC (resets it)
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();   // ACK
        delay_us(250); sio_tx_byte(0x43);           // COMPLETE (complete-only cmd)
        break;
    }
    case 0x41: {                                   // CONTROL (A): DTR/RTS/XMT bits
        if (aux1 & 0x80) {                          // [7]=DTR-change-enable
            uint8_t dtr = (aux1 & 0x40) ? 1 : 0;    // [6]=DTR state
            if (!dtr && modem_dtr) net_event(0x12, 0, 0);   // DTR drop => hang up
            modem_dtr = dtr;
        }
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();
        delay_us(250); sio_tx_byte(0x43);
        break;
    }
    case 0x53: {                                   // STATUS (S): 2-byte {err,handshake}
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();
        uint8_t st[2];
        st[0] = 0;                                  // no error bits
        // handshake byte: DSR[7:6] CTS[5:4] CRX[3:2] all high while connected,
        // RCV[0]=1 when RX data is waiting (FujiNet modem.cpp mdmStatus[1]).
        uint8_t hs = 0xC0 | 0x30;                   // DSR + CTS high = interface ready
        if (net_state_pc == 1) hs |= 0x0C;          // CRX (carrier) when connected
        if (net_avail())        hs |= 0x01;          // RCV data waiting
        st[1] = hs;
        uint8_t sum = sio_checksum(st, 2);
        delay_us(250); sio_tx_byte(0x43); sio_wait_tx_empty();
        delay_us(250);
        sio_tx_byte(st[0]); sio_tx_byte(st[1]); sio_tx_byte(sum);
        sio_wait_tx_empty();
        break;
    }
    case 0x58: {                                   // STREAM (X): POKEY table + concurrent
        const struct modem_baud_ent *be = &modem_baud_tbl[modem_baud_code - 0x8];
        uint8_t lo = be->audf & 0xFF, hi = be->audf >> 8;
        uint8_t tbl[9] = { lo, 0xA0, hi, 0xA0, lo, 0xA0, hi, 0xA0, 0x78 };
        uint8_t sum = sio_checksum(tbl, 9);
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();       // ACK
        delay_us(250); sio_tx_byte(0x43); sio_wait_tx_empty();       // COMPLETE
        delay_us(250);
        for (int i = 0; i < 9; i++) sio_tx_byte(tbl[i]);
        sio_tx_byte(sum); sio_wait_tx_empty();
        rs232_stream_loop();                        // -> raw concurrent byte relay
        break;
    }
    default:
        break;                                      // SILENT on unknowns
    }
}

// Concurrent-mode byte relay. Runs until the Atari asserts the next command
// frame (STATUS poll, CONTROL hang-up, or a re-issued STREAM). The HW SIO
// command snoop (reg_siocmd_b) is the exit signal — we do NOT ack it here, so
// the normal sio_poll_hwcapture() path processes it on the next poll.
static void rs232_stream_loop(void) {
    const struct modem_baud_ent *be = &modem_baud_tbl[modem_baud_code - 0x8];
    if (be->sio_div) reg_sio_divisor = be->sio_div; // match negotiated TX baud

    net_event(0x10, &modem_baud_code, 1);           // STREAM_START -> PC modem (also the "enter" log)

    uint8_t out[64];
    uint8_t entry_seq = (uint8_t)(reg_siocmd_b >> 16);  // seq of the 'X' frame
    uint32_t bad_frames = 0;

    for (;;) {
        bridge_poll();                              // service PC: NET_FEED -> ring

        // Atari -> PC: drain the RX FIFO in batches. A byte tagged with a
        // non-zero cmd_count is the start of a command frame — stop draining and
        // let the exit check below fire (the frame is latched in reg_siocmd_*).
        int n = 0;
        while (n < (int)sizeof(out) && !sio_rx_empty()) {
            uint16_t w = reg_sio_rx;
            if ((w >> 8) & 0x7F) break;
            out[n++] = (uint8_t)(w & 0xFF);
        }
        if (n) net_event(0x11, out, n);             // STREAM_DATA

        // PC -> Atari: drain the ring (BBS text + AT result codes) to POKEY, but
        // only a bounded batch per pass — a big burst at 19200 is ~0.5 ms/byte,
        // and blocking the whole ring here would stall bridge servicing and the
        // command-frame exit check, inviting a bridge-RX overrun. 32 bytes keeps
        // us cycling back to bridge_poll()/RX/exit every ~16 ms.
        for (int i = 0; i < 32 && net_avail(); i++) {
            uint8_t b = net_ring[net_tail];
            net_tail = (net_tail + 1) & (NET_RING - 1);
            sio_tx_byte(b);
        }

        // Exit ONLY on a VALID command frame (BobTerm re-issues 'X' to resume
        // after a STATUS poll). Spurious/corrupt captures — the concurrent stream
        // glitching the COMMAND line, or a frame mangled by the POKEY-mode
        // transition — are ack'd and IGNORED so the relay SURVIVES instead of
        // dropping the session. We log what we see (bounded) to learn BobTerm's
        // real post-XIO-40 behaviour.
        uint32_t sb = reg_siocmd_b;
        if ((sb & 0x0100) && ((uint8_t)(sb >> 16) != entry_seq)) {
            uint32_t a = reg_siocmd_a;                   // LE: dev,cmd,aux1,aux2
            uint8_t dev = a & 0xFF, cmd = (a >> 8) & 0xFF;
            uint8_t rxck = sb & 0xFF;
            uint8_t calc = sio_checksum((const uint8_t *)&a, 4);
            if (calc == rxck) {                          // real frame -> hand it off
                (void)bad_frames;
                break;
            }
            reg_siocmd_b = 0;                            // ack/clear the bad capture
            entry_seq = (uint8_t)(reg_siocmd_b >> 16);   // re-baseline the seq
            bad_frames++;
            if (bad_frames <= 3)                         // rate-limited (no flood)
                uart_printf("R: drop badframe dev=%b cmd=%b ck=%b!=%b\n",
                            dev, cmd, rxck, calc);
        }
    }

    if (be->sio_div) reg_sio_divisor = 0x5D;        // restore standard SIO baud (93)
    net_event(0x13, 0, 0);                          // STREAM_END (concurrent paused)
}

// ── H: SIO protocol (device 0x72) — CIO-shaped file ops over /HDD ───────────
// O(0x4F): aux1=mode(4 rd/8 wr/9 app/6 dir) aux2=handle; 64B name frame.
// R(0x52): aux1=len(1..128) aux2=handle -> data frame len bytes (caller sizes
//          via STATUS avail; short reads are an error by design).
// W(0x57): aux1=len aux2=handle; data frame.
// C(0x43): aux2=handle.   S(0x53): aux2=handle -> {err,flags,avail16}.
// X(0x58): aux1=32 rename ("OLD,NEW" frame) / 33 delete (name frame);
// 40 LIST / 41 MOUNT / 42 UNMOUNT / 43 CART / 44 BOOT / 45 STATUS / 47 OPENR = the
// sd: control set for ASH (spec: ash-tn-proposal.md §3, pinned 2026-10-14).
// Unknown commands: SILENT (boot-glitch lesson — never answer what you don't know).
extern int bridge_req;
extern char bridge_req_path[SD_PATH_MAX];
extern char mounted_atr_name[ATR_DRIVES][16];
int bridge_req_slot = 0;                       // drive index for deferred MOUNT/UNMOUNT

// OSD display name (16 B) = basename of an SD path.
static void name_from_path(char *dst, const char *path) {
    const char *base = strrchr(path, '/');
    strncpy(dst, base ? base + 1 : path, 16);
    dst[15] = '\0';
}

// XIO 45 STATUS as an H: text listing: "d1: name"…"d4: name", "cart: name",
// "xex: 0|1", "boot: basic|ash", "END" ('-' = empty). The shell polls this after
// a deferred MOUNT to see the result.
static int hdd_statuslist(int h) {
    if (hdd_open_f[h]) { f_close(&hdd_fil[h]); hdd_open_f[h] = 0; }
    hdd_dirlen = 0; hdd_dirpos = 0;
    for (int s = 0; s < ATR_DRIVES; s++) {
        char hd[5] = { 'd', (char)('1' + s), ':', ' ', 0 };
        hdd_text_put(hd);
        hdd_text_put((atr_mounted[s] || (s == 0 && xex_active)) ? mounted_atr_name[s] : "-");
        hdd_text_put("\x9b");
    }
    hdd_text_put("cart: "); hdd_text_put((reg_cart_mode & 0xff) ? mounted_cart_name : "-");
    hdd_text_put("\x9bxex: "); hdd_text_put(xex_active ? "1" : "0");
    hdd_text_put("\x9b" "boot: "); hdd_text_put(option_boot_ash ? "ash" : "basic");
    hdd_text_put("\x9b" "END\x9b");
    hdd_open_f[h] = 2;
    return 0;
}

// XIO 41–44 MOUNT/UNMOUNT/CART/BOOT are ACKed now and EXECUTED from the main loop
// through the PC Link's deferred-request path (never reset the core or do slow SD
// work inside the SIO handler; the shell polls STATUS afterwards). Serviced only
// while the OSD is closed, like the PC Link. 0 = queued, -1 = malformed frame.
static int sd_defer(int fn, char *frame) {
    int slot = frame[0] - '1';
    char *path = frame + 1;                        // MOUNT/UNMOUNT: frame[0] = drive
    if (fn == 44) {
        if (frame[0] == 'C') { bridge_req = 2; return 0; }
        if (frame[0] == 'W') { bridge_req = 3; return 0; }
        return -1;
    }
    if (fn == 43) { slot = 0; path = frame; }
    if (slot < 0 || slot >= ATR_DRIVES) return -1;
    if (fn == 42) { bridge_req = 5; bridge_req_slot = slot; return 0; }
    if (!path[0]) return -1;
    if (f_stat(path, 0) != FR_OK) {                // a name cut at HDD_LFN_W: resolve it now,
        const char *r = sd_resolve(path);          // so the shell's answer is truthful
        if (!r) return -1;
        path = (char *)r;
    }
    strncpy(bridge_req_path, path, sizeof(bridge_req_path) - 1);
    bridge_req_path[sizeof(bridge_req_path) - 1] = 0;
    char *ext = strrchr(path, '.');
    if (fn == 43) bridge_req = 6;
    else if (ext && strcasecmp(ext, ".xex") == 0) bridge_req = 1;   // = atari.py run (D1:)
    else { bridge_req = 4; bridge_req_slot = slot; }
    return 0;
}

static void sio_hdd(uint8_t cmd, uint8_t aux1, uint8_t aux2) {
    uint8_t *buf = sio_sector_buf;
    int h = aux2 & 0x03;
    switch (cmd) {
    case 0x4F: {                                   // OPEN
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        if (sio_rx_data_frame(buf, 64)) { delay_us(250); sio_tx_byte(0x4E); break; }
        // ACK the data frame IMMEDIATELY — the OS's window for it is ~1-16 ms
        // and the SD work below takes tens of ms. Slow work belongs between
        // ACK and 'C'/'E' (the v2.4 disk-write lesson, re-hit here on HW:
        // BASIC OPEN "H:" returned a timeout error). Same fix in WRITE/XIO.
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();
        buf[63] = 0;
        int r = hdd_open((char *)buf, aux1, h);
        delay_us(250); sio_tx_byte(r == 0 ? 0x43 : 0x45);
        break;
    }
    case 0x52: {                                   // READ
        int len = aux1 ? aux1 : 128;
        if (len > 128) len = 128;
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        int got = hdd_read(h, buf, len);
        delay_us(250);
        if (got != len) { sio_tx_byte(0x45); break; }   // undersized = error
        sio_tx_byte(0x43); sio_wait_tx_empty();
        uint8_t sum = sio_checksum(buf, len);
        delay_us(250);
        for (int i = 0; i < len; i++) sio_tx_byte(buf[i]);
        sio_tx_byte(sum); sio_wait_tx_empty();
        break;
    }
    case 0x57: {                                   // WRITE
        int len = aux1 ? aux1 : 128;
        if (len > 128) len = 128;
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        if (sio_rx_data_frame(buf, len)) { delay_us(250); sio_tx_byte(0x4E); break; }
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();  // data ACK first (see OPEN)
        int r = hdd_write(h, buf, len);
        delay_us(250); sio_tx_byte(r == 0 ? 0x43 : 0x45);
        break;
    }
    case 0x43: {                                   // CLOSE
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        int r = hdd_close(h);
        delay_us(250); sio_tx_byte(r == 0 ? 0x43 : 0x45);
        break;
    }
    case 0x53: {                                   // STATUS
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        uint8_t st[4];
        hdd_status(h, st);
        uint8_t sum = sio_checksum(st, 4);
        delay_us(250); sio_tx_byte(0x43); sio_wait_tx_empty();
        delay_us(250);
        for (int i = 0; i < 4; i++) sio_tx_byte(st[i]);
        sio_tx_byte(sum); sio_wait_tx_empty();
        break;
    }
    case 0x58: {                                   // XIO: 32 rename, 33 delete
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        if (sio_rx_data_frame(buf, 64)) { delay_us(250); sio_tx_byte(0x4E); break; }
        delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();  // data ACK first (see OPEN)
        int start = buf[62] | (buf[63] << 8);                    // XIO 40 start index (before the terminator)
        buf[63] = 0;
        int r = -1;
        if (aux1 == 33) r = hdd_delete((char *)buf);
        else if (aux1 == 32) {
            char *comma = strchr((char *)buf, ',');
            if (comma) { *comma = 0; r = hdd_rename((char *)buf, comma + 1); }
        }
        else if (aux1 == 40) {                                   // sd: LIST path, start@62..63
            buf[62] = 0;
            r = hdd_list((char *)buf, start, h);
        }
        else if (aux1 == 45) r = hdd_statuslist(h);
        else if (aux1 == 47) r = hdd_openr((char *)buf, h);
        else if (aux1 >= 41 && aux1 <= 44) r = sd_defer(aux1, (char *)buf);
        else if (aux1 == 48) {                                   // WRITEMODE 0 ro / 1 rw / 2 query
            if (buf[0] == 2) {
                hdd_drop(h);
                hdd_dirlen = 0; hdd_dirpos = 0;
                hdd_text_put(sd_rw ? "rw\x9b" "END\x9b" : "ro\x9b" "END\x9b");
                hdd_open_f[h] = 2; r = 0;
            } else if (buf[0] <= 1) { sd_rw = buf[0]; r = 0; }
        }
        else if (aux1 == 49) r = sd_openw((char *)buf, h);
        else if (aux1 == 50) r = sd_delete((char *)buf, h);
        else if (aux1 == 51) {                                   // old, 0, new, 0
            int n = strlen((char *)buf);
            r = (n < 62) ? sd_rename((char *)buf, (char *)buf + n + 1, h) : -1;
        }
        else if (aux1 == 52) r = sd_mkdir((char *)buf);
        delay_us(250); sio_tx_byte(r == 0 ? 0x43 : 0x45);
        break;
    }
    default:
        break;                                     // SILENT on unknowns
    }
}

// ── P: printer emulation (device 0x40 / P1:) — one-way Atari->PC text ───────
// STATUS + WRITE, 820/825-style (frame length by AUX1: N=40, S=29, D=21).
// Payload is forwarded to the PC serial as "PRN: ..." lines: ATASCII EOL ($9B)
// ends a line; frames without an EOL are continuations (80-col AtariWriter
// lines span two frames), so the prefix is emitted only at line start.
// Zero idle cost: this only runs when the Atari actually prints.
static int prn_line_open = 0;
static char prn_buf[240];
static int prn_len = 0;
// Printer text is BUFFERED and flushed only while the serial channel is free
// (bridge_quiet==0): a print job landing inside a transfer/typing session must
// not corrupt the protocol stream — and must not be lost either (both
// HW-observed 2026-07-18). Called from bridge_poll (runs in every loop).
static void prn_append(const char *t) {
    while (*t && prn_len < (int)sizeof(prn_buf) - 1)
        prn_buf[prn_len++] = *t++;
}
static void prn_flush(void) {
    if (prn_len == 0 || bridge_quiet)
        return;
    prn_buf[prn_len] = '\0';
    uart_printf("%s", prn_buf);
    prn_len = 0;
}
static void sio_printer(uint8_t cmd, uint8_t aux1) {
    uint8_t *buf = sio_sector_buf;
    switch (cmd) {
    case 0x53: {                                   // STATUS
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();
        uint8_t st[4] = {0x00, aux1, 0xE0, 0x00};
        uint8_t sum = sio_checksum(st, 4);
        delay_us(250);
        sio_tx_byte(0x43); sio_wait_tx_empty();
        delay_us(250);
        for (int i = 0; i < 4; i++) sio_tx_byte(st[i]);
        sio_tx_byte(sum); sio_wait_tx_empty();
        break;
    }
    case 0x57: {                                   // WRITE one frame
        int len = (aux1 == 'S') ? 29 : (aux1 == 'D') ? 21 : 40;
        delay_us(250);
        sio_tx_byte(0x41); sio_wait_tx_empty();    // ACK command
        int r = sio_rx_data_frame(buf, len);
        delay_us(250);
        if (r != 0) { sio_tx_byte(0x4E); break; }  // NAK: OS resends
        sio_tx_byte(0x41); sio_wait_tx_empty();    // ACK data
        delay_us(250);
        sio_tx_byte(0x43);                         // Complete
        int eol = 0;
        char line[44];
        int k = 0;
        for (int i = 0; i < len; i++) {
            uint8_t c = buf[i];
            if (c == 0x9B) { eol = 1; break; }
            c &= 0x7F;                             // strip inverse video
            line[k++] = (c >= 32 && c < 127) ? (char)c : ' ';
        }
        line[k] = '\0';
        if (!prn_line_open) prn_append("PRN: ");
        prn_append(line);
        prn_line_open = !eol;
        if (eol) prn_append("\n");
        prn_flush();                    // prints now if the channel is free
        break;
    }
    default:
        delay_us(250);
        sio_tx_byte(0x4E);
        break;
    }
}

// Send an SIO read response frame: ACK, COMPLETE, then `len` data bytes + the
// end-around-carry checksum. Used for the small 850 poll responses.
static void sio_read_response(const unsigned char *buf, int len) {
    delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();      // ACK
    delay_us(250); sio_tx_byte(0x43); sio_wait_tx_empty();      // COMPLETE
    delay_us(250);
    uint8_t sum = 0;
    for (int i = 0; i < len; i++) {
        sio_tx_byte(buf[i]);
        uint16_t t = (uint16_t)sum + buf[i];
        sum = (uint8_t)((t & 0xFF) + (t >> 8));
    }
    sio_tx_byte(sum); sio_wait_tx_empty();
}

// Stream a file from the SD as an SIO read response (ACK, [open], COMPLETE, data
// + checksum). Reuses xex_file (idle during the coldstart bootstrap) and the
// 256 B sector buffer — no big RAM blob. 'E' if the file is missing.
static void sio_stream_file(const char *path) {
    delay_us(250); sio_tx_byte(0x41); sio_wait_tx_empty();      // ACK
    if (f_open(&xex_file, path, FA_READ) != FR_OK) {
        delay_us(250); sio_tx_byte(0x45); sio_wait_tx_empty();  // ERROR (no file)
        return;
    }
    delay_us(250); sio_tx_byte(0x43); sio_wait_tx_empty();      // COMPLETE
    delay_us(250);
    uint8_t sum = 0; UINT br;
    do {
        if (f_read(&xex_file, sio_sector_buf, sizeof(sio_sector_buf), &br) != FR_OK)
            break;
        for (UINT i = 0; i < br; i++) {
            sio_tx_byte(sio_sector_buf[i]);
            uint16_t t = (uint16_t)sum + sio_sector_buf[i];
            sum = (uint8_t)((t & 0xFF) + (t >> 8));
        }
    } while (br == sizeof(sio_sector_buf));
    f_close(&xex_file);
    sio_tx_byte(sum); sio_wait_tx_empty();
}

// 850 R: handler bootstrap — the XL/XE OS coldstart poll + relocator/handler
// download, FujiNet-compatible (serves the Altirra 850 handler in r850_blobs.h):
//   0x40 Type-3/4 poll (directed R1: = aux1 'R', aux2 1) -> {hsize16, $50, 0}
//   0x3F Type-1 poll  -> 12-byte boot block (load $21 reply to $0500, run it)
//   0x21 -> the 341-byte relocator      0x26 -> the 1281-byte handler
// The OS runs the relocator @ $0500, which downloads the handler ($26) to MEMLO,
// relocates it, and installs R: in HATABS — all before the disk (BobTerm) boots.
// Returns 1 if it handled the frame.
// Are the handler + relocator actually on the SD? If not, we must NOT answer the
// poll — otherwise the OS would boot-block, try to download, and get an error mid-
// coldstart (possible stall). Missing blobs -> stay silent -> BobTerm just reports
// "No modem handler" (graceful), and a normal boot is undisturbed.
static int r850_blobs_present(void) {
    // f_open (not f_stat) — f_open is already linked all over the firmware, so this
    // pulls in no new FatFs code (BSRAM is tight). xex_file is idle at coldstart.
    if (f_open(&xex_file, R850_HANDLER_PATH, FA_READ) != FR_OK) return 0;
    f_close(&xex_file);
    if (f_open(&xex_file, R850_RELOCATOR_PATH, FA_READ) != FR_OK) return 0;
    f_close(&xex_file);
    return 1;
}

static int sio_r850_boot(uint8_t cmd, uint8_t aux1, uint8_t aux2) {
    switch (cmd) {
    case 0x3F: {                                   // Type-1 poll -> boot block
        unsigned char bb[12] = {
            0x50, 0x01, 0x21, 0x40, 0x00, 0x05, 0x08, 0x00,
            R850_RELOCATOR_SIZE & 0xFF, R850_RELOCATOR_SIZE >> 8, 0x00, 0x00 };
        sio_read_response(bb, 12);
        return 1;
    }
    case 0x40:                                     // Type-3/4 poll — R1: only
        if (aux1 == 0x52 && aux2 == 0x01 && r850_blobs_present()) {
            unsigned char t4[4] = {
                R850_HANDLER_SIZE & 0xFF, R850_HANDLER_SIZE >> 8, 0x50, 0x00 };
            sio_read_response(t4, 4);
            return 1;
        }
        return 0;
    case 0x21:                                     // download relocator (from SD)
        sio_stream_file(R850_RELOCATOR_PATH);
        return 1;
    case 0x26:                                     // download handler (from SD)
        sio_stream_file(R850_HANDLER_PATH);
        return 1;
    }
    return 0;
}

void sio_process_command(void) {
    // NOTE: auto-baud tuning removed (T2) — it read reg_sio_divisor, which is a
    // *different* (measured-receive) register than the TX divisor it writes, and
    // could silently corrupt the TX baud. TX divisor stays fixed (set in sio_init).

    uint8_t device = sio_cmd_buf[0];
    uint8_t cmd = sio_cmd_buf[1];
    uint8_t aux1 = sio_cmd_buf[2];
    uint8_t aux2 = sio_cmd_buf[3];
    uint8_t checksum = sio_cmd_buf[4];
    
    // Verify checksum of command frame (end-around carry, same as the Atari)
    uint8_t calc_sum = sio_checksum(sio_cmd_buf, 4);
    if (calc_sum != checksum) {
        uart_printf("cmd cksum %b != %b\n", checksum, calc_sum);
        dbg_sio_err_count++;
        return;
    }
    
    // 850 R: handler bootstrap: the coldstart poll ($40/$3F) and relocator/handler
    // downloads ($21/$26). GATED on option_modem (default OFF): when off, this whole
    // block is skipped and the firmware stays SILENT to the OS's coldstart handler
    // poll, so a normal gaming boot is byte-for-byte unchanged. Only when the user
    // opts in (OSD Options -> Modem: On) does the OS auto-load the R: handler.
    if (option_modem &&
        (cmd == 0x3F || cmd == 0x40 || cmd == 0x21 || cmd == 0x26 || device == 0x4F)) {
        if ((device == 0x4F || device == 0x50) &&
            (cmd == 0x3F || cmd == 0x40 || cmd == 0x21 || cmd == 0x26)) {
            sio_wait_cmd_high();
            if (sio_r850_boot(cmd, aux1, aux2)) return;
        }
        if (device == 0x4F) return;                // never fall through for polls
    }

    // N: network device (0x71) — PC is the network processor
    if (device == 0x71) {
        dbg_last_sio_cmd = cmd;
        sio_wait_cmd_high();
        sio_net(cmd, aux1, aux2);
        return;
    }

    // R1: modem device (0x50) — 850-style; concurrent mode relays to the PC.
    // The Atari's own POKEY drives the concurrent baud, so this coexists with
    // BobTerm booting off D1: (disk ops happen between stream sessions).
    if (device == 0x50) {
        dbg_last_sio_cmd = cmd;
        sio_wait_cmd_high();
        sio_rs232(cmd, aux1, aux2);
        return;
    }

    // H: hard-drive file device (0x72)
    if (device == 0x72) {
        dbg_last_sio_cmd = cmd;
        sio_wait_cmd_high();
        sio_hdd(cmd, aux1, aux2);
        return;
    }

    // P1: printer (device 0x40) — one-way Atari->PC text channel
    if (device == 0x40) {
        dbg_last_sio_cmd = cmd;
        sio_wait_cmd_high();
        sio_printer(cmd, aux1);
        return;
    }

    // Respond to D1:-D4: (Device IDs 0x31-0x34; D3/D4 = config/bridge drives)
    if (device < 0x31 || device > 0x30 + ATR_DRIVES) {
        return;
    }
    int slot = device - 0x31;

    // An EMPTY drive slot stays SILENT — no drive on the bus. Answering 'E' to
    // the OS's boot probe makes it loop "BOOT ERROR" instead of falling through
    // to BASIC (HW-hit 2026-07-18 when the sio_poll mounted-gate moved to make
    // the printer reachable; the gate belongs per-device, not globally).
    if (!atr_mounted[slot] && !(slot == 0 && xex_active))
        return;

    uint16_t sector = aux1 | (aux2 << 8);
    dbg_last_sio_cmd = cmd;
    dbg_last_sio_sector = sector;
    dbg_last_sio_status = 0;

    // Send the ACK as early as the protocol allows: wait only until the Atari
    // releases the command line (it's then turning around to receive), instead
    // of a fixed multi-ms delay. On this fast machine the ACK window is narrow,
    // so minimizing response latency is what lets the ACK land inside it.
    sio_wait_cmd_high();

    switch (cmd) {
        case 0x53: { // Status command
            // 1. Send ACK (with command-to-ACK SIO delay)
            delay_us(250);
            sio_tx_byte(0x41); // 'A'
            sio_wait_tx_empty();
            
            // 2. Prepare status block (4 bytes)
            uint8_t status_block[4];
            status_block[0] = 0x10; // Drive active (bit 4)
            if (atr_sector_size[slot] == 256) {
                status_block[0] |= 0x20; // Double density (bit 5)
            }
            if (atr_readonly[slot]) {
                status_block[0] |= 0x08; // Write protected (bit 3)
            }
            
            status_block[1] = 0xFF; // Hardware status
            status_block[2] = 0xE0; // Timeout
            status_block[3] = 0x00;
            
            // Calculate status block checksum (Atari end-around carry)
            uint8_t sum = sio_checksum(status_block, 4);

            // 3. Delay 1ms (ACK-to-Complete delay)
            delay_us(250);

            // 4. Send Complete (must precede the data frame for reads/status)
            sio_tx_byte(0x43); // 'C'
            sio_wait_tx_empty();

            // 5. Delay 1ms (Complete-to-Data delay)
            delay_us(250);

            // 6. Send status bytes
            for (int i = 0; i < 4; i++) {
                sio_tx_byte(status_block[i]);
            }

            // 7. Send checksum
            sio_tx_byte(sum);
            sio_wait_tx_empty();
            break;
        }
        
        case 0x52: { // Read sector command
            // NO per-sector uart_printf here: a working DOS reads hundreds of
            // sectors and the log flood crash-loops the BL616's FT2232-emu USB
            // stack (HW-proven 2026-07-20: first successful MyDOS boot = serial
            // link started flapping). dbg_sio_read_count / dbg_last_sio_sector
            // carry the same info to STATUS and the OSD debug line.
            uint8_t *sector_buf = sio_sector_buf;
            int sector_len = 128;
            
            // 1. Send ACK first to satisfy the tight 16ms command-to-ACK window
            delay_us(250);
            sio_tx_byte(0x41); // 'A' (ACK)
            sio_wait_tx_empty();
            
            // 2. Perform the slow read from the SD card (takes several milliseconds)
            int r = (slot == 0 && xex_active)
                        ? xex_read_sector(sector, sector_buf, &sector_len)
                        : atr_read_sector(slot, sector, sector_buf, &sector_len);
            if (r == 0) {
                // Calculate checksum of sector data (Atari end-around carry)
                uint8_t sum = sio_checksum(sector_buf, sector_len);

                // 3. Delay 1ms (ACK-to-Complete delay)
                delay_us(250);

                // 4. Send Complete (must precede the data frame for reads)
                sio_tx_byte(0x43); // 'C' (Complete)
                sio_wait_tx_empty();

                // 5. Delay 1ms (Complete-to-Data delay)
                delay_us(250);

                // 6. Send sector data
                for (int i = 0; i < sector_len; i++) {
                    sio_tx_byte(sector_buf[i]);
                }

                // 7. Send checksum
                sio_tx_byte(sum);
                sio_wait_tx_empty();
            } else {
                uart_printf("rd %d fail\n", sector);
                dbg_last_sio_status = r;
                dbg_sio_err_count++;
                delay_us(250);
                sio_tx_byte(0x45); // 'E' (Error)
            }
            break;
        }
        
        case 0x57:   // Write sector command (with verify)
        case 0x50: { // Write sector command (without verify)
            // no per-sector log — see READ (BL616 flood)
            uint8_t *sector_buf = sio_sector_buf;
            int sector_len = (atr_sector_size[slot] == 128 || sector <= 3) ? 128 : 256;

            // Send ACK (with command-to-ACK SIO delay)
            delay_us(250);
            sio_tx_byte(0x41); // 'A'
            sio_wait_tx_empty();

            // Read data frame from computer
            int r = sio_rx_data_frame(sector_buf, sector_len);
            if (r == 0) {
                // Data frame verified: ACK it IMMEDIATELY — the computer's window for
                // this ACK is tight (sub-16 ms), and the SD write + f_sync below can
                // take tens of ms (FAT update, card GC). Doing the write before the
                // ACK made the OS time out and retry, leaving multi-sector operations
                // (data+VTOC+directory) half-applied = a corrupted filesystem. The
                // slow operation belongs between ACK and 'C'/'E', which is what the
                // long OS timeout is for.
                delay_us(250);
                sio_tx_byte(0x41); // 'A'
                sio_wait_tx_empty();

                int wr = atr_readonly[slot] ? -9
                          : atr_write_sector(slot, sector, sector_buf, sector_len);
                delay_us(250);
                if (wr == 0) {
                    sio_tx_byte(0x43); // 'C'
                } else {
                    // Post-ACK failures report 'E' (OS error 144), like a real drive
                    // with a write-protected/failing disk. NAK is only valid in the
                    // ACK slot.
                    uart_printf("wr %d fail %d\n", sector, wr);
                    dbg_last_sio_status = wr;
                    dbg_sio_err_count++;
                    sio_tx_byte(0x45); // 'E'
                }
            } else {
                uart_printf("rx frame sec %d err %d\n", sector, r);
                dbg_last_sio_status = r;
                dbg_sio_err_count++;
                delay_us(250);
                sio_tx_byte(0x4E); // 'N' (NAK) — asks the OS to resend the frame
            }
            break;
        }

        case 0x21:   // Format disk (image's own geometry)
        case 0x22: { // Format enhanced/medium density (1050 ED only)
            uart_printf("SIO FORMAT %b\n", cmd);
            uint8_t *sector_buf = sio_sector_buf;
            int sector_len = (atr_sector_size[slot] == 256) ? 256 : 128;
            uint32_t data_size = atr_mounted[slot]
                ? f_size(&atr_file[slot]) - atr_hdr_off[slot] : 0;
            // NAK what we can't do: empty/read-only drive, or 0x22 on a non-ED
            // image (DOS 2.5 probes 0x22 and falls back to 0x21 on NAK).
            if (!atr_mounted[slot] || atr_readonly[slot] ||
                (cmd == 0x22 && data_size != 1040u * 128u)) {
                dbg_last_sio_status = -9;
                dbg_sio_err_count++;
                delay_us(250);
                sio_tx_byte(0x4E); // 'N'
                break;
            }
            delay_us(250);
            sio_tx_byte(0x41); // 'A'
            sio_wait_tx_empty();

            // Zero-fill the image (may take seconds — the OS format timeout is long).
            int r = atr_format(slot);
            if (r != 0) {
                uart_printf("Format failed (%d)\n", r);
                dbg_last_sio_status = r;
                dbg_sio_err_count++;
            }
            // 'C'/'E' + data frame: the bad-sector table, all $FF = no bad sectors.
            // The frame is sent after 'E' too — the OS reads it either way.
            memset(sector_buf, 0xFF, sector_len);
            uint8_t sum = sio_checksum(sector_buf, sector_len);
            delay_us(250);
            sio_tx_byte(r == 0 ? 0x43 : 0x45); // 'C' / 'E'
            sio_wait_tx_empty();
            delay_us(250);
            for (int i = 0; i < sector_len; i++) {
                sio_tx_byte(sector_buf[i]);
            }
            sio_tx_byte(sum);
            sio_wait_tx_empty();
            break;
        }
        
        default:
            uart_printf("SIO? %b\n", cmd);
            dbg_sio_err_count++;
            delay_us(250);
            sio_tx_byte(0x4E); // 'N' (NAK)
            break;
    }
}

// sio_poll() — call as frequently as possible from the main loop.
#ifndef SIO_SW_FALLBACK
// Phase B: hardware command-frame capture path (DEFAULT; build -DSIO_SW_FALLBACK for the
// old software-assembly path).
// The 5-byte command frame is assembled in the FPGA (sio_handler snoop); we poll a
// ready flag + seq counter, read the bytes, flush the command bytes the snoop left
// in the RX FIFO, then dispatch exactly as the software path does. The real-time SIO
// timing lives in hardware so a busy firmware loop can no longer miss a command.
static uint8_t sio_hw_last_seq = 0;
static void sio_poll_hwcapture(void) {
    // (no mounted-gate: the P: printer must answer even with no disks attached)

    uint32_t b = reg_siocmd_b;
    uint8_t status = (b >> 8) & 0xff;        // b0=ready b1=error b2=active b3=overrun
    uint8_t seq    = (b >> 16) & 0xff;
    if (!(status & 0x01)) return;            // no command ready
    if (seq == sio_hw_last_seq) return;      // already serviced this frame
    sio_hw_last_seq = seq;

    uint32_t a = reg_siocmd_a;
    sio_cmd_buf[0] = a & 0xff;               // device
    sio_cmd_buf[1] = (a >> 8) & 0xff;        // command
    sio_cmd_buf[2] = (a >> 16) & 0xff;       // aux1
    sio_cmd_buf[3] = (a >> 24) & 0xff;       // aux2
    sio_cmd_buf[4] = b & 0xff;               // checksum
    reg_siocmd_b = 0;                        // ack / re-arm

    // The snoop left the 5 command bytes in the RX FIFO. The data frame (for write
    // commands) only arrives after we ACK, so the FIFO holds exactly those 5 now —
    // drain them so the upcoming data phase starts clean.
    while (!sio_rx_empty()) { (void)reg_sio_rx; }

    sio_process_command();
    sio_cmd_idx = 0;
    while (!sio_rx_empty()) { (void)reg_sio_rx; }
}
#endif

// Accumulates SIO command frame bytes using cmd_count from the FIFO word:
//   cmd_count == 1..5: byte is part of a command frame (1=first, 5=checksum)
//   cmd_count == 0:    data-phase byte (handled inside sio_process_command)
// We reset if too much time passes without completing a frame (line glitch recovery).
// The PBI disk (pbi_disk.s). Its ROM offers us every "read sector" and "status" the OS's
// SIO is asked for on a disk drive by flipping the request bit ($D1FE, read here in
// reg_video_opts bit 8) and waits for the same value in the ROM's P_DONE. The request
// itself is the caller's DCB ($0300). We answer in the ROM, never in the Atari's RAM (the
// 6502 copies the bytes to the caller's buffer, wherever PORTB has put it): P_RESULT 1 with
// the bytes in P_BUF, or 0 = not ours, and the OS uses the serial port as if this device
// were not there (no disk in that drive, a length that is not the sector's, a read error:
// the serial path then reports it as it always did).
static void pbi_poll(void) {
    if (!pbi_on) return;
    uint8_t req = (reg_video_opts >> 8) & 1;
    if (req == pbi_done) return;
    volatile uint8_t *dcb = (volatile uint8_t *)(0x00200000 + 0x0300);
    volatile uint8_t *rom = (volatile uint8_t *)0x003F2000;
    uint8_t cmd = dcb[2], res = 0;
    int slot = (int)dcb[1] - 1;
    int len = dcb[8] | (dcb[9] << 8);
    uint16_t sector = dcb[10] | (dcb[11] << 8);
    if (dcb[0] == 0x31 && slot >= 0 && slot < ATR_DRIVES
        && (atr_mounted[slot] || (slot == 0 && xex_active))) {
        uint8_t *buf = sio_sector_buf;
        int n = 0;
        if (cmd == 0x53) {
            buf[0] = 0x10 | (atr_sector_size[slot] == 256 ? 0x20 : 0)
                          | (atr_readonly[slot] ? 0x08 : 0);
            buf[1] = 0xFF; buf[2] = 0xE0; buf[3] = 0x00;
            n = 4;
        } else if (cmd == 0x52) {
            int sl = 128;
            int r = (slot == 0 && xex_active) ? xex_read_sector(sector, buf, &sl)
                                              : atr_read_sector(slot, sector, buf, &sl);
            if (r == 0) n = sl;
        }
        if (n && n == len) {
            for (int i = 0; i < n; i++) rom[PBI_P_BUF + i] = buf[i];
            res = 1;
            pbi_count++;
            dbg_last_sio_cmd = cmd;
            dbg_last_sio_sector = sector;
            dbg_last_sio_status = 0;
        }
    }
    rom[PBI_P_RESULT] = res;
    pbi_done = req;
    rom[PBI_P_DONE] = req;
}

void sio_poll(void) {
#ifndef SIO_SW_FALLBACK
    pbi_poll();
    sio_poll_hwcapture();
    return;
#endif
    if (!atr_mounted[0] && !atr_mounted[1] && !xex_active) return;

    // Timeout: if a partial frame sits for >200 ms, reset accumulator
    if (sio_cmd_idx > 0 && (time_millis() - sio_cmd_timeout) > 200) {
        uart_printf("SIO: frame timeout, resetting (had %d bytes)\n", sio_cmd_idx);
        sio_cmd_idx = 0;
    }

    for (int i = 0; i < 256 && !sio_rx_empty(); i++) {
        uint16_t rx_val  = reg_sio_rx;
        uint8_t  byte      = rx_val & 0xFF;
        uint8_t  cmd_active = (rx_val >> 8) & 1;

        if (!cmd_active) {
            // Data-phase byte — not expected here; ignore
            continue;
        }

        // A command frame starts if we were idle (sio_cmd_idx == 0) or if a timeout occurred (>50ms gap)
        if (sio_cmd_idx == 0 || (time_millis() - sio_cmd_timeout) > 50) {
            sio_cmd_idx     = 0;
            sio_cmd_timeout = time_millis();
        } else {
            sio_cmd_timeout = time_millis();
        }

        // Accept byte if it's the next expected one
        if (sio_cmd_idx < 5) {
            sio_cmd_buf[sio_cmd_idx++] = byte;
        }

        if (sio_cmd_idx == 5) {
            sio_process_command();
            sio_cmd_idx = 0;

            // Anti-lag resync: the response above blocks for several ms, during
            // which the Atari may fire off command retries that pile up in the RX
            // FIFO. Those are stale — answering them puts us permanently a step
            // behind the Atari (its ACK window has already closed). Discard them
            // and let the NEXT sio_poll catch the Atari's current, fresh command.
            while (!sio_rx_empty()) { (void)reg_sio_rx; }
            break;
        }
    }
}

// Cold-boot the Atari. Caller flips booted/overlay.
// Uses load_system_roms()'s LONG clean reset (core held down for the full ROM
// reload), NOT a short reg_romload_ctrl pulse: the 20 ms pulse was an
// intermittent-stall lottery — the 6502 sometimes never came back (black
// screen, RTCLOK frozen, COLDST still 1; HW-autopsied 2026-07-19 after a
// cart detach). Identical to the fix that cured xex attach-auto-boot (#2)
// and Boot OS (#3): every cold-boot flow now shares the proven sequence.
// Default cartridge (Options "Boot: ASH" / atari.ini boot=ash). Called from the power-on
// path and from cold_boot_atari(): when a cold boot finds the cart slot EMPTY, /ASH.CAR
// goes in. So power-on, Hard Reset, Cart->Detach and a bridge cold reset all come back
// to the shell; a game cart attached from the OSD is only "borrowed" (its mode is set
// before the cold boot, never overridden); Boot to OS / Boot to BASIC bypass this (they
// call load_system_roms directly). Missing or bad file = silent fallback to BASIC (the
// HDD.ATR rule): the OSD Cart line stays "None" and the uart log says why.
static void load_default_cart(void) {
    if (!option_boot_ash || (reg_cart_mode & 0xff) != 0) return;
    mount_silent = 1;
    if (load_cartridge(ASH_CART_FILE) == 0)
        strcpy(mounted_cart_name, "ASH.CAR");
    else
        uart_printf("boot: no %s -> BASIC\n", ASH_CART_FILE);
    mount_silent = 0;
}

// Take the ASH cart OUT for one boot: Boot to BASIC, and every .xex boot (an enabled
// cartridge takes the boot before the OS ever looks at D1:, so `atari.py run` and OSD
// Attach .xex would otherwise land in the shell). A game cart stays in, as today.
// The next Hard Reset / Detach / bridge cold boot puts ASH back (load_default_cart).
static void drop_default_cart(void) {
    if (strcmp(mounted_cart_name, "ASH.CAR") != 0) return;
    reg_cart_mode = 0;
    strcpy(mounted_cart_name, "None");
}

static void cold_boot_atari(void) {
    reg_virt_kbd_0 = 0x00000000;
    apply_machine_options();                        // RAM_SELECT stable before core leaves reset
    sio_init();
    load_default_cart();                            // boot=ash and slot empty -> /ASH.CAR
    *(volatile uint8_t *)(0x00200000 + 0x0244) = 1; // COLDST = 1 (Cold start)
    load_system_roms();                             // long clean reset + release
}

// Cold-boot the virtual XEX disk on D1: with OPTION held (BASIC disabled), then
// keep servicing SIO so the boot loader's sector reads are answered during boot.
static void cold_boot_xex(void) {
    drop_default_cart();                            // the xex must get the boot, not ASH
    reg_virt_kbd_0 = 0x00410000;                    // hold OPTION (disable BASIC)
    sio_init();                                     // SIO ready before the core is released
    // Use the SAME reliable sequence as the "Boot OS" menu item, which boots an attached
    // .xex correctly. load_system_roms() holds the core in reset for the full ROM reload
    // (a long, clean hold) and sets COLDST=1, then releases. The previous short
    // reg_romload_ctrl pulse (delay 20) left the attach-auto-boot intermittently stuck while
    // "Boot OS" always worked (HW-observed 2026-06-30: attach->stuck, Hard->stuck, Boot OS->loads).
    load_system_roms();
   
    // CRITICAL: hide the OSD before servicing the boot. The overlay MASKS inputs to the core
    // while it is on, so the held OPTION (reg_virt_kbd_0) never reaches the Atari and BASIC is
    // NOT disabled -> the .xex boots to the BASIC blue screen / loads with BASIC resident in
    // $A000-$BFFF and garbles. The "Boot OS" menu item works only because it calls overlay(0)
    // before its sio_delay(). Mirror that here.
    overlay(0);
    sio_delay(600);                                 // serve boot reads while OPTION held + UNMASKED
    reg_virt_kbd_0 = 0x00000000;                    // release OPTION
}

// Per-drive object menu (entered by selecting "Dn: <name>" on the main menu).
// Returns 0 = nothing, 1 = disk attached (*sel_idx names it), 2 = detached,
// 3 = XEX attached, 4 = new blank disk created+attached (name already copied
// into cur_name — no *sel_idx).
int menu_drive(int slot, char *cur_name, int *sel_idx) {
    int choice = 0;
    while (1) {
        clear();
        bar_row(1, "DISK DRIVE", 0);
        cursor(2, 9);
        printf("D%d: %s%s", slot + 1, cur_name,
               (atr_mounted[slot] && atr_readonly[slot]) ? " (RO)" : "");
        cursor(2, 11);
        print("1) Attach (.atr/.xfd/.xex)...");
        cursor(2, 12);
        print("2) New blank disk (90K)");
        cursor(2, 13);
        print("3) Detach");
        cursor(2, 14);
        print("<< Back");
        delay(300);
        for (;;) {
            uart_keyboard_poll();
            sio_poll();
            bridge_poll();
            if (joy_choice(11, 4, &choice) == 1) {
                if (choice == 0) {
                    delay(300);
                    int r = menu_loadrom(sel_idx, 0, slot);
                    if (r == 0) return 1;   // ATR attached
                    if (r == 3) return 3;   // XEX attached — caller cold-boots it
                    break;                  // backed out — redraw
                } else if (choice == 1) {
                    // Unformatted image: DOS's "Format disk" works on it (SIO
                    // FORMAT is implemented) — no PC needed for a writable disk.
                    // Diagnostics print at row 24: the status line (row 27) is
                    // hidden behind the logo overlay (HW-observed).
                    cursor(2, 24);
                    print("Creating disk...");
                    char newname[16];
                    int r = create_blank_atr(slot, newname);
                    if (r == 0) {
                        strncpy(cur_name, newname, 16);
                        cur_name[15] = '\0';
                        return 4;           // attached, cur_name updated in place
                    }
                    // The slot's previous disk was detached (its FIL is the
                    // scratch) — reflect that in the shown name.
                    strncpy(cur_name, "None", 16);
                    cursor(2, 24);
                    if (r == -1) {
                        print("No free name    ");
                    } else {
                        printf("Create fail st%d e%d    ", cba_stage, cba_err);
                    }
                    delay(2500);
                    break;                  // redraw
                } else if (choice == 2) {
                    if (slot == 0 && xex_active) {   // detach a mounted XEX from D1:
                        f_close(&xex_file);
                        xex_active = false;
                        return 2;
                    }
                    if (atr_mounted[slot]) {
                        f_close(&atr_file[slot]);
                        atr_mounted[slot] = false;
                        return 2;
                    }
                    status("Drive is empty");
                    delay(500);
                    break;
                } else {
                    return 0;               // << Back
                }
            }
            int j1, j2;
            joy_get(&j1, &j2);
            if ((j1 & 0x200) || (j1 & 0x8) || (j1 & 0x2)) { delay(300); return 0; }   // S2, F12 or Esc
        }
    }
}

// Cartridge object menu (entered by selecting "Cart: <name>" on the main menu).
// Returns 0 = nothing, 2 = cart attached (*sel_idx names it, caller cold-boots),
// 3 = cart detached (caller cold-boots).
int menu_cartridge(char *cur_name, int *sel_idx) {
    int choice = 0;
    while (1) {
        clear();
        bar_row(1, "CARTRIDGE", 0);
        cursor(2, 9);
        printf("Cart: %s", cur_name);
        cursor(2, 11);
        print("1) Attach cartridge...");
        cursor(2, 12);
        print("2) Detach");
        cursor(2, 13);
        print("<< Back");
        delay(300);
        for (;;) {
            uart_keyboard_poll();
            sio_poll();
            bridge_poll();
            if (joy_choice(11, 3, &choice) == 1) {
                if (choice == 0) {
                    delay(300);
                    int r = menu_loadrom(sel_idx, 1, 0);
                    if (r == 2) return 2;   // attached — caller cold-boots into it
                    break;                  // backed out — redraw
                } else if (choice == 1) {
                    if (reg_cart_mode != 0) {
                        reg_cart_mode = 0;
                        return 3;           // detached — caller cold-boots
                    }
                    status("No cartridge inserted");
                    delay(500);
                    break;
                } else {
                    return 0;
                }
            }
            int j1, j2;
            joy_get(&j1, &j2);
            if ((j1 & 0x200) || (j1 & 0x8) || (j1 & 0x2)) { delay(300); return 0; }   // S2, F12 or Esc
        }
    }
}

// Draw the RAM size value + "<- ->" hint at the menu's RAM row (col 16, row 18).
// Trailing spaces clear stale characters when the digit count shrinks (1088->128).
static void draw_ram_line(void) {
    cursor(16, 17);
    int n = ram_opts[option_ram_idx].kb; char s[6]; int k = 0, d = 1000;
    while (d > n && d > 1) d /= 10;
    while (d >= 1) { s[k++] = '0' + (n / d) % 10; d /= 10; }
    s[k] = 0;
    print(s); print("K  <- ->  ");
}

void menu_options() {
    int choice = 0;
    int options_dirty = 0;   // a change was applied live but not yet written to SD
    while (1) {
        clear();
        bar_row(1, "OPTIONS", 0);

        cursor(2, 12);
        print("<< Return to main menu");

        cursor(2, 13);
        print("Arrow keys:");
        cursor(16, 13);
        print(option_arrow_joystick ? "JOYSTICK" : "NORMAL");

        cursor(2, 14);
        print("Scanlines:");
        cursor(16, 14);
        print(option_scanline_level == 1 ? "25%" :
              option_scanline_level == 2 ? "50%" :
              option_scanline_level == 3 ? "75%" : "OFF");

        cursor(2, 15);
        print("H position:");
        cursor(16, 15);
        { char hb[8]; int n = option_h_offset; int k = 0;
          if (n >= 10) hb[k++] = '0' + (n / 10);
          hb[k++] = '0' + (n % 10); hb[k] = 0; print(hb); print("  <- ->"); }

        cursor(2, 16);
        print("Stereo:");
        cursor(16, 16);
        print(option_stereo ? "ON" : "OFF");

        cursor(2, 17);
        print("RAM:");
        draw_ram_line();

        cursor(2, 18);
        print("Modem (R:):");
        cursor(16, 18);
        print(option_modem ? "ON" : "OFF");

        cursor(2, 19);
        print("Keyboard:");
        cursor(16, 19);
        print(option_kbd_layout ? "PC" : "ATARI");

        cursor(2, 20);
        print("Boot:");
        cursor(16, 20);
        print(option_boot_ash ? "ASH" : "BASIC");

        cursor(2, 21);
        print("Fast disk:");
        cursor(16, 21);
        print(option_fastdisk ? "ON" : "OFF");

        cursor(2, 22);
        print(options_dirty ? "Save changes *" : "Save changes");

        delay(300);

        for (;;) {
            uart_keyboard_poll();
            sio_poll();   // Atari runs live behind the menu — keep disk I/O alive
            bridge_poll();   // (as the other menus: atari.py key can drive this one too)
            { // H position: live left/right adjust on the selected item (Save to persist)
                int jj1, jj2; joy_get(&jj1, &jj2);
                // Left arrow moves the picture LEFT (bigger offset = pan source right).
                if (choice == 3 && (jj1 & 0x40) && option_h_offset < 48) {
                    option_h_offset++; apply_video_options(); options_dirty = 1; delay(60);
                } else if (choice == 3 && (jj1 & 0x80) && option_h_offset > 0) {
                    option_h_offset--; apply_video_options(); options_dirty = 1; delay(60);
                }
                // RAM size: Left = smaller, Right = bigger (clamped). NOT applied until
                // Enter (cold boot) — just update the selection and redraw it in place.
                else if (choice == 5 && (jj1 & 0x80) && option_ram_idx < N_RAM_OPTS - 1) {
                    option_ram_idx++; options_dirty = 1; draw_ram_line(); delay(180);
                } else if (choice == 5 && (jj1 & 0x40) && option_ram_idx > 0) {
                    option_ram_idx--; options_dirty = 1; draw_ram_line(); delay(180);
                }
            }
            if (joy_choice(12, 11, &choice) == 1) {
                // Every item applies its change LIVE (so you can see it) but does NOT write
                // to SD — only "Save changes" persists. Leaving without saving keeps the
                // changes for this session; they revert to the saved values on next boot.
                if (choice == 0) {
                    return;
                } else if (choice == 1) {
                    option_arrow_joystick = !option_arrow_joystick;
                    apply_input_options();
                    options_dirty = 1;
                    break; // redraw UI
                } else if (choice == 2) {
                    option_scanline_level = (option_scanline_level + 1) & 0x3; // OFF/25/50/75
                    apply_video_options();
                    options_dirty = 1;
                    break; // redraw UI
                } else if (choice == 3) {
                    // H position is adjusted live with Left/Right; select does nothing
                    // here (use "Save changes" to persist).
                    break; // redraw UI
                } else if (choice == 4) {
                    option_stereo = !option_stereo;   // dual-POKEY stereo on/off
                    apply_video_options();            // applies live (reg_video_opts bit 2)
                    options_dirty = 1;
                    break; // redraw UI
                } else if (choice == 5) {
                    // RAM size is chosen with Left/Right; Enter applies it. A running
                    // machine can't change RAM, so cold-boot (cold_boot_atari writes
                    // RAM_SELECT before releasing the core). Save persists it.
                    status("Rebooting with new RAM size...");
                    cold_boot_atari();
                    break; // redraw UI
                } else if (choice == 6) {
                    option_modem = !option_modem;     // opt in/out of the R: modem handler
                    options_dirty = 1;                // takes effect on the next COLD boot
                    break; // redraw UI
                } else if (choice == 7) {
                    option_kbd_layout = !option_kbd_layout;   // ATARI-positional <-> PC-symbolic
                    apply_video_options();                    // applies live (reg_video_opts bit 3)
                    options_dirty = 1;
                    break; // redraw UI
                } else if (choice == 8) {
                    option_boot_ash = !option_boot_ash;   // BASIC <-> ASH default cartridge
                    options_dirty = 1;                    // takes effect on the next cold boot
                    break; // redraw UI
                } else if (choice == 9) {
                    option_fastdisk = !option_fastdisk;   // PBI disk on/off
                    options_dirty = 1;                    // takes effect on the next cold boot
                    break; // redraw UI
                } else if (choice == 10) {
                    status("Saving options...");
                    if (save_option()) {
                        message("Cannot save options to SD", 1);
                        break;
                    }
                    options_dirty = 0;
                    status("Options saved.");
                    delay(600);
                    break; // redraw UI
                }
            }
            int j1, j2;
            joy_get(&j1, &j2);
            if ((j1 & 0x200) || (j1 & 0x8) || (j1 & 0x2)) {  // S2 button, F12 or Esc
                delay(300);
                return; // Return to main menu
            }
        }
    }
}

void test_sdram(void) {
    volatile uint32_t *ptr = (volatile uint32_t *)0x001F0000;
    
    *ptr = 0x11223344;
    uint32_t val_init = *ptr;
    
    // Byte writes
    *ptr = 0x11223344;
    *(volatile uint8_t *)0x001F0000 = 0xAA;
    uint32_t val_b0 = *ptr;
    
    *ptr = 0x11223344;
    *(volatile uint8_t *)0x001F0001 = 0xBB;
    uint32_t val_b1 = *ptr;
    
    *ptr = 0x11223344;
    *(volatile uint8_t *)0x001F0002 = 0xCC;
    uint32_t val_b2 = *ptr;
    
    *ptr = 0x11223344;
    *(volatile uint8_t *)0x001F0003 = 0xDD;
    uint32_t val_b3 = *ptr;
    
    // Half-word writes
    *ptr = 0x11223344;
    *(volatile uint16_t *)0x001F0000 = 0xAABB;
    uint32_t val_h0 = *ptr;
    
    *ptr = 0x11223344;
    *(volatile uint16_t *)0x001F0002 = 0xCCDD;
    uint32_t val_h2 = *ptr;
    
    clear();
    cursor(2, 2);
    printf("=== SDRAM DIAGNOSTIC MAP ===");
    cursor(2, 4);
    printf("Init: %x", val_init);
    cursor(2, 5);
    printf("B0  : %x", val_b0);
    cursor(2, 6);
    printf("B1  : %x", val_b1);
    cursor(2, 7);
    printf("B2  : %x", val_b2);
    cursor(2, 8);
    printf("B3  : %x", val_b3);
    cursor(2, 9);
    printf("H0  : %x", val_h0);
    cursor(2, 10);
    printf("H2  : %x", val_h2);
    
    // Hold here to let the user view the results on screen
    for(;;);
}

// ── BL616 USB-C serial bridge — protocol v1 (PC tool: tools/atari.py) ────────
// Single-byte commands, PC paces all transfers; replies are raw bytes.
// Refusal/NAK = 0x15 (NAK, was '-' before 2026-07-21 — see BRIDGE_NAK below).
//   0x05 ENQ                        -> "A8OK\n"
//   0x01 PUT  nlen name size32LE    -> '+' | NAK; then '+' per 256-byte chunk;
//        finally sum16LE from PC    -> 'K' | 'E' (mismatch deletes the file)
//   0x02 RUN  nlen name             -> '+' | NAK; mounts the .xex + cold-boots
//   0x03 COLD                       -> '+'  (like the menu's Hard Reset)
//   0x04 WARM                       -> '+'  (like F9)
// RUN/COLD/WARM are queued (bridge_req) and executed by the booted background
// loop, where main's machine state is in scope. PUT runs inline and services
// sio_poll() between chunks so the Atari's disk I/O stays alive mid-transfer.

static FIL bridge_file;
int bridge_req = 0;                     // 1 = run xex, 2 = cold boot, 3 = warm
char bridge_req_path[SD_PATH_MAX];      // full path, subfolders allowed (sd_resolve'd names too)
// OSD drive/cart display names — global so the bridge keeps the menu truthful
// when it mounts/ejects behind the menu's back (remote RUN/eject).
char mounted_atr_name[ATR_DRIVES][16] = {"None", "None", "None", "None"};
int bridge_boot_stage = 0;   // 0 start, 1 sd ok, 2 options, 3 roms tried, 4 running
int bridge_rom_ok = -1;
int bridge_quiet = 0;                   // mute uart_printf during transfers: the
                                        // protocol acks share the TX channel

static void bridge_putc(uint8_t c) { reg_uart_data = c; }

// Protocol refusal byte. MUST be a control char that never appears in the
// firmware's ASCII log text: the PC tools scan a stream that interleaves log
// chatter with protocol replies, and the old refusal byte '-' (0x2D) collides
// with ordinary log content (filenames like "Astro-Droid.atr", "ad_dir")
// -> the tool misreads a log '-' as a refusal (seen live). 0x15 = ASCII NAK.
#define BRIDGE_NAK 0x15

static int blrx_getc(uint32_t timeout_ms) {
    uint32_t start = time_millis();
    for (;;) {
        uint32_t v = reg_blrx;
        if (v & 0x100) { reg_blrx = 0; return (int)(v & 0xFF); }
        if (time_millis() - start > timeout_ms) return -1;
    }
}

// FS half of PUT — kept protocol-free so test/fatfs_host extracts and
// exercises them against a disk image before any hardware run.
// Create every missing directory along "/A/B/NAME" (mkdir /A, then /A/B).
int bridge_mkdirs(char *path) {
    for (char *p = path + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            FRESULT r = f_mkdir(path);
            *p = '/';
            if (r != FR_OK && r != FR_EXIST) return -1;
        }
    }
    return 0;
}
int bridge_put_open(const char *path) {
    // Never overwrite a file the firmware holds open (a mounted ATR, the virtual
    // .xex, an H: handle, the attached cart): the same-file-open-twice case that
    // wiped a card in 2026-07. Names (ROMs, atari.ini) are NOT guarded here — the
    // PC link is the ROM-rescue path. The PC gets a NAK; ashterm reports it.
    if (sd_guarded_p(path, &bridge_file, -1)) return -1;
    return f_open(&bridge_file, path, FA_CREATE_ALWAYS | FA_WRITE);
}
// 0 ok, else the FRESULT (FR_DENIED if the card took fewer bytes than asked).
int bridge_put_chunk(const uint8_t *buf, unsigned int len) {
    unsigned int bw;
    FRESULT r = f_write(&bridge_file, buf, len, &bw);
    if (r != FR_OK) return (int)r;
    return bw != len ? (int)FR_DENIED : 0;
}
int bridge_put_close(void) {
    return f_close(&bridge_file) == FR_OK ? 0 : -1;
}

// nlen + name -> "/PATH/NAME" (max 63 chars, subfolders + leading '/' ok)
static int bridge_read_name(char *path) {
    int nlen = blrx_getc(1000);
    if (nlen <= 0 || nlen > 63) return -1;
    int k = 0;
    path[k++] = '/';
    for (int i = 0; i < nlen; i++) {
        int c = blrx_getc(1000);
        if (c < 0) return -1;
        if (i == 0 && c == '/') continue;
        path[k++] = (char)c;
    }
    path[k] = '\0';
    return 0;
}

static void bridge_cmd_put(void) {
    char path[68];
    uint8_t buf[256];
    bridge_quiet = 1;
    if (bridge_read_name(path)) { bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return; }
    uint32_t size = 0;
    for (int i = 0; i < 4; i++) {
        int c = blrx_getc(1000);
        if (c < 0) { bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return; }
        size |= (uint32_t)c << (8 * i);
    }
    if (bridge_mkdirs(path) || bridge_put_open(path)) {
        bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return;
    }
    bridge_putc('+');
    uint16_t sum = 0;
    uint32_t left = size;
    while (left > 0) {
        unsigned int chunk = left > 256 ? 256 : left;
        int r = 0;                              // -1 = RX byte lost, >0 = FRESULT
        for (unsigned int i = 0; i < chunk; i++) {
            int c = blrx_getc(2000);
            if (c < 0) { r = -1; break; }
            buf[i] = (uint8_t)c;
            sum += (uint8_t)c;
        }
        if (r == 0) r = bridge_put_chunk(buf, chunk);
        if (r) {
            // Abort. After a card-level error (FR_DISK_ERR/FR_INT_ERR) do NOT
            // rewrite directory + FAT sectors on top of it — leave the partial
            // file for fsck rather than risk the volume (2026-10-12 incident).
            bridge_put_close();
            if (r != (int)FR_DISK_ERR && r != (int)FR_INT_ERR) f_unlink(path);
            bridge_quiet = 0;
            bridge_putc(BRIDGE_NAK);
            uart_printf("put abort @%d: %s %d\n", (int)(size - left),
                        r < 0 ? "rx lost" : "f_write", r);
            return;
        }
        left -= chunk;
        sio_poll();                 // Atari runs live behind the transfer
        // '+' is the LAST thing before the tight getc loop: it tells the PC
        // "stream now" — anything slow must happen BEFORE it (the RX register
        // holds ONE byte; bytes arriving while we're busy would be lost).
        bridge_putc('+');
    }
    int c0 = blrx_getc(1000), c1 = blrx_getc(1000);
    int cr = bridge_put_close();
    bridge_quiet = 0;
    if (c0 < 0 || c1 < 0 || cr != 0 ||
        (uint16_t)(c0 | (c1 << 8)) != sum) {
        f_unlink(path);
        bridge_putc('E');
        return;
    }
    bridge_putc('K');
    uart_printf("put %s %d\n", path, (int)size);
}

// ── KEY injection: ASCII -> (HID keycode, shift) on the ATARI layout ─────────
// The HID->matrix table in usb_to_atari800.sv is positional by Atari matrix
// code (letters prove it: A=63, L=0 = POKEY KBCODE), so symbols use the HID
// code whose matrix slot is the Atari key that PRODUCES the char:
//   Atari '-'=KBCODE 14 -> HID 0x2F('[')   '='=15 -> 0x30(']')
//   '+'=6 -> 0x34(''')   '*'=7 -> 0x31('\')   '<'=54 -> 0x2D   '>'=55 -> 0x2E
// Shifted chars follow the ATARI key legends (e.g. '"' = SHIFT+2, '@' = SHIFT+8).
#define KSH 0x80                              // shift flag in the table
static const uint8_t ascii2hid[95] = {
    /* 0x20 ' ' */ 0x2C,        /* ! */ 0x1E|KSH, /* " */ 0x1F|KSH,
    /* # */ 0x20|KSH, /* $ */ 0x21|KSH, /* % */ 0x22|KSH, /* & */ 0x23|KSH,
    /* ' */ 0x24|KSH, /* ( */ 0x26|KSH, /* ) */ 0x27|KSH,
    /* * */ 0x31,     /* + */ 0x34,     /* , */ 0x36, /* - */ 0x2F,
    /* . */ 0x37,     /* / */ 0x38,
    /* 0-9 */ 0x27,0x1E,0x1F,0x20,0x21,0x22,0x23,0x24,0x25,0x26,
    /* : */ 0x33|KSH, /* ; */ 0x33,     /* < */ 0x2D, /* = */ 0x30,
    /* > */ 0x2E,     /* ? */ 0x38|KSH, /* @ */ 0x25|KSH,
    /* A-Z */ 0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,
              0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,
              0x1C,0x1D,
    /* [ */ 0x36|KSH, /* \ */ 0x34|KSH, /* ] */ 0x37|KSH,
    /* ^ */ 0x31|KSH, /* _ */ 0x2F|KSH, /* ` */ 0,
    /* a-z (Atari default caps: same keys as A-Z) */
              0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,
              0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,
              0x1C,0x1D,
    /* { */ 0, /* | */ 0x30|KSH, /* } */ 0, /* ~ */ 0
};

// Same table for the OSD "Keyboard: PC" layout: the injected HID code must then be the
// US-ANSI key that prints the char, because usb_to_atari800 remaps symbolically.
static const uint8_t ascii2hid_pc[95] = {
    /* 0x20 ' ' */ 0x2C,        /* ! */ 0x1E|KSH, /* " */ 0x34|KSH,
    /* # */ 0x20|KSH, /* $ */ 0x21|KSH, /* % */ 0x22|KSH, /* & */ 0x24|KSH,
    /* ' */ 0x34,     /* ( */ 0x26|KSH, /* ) */ 0x27|KSH,
    /* * */ 0x25|KSH, /* + */ 0x2E|KSH, /* , */ 0x36, /* - */ 0x2D,
    /* . */ 0x37,     /* / */ 0x38,
    /* 0-9 */ 0x27,0x1E,0x1F,0x20,0x21,0x22,0x23,0x24,0x25,0x26,
    /* : */ 0x33|KSH, /* ; */ 0x33,     /* < */ 0x36|KSH, /* = */ 0x2E,
    /* > */ 0x37|KSH, /* ? */ 0x38|KSH, /* @ */ 0x1F|KSH,
    /* A-Z */ 0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,
              0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,
              0x1C,0x1D,
    /* [ */ 0x2F,     /* \ */ 0x31,     /* ] */ 0x30,
    /* ^ */ 0x23|KSH, /* _ */ 0x2D|KSH, /* ` */ 0,
    /* a-z */ 0x04,0x05,0x06,0x07,0x08,0x09,0x0A,0x0B,0x0C,0x0D,0x0E,0x0F,
              0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,0x1A,0x1B,
              0x1C,0x1D,
    /* { */ 0, /* | */ 0x31|KSH, /* } */ 0, /* ~ */ 0
};

// getc that keeps the machine alive while waiting — for open-ended typing
// sessions where the next keystroke may be seconds away. Safe with the 1-byte
// RX register: per-char acks mean at most one byte is ever in flight.
static int blrx_getc_serviced(uint32_t timeout_ms) {
    uint32_t start = time_millis();
    for (;;) {
        uint32_t v = reg_blrx;
        if (v & 0x100) { reg_blrx = 0; return (int)(v & 0xFF); }
        if (time_millis() - start > timeout_ms) return -1;
        sio_poll();
        uart_keyboard_poll();
        {   // F12/S2 pressed on the REAL keyboard: the user wants the OSD —
            // yield: end the live session so the main loop can open the menu.
            int j1, j2;
            joy_get(&j1, &j2);
            if ((j1 & 0x8) || (j1 & 0x200)) return -2;
        }
    }
}

// Press one char on the virtual keyboard (blocking ~55 ms; SIO stays alive).
// Typing reaches the core only while the OSD overlay is OFF (inputs are
// masked while the menu is open) — same rule as the OPTION-hold boot inject.
static void bridge_type_char(uint8_t c) {
    uint8_t e;
    if (c == '\n' || c == '\r') e = 0x28;             // RETURN
    else if (c == 0x08 || c == 0x7F) e = 0x2A;         // Backspace
    else if (c == 0x09) e = 0x2B;                      // Tab
    else if (c == 0x1B) e = 0x29;                      // Esc
    else if (c < 0x20 || c > 0x7E) return;             // unmappable -> skip
    else { e = (option_kbd_layout ? ascii2hid_pc : ascii2hid)[c - 0x20]; if (!e) return; }
    // OS same-key debounce (KEYDEL, ~3 jiffies): a re-press of the SAME key
    // within ~50 ms of the previous press is ignored — doubled characters
    // ("LL", "00") lost their second copy at our 55 ms cadence (HW-observed).
    static uint8_t prev_e = 0;
    if (e == prev_e)
        sio_delay(45);
    prev_e = e;
    uint32_t mod = (e & KSH) ? 0x02 : 0x00;            // left shift
    reg_virt_kbd_0 = ((uint32_t)(e & 0x7F) << 8) | mod;
    sio_delay(30);
    reg_virt_kbd_0 = 0;
    sio_delay(25);
    // After RETURN the OS/BASIC is busy processing the line (tokenizing a
    // long BASIC line takes >55 ms) and the keyboard buffer holds ONE char —
    // typing two chars into that window loses the first (HW-observed: pasted
    // lines lost their first digit after long predecessors). Let it settle.
    if (e == 0x28)
        sio_delay(250);
}

// 0x0E KEY: mod, hid, hold(x10 ms) -> '+' after press+release. Raw HID inject for
// everything TYPE's ASCII table can't reach: console keys (F6/F7/F8 = Start/Select/
// Option), F-keys, Esc, arrows. mod bit0 = Ctrl, bit1 = Shift (HID modifier byte).
static void bridge_cmd_key(void) {
    int m = blrx_getc(1000), k = blrx_getc(1000), h = blrx_getc(1000);
    if (m < 0 || k < 0 || h < 0) { bridge_putc(BRIDGE_NAK); return; }
    reg_virt_kbd_0 = ((uint32_t)(k & 0xFF) << 8) | (uint32_t)(m & 0xFF);
    // Release is DEFERRED (joy_get() clears it after the hold): the main loop must see the
    // key down, otherwise firmware hotkeys (F12/F9/F11, OSD navigation) never notice it.
    virt_key_release_at = time_millis() + (h ? h * 10 : 100);
    bridge_putc('+');
}

// 0x07 TYPE: len16LE -> '+', then per char: byte in, '+' out; ends with 'K'.
// Per-character flow control: typing (~55 ms/char) dwarfs the ack round-trip,
// and the 1-byte RX register cannot absorb streaming ahead.
static void bridge_cmd_type(void) {
    bridge_quiet = 1;
    int l0 = blrx_getc(1000), l1 = blrx_getc(1000);
    if (l0 < 0 || l1 < 0) { bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return; }
    uint32_t len = (uint32_t)l0 | ((uint32_t)l1 << 8);
    int live = (len == 0xFFFF);      // live session: until 0x00, SIO serviced
    bridge_putc('+');
    for (uint32_t i = 0; live || i < len; i++) {
        int c = live ? blrx_getc_serviced(120000) : blrx_getc(3000);
        if (c == -2) { bridge_quiet = 0; bridge_putc('M'); return; }  // menu
        if (c < 0) { bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return; }
        if (live && c == 0x00) break;
        bridge_type_char((uint8_t)c);
        bridge_putc('+');
    }
    bridge_quiet = 0;
    bridge_putc('K');
}

// 0x08 STATUS: one parseable text line — the OSD debug line, remotely.
static void bridge_cmd_status(void) {
    extern char _ebss[];
    uart_printf("ST u:%d bs:%d rom:%d x:%d m:%d%d%d%d c:%b s:%d st:%d e:%d cn:%d"
                " hd:%d%d nt:%d,%d br:%d pbi:%d\n",
                (int)time_millis(), bridge_boot_stage, bridge_rom_ok,
                xex_active ? 1 : 0,
                atr_mounted[0] ? 1 : 0, atr_mounted[1] ? 1 : 0,
                atr_mounted[2] ? 1 : 0, atr_mounted[3] ? 1 : 0,
                dbg_last_sio_cmd, dbg_last_sio_sector, dbg_last_sio_status,
                (int)dbg_sio_err_count,
                (*(volatile uint32_t *)_ebss != 0x53544B21u) ? 1 : 0,
                hdd_open_f[0], hdd_open_f[1],
                net_state_pc, net_avail(), boot_retries, (int)pbi_count);
}

// 0x09 PEEK addr16 len16 -> '+', raw bytes, sum16. Reads ATARI memory through
// the SDRAM window — screen RAM, zero page, anything (remote eyes).
static void bridge_cmd_peek(void) {
    bridge_quiet = 1;
    int a0 = blrx_getc(1000), a1 = blrx_getc(1000);
    int l0 = blrx_getc(1000), l1 = blrx_getc(1000);
    uint32_t len = (uint32_t)l0 | ((uint32_t)l1 << 8);
    if (a0 < 0 || a1 < 0 || l0 < 0 || l1 < 0 || len > 1024) {
        bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return;
    }
    uint32_t addr = (uint32_t)a0 | ((uint32_t)a1 << 8);
    bridge_putc('+');
    uint16_t sum = 0;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t b = *(volatile uint8_t *)(0x00200000u + ((addr + i) & 0xFFFFu));
        bridge_putc(b);
        sum += b;
    }
    bridge_putc(sum & 0xFF);
    bridge_putc(sum >> 8);
    bridge_quiet = 0;
}

// 0x0D FWPEEK addr16 len16 -> '+' data sum16. Reads FIRMWARE memory (BSRAM,
// 0x0000-0xFFFF) instead of Atari RAM — remote inspection of fw globals
// (added for the 0xC000 clobber triage; harmless to keep: read-only).
static void bridge_cmd_fwpeek(void) {
    bridge_quiet = 1;
    int a0 = blrx_getc(1000), a1 = blrx_getc(1000);
    int l0 = blrx_getc(1000), l1 = blrx_getc(1000);
    uint32_t len = (uint32_t)l0 | ((uint32_t)l1 << 8);
    if (a0 < 0 || a1 < 0 || l0 < 0 || l1 < 0 || len > 1024) {
        bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return;
    }
    uint32_t addr = (uint32_t)a0 | ((uint32_t)a1 << 8);
    bridge_putc('+');
    uint16_t sum = 0;
    for (uint32_t i = 0; i < len; i++) {
        uint8_t b = *(volatile uint8_t *)((addr + i) & 0xFFFFu);
        bridge_putc(b);
        sum += b;
    }
    bridge_putc(sum & 0xFF);
    bridge_putc(sum >> 8);
    bridge_quiet = 0;
}

// 0x0A POKE addr16 len16 bytes -> '+' ... 'K'. Remote writes into Atari memory.
static void bridge_cmd_poke(void) {
    bridge_quiet = 1;
    int a0 = blrx_getc(1000), a1 = blrx_getc(1000);
    int l0 = blrx_getc(1000), l1 = blrx_getc(1000);
    uint32_t len = (uint32_t)l0 | ((uint32_t)l1 << 8);
    if (a0 < 0 || a1 < 0 || l0 < 0 || l1 < 0 || len > 256) {
        bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return;
    }
    uint32_t addr = (uint32_t)a0 | ((uint32_t)a1 << 8);
    bridge_putc('+');                // in the tight loop from here — stream
    for (uint32_t i = 0; i < len; i++) {
        int c = blrx_getc(2000);
        if (c < 0) { bridge_quiet = 0; bridge_putc(BRIDGE_NAK); return; }
        *(volatile uint8_t *)(0x00200000u + ((addr + i) & 0xFFFFu)) = (uint8_t)c;
    }
    bridge_quiet = 0;
    bridge_putc('K');
}

static void bridge_poll(void) {
    static int busy = 0;             // re-entry guard: bridge_poll is called from
    uint32_t v = reg_blrx;           // many wait loops, incl. ones a command's own
    if (busy) return;                // helpers may reach (e.g. message())
    prn_flush();                     // deliver buffered printer text when free
    if (!(v & 0x100)) return;
    busy = 1;
    reg_blrx = 0;                    // ack (clears valid + overrun)
    // Framing (v3.2.1): every command is 0xA8, cmd, ~cmd. Stray bytes on the link (a
    // resetting BL616, line noise) used to execute as commands — 0x03 = cold boot, 0x07 =
    // type, 0x0A = poke. The PC sends 0xA8, the dispatch beat, then cmd+check together.
    if ((v & 0xFF) != 0xA8) { busy = 0; return; }
    {
        int c = blrx_getc(100), k = blrx_getc(100);
        if (c < 0 || k < 0 || (uint8_t)(c ^ 0xFF) != (uint8_t)k) { busy = 0; return; }
        v = (uint32_t)c;
    }
    switch (v & 0xFF) {
    case 0x05: uart_printf("A8OK\n"); break;
    case 0x01: bridge_cmd_put(); break;
    case 0x02:
        if (bridge_read_name(bridge_req_path) == 0) { bridge_req = 1; bridge_putc('+'); }
        else bridge_putc(BRIDGE_NAK);
        break;
    case 0x03: bridge_req = 2; bridge_putc('+'); break;
    case 0x04: bridge_req = 3; bridge_putc('+'); break;
    case 0x06:                       // EJECT the virtual .xex boot disk (D1:)
        if (xex_active) {
            f_close(&xex_file);
            xex_active = false;
            strncpy(mounted_atr_name[0], "None", 16);
        }
        bridge_putc('+');
        break;
    case 0x07: bridge_cmd_type(); break;
    case 0x08: bridge_cmd_status(); break;
    case 0x0D: bridge_cmd_fwpeek(); break;
    case 0x0E: bridge_cmd_key(); break;
    case 0x0B: {                     // NET_FEED: len16 + payload -> rx ring
        bridge_quiet = 1;
        int l0 = blrx_getc(1000), l1 = blrx_getc(1000);
        uint32_t len = (l0 < 0 || l1 < 0) ? 0xFFFFFFFF
                     : ((uint32_t)l0 | ((uint32_t)l1 << 8));
        if (len > 256 || net_free() < len) {
            bridge_quiet = 0; bridge_putc(BRIDGE_NAK); break;
        }
        bridge_putc('+');            // in the tight loop from here — stream
        int died = 0;
        for (uint32_t i = 0; i < len; i++) {
            int c = blrx_getc(2000);
            if (c < 0) { died = 1; break; }
            net_ring[net_head] = (uint8_t)c;
            net_head = (net_head + 1) & (NET_RING - 1);
        }
        bridge_quiet = 0;
        if (died) { bridge_putc(BRIDGE_NAK); break; }
        bridge_putc('K');
        bridge_putc(net_free() > 255 ? 255 : (uint8_t)net_free());
        break;
    }
    case 0x0C: {                     // NET_STATE: 1 byte connection state
        int c = blrx_getc(1000);
        if (c < 0) { bridge_putc(BRIDGE_NAK); break; }
        net_state_pc = (uint8_t)c;
        bridge_putc('+');
        break;
    }
    case 0x09: bridge_cmd_peek(); break;
    case 0x0A: bridge_cmd_poke(); break;
    default: break;                  // tolerate stray bytes
    }
    busy = 0;
}

// Stack canary at the very bottom of the stack region (= _ebss, no heap in this
// firmware). The linker guarantees >= 4 KB between _ebss and STACK_TOP; if the
// stack ever reaches the canary it has (nearly) collided with the top of bss —
// which holds the FatFs volume pointer, atr_mounted[], the OSD cursor... (=
// exactly the "everything FS goes weird after a write" corruption pattern).
// Checked on every main-menu paint: '!' appended to the SIO debug line.
extern char _ebss[];
#define STACK_CANARY_MAGIC 0x53544B21u   // "STK!"
static inline void stack_canary_arm(void)  { *(volatile uint32_t *)_ebss = STACK_CANARY_MAGIC; }
static inline int  stack_canary_dead(void) { return *(volatile uint32_t *)_ebss != STACK_CANARY_MAGIC; }

int main() {
    stack_canary_arm();
    delay(200); // Give SD card time to stabilize power on startup
    CORE_ID = reg_core_id;
    overlay(1);

    // Initialize UART
    reg_uart_clkdiv = 234; // 27000000 / 115200;

    // Initialize SD Card
    int mounted = 0;
    while(!mounted) {
        for (int attempts = 0; attempts < 255; attempts++) {
            if (f_mount(&fs, "", 0) == FR_OK) {
                mounted = 1;
                break;
            }
            bridge_poll();           // stay reachable while waiting for the card
        }
        if (!mounted)
            message("Insert SD card and press any key", 1);
    }

    bridge_boot_stage = 1;
    uart_printf("boot: sd ok\n");
   

    // load_option() is the first real SD access (f_mount above is lazy). On a warm
    // reset the card is mid-state and this first read can fail transiently — retry with
    // a full remount, exactly like the ROM loader below. Without this, a glitched first
    // read silently reverts ALL options to defaults while the ROM loader still recovers,
    // i.e. "settings saved fine but boot comes up with defaults". (-1 = transient.)
    int opt_r = load_option();
    for (int attempt = 0; opt_r < 0 && attempt < 5; attempt++) {
        uart_printf("load_option failed (transient), remount+retry %d\n", attempt + 1);
        delay(50);
        f_mount(0, "", 0);                       // unmount (deinit volume)
        delay(20);
        if (f_mount(&fs, "", 0) != FR_OK) { delay(80); continue; }
        opt_r = load_option();
    }
    // Initialize USB Host enable state based on loaded option (0 = UART, 1 = USB)
   
    apply_input_options();
    apply_video_options();
    apply_machine_options();   // set RAM_SELECT before the core is released below
    sio_init();
   

    bridge_boot_stage = 2;

    // Auto-load system ROMs on boot. On a warm reset (S1) the SD card is left
    // mid-state and FatFs reads can fail transiently (e.g. FR_INT_ERR on the 2nd
    // file). Retry with a full unmount/re-mount (resets FatFs state + forces a
    // fresh SD re-init on the next access) before giving up.
    load_default_cart();          // boot=ash: /ASH.CAR into the slot before the ROMs go in
    int rom_ok = load_system_roms();
    for (int attempt = 0; rom_ok != 0 && attempt < 5; attempt++) {
        uart_printf("ROM load failed (0x%x), remount+retry %d\n", rom_ok, attempt + 1);
        delay(50);
        f_mount(0, "", 0);                       // unmount (deinit volume)
        delay(20);
        if (f_mount(&fs, "", 0) != FR_OK) { delay(80); continue; }
        rom_ok = load_system_roms();
    }
    bridge_boot_stage = 3;
    bridge_rom_ok = rom_ok;
    uart_printf("boot: roms %d\n", rom_ok);
   
    if (rom_ok != 0) {
        clear();
        cursor(2, 2);
        printf("=== Atari 800 ROM Load Error ===");
        cursor(2, 4);
        printf("OS/BASIC.ROM loading failed.");
        cursor(2, 5);
        printf("ErrCode: 0x%w", rom_ok);
        cursor(2, 6);
        printf("  Op code: %d (1=OpOS, 2=RdOS,", rom_ok >> 8);
        cursor(2, 7);
        printf("            3=OpBas, 4=RdBas)");
        cursor(2, 8);
        printf("  FS Error: %d (9=NoFile, 5=NoPath)", rom_ok & 0xFF);
        
        cursor(2, 10);
        printf("Root dir:");
        DIR dir;
        FILINFO fno;
        int r = f_opendir(&dir, "/");
        if (r == FR_OK) {
            int line = 11;
            while (line < 22) {
                r = f_readdir(&dir, &fno);
                if (r != FR_OK || fno.fname[0] == 0) break;
                cursor(2, line++);
                printf(" - %s", fno.fname);
            }
            f_closedir(&dir);
            if (line == 11) {
                cursor(2, 11);
                printf("(Directory is empty)");
            }
        } else if (r == FR_NOT_READY) {
            cursor(2, 11);
            printf("No SD card, or card not readable.");
            cursor(2, 12);
            printf("Use a FAT32 card, fully inserted.");
        } else {
            cursor(2, 11);
            printf("Failed to open root: %x", (unsigned int)r);
            cursor(2, 12);
            printf("type: %x", (unsigned int)fs.fs_type);
            cursor(2, 13);
            printf("cls: %x", (unsigned int)fs.csize);
            cursor(2, 14);
            printf("fate: %x", (unsigned int)fs.n_fatent);
            cursor(2, 15);
            printf("db: %x", (unsigned int)fs.database);
            cursor(2, 16);
            printf("dirb: %x", (unsigned int)fs.dirbase);
        }

        cursor(2, 24);
        printf("Please check your SD card files.");
        cursor(2, 26);
        printf("Insert SD card, then press S1");
        // Hot-inserting the card and "pressing a key to retry" left the card layer wedged
        // (HW-observed on a new board); the honest instruction is a reboot: S1 resets the
        // whole firmware. Stay reachable over the PC Link (files can still be sent); a
        // bridge reset request (0x03/0x04) leaves this screen for the menu.
        for (;;) {
            bridge_poll();
            uart_keyboard_poll();
            if (bridge_req) { bridge_req = 0; break; }
        }
    }

    // Rung-1 "hard drive": if /HDD.ATR exists it auto-mounts on D4: at every
    // boot (convention over configuration — no menu, no ini key). Create one
    // with the OSD's New-blank-disk + rename, or copy any big MyDOS ATR.
    if (rom_ok == 0) {
        mount_silent = 1;
        if (mount_atr("/HDD.ATR", 3) == 0) {
            strncpy(mounted_atr_name[3], "HDD.ATR", 16);
            uart_printf("boot: hdd mounted on D4\n");
        }
        mount_silent = 0;
    }
   
    if (rom_ok == 0) {
        bridge_boot_stage = 4;
        uart_printf("boot: running\n");
    }
    bool booted = (rom_ok == 0); // auto-boot to BASIC if ROMs loaded successfully
    int f9_prev = 0;             // F9 soft-reset hotkey edge detector
    int f11_prev = 0;            // F11 arrows<->joystick live-toggle edge detector
    if (booted) overlay(0);      // hide OSD immediately on auto-boot

    for (;;) {
        if (!booted) {
            overlay(1);
            clear();
            bar_row(1, "TANG ATARI 800", __DATE__);

            cursor(2, 4);
            printf("1) D1: %s%s", mounted_atr_name[0],
                   (atr_mounted[0] && atr_readonly[0]) ? " (RO)" : "");
            cursor(2, 5);
            printf("2) D2: %s%s", mounted_atr_name[1],
                   (atr_mounted[1] && atr_readonly[1]) ? " (RO)" : "");
            cursor(2, 6);
            printf("3) Cart: %s", mounted_cart_name);
            cursor(2, 7);
            print("4) Boot to OS (No BASIC)\n");
            cursor(2, 8);
            print("5) Boot to BASIC\n");
            cursor(2, 9);
            print("6) Soft Reset\n");
            cursor(2, 10);
            print("7) Hard Reset\n");
            cursor(2, 11);
            print("8) Options\n");
            cursor(2, 12);
            print("9) Return to Atari (Esc/F12)\n");

            // SIO triage line (uart_tx is unwired on HW — this is the only way to
            // see which branch failed): last device+cmd+sector, last status, err
            // count, and each slot's mounted flag. sio_cmd_buf[0] persists after
            // dispatch = the last serviced command's device byte.
            cursor(1, 25);
            printf("d%b c%b s%d st%d e%d m%d%d%d%d", sio_cmd_buf[0],
                   dbg_last_sio_cmd, dbg_last_sio_sector, dbg_last_sio_status,
                   dbg_sio_err_count, atr_mounted[0] ? 1 : 0, atr_mounted[1] ? 1 : 0,
                   atr_mounted[2] ? 1 : 0, atr_mounted[3] ? 1 : 0);
            if (stack_canary_dead())
                print("!");   // stack hit bottom = bss corruption likely

            bar_row(26, "Up/Down move Enter select Esc", 0);

            delay(300);

            int choice = 0;
            for (;;) {
                uart_keyboard_poll();
                sio_poll();   // Atari runs live behind the menu — keep disk I/O alive
                bridge_poll();
                int r = joy_choice(4, 9, &choice);
                if (r == 1) break;
                int j1, j2;
                joy_get(&j1, &j2);
                if ((j1 & 0x200) || (j1 & 0x8) || (j1 & 0x2)) {  // S2 button, F12 or Esc
                    // Esc closes the OSD too (QoL, v3.1.1). Inputs unmask the moment the
                    // overlay drops, so wait for the key to be released first — otherwise
                    // the Atari would receive the Escape that dismissed the menu.
                    while (j1 & 0x2) { sio_poll(); joy_get(&j1, &j2); }
                    booted = true;
                    overlay(0);
                    delay(300);
                    choice = -1; // Ignore choices
                    break;
                }
            }

            if (choice == 0 || choice == 1) {
                int selected_idx;
                int dslot = choice;
                delay(300);
                int r = menu_drive(dslot, mounted_atr_name[dslot], &selected_idx);
                if (r == 1) {
                    strncpy(mounted_atr_name[dslot], file_names[selected_idx], 16);
                    mounted_atr_name[dslot][15] = '\0';
                } else if (r == 2) {
                    strncpy(mounted_atr_name[dslot], "None", 16);
                } else if (r == 3) {
                    // XEX mounted on D1: as a virtual boot disk — cold-boot into it
                    strncpy(mounted_atr_name[dslot], file_names[selected_idx], 16);
                    mounted_atr_name[dslot][15] = '\0';
                    cold_boot_xex();
                    booted = true;
                    overlay(0);
                }
            } else if (choice == 2) {
                int selected_idx;
                delay(300);
                int r = menu_cartridge(mounted_cart_name, &selected_idx);
                if (r == 2) {
                    // Cartridge loaded into SDRAM + reg_cart_mode set: cold-boot into it
                    strncpy(mounted_cart_name, file_names[selected_idx], sizeof(mounted_cart_name));
                    mounted_cart_name[sizeof(mounted_cart_name)-1] = '\0';
                    cold_boot_atari();
                    booted = true;
                    overlay(0);
                } else if (r == 3) {
                    strncpy(mounted_cart_name, "None", sizeof(mounted_cart_name));
                    cold_boot_atari();
                    booted = true;
                    overlay(0);
                }
            } else if (choice == 3) {
                reg_virt_kbd_0 = 0x00410000; // Hold OPTION (F8)
                // sio_init() MUST precede load_system_roms(): the latter releases the core
                // from reset internally, and with a disk attached the OS issues D1: boot
                // commands immediately. Initialising SIO *after* the release wiped the
                // firmware's SIO state mid-transaction -> the boot read was lost and the
                // disk boot stalled (only with a disk attached). Matches cold_boot_atari().
                sio_init();
                load_system_roms();
                booted = true;
                overlay(0);
                sio_delay(400);              // Wait for boot process to read OPTION
                reg_virt_kbd_0 = 0x00000000; // Release OPTION
            } else if (choice == 4) {
                reg_virt_kbd_0 = 0x00000000; // Ensure OPTION released
                drop_default_cart();         // "Boot to BASIC" means BASIC even with boot=ash
                sio_init();                  // before load_system_roms() releases the core (see choice 3)
                load_system_roms();
                booted = true;
                overlay(0);
            } else if (choice == 5) {
                reg_virt_kbd_0 = 0x00000000; // Ensure OPTION released
                warm_reset();
                booted = true;
                overlay(0);
            } else if (choice == 6) {
                // Hard Reset
                cold_boot_atari();
                booted = true;
                overlay(0);
            } else if (choice == 7) {
                delay(300);
                menu_options();
            } else if (choice == 8) {
                // Return to Atari: always just dismiss the OSD, disk or not.
                booted = true;
                overlay(0);
            }
        } else {
            bootwd_poll();               // cold-boot watchdog (no-op once the OS is running)
            // Check the menu toggle key FIRST, before sio_poll — otherwise a mounted
            // disk's SIO flood keeps the loop busy in sio_poll and the OSD becomes
            // unreachable. (S2 button bit9, or F12 bit3.)
            int joy1, joy2;
            joy_get(&joy1, &joy2);
            if ((joy1 & 8) || (joy1 & 0x200) || (joy2 & 0x200)) { // START / F12 or S2 button
                booted = false;
                delay(300);
                continue;   // enter the menu now; skip SIO this iteration
            }
            // F9 = soft reset hotkey (same warm start as the menu's Soft Reset)
            int f9 = (joy1 & 0x4);
            if (f9 && !f9_prev) {
                reg_virt_kbd_0 = 0x00000000;
                warm_reset();
                delay(300);
            }
            f9_prev = f9;

            // F11 = quick LIVE toggle: arrow keys drive Joystick 1 <-> normal
            // typing (the same option_arrow_joystick the OSD "Arrow keys" item
            // sets, applied live via reg_virt_kbd_1). Live-only: it is NOT written
            // to atari.ini, so it reverts to the saved default on the next reboot
            // (use OSD Options -> Save changes to make a preference permanent).
            int f11 = (joy1 & 0x400);            // rv_joy1 bit 10 = F11
            if (f11 && !f11_prev) {
                option_arrow_joystick = !option_arrow_joystick;
                apply_input_options();
                delay(200);                      // debounce the keypress
            }
            f11_prev = f11;

            // Background polling loop — service SIO (bounded per call).
            sio_poll();
            sio_poll();
            sio_poll();
            // (frame_rate_sample() retired 2026-09-20: its result was never displayed; image size)
            uart_keyboard_poll();
            bridge_poll();
            if (bridge_req) {        // deferred bridge actions (RUN/COLD/WARM)
                int r = bridge_req;
                bridge_req = 0;
                if (r == 1) {
                    // Remote mount: never popup (mount_silent), and retry once —
                    // a fresh f_open right after the PUT's f_close failed
                    // transiently on HW (same FatFs mid-state family as
                    // load_option's documented remount-retry).
                    mount_silent = 1;
                    int mr = mount_xex(bridge_req_path);
                    if (mr != 0) {
                        delay(100);
                        mr = mount_xex(bridge_req_path);
                    }
                    mount_silent = 0;
                    if (mr == 0) {
                        name_from_path(mounted_atr_name[0], bridge_req_path);
                        cold_boot_xex();
                    } else {
                        uart_printf("run: mount failed %d\n", mr);
                    }
                } else if (r == 2) {
                    cold_boot_atari();
                } else if (r == 3) {
                    reg_virt_kbd_0 = 0x00000000;
                    warm_reset();
                } else if (r == 4) {                 // sd: MOUNT atr (XIO 41)
                    int s = bridge_req_slot;
                    mount_silent = 1;
                    int mr = mount_atr(bridge_req_path, s);
                    mount_silent = 0;
                    if (mr == 0) name_from_path(mounted_atr_name[s], bridge_req_path);
                    else uart_printf("sd: mount D%d failed %d\n", s + 1, mr);
                } else if (r == 5) {                 // sd: UNMOUNT (XIO 42)
                    int s = bridge_req_slot;
                    if (s == 0 && xex_active) { f_close(&xex_file); xex_active = false; }
                    if (atr_mounted[s]) { f_close(&atr_file[s]); atr_mounted[s] = false; }
                    strncpy(mounted_atr_name[s], "None", 16);
                } else if (r == 6) {                 // sd: CART path (XIO 43) + cold boot
                    mount_silent = 1;
                    int cr = load_cartridge(bridge_req_path);
                    mount_silent = 0;
                    if (cr == 0) {
                        name_from_path(mounted_cart_name, bridge_req_path);
                        cold_boot_atari();
                    } else uart_printf("sd: cart failed %d\n", cr);
                }
            }
        }
    }
}

#define CH9350_STATE_IDLE 0
#define CH9350_STATE_AB   1
#define CH9350_STATE_CMD  2
#define CH9350_STATE_LEN  3
#define CH9350_STATE_DATA 4

static int ch_state = CH9350_STATE_IDLE;
static uint8_t ch_cmd = 0;
static uint8_t ch_len = 0;
static uint8_t ch_buf[16];
static uint8_t ch_idx = 0;
static uint32_t last_kbd_time = 0;

void uart_keyboard_poll(void) {
    // Process pending bytes in the UART receiver, but BOUNDED: a continuous RX
    // stream (e.g. noise on a repurposed/floating UART pin) must not spin here
    // forever, or the main loop never reaches the S2/F12 menu-key check and the
    // menu becomes unreachable. 64 bytes/call drains real CH9350 packets fine;
    // the state machine (ch_state) persists across calls.
    for (int _n = 0; _n < 64; _n++) {
        uint32_t val = reg_uart_data;
        if (val == 0xFFFFFFFF) {
            break;
        }
        uint8_t b = val & 0xFF;
        
        switch (ch_state) {
            case CH9350_STATE_IDLE:
                if (b == 0x57) {
                    ch_state = CH9350_STATE_AB;
                }
                break;
            case CH9350_STATE_AB:
                if (b == 0xAB) {
                    ch_state = CH9350_STATE_CMD;
                } else if (b != 0x57) {
                    ch_state = CH9350_STATE_IDLE;
                }
                break;
            case CH9350_STATE_CMD:
                ch_cmd = b;
                ch_state = CH9350_STATE_LEN;
                break;
            case CH9350_STATE_LEN:
                ch_len = b;
                ch_idx = 0;
                if (ch_len > 0 && ch_len <= 16) {
                    ch_state = CH9350_STATE_DATA;
                } else {
                    ch_state = CH9350_STATE_IDLE;
                }
                break;
            case CH9350_STATE_DATA:
                ch_buf[ch_idx++] = b;
                if (ch_idx >= ch_len) {
                    // Packet fully received! Verify checksum.
                    uint8_t sum = 0;
                    for (int i = 0; i < ch_len - 1; i++) {
                        sum += ch_buf[i];
                    }
                    if (sum == ch_buf[ch_len - 1]) {
                        // Checksum ok. Extract keyboard reports.
                        if ((ch_cmd == 0x88 || ch_cmd == 0x83) && ch_buf[0] == 0x10) {
                            uint8_t modifier = ch_buf[1];
                            uint8_t key1 = ch_buf[3]; // ch_buf[2] is reserved
                            uint8_t key2 = ch_buf[4];
                            uint8_t key3 = ch_buf[5];
                            uint8_t key4 = ch_buf[6];
                            
                            reg_virt_kbd_0 = modifier | (key1 << 8) | (key2 << 16) | (key3 << 24);
                            reg_virt_kbd_1 = (option_arrow_joystick ? 0x200 : 0x000) | key4;
                            last_kbd_time = time_millis();
                        }
                    }
                    ch_state = CH9350_STATE_IDLE;
                }
                break;
        }
    }

    // Safety timeout: if no keyboard packet received for 1 second, clear keys
    if (last_kbd_time != 0 && (time_millis() - last_kbd_time) > 1000) {
        reg_virt_kbd_0 = 0;
        apply_input_options();
        last_kbd_time = 0;
    }
}

void backup_process(void) {
    // Stub to satisfy picorv32 dependency
}
