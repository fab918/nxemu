// peanuts_rt: the Eden Duo DSMod companion runtime as a standalone library (C API).
//
// One runtime instance drives one package for one running title: the host calls pn_rt_tick at
// 60 Hz, the rate the runtime counts its ticks at (PN_RT_TICK_HZ; Eden drives it from a 60 Hz
// timing event that stops while the game is paused), and not at all while the game is suspended.
// A tick samples guest memory through the configured backend, runs the page logic and hands a
// redraw to the runtime's own worker thread; the host then polls pn_rt_frame for the latest
// second-screen image. Everything here is thread-safe with respect to the runtime's own worker;
// the host should call pn_rt_tick from one thread. pn_rt_touch, pn_rt_set_present,
// pn_rt_lifecycle, pn_rt_pad_state and pn_rt_pad_gate may be called from any thread.
#ifndef PEANUTS_RT_H
#define PEANUTS_RT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct PnRt PnRt;

/// Ticks a second the runtime counts with (its ModTickHz): every_ms periods, retries, a module's
/// get_tick and fades are all in these ticks, so the host must tick at this rate.
#define PN_RT_TICK_HZ 60

/// Guest-memory backend. `read` copies `len` bytes at guest `addr` into `buf` and returns 1, or
/// returns 0 (leaving `buf` unspecified) when any byte is unmapped. `write` mirrors it.
/// `pointer_at` (optional) returns a host pointer to `len` contiguous bytes, or NULL.
typedef struct PnRtMemory {
    void* user;
    int (*read)(void* user, uint64_t addr, void* buf, size_t len);
    int (*write)(void* user, uint64_t addr, const void* buf, size_t len);
    uint8_t* (*pointer_at)(void* user, uint64_t addr, size_t len);
    /// Optional: the game's heap, its base and the length the game has opened (0 / 0 until it opens one). Without it a module's
    /// get_heap_begin is a fixed address of another host, and every read a module makes from the heap's start fails.
    void (*heap_range)(void* user, uint64_t* base, uint64_t* open_len);
} PnRtMemory;

/// Optional UI sink: each publish is forwarded as it happens (the host may instead poll
/// pn_rt_frame). Pixels are 0xAARRGGBB, tightly packed, w*h.
typedef struct PnRtUiSink {
    void* user;
    void (*publish_ui)(void* user, uint32_t w, uint32_t h, const uint32_t* pixels);
    void (*publish_ui_partial)(void* user, uint32_t w, uint32_t h, const uint32_t* pixels,
                               const int32_t rect[4]); /* rect = {x, y, w, h} that changed */
    void (*clear_ui)(void* user);
} PnRtUiSink;

/// Optional virtual pad: button ids are InputCommon::VirtualGamepad::VirtualButton (A=0, B=1,
/// X=2, Y=3, StickL=4, StickR=5, L=6, R=7, ZL=8, ZR=9, Plus=10, Minus=11, Left=12, Up=13,
/// Right=14, Down=15, SL=16, SR=17, Home=18, Capture=19); stick 0 = left, 1 = right.
typedef struct PnRtPad {
    void* user;
    void (*set_button)(void* user, size_t player, int button, int pressed);
    void (*set_stick)(void* user, size_t player, int stick, float x, float y);
    /// Optional, the other direction: the controller as the game's player 1 has it now, before the pad gate (as pn_rt_pad_state
    /// takes it: the npad it is on, NpadButton bits, four axes). When set, the runtime's emulated controllers read through it
    /// each time they are asked, so what the companion itself just pressed or released for the game (set_button) is seen at
    /// once: read from a state sampled before the tick, the companion's own release was a button still held, which controller
    /// focus took for a press. Called on the tick thread; must not block. NULL: the state of the last pn_rt_pad_state.
    void (*read)(void* user, uint32_t* npad_id, uint64_t* buttons, int32_t axes[4]);
} PnRtPad;

/// Optional haptics: at most one pulse per pn_rt_tick (the runtime's own one-haptic-per-tick
/// rule), already turned into an amplitude/duration pair (PnRtHaptics::pulse) from the
/// manifest's HapticStrength/HapticKind. NULL = none (haptics are silently dropped).
/// `respect_system` mirrors AuxRouting::HapticEvent::flags bit 0 (the manifest's
/// "haptics":{"respect_system":...}, true by default): non-zero means the host should honour
/// the device's own touch-feedback switch (Eden Duo's AuxScreenHost does the same), zero means
/// the package asked to play regardless of it.
/// `kind` is Core::Mods::HapticKind (0 Tap, 1 Write, 2 Select, 3 Drag, 4 Drop, 5 Marker,
/// 6 Refused, 7 Hold, 8 Swipe): what raised the pulse, so a host can play a different effect for
/// e.g. a held action versus a refused tap (amplitude/ms alone collapse into "tap" on a device
/// whose view-level haptic feedback API ignores both and only takes a named effect).
typedef struct PnRtHaptics {
    void* user;
    void (*pulse)(void* user, float amplitude_0_1, uint32_t ms, int respect_system, int kind);
} PnRtHaptics;

