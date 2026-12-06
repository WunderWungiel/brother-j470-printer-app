# MFC-J470DW Printer Application — Phase 5 Implementation Plan (scan buttons)

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** On the printer's panel, Scan → to PC → Image / OCR / E-mail /
File → <this PC> → Start scans on this computer. The pages are saved in a
folder set on the service's web page, and an optional command set there
then runs on them.

**Architecture:**
- **libbrj** gains `skey`, which holds no sockets and no PAPPL. It builds
  the SNMPv1 registration, parses the device's reply and the UDP button
  event, and drops the device's repeated events. It ports
  `tools/skey_probe.py` to C.
- **The service** gains three units, none of which include PAPPL:
  - `buttons_conf`: the button settings, their defaults, checks, and
    `buttons.conf` load and save;
  - `buttons`: the registrar thread, the UDP 54925 listener thread and
    one scan thread per press;
  - `button_action`: one press becomes a scan into the folder, file
    naming, and the post-scan command.

  It also gains `buttons_web`, the PAPPL page `/buttons` and the only one
  of these that includes PAPPL.
- Button scans take the existing device lock as `BRJ_DEV_SCAN`. So eSCL
  reports `Processing`, and prints wait for them, with no change to
  `escl.c` or `driver.c`.
- The PAPPL system is created with the PAM auth service `login`, so
  saving any settings page needs the owner's Unix password. `/buttons`
  also accepts only the service's own user.

**Tech Stack:**
- C17 and meson ≥ 1.3, with PAPPL 1.4.13 and libcups 2.4.
- No new dependencies. SNMP is hand-written BER, as in `skey_probe.py`.
- The tests use Python 3 stdlib for the fake device's SNMP and events,
  and `fake54921.py synth` for the scan.

**Spec:** there is no separate Phase 5 design document. This plan
implements:
- the main design's §3 goal 3, §7.4 Scan buttons and the button part of
  §7.6 Web UI
  (`docs/superpowers/specs/2026-11-27-mfc-j470dw-printer-app-design.md`);
- `docs/protocol/buttons.md`, all of it, and §5 in particular;
- the owner's decisions of 2026-12-06 (below).

Previous plan: `docs/superpowers/plans/2026-12-05-phase4-escl.md`.

### Decisions (owner, 2026-12-06, and builder's calls under main spec §12)

- **Owner:** saving settings needs a login. PAPPL is created with auth
  service `login`. On top of PAPPL's check, `/buttons` accepts a POST only
  when the Basic-auth user is the user the service runs as.
- **Owner:** one image file per page (PNG or JPEG, per button). There is
  no PDF writer. The command gets every file of the press as arguments.
- **Builder:** settings live in `<state_dir>/buttons.conf` (mode 0600).
  Only the web page and the service write it. The PAPPL 1.4 state file
  has no room for extra keys. The user still has one place to edit
  settings, the web page, which keeps §5's "one place" anti-goal.
- **Builder:** the source is chosen per button: auto (the feeder if it
  holds paper, else the glass), glass or feeder. The default is auto,
  through `BRJ_SCAN_SRC_AUTO`.
- **Builder:** a command runs only when the scan ended `BRJ_SCAN_OK`.
  Pages from a failed scan are kept and logged.

## Global Constraints

Every Phase 0–4 global constraint still applies. In particular:

- **Brother code and captures:** never shipped. Committed tests use
  synthetic data. The registration bytes in `test_skey.c` come from
  `tools/skey_probe.py`, our own code.
- **Real device:** live checks run only in Task 7. Announce each one
  first, with what to load. Button presses and loading the feeder are the
  owner's steps. Scans need no permission. Nothing in this phase prints.
- **Device addressing:** by mDNS name, through the default printer's
  device URI. The same `scan_host` helper as eSCL resolves it again for
  each registration and each scan. Tests use `127.0.0.1`.
- **No PAPPL** in `libbrj/skey.c`, `src/buttons_conf.c`, `src/buttons.c`
  or `src/button_action.c`. Only `src/buttons_web.c` and `src/system.c`
  include PAPPL.
- **Protocol values (`buttons.md` §2–3):**
  - SNMP: v1, community `internal`, a SetRequest (`0xA3`) to UDP 161.
  - OID: `1.3.6.1.4.1.2435.2.3.9.2.11.1.1.0`, with four varbinds in the
    order IMAGE 1, OCR 3, EMAIL 2, FILE 5.
  - Value:
    `TYPE=BR;BUTTON=SCAN;USER="<name>";FUNC=<F>;HOST=<ipv4>:<port>;APPNUM=<n>;DURATION=360;BRID=;`
  - Event: `02 00 <len> 30` followed by ASCII.
- **Timing:**
  - Re-register every 300 s while it succeeds.
  - Retry after 10 s on no reply or an error. After 6 failures in a row,
    retry every 60 s instead.
  - Wait up to 3 s for a reply, and send each request at most 3 times.
  - Drop a repeated event for 10 s.
  - Wait at most 10 s for the device lock.
- **Ports and switches:**
  - `BRJ_BUTTONS=off` disables registration and the listener.
  - `BRJ_BUTTON_PORT`: the event port, 54925 by default. The service
    binds it and advertises it in `HOST=`.
  - `BRJ_DEVICE_SNMP_PORT`: 161 by default.
  - `BRJ_BUTTON_REGISTER_S`: 300 by default. It is for tests.
  - `BRJ_AUTH_SERVICE`: `login` by default. `off` means no auth, which the
    tests use.