typedef void (*PnRtLogFn)(int level, const char* where, const char* message);

/// R6, optional: the game's RomFS served by host callbacks instead of a directory on disk (a game
/// imported as a .nup container: dm/peanuts/peanuts_nup.h is the host's provider over nup_image.h).
/// Used when `romfs_dir` is NULL (or not a directory) and `open` and `read` are both set. Paths are
/// RomFS-relative with '/' separators and no leading slash ("Font/jpn_main.bffnt"); the runtime
/// reads ranges on demand (the asset workers and the tick thread may call concurrently: every
/// callback must be thread-safe). `user` must outlive the runtime.
typedef struct PnRtRomfs {
    void* user;
    /// Opens a file: returns a handle >= 0 and stores its size, or -1 when there is no such file
    /// (a directory is not a file).
    int (*open)(void* user, const char* path, uint64_t* size);
    /// Copies up to `n` bytes at `off` into `buf`; returns the count read (0 at or past the end),
    /// or -1 on an I/O error.
    int64_t (*read)(void* user, int handle, uint64_t off, void* buf, uint64_t n);
    void (*close)(void* user, int handle);
    /// Optional. Lists a directory ("" = the root): `cb(cb_user, name, is_dir)` once per child;
    /// returns 1 when `path` is a directory, 0 when not. `cb` may be NULL (existence check only).
    /// NULL = the runtime cannot enumerate or descend into directories, only open known paths.
    int (*list)(void* user, const char* path, void (*cb)(void* cb_user, const char* name, int is_dir),
                void* cb_user);
} PnRtRomfs;

/// The host's part in applying a package's load plan to the running game (peanuts_helper.cpp). All zero = no load plans.
typedef struct PnRtCode {
    void* user;
    /// 1 when [addr, addr + len) of main holds an instruction the host's rewriter changed or moved, or when the host cannot tell.
    int (*code_rewritten)(void* user, uint64_t addr, size_t len);
    /// The offset of the guest's x18 slot in the block Bionic's TLS_SLOT_APP holds for each guest thread ([tpidr_el0 + 0x10]).
    uint32_t slot18_offset;
    /// `size` bytes (a multiple of 16 KiB) of zeroed, writable memory within a branch's reach of all of main's code, which the
    /// caller may make executable and keeps for the life of the process. 0 when the host has none.
    uint64_t (*code_block)(void* user, size_t size);
    /// The length of main's code (text) from its base: a load plan may write only below its 16 KiB page end.
    uint64_t text_end;
    /// Optional: the rewriter's table of main's rewrite sites (the pack's main.sites.tsv), read for the lines "<lo> W <hi>": a
    /// sequence [lo, hi) of main, as offsets, that runs from a copy elsewhere. A load plan may enter main at lo (the branch to
    /// the copy stands there) but not after it. NULL or unreadable: an address the plan enters that code_rewritten reports as
    /// changed is refused, since nothing says what kind of change it is.
    const char* sites_tsv;
} PnRtCode;

/// The host's stop of the game's threads, for the runtime's writes "with the guest stopped" (a module's write batch, a manifest
/// write with expected values, a module's restores): all zero = the host cannot stop them, and such a write then FAILS instead
/// of running beside the game. Eden suspends its emulated threads around these; under NCE a suspended thread is between two
/// instructions, anywhere, and that is all this asks of the host too.
typedef struct PnRtGuest {
    void* user;
    /// Stops every game thread. 1: all are stopped and stay so until `resume`; 0: not within `timeout_ms` (none stays stopped);
    /// -1: another stop was under way for all of `timeout_ms` (the host's stop is exclusive and waits for the other, bounded).
    /// Between a successful stop and `resume` the runtime only reads and writes guest memory through PnRtMemory and logs: those
    /// callbacks must not need a lock a stopped game thread can hold.
    int (*stop)(void* user, uint32_t timeout_ms);
    void (*resume)(void* user);
    /// Optional, between stop and resume: how many game threads may be executing in [lo, hi) of guest code or return into it
    /// (their pc, registers and stacks looked at; conservative, a wrong hit only costs the caller a retry).
    int (*stopped_in)(void* user, uint64_t lo, uint64_t hi);
} PnRtGuest;