- **If UDP 54925 can't be bound, printing and eSCL keep running.** Log an
  error that names brscan-skey. `/buttons` shows "listener not running".
- **LCD name:** 1–15 printable ASCII characters, none of `"`, `;`, `=`.
  The default is the hostname, cut to 15 characters and stripped of
  illegal characters. If nothing is left, `Linux`.
- **Names:** libbrj uses the prefix `brj_skey_`. The service uses
  `brj_buttons_` and `brj_button_`.
- **Branch:** work on `phase5-buttons`. It merges to `main`
  fast-forward only.

## Review Focus

1. **A spoofed button event from another LAN host.** Anyone can send UDP
   to 54925. The listener accepts a datagram only if its source address
   equals the device IPv4 from the latest registration. Anything else is
   logged at debug level and dropped. So a stranger can't trigger a scan,
   or the post-scan command on its output. The test is in Task 3
   (`test_event_from_other_host_ignored`).
2. **The command field as code execution.** The service saves the
   command only from an authorised owner POST with a valid CSRF token.
   It runs the command with `/bin/sh -c <command> brother-j470 <files…>`.
   File names are passed as arguments, never pasted into the command
   string. A newline in the command is refused. Tested in Task 2
   (`test_conf_rejects_newline_in_command`), Task 4
   (`test_command_gets_files_as_args`, using a folder name with a space
   and a `$`) and Task 5 (`test_buttons_post_needs_auth`, and
   `wrong_user_forbidden` in `test_webauth.c`).
3. **Two presses in the same second, or a name already in the folder.**
   An existing file must never be overwritten. If any `<stem>-1.<ext>`
   exists, the stem gets `_2`, `_3`, and so on. Tested in Task 4
   (`test_stem_avoids_existing_file`).
4. **A press while the device is busy** with an eSCL scan, a print or an
   eSCL probe. The press waits up to 10 s for the lock, which covers a
   probe. Then it logs "scanner busy, button press ignored" and the LCD
   times out by itself. It never queues a scan for later. Tested in Task 3
   (`test_press_while_locked_is_dropped`).
5. **Turning on login must not break printing.** CUPS sends jobs without
   credentials. `service-smoke` runs with the default `login` service and
   must still print. The plan does not settle whether PAPPL 1.4.13 asks
   for auth on Print-Job or Get-Printer-Attributes; Task 5 Step 1 checks
   it before anything is built on it.

---

## File Structure

| File | Status | Responsibility |
|---|---|---|
| `libbrj/skey.{c,h}` | new | SNMP registration build, response parse, event parse, dedup |
| `src/buttons_conf.{c,h}` | new | settings struct, defaults, check, load and save `buttons.conf` |
| `src/button_action.{c,h}` | new | one press → scan → files in the folder → command |
| `src/buttons.{c,h}` | new | registrar thread, listener thread, per-press worker, state snapshot |
| `src/webauth.{c,h}` | new | Basic-auth user name from an `Authorization` header (pure) |
| `src/buttons_web.{c,h}` | new | PAPPL `/buttons` page: GET form and status, POST save |
| `src/system.c` | modify | auth service; start and stop buttons; register the page |
| `meson.build` | modify | sources and tests |
| `tests/test_skey.c`, `tests/test_buttons_conf.c`, `tests/test_button_action.c`, `tests/test_buttons.c`, `tests/test_webauth.c` | new | unit tests |
| `tests/integration/fakeskey.py` | new | fake device: SNMP responder and event sender |
| `tests/integration/test_buttons.py` | new | service end to end |
| `docs/usage.md`, `docs/acceptance/phase5.md`, `docs/protocol/buttons.md` | modify/new | Task 7 |

---

### Task 1: libbrj `skey` — registration, reply, event, dedup

**Files:**
- Create: `libbrj/skey.h`, `libbrj/skey.c`, `tests/test_skey.c`
- Modify: `meson.build` (add `libbrj/skey.c` to `libbrj`, and `skey` to
  the first unit-test `foreach`)

**Interfaces:**
- Produces:
  ```c
  typedef enum { BRJ_SKEY_IMAGE, BRJ_SKEY_OCR, BRJ_SKEY_EMAIL, BRJ_SKEY_FILE,
                 BRJ_SKEY_FUNC_COUNT } brj_skey_func_t;
  const char *brj_skey_func_name(brj_skey_func_t f);   // "image","ocr","email","file"
  bool brj_skey_func_parse(const char *name, brj_skey_func_t *f); // the lower-case names
  bool brj_skey_name_valid(const char *name);          // 1–15 printable ASCII, no " ; =
  // One SetRequest, four varbinds (IMAGE, OCR, EMAIL, FILE). Returns length, 0 on
  // overflow or invalid name/ip. host_ip is a dotted IPv4 literal.
  size_t brj_skey_build_registration(uint8_t *buf, size_t cap, const char *user,
      const char *host_ip, int event_port, int32_t request_id, const char *community,
      int duration);
  // A GetResponse (0xA2): request id and error-status. false if malformed.
  bool brj_skey_parse_response(const uint8_t *buf, size_t len, int32_t *request_id,
                               int *error_status);
  typedef struct { brj_skey_func_t func; long seq; char user[16]; } brj_skey_event_t;
  // false if not a SCAN button event (bad header, TYPE≠BR, BUTTON≠SCAN, unknown FUNC).
  // seq = -1 when SEQ is missing or not a number.
  bool brj_skey_parse_event(const uint8_t *buf, size_t len, brj_skey_event_t *ev);
  typedef struct { uint32_t ip; uint16_t port; long seq; int64_t at_ms; } brj_skey_seen_t;
  typedef struct { brj_skey_seen_t seen[64]; unsigned next; } brj_skey_dedup_t;
  // true the first time (ip, port, seq) is seen within window_ms; records it.
  bool brj_skey_dedup_fresh(brj_skey_dedup_t *d, uint32_t ip, uint16_t port, long seq,
                            int64_t now_ms, int window_ms);
  ```

- [ ] **Step 1: Generate the expected registration bytes** from our probe:
  ```sh
  python3 -I -c 'import sys; sys.path.insert(0,"tools"); import skey_probe as s; print(s.build_registration("brjtest","192.168.1.79",4660).hex())'
  ```
  Paste the hex into `test_skey.c` as `REG_HEX`.

- [ ] **Step 2: Write the failing tests** in `tests/test_skey.c`:
  - `registration_matches_probe`: build `("brjtest","192.168.1.79",54925,4660,"internal",360)`. The result is byte-equal to `REG_HEX`.
  - `registration_rejects_bad_name`: the names `""`, `"a\"b"`, `"a;b"`,
    `"sixteen-chars-xx"` and `"caf\xc3\xa9"` each return 0.
  - `registration_rejects_non_ipv4`: `"BRW1.local"` and `"::1"` return 0.
  - `registration_overflow`: a cap of 50 returns 0.
  - `response_parses`: a GetResponse built in the test (tag `0xA2`, id
    4660, error 0, one varbind) gives id 4660, error 0. A truncated copy
    (len−3) gives false.
  - `event_parses`: `02 00 76 30` +
    `TYPE=BR;BUTTON=SCAN;USER="root";FUNC=FILE;HOST=192.168.1.79:54925;APPNUM=5;P1=0;P2=0;P3=0;P4=0;REGID=18044;SEQ=1;`
    → FILE, seq 1, user `root`.
  - `event_rejects`: a first byte ≠ 2, byte 3 ≠ `'0'`, `BUTTON=FAX`,
    `FUNC=COPY`, a non-ASCII byte, and len < 5 each give false.
  - `event_missing_seq`: the text without `SEQ=` gives seq −1.
  - `dedup_drops_repeat_within_window`: (ip, port, 7) at 0 ms is fresh,
    at 2000 ms not, and at 12001 ms fresh again. Another port with the
    same seq is fresh.
  - `func_names_roundtrip`: each `name` → `parse` gives the same enum.
    `"IMAGE"` gives false.

- [ ] **Step 3: Run** `meson test -C build skey --verbose`. Expect it to
  fail to build because `skey.h` is missing.

- [ ] **Step 4: Implement `libbrj/skey.c`.** BER is short-form or
  `0x81`/`0x82` long-form lengths. Integers are minimal two's complement,
  as `ber_int` is in the probe. The response parser must check every
  length against the buffer before reading.

- [ ] **Step 5: Run** `meson test -C build skey`. Expect PASS.

- [ ] **Step 6: Commit** `libbrj: skey registration and event codec`.

---

### Task 2: Button settings and `buttons.conf`

**Files:**
- Create: `src/buttons_conf.h`, `src/buttons_conf.c`, `tests/test_buttons_conf.c`
- Modify: `meson.build` (test `buttons_conf`: `tests/test_buttons_conf.c` + `src/buttons_conf.c`, deps `libbrj_dep`)

**Interfaces:**
- Consumes: `brj_skey_func_t`, `brj_skey_name_valid`, `brj_skey_func_name`
  (Task 1); `brj_scan_source_t`, `brj_scan_mode_t`, `brj_out_format_t`.
- Produces:
  ```c
  typedef struct {
    brj_scan_source_t source;  // AUTO, FLATBED, ADF
    brj_scan_mode_t mode;
    int dpi;                   // one of model->scan resolutions
    brj_out_format_t format;   // BRJ_OUT_PNG or BRJ_OUT_JPEG only
    char command[1024];        // "" = none
  } brj_button_action_t;
  typedef struct {
    bool enabled;
    char lcd_name[16];
    char folder[1024];         // absolute
    brj_button_action_t action[BRJ_SKEY_FUNC_COUNT];
  } brj_buttons_conf_t;
  // home and hostname are passed in so tests are deterministic.
  void brj_buttons_conf_default(brj_buttons_conf_t *c, const char *home, const char *hostname);
  bool brj_buttons_conf_check(const brj_model_t *m, const brj_buttons_conf_t *c,
                              char *err, size_t errlen);
  // Missing file → defaults, true. Unknown keys are ignored; a bad value fails (err set).
  bool brj_buttons_conf_load(const brj_model_t *m, const char *path, const char *home,
                             const char *hostname, brj_buttons_conf_t *c, char *err, size_t errlen);
  // Atomic (path.tmp, fsync, rename), mode 0600.
  bool brj_buttons_conf_save(const brj_buttons_conf_t *c, const char *path, char *err, size_t errlen);
  // Applies one form or file key ("enabled", "lcd_name", "folder", "<func>_source",
  // "<func>_mode", "<func>_dpi", "<func>_format", "<func>_command"). "~/" in folder
  // expands with home.
  bool brj_buttons_conf_set(brj_buttons_conf_t *c, const char *key, const char *value,
                            const char *home, char *err, size_t errlen);
  ```
  File format: one `key=value` per line. The value runs to the end of
  the line. Source values are `auto|glass|feeder`. Mode values are
  `color|gray|lineart`. Format values are `png|jpeg`. `enabled` is
  `yes|no`.