typedef struct PnRtConfig {
    /// The package directory (contains package.json and dualscreen/). Required.
    const char* package_dir;
    /// The game's romfs extracted to a directory ("romfs:/..." assets). Optional (NULL = none:
    /// such assets are logged as missing and their widgets left blank).
    const char* romfs_dir;
    /// Optional: the mods' RomFS folders the game reads before its own files (':'-separated, the first wins: the host's DM_ROMFS_OVERLAY).
    /// They are layered over the game's RomFS for "romfs:", as a module sees LayeredFS mods on the emulator; "base:" stays without them.
    const char* romfs_overlay_dirs;
    /// R5: a writable per-app data directory. Holds the persisted runtime flags
    /// (<data_dir>/dualscreen/persist), the player's "user:" assets (<data_dir>/dualscreen/user)
    /// and the private staging directory a package's native module is copied to before dlopen
    /// (<data_dir>/dualscreen-code; on Android this must be app-private storage that allows
    /// executable code, e.g. the code-cache dir). NULL = <system temp>/peanuts_rt.
    const char* data_dir;
    /// R5, optional: the title's save-data folder (a module's read_save_file). NULL = none.
    const char* save_dir;
    /// R5, optional: a folder with the console's shared .bfttf fonts ("sysfont:" assets).
    /// NULL = none (such assets read as missing).
    const char* sysfont_dir;
    /// The running title and its main module build id (hex, up to 64 chars; shorter is padded).
    uint64_t title_id;
    const char* build_id_hex;
    /// Guest address range of the main module ("main+0x..." offsets are relative to it).
    uint64_t main_base;
    uint64_t main_size;
    /// Second-screen panel size in pixels (the manifest's canvas size wins when it sets one).
    uint32_t panel_w;
    uint32_t panel_h;
    PnRtMemory memory;
    PnRtUiSink ui;       /* all fields may be NULL */
    PnRtPad pad;         /* all fields may be NULL */
    PnRtHaptics haptics; /* pulse may be NULL = no haptics */
    PnRtLogFn log;   /* NULL = stderr (and logcat on Android) */
    int log_level;   /* 0 trace .. 5 critical; messages below it are dropped (default 2 = info) */
    /// (R5 fields data_dir / save_dir / sysfont_dir above; NULL = defaults.)
    /// System language for "msbt:" texts: 0 = default (American English), else 1 + Eden's
    /// Settings::Language index (1 Japanese, 2 EnglishAmerican, 3 French, 4 German, 5 Italian,
    /// 6 Spanish, 7 Chinese, 8 Korean, 9 Dutch, 10 Portuguese, 11 Russian, 12 Taiwanese,
    /// 13 EnglishBritish, 14 FrenchCanadian, 15 SpanishLatin, 16 ChineseSimplified,
    /// 17 ChineseTraditional, 18 PortugueseBrazilian, 19 Polish, 20 Thai).
    int language;
    /// R6, optional: the game's RomFS through callbacks when `romfs_dir` is NULL (see PnRtRomfs).
    /// All fields NULL = none.
    PnRtRomfs romfs;
    /// Optional: what the host gives for a package's load plan (guest helper); see PnRtCode. All zero = a plan is not applied.
    PnRtCode helper;
    /// Optional: the host's stop of the game's threads; see PnRtGuest. One per process (the runtime's stop is process-wide state).
    PnRtGuest guest;
} PnRtConfig;

/// Creates a runtime for `config`. NULL when the package has no usable manifest for the title
/// (the reason is logged). `config` need not outlive this call: its callback tables are copied and its strings and files
/// are read here. The user pointers inside it must stay valid until pn_rt_destroy.
PnRt* pn_rt_create(const PnRtConfig* config);
void pn_rt_destroy(PnRt* rt);

/// One runtime tick (sample -> page logic -> redraw dispatch). Call at PN_RT_TICK_HZ, and not while the game is suspended.
void pn_rt_tick(PnRt* rt);

/// The second screen's size in pixels, when it is known or changes (the page's view; PnRtConfig's panel_w / panel_h until then):
/// what "@screen.*" reports, what picks a package's alternate canvas, and the frame of reference of pn_rt_touch. Any thread.
void pn_rt_set_panel(PnRt* rt, uint32_t w, uint32_t h);

/// Companions off for this launch (Eden Duo's dual screen mode "Off", mods/mod_launch_gate.h): set before pn_rt_create, which
/// then selects no package, so no runtime starts and no load plan reaches the game. Process-wide.
void pn_rt_set_companions_disabled(int disabled);

/// Whether the second screen shows the page (the runtime's "__aux_present"; 1 after pn_rt_create). Hidden, a tick skips the
/// sampler and the page (only a module that asked to tick while hidden runs), controller focus ends, and every finger still
/// down is released, as Eden does when its second surface goes away: a module never sees a pointer stuck down.
void pn_rt_set_present(PnRt* rt, int shown);