- **Defaults:**
  - enabled yes. LCD name from the hostname rule in Global Constraints.
    Folder `<home>/Pictures/Scans`.
  - image: auto, color, 300, jpeg.
  - ocr: auto, gray, 300, png.
  - email: auto, color, 200, jpeg.
  - file: auto, color, 300, jpeg.
  - All commands are empty.

- [ ] **Step 1: Write the failing tests:**
  - `conf_defaults`: with home `/home/u` and host
    `my-very-long-hostname.lan`, `lcd_name` is `my-very-long-ho`, the
    folder is `/home/u/Pictures/Scans`, and each action is as above. Host
    `"\"\";;"` gives `Linux`.
  - `conf_roundtrip`: set every key to a non-default value, save, load,
    and `memcmp`-equal fields. The file mode is 0600.
  - `conf_missing_file_is_default`.
  - `conf_rejects_newline_in_command`: `set("ocr_command","a\nb")` gives
    false.
  - `conf_rejects_lineart_jpeg`: `file_mode=lineart` with
    `file_format=jpeg` fails `check` with a message that names `file`.
  - `conf_rejects_bad_values`: `image_dpi=250`, `folder=relative/path`,
    `lcd_name=a;b` and `email_source=adf2` each give false.
  - `conf_tilde_expands`: `folder=~/Scans` gives `/home/u/Scans`.
  - `conf_unknown_key_ignored_on_load`.
  - `conf_command_keeps_equals_and_spaces`:
    `ocr_command=ocrmypdf -l eng+pol "$1" out=x.pdf` round-trips exactly.
- [ ] **Step 2: Run** `meson test -C build buttons_conf`. Expect FAIL
  (does not build).
- [ ] **Step 3: Implement `src/buttons_conf.c`.**
- [ ] **Step 4: Run.** Expect PASS.
- [ ] **Step 5: Commit** `buttons: settings and buttons.conf`.

---

### Task 3: Registrar and listener (`src/buttons.c`)

**Files:**
- Create: `src/buttons.h`, `src/buttons.c`, `tests/test_buttons.c`
- Modify: `meson.build` (test `buttons`: `tests/test_buttons.c`, `src/buttons.c`, `src/button_action.c`, `src/buttons_conf.c`, `src/devlock.c`; `timeout: 120`)

Task 4's `button_action.c` is linked here. Create `src/button_action.h`
now, with the exact declarations from Task 4's Interfaces block. Add a stub
`src/button_action.c` whose `brj_button_run` calls `c->run` once with
`NULL` pages and returns its result, so the tests can count runs. Task 4
replaces the stub.

**Interfaces:**
- Consumes: Task 1 and Task 2. `brj_devlock_wait` and
  `brj_devlock_release` (`BRJ_DEV_SCAN`).
- Produces:
  ```c
  typedef brj_scan_result_t (*brj_buttons_run_fn)(const brj_model_t *, const char *host,
      const brj_scan_opts_t *, const brj_scan_request_t *, brj_scan_page_fn, void *,
      char *err, size_t errlen);              // = brj_scan_run's signature
  typedef struct brj_buttons_cfg_s {
    const brj_model_t *model;
    bool (*get_host)(void *ctx, char *buf, size_t len); void *host_ctx;
    int snmp_port;          // 161
    int event_port;         // 54925
    int scan_port;          // 54921
    const char *community;  // "internal"
    int register_interval_s;// 300
    int retry_interval_s;   // 10, then 60 after 6 failures
    int reply_timeout_ms;   // 3000
    int dedup_window_ms;    // 10000
    int lock_wait_ms;       // 10000
    brj_buttons_run_fn run; // brj_scan_run
    void (*log)(void *ctx, int level, const char *msg); void *log_ctx; // 0–3 as eSCL
  } brj_buttons_cfg_t;
  void brj_buttons_cfg_default(brj_buttons_cfg_t *c);

  typedef enum { BRJ_REG_OFF, BRJ_REG_PENDING, BRJ_REG_OK, BRJ_REG_NO_REPLY,
                 BRJ_REG_ERROR, BRJ_REG_NO_HOST } brj_reg_state_t;
  typedef struct {
    bool listening;                 // UDP port bound
    brj_reg_state_t reg;
    int reg_error_status;           // SNMP error-status when BRJ_REG_ERROR
    char device_ip[16], local_ip[16];
    time_t reg_time;                // last successful registration, 0 = never
    bool press_seen; brj_skey_func_t last_func; time_t last_press;
    bool scanning;
    brj_scan_result_t last_result; int last_pages; char last_error[256];
  } brj_buttons_state_t;

  typedef struct brj_buttons_s brj_buttons_t;
  // Never NULL except on OOM. If the port can't be bound, state.listening is false
  // and registration is not attempted (the device would send to a port we don't own).
  brj_buttons_t *brj_buttons_start(const brj_buttons_cfg_t *c, const brj_buttons_conf_t *conf);
  void brj_buttons_set_conf(brj_buttons_t *b, const brj_buttons_conf_t *conf); // re-registers now
  void brj_buttons_get_state(brj_buttons_t *b, brj_buttons_state_t *st);
  void brj_buttons_stop(brj_buttons_t *b);   // cancels a running scan, joins all threads
  ```
- **Behaviour:**
  - **Registrar thread.** On each round:
    1. Call `get_host` and resolve it with `getaddrinfo(AF_INET)`.
    2. Find the local IPv4 with a UDP `connect` and `getsockname`.
    3. Send the registration. Accept only a reply whose request id
       matches.
    4. Sleep until the next round on a condvar, so `set_conf` and `stop`
       wake it.

    `enabled=no` → `BRJ_REG_OFF`, with nothing sent. The entries expire
    on the device in 360 s.
  - **Listener thread.** It `poll`s the bound socket with a 250 ms tick,
    so it can stop. A datagram is accepted only if all of these hold:
    - its source IP equals the latest resolved device IP;
    - it parses as an event;
    - its `USER` equals the current LCD name;
    - it is fresh by dedup.

    Accepted presses start a worker. If a worker is already running, the
    press is logged and dropped.
  - **Worker:**
    1. `brj_devlock_wait(BRJ_DEV_SCAN, …)`, with a canceled-callback that
       returns true once `lock_wait_ms` has passed or on stop. On a
       timeout, log `"scanner busy, button press ignored"` (warn) and
       end.
    2. `brj_button_run(...)` (Task 4).
    3. Release the lock and record the result in the state.
  - Log lines (info):
    - `"Registered as \"%s\" with %s (from %s)"`, only on a change of
      state or address, so the journal does not grow every 5 minutes;
    - `"Button %s pressed"`;
    - `"Button %s: %d page(s) saved to %s"`;
    - on failure, `"Button %s: %s"`.

- [ ] **Step 1: Write the failing tests** in `tests/test_buttons.c`. A
  fake device thread binds UDP on 127.0.0.1 at a free port and answers
  each SetRequest with a GetResponse that echoes its id. It records the
  request. `get_host` returns `"127.0.0.1"`, and the event port is a free
  port.
  - `registers_on_start`: within 2 s the fake has one request. Its first
    varbind value has `USER="brjtest"`, `HOST=127.0.0.1:<event_port>`
    and `FUNC=IMAGE`. The state is `BRJ_REG_OK`.
  - `reregisters_on_interval`: with `register_interval_s=1`, at least 3
    requests arrive within 3.5 s.
  - `retries_on_no_reply`: the fake stays silent. Use
    `reply_timeout_ms=300` and `retry_interval_s=1`. After 1.5 s the state
    is `BRJ_REG_NO_REPLY`, and the first round sent 3 copies about 300 ms
    apart.
  - `set_conf_reregisters_with_new_name`: change `lcd_name` to `other`.
    Within 1 s the fake sees `USER="other"`.
  - `disabled_sends_nothing`: `enabled=no`. After 1.5 s the fake has
    seen no request, and the state is `BRJ_REG_OFF`.
  - `duplicate_event_runs_once`: send the same FILE event twice from one
    socket. The stub `run` is called once.
  - `event_from_other_host_ignored`: the same event from a socket bound
    to `127.0.0.2` → 0 runs.
  - `event_for_other_name_ignored`: `USER="someone"` → 0 runs.
  - `press_while_locked_is_dropped`: hold `brj_devlock_try(BRJ_DEV_PRINT)`
    and use `lock_wait_ms=300`. Send an event. 0 runs, the warn log
    contains `scanner busy`, and the lock is still held by PRINT.
  - `port_in_use_keeps_running`: bind the event port first. `start` still
    returns a handle, with `listening` false and no request sent.
  - `stop_joins_cleanly`: start, stop within 100 ms, and no thread is
    left behind (run under the meson test timeout).
- [ ] **Step 2: Run** `meson test -C build buttons`. Expect FAIL.
- [ ] **Step 3: Implement `src/buttons.c`.** Implement the stub too.
- [ ] **Step 4: Run.** Expect PASS. Also run
  `meson test -C build buttons --repeat 20` to look for races.
- [ ] **Step 5: Commit** `buttons: registrar and event listener`.

---

### Task 4: Press → scan → files → command (`src/button_action.c`)

**Files:**
- Create: `src/button_action.h`, `src/button_action.c` (this replaces the
  stub), `tests/test_button_action.c`
- Modify: `meson.build` (test `button_action`: `tests/test_button_action.c`, `src/button_action.c`, `src/buttons_conf.c`, deps `libbrj_dep, threads_dep`)

**Interfaces:**
- Consumes: `brj_buttons_cfg_t` (Task 3), `brj_buttons_conf_t` (Task 2),
  `brj_scan_page_write`, `brj_scan_request_default`.
- Produces:
  ```c
  // Picks "<folder>/<func>-YYYY-MM-DD-HHMMSS" (local time from *when); if
  // "<stem>-1.<ext>" exists, appends "_2", "_3", … up to _99. false if none free.
  bool brj_button_file_stem(const char *folder, brj_skey_func_t f, const struct tm *when,
                            const char *ext, char *stem, size_t len);
  // Creates the folder (mkdir -p, 0700), scans with conf->action[f] into
  // "<stem>-<n>.<ext>" (n from 1), and on BRJ_SCAN_OK with >= 1 page starts the
  // command, if one is set, without waiting for it. *pages = files written.
  brj_scan_result_t brj_button_run(const brj_buttons_cfg_t *c, const brj_buttons_conf_t *conf,
      brj_skey_func_t f, const char *host, bool (*canceled)(void *), void *cancel_ctx,
      const struct tm *when, int *pages, char *err, size_t errlen);
  ```