/// The game was suspended (1) or is about to run again (0). Each call moves the load plan's mailbox epoch on by one (the word in
/// the guest mailbox and "__mailbox_epoch"), as Eden does at every pause and every resume: a helper or module that waits for an
/// answer through the mailbox learns that time stood still in between. Call after the game was told to stop, and before it runs.
void pn_rt_lifecycle(PnRt* rt, int suspended);

/// The controller as the game's player 1 has it, before the pad gate: `npad_id` is the npad it is on (0 = No1, 0x20 = Handheld),
/// buttons are nn::hid::NpadButton bits (0..15 the buttons, 16..23 the sticks' directions), axes lx, ly, rx, ry in -32767..32767.
/// Call once a tick, before pn_rt_tick; the runtime reads it for controller focus mode. The other of the two npads holds the
/// same state and reads as not connected.
void pn_rt_pad_state(PnRt* rt, uint32_t npad_id, uint64_t buttons, const int32_t axes[4]);

/// The pad gate, for the host's HID where it composes what the game reads: filters one state of npad slot `slot` (0..7 = No1..No8,
/// 8 = Handheld, 9 = Other) in place. While the second screen has the controller's focus the game gets a neutral pad (only what
/// the companion presses for the game passes), and what was held when focus ended stays hidden until released. Returns 1 while it
/// suppresses. Lock-free; does nothing until a package turns focus mode on, and passes everything through when the runtime
/// has not ticked for half a second (a runtime that stalled or went away must not keep the game's controller).
int pn_rt_pad_gate(int slot, uint64_t* buttons, int32_t axes[4]);

/// The stops of the game's threads so far (PnRtGuest): how many succeeded, how many were given up, and the longest time the
/// game stood still for one, in microseconds (from the request to the resume). Any pointer may be NULL.
void pn_rt_stop_stats(uint64_t* stops, uint64_t* failed, uint64_t* longest_us);

/// Copies the latest published frame into `out_rgba` (w*h uint32 0xAARRGGBB; `*w`/`*h` receive the
/// frame size; when `out_rgba` is NULL only the size is reported). Returns 1 when a frame newer
/// than the previous call's was copied, 0 when nothing new (or nothing published yet).
int pn_rt_frame(PnRt* rt, uint32_t* w, uint32_t* h, uint32_t* out_rgba, size_t out_capacity);

/// Touch input in panel pixels (scaled to the manifest's canvas size internally, as Eden's own
/// hosts do). Call once per finger per tick; the runtime tracks every live finger_id across calls
/// and feeds the full current set to the aux touch mailbox, so multi-finger gestures (pinch-zoom,
/// drag-and-drop) work exactly as on a real second screen. `down` false removes that finger.
void pn_rt_touch(PnRt* rt, uint32_t finger_id, uint32_t x, uint32_t y, int down);

/// Switches to the page with this manifest id (e.g. "gear"). Returns 1 when found.
int pn_rt_set_page(PnRt* rt, const char* page_id);

/// One line: "<package name> page=<id> tick=<n> frames=<n> module=<m> err=<last error or ->"
/// where <m> is the native module's ABI name while its instance runs, "none" for a package
/// without one, or "error: <why>" (R5), and frames is the number of pages published (through the UI sink or for pn_rt_frame;
/// the frames pn_rt_frame took when that is more). Returns the length written (truncated to n-1). Any thread: it is the line as
/// of the last pn_rt_tick (or pn_rt_set_page), kept under a lock; the frames count is as of that tick.
size_t pn_rt_status(PnRt* rt, char* buf, size_t n);

#ifdef __cplusplus
}

#include <functional>
/// What the shim headers call (shim.cpp has the bodies): Core::System::RunWithGuestThreadsSuspended and the emulated
/// controllers the runtime reads for controller focus mode.
namespace PnShim {
/// Runs `fn` with every game thread stopped. False, without running it, when the host cannot stop them now.
bool RunWithGuestStopped(const std::function<void()>& fn);
void SetGuest(const PnRtGuest& guest);
/// Inside the function of RunWithGuestStopped only: how many game threads may be executing in [lo, hi) or return into it
/// (PnRtGuest::stopped_in); -1 when the host cannot tell. For a writer of several instructions (peanuts_patches.cpp's Target).
int StoppedIn(uint64_t lo, uint64_t hi);
void SetPadReader(const PnRtPad& pad);
/// The runtime ticked (or the game is about to run again after a pause): the pad gate stays in force for half a second from here.
void NoteTick();
/// The controller on npad `npad_id` (Core::HID::NpadIdType's value) as pn_rt_pad_state left it.
bool PadConnected(uint32_t npad_id);
uint64_t PadButtons(uint32_t npad_id);
void PadSticks(uint32_t npad_id, int32_t out[4]);
} // namespace PnShim
#endif

#endif /* PEANUTS_RT_H */