- **The command** is started with `posix_spawn`:
  - argv `{"/bin/sh","-c",command,"brother-j470",file1,…,NULL}`;
  - working directory: the folder (`chdir` in a `fork` child is fine
    instead);
  - stdin `/dev/null`, with stdout and stderr inherited, so they reach
    the journal;
  - the environment of the service plus `BRJ_BUTTON=<func name>`.

  A detached reaper thread calls `waitpid`. It logs
  `"Button %s: command exited with status %d"` (info if 0, else warn), or
  the signal.
- The scan request is `brj_scan_request_default` with source, mode and
  dpi from the action. Brightness and contrast stay 50, and the area is
  the whole source.

- [ ] **Step 1: Write the failing tests.** A stub `run` emits N synthetic
  grey pages (as `test_escl_core.c`'s `run` does) and records the
  request. The folder is a `mkdtemp` directory with a space and a `$` in
  its name.
  - `scan_writes_numbered_files`: a FILE press with format png and a
    3-page stub gives `file-2026-12-06-143005-1.png` to `-3.png`. Each is
    a valid PNG (check the signature), and `*pages` is 3.
  - `request_follows_action`: an action of glass, gray, 600 gives the
    stub `{FLATBED, GRAY, 600, 50, 50, {0}}`.
  - `stem_avoids_existing_file`: create `image-…-1.jpg`. The stem ends
    `_2`. With `_2-1.jpg` there too, it ends `_3`.
  - `folder_created`: a non-existent nested folder is created with mode
    0700.
  - `command_gets_files_as_args`: the command is
    `printf '%s\n' "$BRJ_BUTTON" "$@" > args.txt`. After the run, wait up
    to 2 s for `args.txt`. Its lines are `ocr` and then the absolute paths
    of the 2 pages, exactly as written. The `$` and the space in the
    folder are intact.
  - `no_command_on_failure`: the stub delivers 1 page and then returns
    `BRJ_SCAN_ERR_IO`. The page file exists, `args.txt` never appears
    (wait 1 s), and the result is `IO`.
  - `empty_command_spawns_nothing`.
  - `unwritable_folder_fails_cleanly`: the folder is under a
    `chmod 0500` dir. The result is `BRJ_SCAN_ERR_SINK`, err names the
    folder, and the stub is never called. Skip when running as root.
- [ ] **Step 2: Run** `meson test -C build button_action`. Expect FAIL.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Run** `meson test -C build button_action buttons`.
  Expect PASS.
- [ ] **Step 5: Commit** `buttons: scan to folder and post-scan command`.

---

### Task 5: Login, `/buttons` web page, service wiring

**Files:**
- Create: `src/webauth.{c,h}`, `src/buttons_web.{c,h}`, `tests/test_webauth.c`
- Modify: `src/system.c`, `meson.build` (add the new `src/` files to `brother-j470`, plus the test `webauth`)

**Interfaces:**
- Produces:
  ```c
  // webauth.h (no PAPPL) — "Basic <base64(user:pass)>" → user. false for other
  // schemes or bad base64.
  bool brj_basic_auth_user(const char *authorization, char *user, size_t len);
  // true only if authorization is Basic for exactly `owner`.
  bool brj_webauth_owner_ok(const char *authorization, const char *owner);
  // buttons_web.h
  typedef struct brj_buttons_web_s brj_buttons_web_t;
  brj_buttons_web_t *brj_buttons_web_add(pappl_system_t *system, brj_buttons_t *b,
      const brj_model_t *m, const char *conf_path, const char *home, const char *hostname,
      bool owner_only);   // registers "/buttons" and a navigation link "Scan buttons"
  void brj_buttons_web_free(brj_buttons_web_t *w);   // after papplSystemRun returns
  ```
- **The page.** GET shows:
  - Status:
    - "Listening on UDP <port>", or "Not listening: port <port> is in use
      (is brscan-skey running?)";
    - the registration state, with device IP, local IP and time;
    - the last press, with its function, time, result and page count.
  - A form, from `papplClientHTMLStartForm`:
    - `enabled`, `lcd_name` and `folder`;
    - per function a fieldset with selects for source, mode, dpi (from
      the model's list) and format, and a text input for the command.

  POST:
  1. Call `papplClientHTMLAuthorize`. If it returns false, PAPPL has
     already answered.
  2. If `owner_only`, `brj_webauth_owner_ok(httpGetField(…,
     HTTP_FIELD_AUTHORIZATION), getpwuid(geteuid())->pw_name)` must hold. Otherwise answer 403 with the
     page "Only <owner> can change scan-button settings."
  3. `papplClientGetForm` and `papplClientIsValidForm` (CSRF).
  4. `brj_buttons_conf_set` for each key, then `check`, then `save`, then
     `brj_buttons_set_conf`.
  5. Show the page again with "Saved." or the error message.

  Checkboxes are missing from the form when unchecked. So `enabled` is
  set from its presence.
- **`system.c`:**
  - `papplSystemCreate(..., auth_service, false)`, where `auth_service`
    = `BRJ_AUTH_SERVICE` (default `login`; `off` → `NULL`).
  - In `brj_server_cb`, after `start_scanner`, call `start_buttons`:
    1. load `<state_dir>/buttons.conf` (a load error is logged and the
       defaults are used);
    2. fill `brj_buttons_cfg_t` from the env vars in Global Constraints,
       using `scan_host` and `scan_log`;
    3. `brj_buttons_start`, then `brj_buttons_web_add`.

    `BRJ_BUTTONS=off` skips all of it.
  - After `papplSystemRun`, stop in this order: buttons, then eSCL, then
    `papplSystemDelete`, then free the web context.
  - `state_dir` is needed in `brj_server_cb`. Factor the
    `pick_dir(... "BRJ_STATE_DIR" ...)` call so both callers use it.

- [ ] **Step 1: Check PAPPL's auth behaviour before building on it.**
  Build `main` with `auth_service="login"` hard-coded on a throwaway
  branch, and start it with the test env. Then check:
  - `curl -s -o /dev/null -w '%{http_code}' -X POST localhost:<port>/network`
    gives 401;
  - `ipptool -tv ipp://localhost:<port>/ipp/print/MFC-J470DW get-printer-attributes.test`
    passes without credentials;
  - a print through `tests/integration/service-smoke.sh` passes;
  - a GET of `/` gives 200.

  Write the results in the commit message of Step 8. **If printing or
  Get-Printer-Attributes now needs credentials, stop and report to the
  owner. Do not work around it.**
- [ ] **Step 2: Write the failing `tests/test_webauth.c`:**
  - `basic_user`: `"Basic YWxpY2U6czNjcjN0"` gives `alice`.
  - `basic_colon_in_password`: `alice:a:b` gives `alice`.
  - `not_basic`: `"Bearer x"` gives false.
  - `bad_base64`: `"Basic !!!"` gives false.
  - `user_too_long`: a cap of 4 for `alice` gives false.
  - `owner_ok`: Basic for `alice` with owner `alice` gives true. Owner
    `alicex` gives false, and so does a NULL header.
  - `wrong_user_forbidden`: Basic for `mallory` with owner `alice` gives
    false.
- [ ] **Step 3: Run.** Expect FAIL. **Implement it** with `httpDecode64_3`
  from libcups. **Run** again. Expect PASS.
- [ ] **Step 4: Implement `buttons_web.c` and the `system.c` wiring.**
- [ ] **Step 5: Add to `tests/integration/test_buttons.py`** (created
  here; Task 6 extends it, with the `Service` helper copied from
  `test_escl.py` and extended with `BRJ_BUTTON_PORT`,
  `BRJ_DEVICE_SNMP_PORT`, `BRJ_AUTH_SERVICE`):
  - `test_buttons_page_lists_settings`: with `BRJ_AUTH_SERVICE=off`, GET
    `/buttons` gives 200. The body contains `name="lcd_name"`, four
    `_command` inputs and the default folder under the test's `HOME`.
  - `test_buttons_post_saves`: GET the page, take the CSRF token from
    `name="session-key"`, and POST `lcd_name=tester`,
    `ocr_command=true`. The response says `Saved.`, `buttons.conf`
    contains `lcd_name=tester` and has mode 0600.
  - `test_buttons_post_needs_auth`: with the default `login`, a POST
    without `Authorization` gives 401, and `buttons.conf` is unchanged.
  - `test_bad_setting_shows_error`: a POST with `file_mode=lineart` and
    `file_format=jpeg` shows the error naming `file`. The file is
    unchanged.
- [ ] **Step 6: Run** `meson test -C build` (everything). `service-smoke`
  and `escl-service` must still pass.
- [ ] **Step 7: Make `service-smoke.sh` and `test_escl.py` set
  `BRJ_BUTTONS=off`**, unless they already pass with buttons on. They must
  not bind 54925 on the developer's machine during tests.
- [ ] **Step 8: Commit** `service: login, /buttons settings page, start buttons`.

---

### Task 6: End to end with a fake device

**Files:**
- Create: `tests/integration/fakeskey.py`
- Modify: `tests/integration/test_buttons.py`, `meson.build` (test `buttons-service`, like `escl-service`, with env `BRJ_SKEY_FAKE`)

**Interfaces:**
- `fakeskey.py --snmp-port P --log FILE`:
  - It answers each SetRequest with a GetResponse that echoes the id and
    the varbinds, error 0. It reuses `skey_probe.decode_message` by
    importing `tools/skey_probe.py` through its path.
  - It logs one JSON line per request: `{"user":…, "host":…, "funcs":[…]}`.
  - `--silent` makes it never reply.
- A test helper sends an event, as the device does, to
  `127.0.0.1:<BRJ_BUTTON_PORT>`. It uses
  `02 00 <len+5> 30 TYPE=BR;BUTTON=SCAN;USER="<name>";FUNC=<F>;HOST=…;APPNUM=<n>;P1=0;P2=0;P3=0;P4=0;REGID=1;SEQ=<s>;`,
  sent twice, 0.2 s apart.

- [ ] **Step 1: Write the failing tests** in `test_buttons.py`. Each uses
  `fake54921.py synth` for the scan, with `HOME` set to a temp dir and
  `BRJ_AUTH_SERVICE=off`.
  - `test_registers_with_fake`: within 3 s the fake logs `user` = the
    default LCD name, `host` = `127.0.0.1:<BRJ_BUTTON_PORT>`, and funcs
    `IMAGE,OCR,EMAIL,FILE`.
  - `test_press_scans_to_folder`: a FILE event sent twice gives exactly
    one `file-*-1.jpg` in `~/Pictures/Scans` within 15 s. The service log
    has one `Button file pressed`.
  - `test_adf_press_saves_all_pages`: with fake `--adf 1 --pages 3` and
    an IMAGE press, files `-1` to `-3` appear.
  - `test_command_runs`: set `email_command` through a POST (as in
    Task 5). After an EMAIL press, a marker file written by the command
    lists the scanned file.
  - `test_escl_reports_processing_during_button_scan`: fake
    `--row-delay-ms 50`. After a press, `GET /eSCL/ScannerStatus` gives
    `Processing` while the scan runs, and `Idle` after it.
  - `test_escl_post_during_button_scan_is_busy`: as above, a
    `POST /eSCL/ScanJobs` during the button scan gives 503.
  - `test_no_reply_shown_on_page`: with fake `--silent`, `/buttons`
    contains `No reply` within 5 s.
  - `test_port_in_use`: the test binds the button port first. The
    service still starts, eSCL answers, and `/buttons` contains
    `in use`.
  - `test_buttons_off`: `BRJ_BUTTONS=off`. No request reaches the fake
    in 2 s, and `/buttons` gives 404.
- [ ] **Step 2: Run** `meson test -C build buttons-service --verbose`.
  Expect FAIL until `fakeskey.py` exists. **Write it**, then run again.
  Any other failure is a fix in Tasks 3–5 code, on this branch.
- [ ] **Step 3: Run the full suite** with `meson test -C build`. Expect
  all to pass.
- [ ] **Step 4: Commit** `tests: scan buttons end to end with a fake device`.

---

### Task 7: Live acceptance and docs

**Files:**
- Create: `docs/acceptance/phase5.md`
- Modify:
  - `docs/usage.md`;
  - `docs/protocol/buttons.md` (§4's open questions, as observed);
  - `docs/superpowers/specs/2026-11-27-mfc-j470dw-printer-app-design.md`
    (a §7.4 note on `buttons.conf`, the owner-only login, and the
    per-page files).

- [ ] **Step 1: Ask the owner to stop `brscan-skey`** if it is running
  anywhere on this machine, and to open UDP 54925 from the printer if a
  firewall is active. Don't change firewall rules yourself. Then
  restart the service from this branch.
- [ ] **Step 2: Write `docs/acceptance/phase5.md`** in the Phase 4 table
  format (#, action, owner loads, expected, observed). Items:
  1. `/buttons` shows "Registered" within 10 s of the start. On the LCD,
     Scan → to PC → File lists the LCD name.
  2. **File** from the glass, with an A4 page on the glass and the feeder
     empty: one `file-…-1.jpg` at 300 dpi colour in `~/Pictures/Scans`,
     and the LCD leaves "Connecting to PC".
  3. **Image** from the feeder, with 3 pages in the feeder: 3 files.
     Record what the LCD shows at the end.
  4. **OCR** with `ocr_command` = `ocrmypdf --image-dpi 300 "$1" "${1%.png}.pdf"`
     (or `img2pdf "$@" -o out.pdf` if ocrmypdf is missing). A page on
     the glass gives a PDF with selectable text.
  5. **E-mail** with `email_command` = `xdg-email --attach "$1"`. The mail
     client opens with the scan attached. If it doesn't, record why,
     because the systemd user environment may lack `DISPLAY` or
     `WAYLAND_DISPLAY`. Document the
     `systemctl --user import-environment` fix in usage.md.
  6. **Glass "Next page?" → Yes:** record what reaches the wire. Is it
     another event or another session? Does a second file appear?
  7. Press during an eSCL scan from Simple Scan: the log says "scanner
     busy", the LCD gives up by itself, and the Simple Scan page is
     fine.
  8. Change the LCD name on `/buttons`. Within a few seconds the panel
     shows the new name, and the old one is gone within about 6 min.
  9. Untick "enabled": within about 6 min the name leaves the LCD list.
  10. Restart the service: the name is still listed, and a press right
      after the restart works.
  11. A POST to `/buttons` from the browser asks for a login. The owner's
      password is accepted, and another local account (if one exists)
      gets 403. Printing from the desktop still needs no password.
  12. Printer asleep (wait for sleep): record whether SNMP wakes it, and
      how long registration takes after it wakes.
- [ ] **Step 3: Run the checklist with the owner,** item by item. Announce
  each item and what to load, and record what was observed. Each failure
  becomes a fix on this branch, with a test that reproduces it against
  the fakes. Then rerun the item.
- [ ] **Step 4: Add "Scan buttons" to `docs/usage.md`.** Cover:
  - the panel path;
  - the `/buttons` page and its login;
  - the folder and the file names;
  - how commands get their files, with `"$@"` and `BRJ_BUTTON` and
    examples;
  - UDP 54925 and the firewall;
  - the brscan-skey conflict;
  - `BRJ_BUTTONS=off`, `BRJ_BUTTON_PORT` and `BRJ_AUTH_SERVICE`;
  - that the service kills a running command when it stops (systemd
    stops the whole unit).
- [ ] **Step 5: Run** `meson test -C build`. Expect all to pass.
- [ ] **Step 6: Commit** `phase 5: live acceptance and docs`. Then
  finish the branch with superpowers:finishing-a-development-branch,
  fast-forward only.

## After this plan

Phase 6 (polish) picks up:
- device asleep and Wi-Fi drops, in registration and in scans;
- jam and cover-open in scans;
- a backoff policy based on item 12's findings;
- the colour calibration rounds.
